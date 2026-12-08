# SPDX-License-Identifier: GPL-2.0-only
"""One device/release session shared by the Windows and macOS front ends."""
import copy
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile
import threading
import time
import uuid

from flasher_app_update import trial_build
from nb4_releases import ReleaseClient, bootloader_required, image_bootloader_generation, update_decision
from nb4_usb_update import (InstallationUnconfirmed, UpdateError, discover, probe,
                            read_installation_status, release, run_update)
from nb4_update_image import HEADER
from nb4_trial_catalog import TrialCatalog
from nb4_maintenance import TARGETS, connection
from nb4_rf_transfer import AssetClient, publish_assets, receiver_files, reboot_into_update

REPLUG = 'Unplug USB, plug it again and choose ApexTX Flasher on the radio.'


@dataclass(frozen=True)
class PendingRecovery:
    serial: str
    target: int
    operation: str
    application: tuple
    rom_sha256: str | None = None

    def matches(self, device):
        return (device.get('serial') == self.serial and
                device.get('target') in (self.target, None))


def maintenance_mode(device):
    return device.get('state') == 'normal' and device.get('maintenance') is True


def matches_radio(record, device):
    return (record['serial'] == device.get('serial') and
            device.get('target') in (None, record['target']))


def recovery_pending(record):
    restoration = record.get('factory_restoration', {}).get('state')
    return restoration in ('reconnect_for_nor', 'restoring_nor', 'reconnect_rom',
                           'restoring_internal', 'recovery_required') or (
        restoration != 'complete' and (
            any(step['state'] in ('staged', 'running', 'verifying', 'recovery_required') for step in record['steps'].values()) or
            any(record.get(key, {}).get('state') in ('running', 'recovery_required')
                for key in ('nor_restoration', 'internal_restoration'))))


def trial_checkpoint_active(plan):
    return bool(plan and plan.is_trial() and plan.record.get('backup') and
                plan.record['steps']['application']['state'] in ('running', 'verifying', 'current', 'complete', 'recovery_required') and
                plan.record.get('factory_restoration', {}).get('state') != 'complete')


def downloads_directory():
    home = Path.home()
    directory = None
    try:
        if sys.platform == 'win32':
            import winreg

            key = r'Software\Microsoft\Windows\CurrentVersion\Explorer\User Shell Folders'
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key) as folders:
                value, _ = winreg.QueryValueEx(folders, '{374DE290-123F-4565-9164-39C4925E467B}')
                directory = Path(winreg.ExpandEnvironmentStrings(value))
        elif sys.platform == 'linux':
            config = Path(os.environ.get('XDG_CONFIG_HOME') or home / '.config')
            with (config / 'user-dirs.dirs').open(encoding='utf-8') as stream:
                value = re.search(r'^XDG_DOWNLOAD_DIR="([^"\n]+)"$', stream.read(16384), re.MULTILINE)
            if value:
                path = value[1]
                directory = Path(str(home) + path[5:] if path == '$HOME' or path.startswith('$HOME/') else path)
    except (OSError, ValueError, TypeError):
        pass
    return directory if directory and directory.is_absolute() else home / 'Downloads'


class FlasherSession:
    def __init__(self, client=None):
        self.client = client or ReleaseClient()
        self.trial_catalog = TrialCatalog(Path(__file__).with_name('trial-firmware')) if trial_build() else None
        self.lock = threading.RLock()
        self.usb_lock = threading.RLock()
        self.stop = threading.Event()
        self.wake = threading.Event()
        self.device = dict(state='searching')
        self.offer = None
        self.inventory = None
        self.inventory_time = 0
        self.integrated = None
        self.integrated_view = None
        self.backup_lookup_key = None
        self.saved_backup = None
        self.unavailable_recovery = None
        self.bootloader_install = None
        self.app_updating = False
        self.editor_dirty = False
        self.saved_recovery_unreadable = False
        self.pending_recovery = None
        self.recovery_stage = None
        self.next_application_check = 0
        self.preview = True  # ApexTX is currently an alpha; clearly labelled in the UI.
        self.release_error = None
        self.checking = False
        self.next_check = 0
        self.cache_key = None
        self.status = dict(running=False, progress=0, message='', error=False,
                           operation=None, serial=None, target=None, rf_assets_skipped_for_space=False,
                           rf_storage_shortfall=None, recovery_result=None)

    def snapshot(self):
        with self.lock:
            offer = None
            selected = self.bootloader_install['offer'] if self.bootloader_install else self.offer
            if selected:
                offer = {k: selected[k] for k in ('id', 'version', 'prerelease', 'url', 'target')}
                offer['bootloader'] = selected.get('bootloader', 0)
                offer['audio_languages'] = list(selected.get('audio_assets',{}))
                offer['decision'] = update_decision(self.device, selected)
            plan = None
            if self.bootloader_install:
                original = self.bootloader_install['device']
                plan = {k: original.get(k) for k in ('serial', 'target', 'model', 'version')}
                plan['ready'] = (self.device.get('state') == 'recovery' and
                                 self.device.get('serial') == original['serial'])
            hardware = TARGETS.get(self.device.get('target'))
            return copy.deepcopy(dict(self.status, device=self.device, release=offer,
                bootloader_install=plan,
                preview=self.preview, checking=self.checking, release_error=self.release_error,
                app_updating=self.app_updating, components=self.inventory,
                receiver_files=receiver_files(hardware) if hardware and maintenance_mode(self.device) else [],
                integrated=self.integrated_view,
                trial_offer=self.trial_catalog.offer(self.device.get('target')) if self.trial_catalog and self.preview else None,
                trial_checkpoint_active=trial_checkpoint_active(self.integrated) and
                    (not self.device.get('serial') or matches_radio(self.integrated.record, self.device)),
                application_verification=bool(self.pending_recovery or self.integrated_view and
                    self.integrated_view['steps']['application']['state'] == 'verifying' and
                    not self.integrated_view.get('factory_restoration')),
                firmware_retry=self.can_retry_firmware(self.device),
                rom_recovery_retry=bool(self.pending_recovery and self.device.get('state') == 'recovery' and
                    self.pending_recovery.matches(self.device) and
                    (not self.pending_recovery.rom_sha256 or self.recovery_stage == 'rom_retry')),
                recovery_notice=self.recovery_notice(),
                saved_backup=self.saved_backup,
                components_fresh=bool(self.inventory and time.monotonic() - self.inventory_time < 10)))

    def refresh(self, preview=None):
        with self.lock:
            if self.status['running'] or self.app_updating:
                raise UpdateError('An operation is already in progress.')
            if preview is not None and self.bootloader_install:
                raise UpdateError('Finish or cancel the bootloader installation before changing release channels.')
            if preview is not None:
                self.preview = preview
                self.offer = None
                self.release_error = None
                self.checking = bool(self.device.get('target'))
            self.next_check = 0
            self.next_application_check = 0
            self.recovery_stage = None
            self.backup_lookup_key = None
            self.wake.set()

    def scan(self):
        with self.usb_lock:
            with self.lock:
                if self.status['running'] or self.app_updating:
                    return
            try:
                device = probe()
            except Exception as error:
                device = dict(state='error', message=str(error))
            with self.lock:
                # A completed operation belongs to its radio. Keep its restart
                # instruction across a detach, but never show it for another.
                if (not self.bootloader_install and device.get('serial') and self.status['serial'] and
                        (device['serial'] != self.status['serial'] or
                         device.get('target') not in (None, self.status['target']))):
                    self.status.update(operation=None, progress=0, message='',
                                       error=False, serial=None, target=None, rf_assets_skipped_for_space=False,
                                       rf_storage_shortfall=None, recovery_result=None)
                keys = ('state', 'mode', 'serial', 'target')
                if any(device.get(key) != self.device.get(key) for key in keys):
                    self.next_application_check = 0
                    self.recovery_stage = None
                self.device = device
                if (self.inventory and (device.get('state') != 'normal' or
                        device.get('maintenance') is not True or
                        device.get('serial') != self.inventory.get('serial') or
                        TARGETS.get(device.get('target')) != self.inventory.get('target'))):
                    self.inventory = None
                guided = bool(self.bootloader_install)
            if not guided:
                self.find_saved_components(device)
            self.reconcile_application(device)
            with self.lock:
                if guided:
                    self.checking = False
                    return
                key = self.release_key()
                if key is None:
                    self.offer = None
                    self.release_error = None
                    self.cache_key = None
                    self.checking = False
                    return
                if key != self.cache_key:
                    self.offer = None
                    self.release_error = None
                    self.next_check = 0
                if time.monotonic() < self.next_check:
                    return
                self.cache_key = key
                self.checking = True
        # Network I/O never holds the USB lock. A check for another channel or
        # target cannot replace the currently selected offer.
        try:
            offer = self.client.latest(*key, beta_only=True) if trial_build() and key[1] else self.client.latest(*key)
            error = None
        except Exception as cause:
            offer, error = None, str(cause)
        with self.lock:
            if key != self.release_key():
                self.checking = False
                return
            self.offer, self.release_error, self.checking = offer, error, False
            self.next_check = time.monotonic() + (30 if error else 300)

    def release_key(self):
        target = self.device.get('target')
        if trial_build():
            return (target or 1, self.preview)
        if self.device.get('state') in ('ready', 'normal') and target:
            return (target, self.preview)

    def wait_for_application_confirmation(self, device, image, *, rom=False):
        from nb4_integrated_update import APPLICATION_RECONNECT

        _, _, _, size, crc, _, _ = HEADER.unpack(image[-HEADER.size:])
        with self.lock:
            self.pending_recovery = PendingRecovery(device['serial'], device['target'],
                self.status['operation'], (size, crc), hashlib.sha256(image).hexdigest() if rom else None)
            self.next_application_check = 0
            self.recovery_stage = None
            if not rom:
                self.progress(APPLICATION_RECONNECT, 98)

    def can_retry_firmware(self, device):
        pending = self.pending_recovery
        return bool(pending and pending.matches(device) and
                    ((device.get('state') == 'ready' and self.recovery_stage == 'update_retry') or
                     (maintenance_mode(device) and self.recovery_stage == 'application_invalid')))

    def clear_pending_recovery(self, device):
        with self.lock:
            if self.pending_recovery and self.pending_recovery.matches(device):
                self.pending_recovery = None
                self.recovery_stage = None

    def read_pending_recovery(self, pending, device):
        if pending.rom_sha256:
            from nb4_rom_flash import backup_internal

            with tempfile.TemporaryDirectory(prefix='apextx-verify-rom-') as folder:
                image = Path(folder) / 'internal.bin'
                backup_internal(image, lambda *_: None, pending.serial)
                if hashlib.sha256(image.read_bytes()).hexdigest() == pending.rom_sha256:
                    return 'rom_verified'
            return 'rom_retry'
        if device['state'] == 'ready':
            selection = self.pinned_finder(device)(pending.serial)
            if selection is None:
                return None
            state, size, crc, error, received = read_installation_status(selection)
            if (state in (3, 5) and error == 0 and (size, crc) == pending.application and
                    received == size + HEADER.size):
                return 'restart' if state == 3 else 'verified'
            if state in (0, 3, 4):
                return 'update_retry'
            return 'update_wait'
        from nb4_maintenance import read_inventory

        application = read_inventory(pending.serial, TARGETS[pending.target], verified=True).get('application', {})
        if not application.get('valid'):
            return 'application_invalid'
        return 'verified' if (application['bytes'], application['crc32']) == pending.application else 'different'

    def reconcile_application(self, device):
        # scan holds the USB lock. Reserve the shared operation slot while
        # reading so an incoming write cannot supersede the verification.
        identity = (device.get('serial'), device.get('target'))
        with self.lock:
            if self.status['running'] or self.app_updating or time.monotonic() < self.next_application_check:
                return
            plan = self.integrated
            pending = self.pending_recovery
            if (pending and pending.matches(device) and self.recovery_stage not in ('rom_retry', 'update_retry') and
                    (device['state'] == 'recovery' if pending.rom_sha256 else
                     identity[1] == pending.target and (device['state'] == 'ready' or maintenance_mode(device)))):
                operation = pending.operation
                plan = None
            elif (not pending and maintenance_mode(device) and plan and
                  identity == (plan.record['serial'], plan.record['target']) and
                  not plan.record.get('factory_restoration') and
                  plan.record['steps']['application']['state'] in ('verifying', 'recovery_required') and
                  not plan.record['steps']['application'].get('checked_installed_image')):
                operation = 'components'
            else:
                return
            self.next_application_check = time.monotonic() + 4
            self.status['running'] = True
        try:
            if plan:
                plan.verify_application()
                verified = plan.record['steps']['application']['state'] == 'current'
                with self.lock:
                    self.integrated_view = plan.snapshot()
                    self.status.update(operation=operation, serial=identity[0], target=identity[1],
                        progress=100 if verified else 0, error=not verified,
                        message='Installed firmware verified.' if verified else
                            'The installed application does not match the selected firmware.')
            else:
                result = self.read_pending_recovery(pending, device)
                with self.lock:
                    messages = {
                        'verified': 'Installed firmware verified.',
                        'restart': 'Firmware verified, but the radio is still in update mode. Hold the power button on the radio to restart it.',
                        'rom_verified': 'Installation complete and verified. Switch the radio OFF (hold the power button until it is fully off), then switch it ON again to start it.',
                        'different': 'The installed application does not match the selected firmware.',
                    }
                    if result in messages:
                        self.clear_pending_recovery(device)
                        if result == 'rom_verified':
                            self.bootloader_install = None
                        self.status.update(operation=operation, serial=pending.serial, target=pending.target,
                            recovery_result=result, progress=0 if result == 'different' else 100,
                            error=result == 'different', message=messages[result])
                    else:
                        self.recovery_stage = result
        except (OSError, ValueError, RuntimeError):
            # The radio may still be initialising maintenance. Retry only the
            # read and retain the saved expectation.
            if pending:
                with self.lock:
                    self.recovery_stage = 'read_failed'
        finally:
            with self.lock:
                self.status['running'] = False

    def monitor(self):
        while not self.stop.is_set():
            self.scan()
            self.wake.wait(1.5)
            self.wake.clear()

    def progress(self, message, percent):
        with self.lock:
            self.status.update(message=message, progress=percent)

    def app_restart_blocked(self):
        return bool(self.status['running'] or self.recovery_notice())

    def recovery_notice(self):
        device = self.device
        pending = self.pending_recovery
        saved = self.integrated_view
        if pending:
            page = 'recover' if pending.rom_sha256 else 'update'
            if not pending.matches(device):
                reason = 'recoveryOtherRadio' if device.get('serial') else 'recoveryConnect'
            elif pending.rom_sha256:
                reason = {'rom_retry': 'recoveryRetryRom', 'read_failed': 'recoveryReadFailed'}.get(
                    self.recovery_stage, 'recoveryChecking' if device['state'] == 'recovery' else 'recoveryEnterRom')
            elif device['state'] == 'ready':
                reason = {'update_retry': 'recoveryRetryUpdate', 'update_wait': 'recoveryWriting',
                          'read_failed': 'recoveryWriting'}.get(self.recovery_stage, 'recoveryChecking')
            elif maintenance_mode(device):
                reason = {'application_invalid': 'recoveryRetryUpdate', 'read_failed': 'recoveryReadFailed'}.get(
                    self.recovery_stage, 'recoveryChecking')
            elif device['state'] == 'recovery':
                return dict(reason='recoveryRetryRom', page='recover')
            else:
                reason = 'recoveryEnterMaintenance'
            return dict(reason=reason, page=page)
        if self.bootloader_install:
            return dict(reason='recoveryEnterRom', page='update')
        if self.unavailable_recovery or self.saved_recovery_unreadable:
            return dict(reason='recoveryOpenBackup', page='factory')
        if saved and (recovery_pending(saved) or saved.get('outcome') == 'recovery_required'):
            page = 'trial' if saved.get('trial') else 'factory' if saved.get('first_installation') or saved.get('factory_restoration') else 'components'
            if saved.get('factory_restoration'):
                reason = 'recoveryContinueRestore' if device['state'] == 'recovery' and matches_radio(saved, device) else 'recoveryRestoreRom'
            elif saved['steps']['application']['state'] == 'verifying':
                reason = 'recoveryChecking' if maintenance_mode(device) and matches_radio(saved, device) else 'recoveryEnterMaintenance'
            else:
                reason = 'recoveryContinueComponents'
            return dict(reason=reason, page=page)

    def reserve_app_update(self):
        with self.lock:
            if self.editor_dirty:
                raise UpdateError('Save or discard the Editor drafts before updating ApexTX Flasher.')
            if self.app_updating or self.app_restart_blocked():
                raise UpdateError('Finish the radio operation or recovery before updating ApexTX Flasher.')
            self.app_updating = True

    def begin(self, operation):
        with self.lock:
            if self.status['running'] or self.app_updating:
                raise UpdateError('An operation is already in progress.')
            if (operation not in ('components', 'inventory') and
                    (self.unavailable_recovery or (self.integrated and self.integrated.factory_restore_pending()))):
                raise UpdateError('Finish restoring the factory backup before starting another radio operation.')
            self.status.update(running=True, error=False, progress=0, message='',
                               operation=operation, serial=self.device.get('serial'),
                               target=self.device.get('target'), rf_assets_skipped_for_space=False,
                               rf_storage_shortfall=None, recovery_result=None, rf_assets_skipped_busy=False)

    def finish(self, error=None):
        with self.lock:
            if error:
                self.status.update(error=True, message=str(error))
            self.status['running'] = False
        self.wake.set()

    def inventory_choice(self, serial, target):
        with self.lock:
            if (self.bootloader_install or self.device.get('state') != 'normal' or
                    self.device.get('maintenance') is not True or
                    not serial or (serial, target) !=
                    (self.device.get('serial'), self.device.get('target'))):
                raise UpdateError('Select the original radio in its ApexTX Flasher connection mode.')
            return copy.deepcopy(self.device)

    def read_inventory(self, device):
        from nb4_maintenance import TARGETS, read_inventory
        try:
            with self.usb_lock:
                current = probe()
                identity = (device['serial'], device['target'])
                if current.get('state') != 'normal' or current.get('maintenance') is not True or identity != (current.get('serial'), current.get('target')):
                    raise UpdateError('The selected radio changed. Nothing was written.')
                inventory = read_inventory(device['serial'], TARGETS[device['target']], verified=True)
                current = probe()
                if current.get('state') != 'normal' or current.get('maintenance') is not True or identity != (current.get('serial'), current.get('target')):
                    raise UpdateError('The radio disconnected during inventory. Read it again.')
                with self.lock:
                    self.inventory, self.inventory_time = inventory, time.monotonic()
                self.progress('Component versions read. Nothing was written.', 100)
        except Exception as error:
            self.inventory = None
            self.finish(error)
        else:
            self.finish()

    def receiver_file_choice(self, serial, target, index):
        with self.lock:
            device = self.inventory_choice(serial, target)
            if self.pending_recovery:
                raise UpdateError('Reconnect in ApexTX Flasher mode to verify the installed firmware.')
            hardware = TARGETS.get(device['target'])
            if not hardware or type(index) is not int or not any(
                    file['index'] == index for file in receiver_files(hardware)):
                raise UpdateError('Select a receiver file supported by this radio.')
            return device, index

    def copy_receiver_file(self, device, index):
        try:
            with self.usb_lock:
                self.require_maintenance(device)
                hardware = TARGETS[device['target']]
                images = self.catalog_images(device)
                with connection(device['serial'], hardware, verified=True) as port:
                    result = publish_assets(AssetClient(port), hardware, images,
                                            indices=(index,), progress=self.progress)[0]
                if result['state'] == 'skipped_for_space':
                    self.note_rf_storage_shortfall([result])
                    raise UpdateError('The radio needs more free space to copy this receiver file.')
                self.progress('Receiver update file ready.', 100)
        except Exception as error:
            self.finish(error)
        else:
            self.finish()

    def note_rf_storage_shortfall(self, assets):
        skipped = next((asset for asset in assets if asset['state'] == 'skipped_for_space'), None)
        if skipped:
            with self.lock:
                self.status['rf_assets_skipped_for_space'] = True
                if 'free' in skipped:
                    self.status['rf_storage_shortfall'] = {key: skipped[key] for key in ('free', 'required')}

    def require_replaceable_components(self, identifier=None):
        if self.unavailable_recovery and self.unavailable_recovery != identifier:
            raise UpdateError('Open the original saved recovery before starting another installation.')
        if self.integrated and recovery_pending(self.integrated.record) and self.integrated.record['id'] != identifier:
            raise UpdateError('Finish the existing installation or restoration before starting another.')

    @staticmethod
    def backup_root():
        root = Path.home() / 'ApexTX-updates'
        return root / 'trials' if trial_build() else root

    def select_components(self, plan):
        self.remember_components(plan)
        with self.lock:
            self.integrated, self.integrated_view = plan, plan.snapshot()
            self.saved_backup = 'found' if plan.record.get('backup') else 'missing'
            self.backup_lookup_key = (self.device.get('serial'), self.device.get('target'))
            self.unavailable_recovery = None
            self.saved_recovery_unreadable = False

    def find_saved_components(self, device):
        from nb4_integrated_update import IntegratedUpdate

        serial, target = device.get('serial'), device.get('target')
        with self.lock:
            if self.status['running'] or self.app_updating:
                return
            if not isinstance(serial, str) or not re.fullmatch('[0-9A-F]{12}', serial):
                self.backup_lookup_key = None
                self.saved_backup = None
                return
            key = (serial, target)
            if self.backup_lookup_key == key:
                return
            current = self.integrated
            if current and recovery_pending(current.record) and not matches_radio(current.record, device):
                self.backup_lookup_key, self.saved_backup = key, 'other'
                return
            self.saved_backup = 'searching'

        root = self.backup_root() / serial
        folders = set()
        if not root.is_symlink():
            folders.update(path.parent for path in root.glob('*/session.json'))
        try:
            folders.add(self.read_components_marker(root / 'active.json'))
        except (OSError, ValueError, RuntimeError):
            pass
        if current and matches_radio(current.record, device):
            if recovery_pending(current.record):
                folders = {current.root}
            else:
                folders.add(current.root)

        candidates = []
        for folder in folders:
            try:
                record = IntegratedUpdate.read_record(folder)
                if matches_radio(record, device):
                    date = (folder / 'session.json').stat().st_mtime_ns
                    keep_current = bool(current and folder == current.root and recovery_pending(record))
                    candidates.append((keep_current, recovery_pending(record), bool(record.get('backup')),
                                       bool(record.get('first_installation')), date, str(folder), record['id']))
            except (OSError, ValueError, RuntimeError, TypeError, AttributeError):
                continue

        blocked = current.record['id'] if current and recovery_pending(current.record) else None
        state, found = ('unavailable' if blocked else 'missing'), None
        for _, pending, backed_up, _, _, folder, identifier in sorted(candidates, reverse=True):
            if not (pending or backed_up) and state == 'unavailable':
                break
            try:
                plan = IntegratedUpdate.load(folder)
                if plan.record['id'] != identifier or not matches_radio(plan.record, device):
                    raise UpdateError('The saved backup changed while it was being opened.')
                if pending or backed_up:
                    plan.checked_backup()
                found = plan
                break
            except (OSError, ValueError, RuntimeError, KeyError, TypeError, AttributeError):
                state = 'unavailable'
                if pending:
                    blocked = identifier
                    break

        with self.lock:
            if self.status['running'] or self.app_updating:
                return
            if found:
                try:
                    self.select_components(found)
                    return
                except OSError:
                    state = 'unavailable'
                    if recovery_pending(found.record):
                        blocked = found.record['id']
            self.backup_lookup_key, self.saved_backup = key, state
            self.unavailable_recovery = blocked

    def prepare_components(self,data,expected_serial=None,expected_target=None,create_backup=False, *,
                           recovery_plan=None, installed_flash=None, require_trial=False):
        from pathlib import Path
        import tempfile,uuid
        from nb4_integrated_update import IntegratedUpdate,unpack_package,Package
        try:
            if require_trial != trial_build() or (require_trial and not (create_backup or recovery_plan)):
                raise UpdateError('Use the matching ApexTX Flasher to prepare this package.')
            with self.usb_lock:
                device=probe()
                if not device.get('serial') or device.get('state') not in ('normal','ready','recovery'):
                    raise UpdateError('Connect only the transmitter you want to prepare.')
                if device['serial']!=expected_serial: raise UpdateError('The selected transmitter changed before package preparation.')
                if create_backup and device['state']!='recovery':
                    raise UpdateError('Reconnect the original transmitter in rom mode to create a complete backup.')
                if recovery_plan is not None:
                    plan = self.integrated
                    if (not plan or plan.record['id'] != recovery_plan or plan.record['serial'] != expected_serial
                            or device['state'] != 'recovery' or device.get('target') not in (None, plan.package.target)):
                        raise UpdateError('Reconnect the original transmitter in rom mode to prepare the recovery package.')
                    with tempfile.TemporaryDirectory(prefix='apextx-recovery-package-') as folder:
                        package = unpack_package(data, Path(folder)/'package')
                        replacement = Package(package)
                        if (replacement.manifest.get('trial') is True) != require_trial:
                            raise UpdateError('Choose a matching recovery package.')
                        plan.set_recovery_package(replacement)
                    with self.lock: self.integrated_view = plan.snapshot()
                    self.progress('Recovery package verified. Confirm the saved plan to continue.', 100)
                    self.finish()
                    return
                self.require_replaceable_components()
                if require_trial:
                    current = self.integrated
                    if trial_checkpoint_active(current) and matches_radio(current.record, device):
                        raise UpdateError('Restore the original ApexTX checkpoint before preparing another trial.')
                with tempfile.TemporaryDirectory(prefix='apextx-components-') as folder:
                    package=unpack_package(data,Path(folder)/'package')
                    candidate = Package(package)
                    if (candidate.manifest.get('trial') is True) != require_trial:
                        raise UpdateError('Choose a package made for this Flasher.')
                    target = candidate.target
                    if device.get('target') not in (None,target) or expected_target not in (None,target):
                        raise UpdateError('This complete package is for another transmitter.')
                    plan=IntegratedUpdate.create(package,device['serial'],target,
                        self.backup_root()/device['serial']/uuid.uuid4().hex)
                self.select_components(plan)
                if create_backup:
                    self.progress('Backing up both radio memories.',8)
                    plan.backup(lambda message,percent: self.progress(message,8+percent*92//100),
                                installed_flash=installed_flash)
                    with self.lock:
                        self.integrated_view=plan.snapshot()
                        self.saved_backup='found'
                else:
                    self.progress('Complete package verified and prepared offline. Review components and create the recovery backup.',100)
        except Exception as error: self.finish(error)
        else: self.finish()

    def prepare_bundled_trial(self, serial, revision):
        from nb4_backup_agent import read_identified_flash
        from nb4_update_image import VARIANTS

        try:
            if not isinstance(serial, str) or not re.fullmatch(r'[0-9A-F]{12}', serial):
                raise UpdateError('The selected transmitter did not report a valid ROM DFU serial.')
            with self.usb_lock:
                device = probe()
                if (not self.trial_catalog or device.get('state') != 'recovery' or
                        device.get('serial') != serial):
                    raise UpdateError('Reconnect the selected transmitter in ROM DFU to create a checkpoint.')
                self.require_replaceable_components()
                if trial_checkpoint_active(self.integrated) and matches_radio(self.integrated.record, device):
                    raise UpdateError('Restore the original ApexTX checkpoint before preparing another trial.')
                model, installed_flash = read_identified_flash(
                    self.backup_root() / serial / 'trial', serial,
                    lambda message, percent: self.progress(message, min(5, percent * 5 // 22)))
                target = next(value for value, name in VARIANTS.items() if name == model)
                offer = self.trial_catalog.offer(target)
                if not offer or offer['revision'] != revision:
                    raise UpdateError('The selected trial is unavailable for this transmitter.')
                data = self.trial_catalog.package(TARGETS[target])
                self.prepare_components(data, serial, target, create_backup=True,
                                        installed_flash=installed_flash, require_trial=True)
        except Exception as error:
            self.finish(error)

    def download_components(self,device,offer,rom_target=None,create_backup=False):
        from nb4_backup_agent import read_identified_flash
        from nb4_update_image import VARIANTS

        try:
            if trial_build():
                raise UpdateError('Choose a local ApexTX trial package.')
            installed_flash = None
            if create_backup and rom_target is None:
                serial = device['serial']
                if not isinstance(serial, str) or not re.fullmatch('[0-9A-F]{12}', serial):
                    raise UpdateError('The selected transmitter did not report a valid ROM DFU serial.')
                with self.usb_lock:
                    current = probe()
                    if current.get('serial') != serial or current.get('state') != 'recovery':
                        raise UpdateError('The selected transmitter changed before model detection.')
                    self.require_replaceable_components()
                    model, installed_flash = read_identified_flash(
                        self.backup_root() / serial / 'first-install', serial,
                        lambda message, percent: self.progress(message, min(5, percent * 5 // 22)))
                rom_target = next(target for target, name in VARIANTS.items() if name == model)
            if rom_target is not None:
                offer = self.client.latest(rom_target, self.preview)
            if not offer:
                raise UpdateError('No complete release is available for this model.')
            asset=offer.get('package_asset')
            if not asset: raise UpdateError('This release has no complete component package. Choose a local package.')
            data=self.client.download_asset(offer,asset,self.progress)
            with self.usb_lock:
                current=probe()
                if ((current.get('serial'), current.get('target')) != (device['serial'], device.get('target')) or
                        (rom_target is not None and current.get('state') != 'recovery')):
                    raise UpdateError('The selected transmitter changed while downloading.')
                self.prepare_components(data,device['serial'],rom_target or device.get('target'),
                                        create_backup=create_backup, installed_flash=installed_flash)
        except Exception as error: self.finish(error)

    def download_component_audio(self,device,offer,identifier,language):
        from pathlib import Path
        import tempfile
        from nb4_audio_install import safe_extract,read_and_verify_pack
        try:
            with self.lock:
                plan=self.integrated
                if (not plan or plan.record['id']!=identifier or plan.record['serial']!=device['serial'] or
                        plan.record['target']!=device['target'] or plan.package.manifest['release']!=offer['version']):
                    raise UpdateError('The selected radio, package or release changed. Review the component plan.')
            asset=offer.get('audio_assets',{}).get(language)
            if not asset: raise UpdateError('This release has no selected voice pack. Choose a local audio ZIP.')
            data=self.client.download_asset(offer,asset,self.progress)
            with tempfile.TemporaryDirectory(prefix='apextx-voice-download-') as folder:
                archive=Path(folder)/'audio.zip'; archive.write_bytes(data)
                safe_extract(archive,Path(folder)/'pack')
                manifest,_=read_and_verify_pack(Path(folder)/'pack')
                if (manifest['language'],manifest['release'])!=(language,offer['version']):
                    raise UpdateError('The downloaded voice pack does not match the selected language/release.')
            self.component_audio(data,identifier)
        except Exception as error: self.finish(error)

    def component_action(self,identifier,action,component=None,path=None,selected=None,reinstall=False):
        from nb4_integrated_update import TRIAL_DESTINATION

        plan=None
        def progress(message,percent):
            self.progress(message,percent)
            if plan:
                with self.lock:
                    self.integrated_view=plan.snapshot()
                    if plan.record.get('backup'): self.saved_backup = 'found'
        try:
            with self.usb_lock:
                plan=self.integrated
                if not plan or plan.record['id']!=identifier: raise UpdateError('The selected component plan changed.')
                progress('Preparing component action',0)
                if action=='read': plan.inventory()
                elif action=='select': plan.select(selected)
                elif action=='approve': plan.approve()
                elif action=='backup': plan.backup(progress)
                elif action=='attach-backup': plan.attach_backup(path)
                elif action=='storage': plan.prepare_storage()
                elif action=='restore-nor': plan.restore_nor(progress)
                elif action=='restore-application': plan.restore_application(progress)
                elif action=='restore-factory':
                    plan.restore_factory(progress)
                elif action == 'restore-trial' and trial_build():
                    plan.restore_factory(progress, destination=TRIAL_DESTINATION)
                elif action=='restore-apextx':
                    plan.restore_factory(progress, destination='apextx')
                elif action=='restore-audio': plan.restore_audio(path,progress)
                elif action=='audio-pack': plan.add_audio(path)
                elif component in ('module','receiver') and action in ('stage','install','recover','cancel'):
                    plan.rf(component,action,progress,reinstall=reinstall)
                elif action=='install' and component=='application': plan.application(progress)
                elif action=='install' and component=='resources': plan.resources(path,progress)
                elif action=='install' and component=='audio': plan.audio(path,progress)
                else: raise UpdateError('Unsupported component-plan action.')
                with self.lock: self.integrated_view=plan.snapshot()
                if (action == 'install' and component == 'application' and
                        plan.record['steps']['application']['state'] == 'verifying'):
                    from nb4_integrated_update import APPLICATION_RECONNECT
                    self.progress(APPLICATION_RECONNECT, 98)
                elif action not in ('restore-factory', 'restore-apextx', 'restore-trial'):
                    self.progress('Component plan saved. Review the result and the required connection for the next phase.',100)
        except Exception as error:
            if plan:
                with self.lock: self.integrated_view=plan.snapshot()
            self.finish(error)
        else: self.finish()

    def open_components(self, path, serial):
        import tempfile
        from nb4_backup_agent import extract_backup_archive
        from nb4_integrated_update import IntegratedUpdate
        try:
            if not isinstance(path, str) or not path.strip():
                raise UpdateError('Select a complete ApexTX Flasher backup.')
            chosen = Path(path.strip()).expanduser()
            with self.usb_lock:
                device = probe()
                if not serial or serial != device.get('serial'):
                    raise UpdateError('The selected transmitter changed. Reconnect it and try again.')
            if chosen.suffix.lower() == '.zip':
                with tempfile.TemporaryDirectory(prefix='apextx-backup-open-') as folder:
                    extract_backup_archive(chosen, folder)
                    plan = self.import_components_backup(Path(folder), device)
            elif chosen.name == 'backup.json':
                plan = self.import_components_backup(chosen.parent, device)
            else:
                if chosen.name == 'session.json':
                    if chosen.is_symlink():
                        raise UpdateError('Select the original saved backup file.')
                    chosen = chosen.parent
                record = IntegratedUpdate.read_record(chosen)
                if not matches_radio(record, device):
                    raise UpdateError('The saved backup belongs to another radio.')
                self.require_replaceable_components(record['id'])
                if self.integrated and recovery_pending(self.integrated.record) and (
                        self.integrated.record.get('backup_sha256') != record.get('backup_sha256') or
                        not recovery_pending(record)):
                    raise UpdateError('Open the original saved recovery before starting another installation.')
                plan = IntegratedUpdate.load(chosen)
                if plan.is_trial() != trial_build():
                    raise UpdateError('Open this backup with the Flasher used to create it.')
                plan.checked_backup()
            with self.usb_lock:
                if not matches_radio(plan.record, probe()):
                    raise UpdateError('The selected transmitter changed. Reconnect it and try again.')
                self.select_components(plan)
            self.progress('Backup verified. Review the installation or restoration before continuing.', 100)
        except Exception as error: self.finish(error)
        else: self.finish()

    def import_components_backup(self, backup, device):
        if not trial_build():
            return self.import_factory_backup(backup, device)

        from nb4_backup_agent import verify
        from nb4_integrated_update import IntegratedUpdate
        from nb4_storage_backup import file_hash

        manifest = backup / 'backup.json'
        if manifest.is_symlink() or not manifest.is_file() or manifest.stat().st_size > 4096:
            raise UpdateError('Select a complete ApexTX trial checkpoint.')
        digest = file_hash(manifest)
        metadata = verify(backup, expected_sha256=digest)
        serial = metadata['identity']['serial']
        if device['state'] != 'recovery' or device['serial'] != serial:
            raise UpdateError('Reconnect the original radio in ROM DFU to open its checkpoint.')
        for path in (self.backup_root() / serial).glob('*/session.json'):
            try:
                plan = IntegratedUpdate.load(path.parent)
            except (OSError, ValueError, RuntimeError):
                continue
            if not (plan.is_trial() and matches_radio(plan.record, device) and
                    plan.record.get('backup_sha256') == digest):
                continue
            self.require_replaceable_components(plan.record['id'])
            installed = plan.root / Path(plan.record['backup']).name
            if not installed.exists():
                self.copy_verified_backup(backup, installed, digest)
            plan = IntegratedUpdate.load(path.parent)
            plan.checked_backup()
            return plan
        raise UpdateError('Open the checkpoint on the computer that prepared the trial, with its saved session.')

    def import_factory_backup(self, backup, device):
        import tempfile
        from nb4_integrated_update import IntegratedUpdate, unpack_package
        from nb4_backup_agent import verify
        from nb4_storage_backup import file_hash
        from nb4_update_image import VARIANTS, update_package

        self.require_replaceable_components()
        if device['state'] != 'recovery':
            raise UpdateError('Reconnect the original transmitter in rom mode to open a factory backup.')
        manifest = backup / 'backup.json'
        if manifest.is_symlink() or not manifest.is_file() or manifest.stat().st_size > 4096:
            raise UpdateError('Select a complete ApexTX Flasher backup.')
        digest = file_hash(manifest)
        metadata = verify(backup, expected_sha256=digest)
        target = next(key for key, model in VARIANTS.items() if model == metadata['target'])
        serial = metadata['identity']['serial']
        if not matches_radio({'serial': serial, 'target': target}, device):
            raise UpdateError('The saved backup belongs to another radio.')
        try:
            update_package((backup / 'internal.bin').read_bytes())
        except ValueError:
            pass
        else:
            raise UpdateError('Choose the original FlySky backup or the complete saved session to restore ApexTX.')
        offer = self.client.latest(target, self.preview)
        if not offer or not offer.get('package_asset'):
            raise UpdateError('Connect to the internet once to download the recovery tools for this backup.')
        data = self.client.download_asset(offer, offer['package_asset'], self.progress)
        with tempfile.TemporaryDirectory(prefix='apextx-backup-import-') as folder:
            package = unpack_package(data, Path(folder) / 'package')
            with self.usb_lock:
                if not matches_radio({'serial': serial, 'target': target}, probe()):
                    raise UpdateError('The selected transmitter changed. Reconnect it and try again.')
            plan = IntegratedUpdate.create(package, serial, target, self.backup_root() / serial / uuid.uuid4().hex)
        copy_path = self.copy_verified_backup(backup, plan.root / 'factory-backup', digest)
        plan.attach_backup(copy_path)
        return plan

    @staticmethod
    def copy_verified_backup(source, destination, digest):
        import tempfile
        from nb4_backup_agent import BACKUP_FILES, verify
        from nb4_storage_backup import sync_directory

        verify(source, expected_sha256=digest)
        temporary = Path(tempfile.mkdtemp(prefix='.apextx-backup-', dir=destination.parent))
        try:
            for name in BACKUP_FILES:
                with (Path(source) / name).open('rb') as original, (temporary / name).open('xb') as copy_file:
                    shutil.copyfileobj(original, copy_file)
                    copy_file.flush()
                    os.fsync(copy_file.fileno())
            verify(temporary, expected_sha256=digest)
            sync_directory(temporary)
            temporary.rename(destination)
        finally:
            if temporary.exists():
                shutil.rmtree(temporary)
        sync_directory(destination.parent)
        return destination

    def export_factory_backup(self, identifier):
        from nb4_backup_agent import export_backup_archive

        try:
            plan = self.integrated
            if not plan or plan.record['id'] != identifier or not (plan.record.get('first_installation') or plan.is_trial()):
                raise UpdateError('Open the original backup first.')
            label = 'ApexTX-Checkpoint' if plan.is_trial() else 'FlySky'
            with self.lock:
                self.status.update(serial=plan.record['serial'], target=plan.record['target'])
            plan.checked_backup()
            folder = downloads_directory()
            folder.mkdir(mode=0o700, parents=True, exist_ok=True)
            destination = folder / (label + '-' + plan.record['serial'] + '-' + uuid.uuid4().hex[:8] + '.zip')
            export_backup_archive(plan.record['backup'], destination, plan.record['backup_sha256'])
            with self.lock: self.integrated_view = dict(plan.snapshot(), exported_backup=str(destination))
            self.progress('Backup ZIP verified and saved.', 100)
        except Exception as error: self.finish(error)
        else: self.finish()

    def remember_components(self, plan=None):
        from nb4_rf_transfer import save_json
        plan = plan or self.integrated
        if not plan: return
        root = self.backup_root()
        radio = root / plan.record['serial']
        radio.mkdir(mode=0o700, parents=True, exist_ok=True)
        marker = dict(format='apextx-active-components-1', directory=str(plan.root.resolve()))
        save_json(radio / 'active.json', marker)
        save_json(root / 'active.json', marker)

    @staticmethod
    def read_components_marker(marker):
        if marker.is_symlink() or marker.stat().st_size > 4096:
            raise UpdateError('Invalid active component-session record.')
        value = json.loads(marker.read_text(encoding='utf-8'))
        if (not isinstance(value, dict) or value.get('format') != 'apextx-active-components-1' or
                not isinstance(value.get('directory'), str) or not Path(value['directory']).is_absolute()):
            raise UpdateError('Invalid active component-session record.')
        return Path(value['directory'])

    def resume_components(self):
        from nb4_integrated_update import IntegratedUpdate

        marker = self.backup_root() / 'active.json'
        if not marker.exists(): return
        try:
            plan = IntegratedUpdate.load(self.read_components_marker(marker))
            self.integrated=plan; self.integrated_view=plan.snapshot()
        except Exception as error:
            self.saved_recovery_unreadable = True
            self.status.update(error=True, operation='components', message=str(error))

    def component_audio(self,data,identifier):
        import tempfile
        from pathlib import Path
        try:
            with tempfile.TemporaryDirectory(prefix='apextx-audio-input-') as folder:
                path=Path(folder)/'audio.zip'; path.write_bytes(data)
                self.component_action(identifier,'audio-pack',path=path)
        except Exception as error: self.finish(error)

    def local_update_choice(self, target, serial=None, *, current=None):
        with self.lock:
            device = self.device if current is None else current
            self.require_application_retry(device)
            if device.get('state') != 'ready' and not maintenance_mode(device):
                raise UpdateError('Reconnect the selected radio in ApexTX Flasher or ApexTX Update mode.')
            if serial and serial != device.get('serial'):
                raise UpdateError('The radio changed. Check the detected radio and try again.')
            if not device.get('serial') or device.get('target') != target:
                raise UpdateError('The local image does not match the detected Noble model. Nothing was written.')
            return dict(device)

    def require_application_retry(self, device):
        pending = self.pending_recovery
        if pending and (pending.rom_sha256 or not self.can_retry_firmware(device)):
            raise UpdateError('Reconnect the original radio to verify the installed firmware.')

    def local_recovery_choice(self, target):
        device = self.device
        if (device.get('state') != 'recovery' or not device.get('serial') or
                device.get('target') not in (None, target)):
            raise UpdateError('Reconnect the selected radio in STM32 ROM DFU mode.')
        pending = self.pending_recovery
        if pending and (not pending.matches(device) or target != pending.target or
                        pending.rom_sha256 and self.recovery_stage != 'rom_retry'):
            raise UpdateError('Reconnect the original radio to check its recovery before trying again.')
        return device['serial']

    def choice(self, serial, target, release_id, bootloader=False):
        with self.lock:
            device = self.device
            if self.bootloader_install:
                raise UpdateError('Finish or cancel the pending bootloader installation first.')
            self.require_application_retry(device)
            if trial_checkpoint_active(self.integrated) and matches_radio(self.integrated.record, device):
                raise UpdateError('Restore the original ApexTX checkpoint to leave the trial.')
            # Update mode, or the radio's own ApexTX Flasher connection, which
            # the one-click path restarts into Update mode. Any other USB mode
            # (joystick, storage, plain serial) cannot be updated from here.
            if ((device.get('state') != 'ready' and not maintenance_mode(device)) or not serial or
                    (serial, target) != (device.get('serial'), device.get('target')) or
                    not self.offer or release_id != self.offer['id'] or target != self.offer['target']):
                raise UpdateError('The radio or release changed. Check the detected radio and try again.')
            decision = update_decision(device, self.offer)
            if bootloader:
                if decision != 'bootloader':
                    raise UpdateError('This radio does not need a bootloader update. Check again.')
            elif decision == 'bootloader':
                raise UpdateError('This release needs a bootloader update. Follow the STM32 ROM DFU installation guide in the flasher.')
            elif decision in ('current', 'ahead', 'development'):
                raise UpdateError('No automatic upgrade is available. Use a local image for a deliberate reinstall or development build replacement.')
            return copy.deepcopy(device), copy.deepcopy(self.offer)

    def prepare_bootloader(self, device, offer):
        try:
            image = self.client.download(offer, self.progress)
            from nb4_rom_flash import validate_full_image
            if validate_full_image(image) != device['model']:
                raise UpdateError('The complete image is for another radio. Nothing was written.')
            with self.lock:
                self.bootloader_install = dict(device=device, offer=offer, image=image)
                self.status.update(progress=0, message='Firmware downloaded and verified. Enter STM32 ROM DFU to continue.')
        except Exception as error:
            self.finish(error)
        else:
            self.finish()

    def cancel_bootloader(self):
        with self.lock:
            if self.status['running'] or self.app_updating:
                raise UpdateError('An operation is already in progress.')
            self.bootloader_install = None
            self.status.update(operation=None, progress=0, message='', error=False, serial=None, target=None)
            self.next_check = 0
            self.wake.set()

    def bootloader_choice(self, serial, target, release_id):
        with self.lock:
            plan = self.bootloader_install
            if (not plan or (serial, target, release_id) !=
                    (plan['device']['serial'], plan['device']['target'], plan['offer']['id']) or
                    self.device.get('state') != 'recovery' or self.device.get('serial') != serial):
                raise UpdateError('Reconnect the original radio in STM32 ROM DFU mode before installing.')
            self.local_recovery_choice(target)
            return plan['image'], plan['device']['model'], serial

    @staticmethod
    def check_bootloader(device, image):
        if bootloader_required(device, image_bootloader_generation(image)):
            raise UpdateError('This firmware needs a new bootloader. Use the guided STM32 ROM DFU installation or Install / Recovery; a normal Update preserves the old bootloader.')

    @staticmethod
    def pinned_finder(device):
        def find(_serial):
            selection = discover()  # Also rejects multiple attached Update radios.
            if selection is None:
                return None
            if (selection.serial, selection.target) != (device['serial'], device['target']):
                release(selection)
                raise UpdateError('The connected radio changed. Nothing was written. Reconnect the original radio.')
            return selection
        return find

    @staticmethod
    def require_maintenance(device):
        current = probe()
        if not maintenance_mode(current) or (current.get('serial'), current.get('target')) != (device['serial'], device['target']):
            raise UpdateError('The radio left its ApexTX Flasher connection. Nothing was written. ' + REPLUG)
        return current

    def catalog_images(self, device, offer=None):
        """Verified RF images for this radio: the downloaded release package's
        rf/catalog.zip when a plan for this radio and release holds one, else
        the catalog embedded next to the tools. Both are re-verified here."""
        from nb4_rf_catalog import MAX_BUNDLE, verify_bundle
        hardware = TARGETS[device['target']]
        with self.lock:
            plan = self.integrated
        if (offer and plan and plan.package.catalog and plan.record['serial'] == device['serial'] and
                plan.record['target'] == device['target'] and plan.package.manifest.get('release') == offer['version']):
            return plan.package.images
        path = Path(__file__).with_name('rf-catalog') / f'{hardware}.zip'
        if path.is_symlink() or not path.is_file() or path.stat().st_size > MAX_BUNDLE:
            raise UpdateError('The RF catalog for this radio is missing from ApexTX Flasher. Download a complete copy.')
        catalog, images = verify_bundle(path.read_bytes())
        if catalog['radio'] != hardware:
            raise UpdateError('The RF catalog targets a different transmitter. Nothing was written.')
        return images

    @staticmethod
    def wait_for_update_mode(device, *, timeout=20, clock=time.monotonic, sleep=time.sleep):
        """Only standard descriptor reads while the radio re-enumerates. A
        read that fails mid-transition is retried; a different radio is not."""
        deadline = clock() + timeout
        while True:
            try:
                current = probe()
            except UpdateError:
                current = dict(state='error')
            if (current.get('state'), current.get('serial'), current.get('target')) == ('ready', device['serial'], device['target']):
                return current
            if current.get('state') == 'multiple' or current.get('serial') not in (None, device['serial']):
                raise UpdateError('A different radio appeared. Nothing was written. Reconnect the original radio.')
            if clock() >= deadline:
                raise UpdateError('The radio did not return in ApexTX Update mode. Nothing was written. '
                                  'Reconnect the radio and choose Connect to ApexTX Flasher, then retry.')
            sleep(.5)

    def automatic(self, device, offer, *, copy_rf_assets=True, clock=time.monotonic, sleep=time.sleep):
        try:
            with self.usb_lock:
                finder = self.pinned_finder(device)
                maintenance = maintenance_mode(device)
                if maintenance:
                    self.require_maintenance(device)
                else:
                    selection = finder(device['serial'])
                    if selection is None:
                        raise UpdateError('The radio was disconnected. Reconnect it in ApexTX Update mode.')
                    release(selection)
                image = self.client.download(offer, self.progress)
                if maintenance:
                    # Check the bootloader generation once the radio has
                    # restarted into Update mode.
                    images = self.catalog_images(device, offer) if copy_rf_assets else None
                    self.require_maintenance(device)
                    hardware = TARGETS[device['target']]
                    with connection(device['serial'], hardware, verified=True) as port:
                        client = AssetClient(port)
                        if images is not None:
                            assets = publish_assets(client, hardware, images, skip_busy=True,
                                progress=lambda message, percent: self.progress(message, 8 + percent * 4 // 100))
                            self.note_rf_storage_shortfall(assets)
                            if any(asset['state'] == 'skipped_storage_busy' for asset in assets):
                                with self.lock:
                                    self.status['rf_assets_skipped_busy'] = True
                        self.progress('Restarting the radio into ApexTX Update...', 12)
                        reboot_into_update(client)
                    current = self.wait_for_update_mode(device, clock=clock, sleep=sleep)
                    self.check_bootloader(current, image)
                    wait_seconds = 10
                else:
                    self.check_bootloader(device, image)
                    if offer.get('bootloader'):
                        # Re-read only standard descriptors before opening a write
                        # transaction; discovery alone does not prove compatibility.
                        current = probe()
                        if (current.get('state'), current.get('serial'), current.get('target')) != ('ready', device['serial'], device['target']):
                            raise UpdateError('The connected radio changed. Nothing was written.')
                        self.check_bootloader(current, image)
                    wait_seconds = 0
                run_update(image, lambda message, percent: self.progress(message, 12 + percent * 88 // 100),
                           serial=device['serial'], wait_seconds=wait_seconds, finder=finder)
        except InstallationUnconfirmed:
            self.wait_for_application_confirmation(device, image)
            self.finish()
        except Exception as error:
            self.finish(error)
        else:
            self.clear_pending_recovery(device)
            self.finish()
