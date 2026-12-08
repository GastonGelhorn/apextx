# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the shared GUI lifecycle and frozen USB runtime, without a radio."""
from contextlib import nullcontext
import importlib.util
import json
import pathlib
import sys
import tempfile
import threading
import time
import types
import unittest
import urllib.parse
import urllib.request
from unittest.mock import Mock, patch

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import nb4_usb_update as usb_update
from tools.tests.test_nb4_updater import fixture

spec = importlib.util.spec_from_file_location('apextx_flasher', ROOT / 'tools/apextx-updater.py')
flasher = importlib.util.module_from_spec(spec)
spec.loader.exec_module(flasher)


class EditorClosing(unittest.TestCase):
    def test_webkit_check_does_not_block_the_native_closing_callback(self):
        entered, finish, destroyed = threading.Event(), threading.Event(), threading.Event()
        def run(_script):
            entered.set()
            finish.wait(2)
        window = types.SimpleNamespace(run_js=run, destroy=destroyed.set)
        close = flasher.EditorWindowClose(window)
        try:
            self.assertFalse(close())
            self.assertTrue(entered.wait(1))
            self.assertFalse(close())
            self.assertFalse(destroyed.is_set())
        finally:
            finish.set()
        with close.pending:
            pass
        self.assertFalse(destroyed.is_set())
        close.approve()
        self.assertTrue(destroyed.is_set())
        self.assertTrue(close())

    def test_cancel_keeps_window_open_and_a_later_close_can_retry(self):
        window = types.SimpleNamespace(run_js=Mock(), destroy=Mock())
        close = flasher.EditorWindowClose(window)
        self.assertFalse(close())
        with close.pending:
            pass
        self.assertFalse(close.approved.is_set())
        window.destroy.assert_not_called()
        self.assertFalse(close())
        with close.pending:
            pass
        self.assertEqual(window.run_js.call_count, 2)
        self.assertNotIn('eval(', window.run_js.call_args.args[0])
        self.assertIn('X-ApexTX-Token', window.run_js.call_args.args[0])
        close.approve()
        window.destroy.assert_called_once()
        self.assertTrue(close())


class BundledUsb(unittest.TestCase):
    def modules(self):
        usb = types.ModuleType('usb')
        usb.core = types.ModuleType('usb.core')
        usb.util = types.ModuleType('usb.util')
        usb.backend = types.ModuleType('usb.backend')
        usb.backend.libusb1 = types.ModuleType('usb.backend.libusb1')
        usb.backend.libusb1.get_backend = Mock(return_value=object())
        return {name: module for name, module in (
            ('usb', usb), ('usb.core', usb.core), ('usb.util', usb.util),
            ('usb.backend', usb.backend), ('usb.backend.libusb1', usb.backend.libusb1))}

    def test_frozen_apps_load_their_own_runtime_on_all_platforms(self):
        for platform, filename in [('darwin', 'libusb-1.0.0.dylib'),
                                   ('win32', 'libusb-1.0.dll'),
                                   ('linux', 'libusb-1.0.so.0')]:
            with self.subTest(platform=platform), tempfile.TemporaryDirectory() as folder:
                library = pathlib.Path(folder) / filename
                library.touch()
                modules = self.modules()
                loader = modules['usb.backend.libusb1'].get_backend
                with patch.dict(sys.modules, modules), \
                        patch.object(sys, 'frozen', True, create=True), \
                        patch.object(sys, '_MEIPASS', folder, create=True), \
                        patch.object(sys, 'platform', platform):
                    usb_update.usb_modules()
                loader.assert_called_once()
                finder = loader.call_args.kwargs['find_library']
                self.assertEqual(finder('usb-1.0'), str(library))

    def test_incomplete_bundle_never_silently_uses_a_host_library(self):
        for platform in ('darwin', 'win32', 'linux'):
            modules = self.modules()
            with self.subTest(platform=platform), tempfile.TemporaryDirectory() as folder, \
                    patch.dict(sys.modules, modules), \
                    patch.object(sys, 'frozen', True, create=True), \
                    patch.object(sys, '_MEIPASS', folder, create=True), \
                    patch.object(sys, 'platform', platform):
                with self.assertRaisesRegex(usb_update.UpdateError, 'missing its bundled libusb'):
                    usb_update.usb_modules()
            modules['usb.backend.libusb1'].get_backend.assert_not_called()

    def test_linux_packager_stages_the_soname_from_a_versioned_system_library(self):
        builder_spec = importlib.util.spec_from_file_location('flasher_builder', ROOT / 'tools/build-flasher.py')
        builder = importlib.util.module_from_spec(builder_spec)
        builder_spec.loader.exec_module(builder)
        with tempfile.TemporaryDirectory() as folder:
            root = pathlib.Path(folder)
            system, work = root / 'system', root / 'work'
            system.mkdir(); work.mkdir()
            versioned = system / 'libusb-1.0.so.0.3.0'
            versioned.write_bytes(b'ELF runtime fixture')
            soname = system / 'libusb-1.0.so.0'
            try:
                soname.symlink_to(versioned.name)
            except OSError as error:
                if sys.platform != 'win32':
                    raise
                self.skipTest(f'This Windows account cannot create symlinks: {error}')
            # main resolves CLI paths first, as it does for the other platforms.
            staged = builder.stage_linux_libusb(soname.resolve(), work)
            self.assertEqual(staged.name, 'libusb-1.0.so.0')
            self.assertFalse(staged.is_symlink())
            self.assertEqual(staged.read_bytes(), versioned.read_bytes())
            versioned.unlink()
            self.assertEqual(staged.read_bytes(), b'ELF runtime fixture')
            self.assertEqual(builder.stage_linux_libusb(staged, work), staged)


class SharedWindow(unittest.TestCase):
    def test_window_stays_open_during_transfer_and_can_close_afterwards(self):
        entered, finish = threading.Event(), threading.Event()
        errors = []

        class Closing:
            def __iadd__(self, callback):
                self.callback = callback
                return self

        window = types.SimpleNamespace(evaluate_js=lambda script: True, events=types.SimpleNamespace(closing=Closing()))

        def transfer(_image, _progress, **kwargs):
            entered.set()
            if not finish.wait(5):
                raise RuntimeError('Test did not release the transfer')

        def start():
            try:
                url = webview.create_window.call_args.args[1]
                parsed = urllib.parse.urlparse(url)
                token = urllib.parse.parse_qs(parsed.query)['token'][0]
                base = f'http://{parsed.netloc}'
                headers = {'X-ApexTX-Token': token}
                self.assertTrue(window.events.closing.callback())
                with urllib.request.urlopen(url) as response:
                    page = response.read().decode()
                self.assertIn('ApexTX', page)
                self.assertNotIn('__SESSION_TOKEN__', page)
                self.assertNotIn('__HOST_PLATFORM__', page)
                self.assertIn(f'data-platform="{sys.platform}"', page)
                request = urllib.request.Request(base + '/api/update', data=fixture(), headers=headers)
                with urllib.request.urlopen(request) as response:
                    self.assertEqual(response.status, 202)
                self.assertTrue(entered.wait(2))
                self.assertFalse(window.events.closing.callback())
                finish.set()
                deadline = time.monotonic() + 2
                while time.monotonic() < deadline:
                    request = urllib.request.Request(base + '/api/status', headers=headers)
                    with urllib.request.urlopen(request) as response:
                        if not json.load(response)['running']:
                            break
                    time.sleep(0.01)
                self.assertTrue(window.events.closing.callback())
            except Exception as error:
                errors.append(error)
            finally:
                finish.set()

        device = dict(state='ready', serial='A', target=1, model='NB4', bootloader=1)
        webview = types.SimpleNamespace(create_window=Mock(return_value=window), start=start)
        with patch.dict(sys.modules, {'webview': webview}), \
                patch.dict('os.environ', {'APEXTX_UPDATER_WINDOW': '1'}), \
                patch.object(flasher, 'run_update', side_effect=transfer), \
                patch('nb4_flasher_session.probe', return_value=device), \
                patch.object(usb_update, 'probe', return_value=device), \
                patch.object(flasher, 'webbrowser') as browser, \
                patch('builtins.print'):
            flasher.serve()
        self.assertEqual(errors, [])
        browser.open.assert_not_called()


class AutomaticWindow(unittest.TestCase):
    def test_http_auto_update_requires_the_detected_choice_and_keeps_window_open(self):
        from nb4_flasher_session import FlasherSession
        session = flasher.FlasherSession(client=Mock())
        session.device = dict(state='ready', serial='A', target=1, model='NB4', version=None)
        session.offer = dict(id=42, version='0.1.0-alpha.4', prerelease=True, target=1, url='https://github.com/')
        session.monitor = Mock()
        entered, finish = threading.Event(), threading.Event()
        errors = []

        class Closing:
            def __iadd__(self, callback):
                self.callback = callback
                return self
        window = types.SimpleNamespace(evaluate_js=lambda script: True, events=types.SimpleNamespace(closing=Closing()))

        def automatic(device, offer):
            self.assertEqual((device['serial'],offer['id']),('A',42))
            entered.set()
            finish.wait(5)
            session.progress('Verified',100)
            session.finish()
        session.automatic = automatic

        def start():
            try:
                parsed = urllib.parse.urlparse(webview.create_window.call_args.args[1])
                token = urllib.parse.parse_qs(parsed.query)['token'][0]
                base = f'http://{parsed.netloc}'
                def call(path, data=None, authorized=True):
                    headers = {'X-ApexTX-Token':token} if authorized else {}
                    request = urllib.request.Request(base+path,
                        data=json.dumps(data).encode() if data is not None else None, headers=headers)
                    return urllib.request.urlopen(request)
                with call('/api/status') as response:
                    self.assertEqual(json.load(response)['release']['decision'],'unknown')
                for choice in [dict(serial='B',target=1,release_id=42),dict(serial='A',target=2,release_id=42),dict(serial='A',target=1,release_id=99)]:
                    with self.assertRaises(urllib.error.HTTPError) as caught: call('/api/upgrade',choice)
                    self.assertEqual(caught.exception.code,409)
                    caught.exception.close()
                choice=dict(serial='A',target=1,release_id=42)
                with self.assertRaises(urllib.error.HTTPError) as caught: call('/api/upgrade',choice,False)
                self.assertEqual(caught.exception.code,403)
                caught.exception.close()
                with call('/api/upgrade',choice) as response: self.assertEqual(response.status,202)
                self.assertTrue(entered.wait(2))
                self.assertFalse(window.events.closing.callback())
                with self.assertRaises(urllib.error.HTTPError) as caught: call('/api/upgrade',choice)
                self.assertEqual(caught.exception.code,409)
                caught.exception.close()
                with self.assertRaises(urllib.error.HTTPError) as caught: call('/api/channel',dict(preview=False))
                caught.exception.close()
                finish.set()
                deadline=time.monotonic()+2
                while session.snapshot()['running'] and time.monotonic()<deadline: time.sleep(.01)
                self.assertTrue(window.events.closing.callback())
                with call('/api/channel',dict(preview=False)) as response: self.assertEqual(response.status,202)
                self.assertFalse(session.preview)
            except Exception as error:
                errors.append(error)
            finally: finish.set()
        webview=types.SimpleNamespace(create_window=Mock(return_value=window),start=start)
        with patch.dict(sys.modules,{'webview':webview}),patch.dict('os.environ',{'APEXTX_UPDATER_WINDOW':'1'}), \
                patch.object(flasher,'FlasherSession',return_value=session),patch('builtins.print'):
            flasher.serve()
        self.assertEqual(errors,[])


class StorageWindow(unittest.TestCase):
    def test_storage_routes_require_authentication_identity_and_removal_confirmation(self):
        from nb4_flasher_session import FlasherSession

        session = flasher.FlasherSession(client=Mock())
        session.monitor = Mock()
        identity = {'serial': '000000000001', 'target': 'nb4'}
        volume = Mock(identity=identity)
        volume.list.return_value = {'radio': identity, 'entries': []}
        volume.remove.return_value = '/computer/backup/es'
        errors = []

        def verify_routes():
            parsed = urllib.parse.urlparse(webview.create_window.call_args.args[1])
            auth = {'X-ApexTX-Token': urllib.parse.parse_qs(parsed.query)['token'][0]}
            base = f'http://{parsed.netloc}'

            def call(path, *, data=None, authorized=True):
                request = urllib.request.Request(base + path, data=data, headers=auth if authorized else {})
                return urllib.request.urlopen(request, timeout=5)

            def reject(code, path, *, data=None, authorized=True):
                with self.assertRaises(urllib.error.HTTPError) as caught:
                    call(path, data=data, authorized=authorized)
                self.assertEqual(caught.exception.code, code)
                caught.exception.close()

            reject(403, '/api/storage?folder=SOUNDS', authorized=False)
            with call('/api/storage?folder=SOUNDS') as response:
                self.assertEqual(json.load(response)['radio'], identity)
            volume.list.assert_called_once_with('SOUNDS')

            removal = dict(identity, path='SOUNDS/es', stamp='viewed-file')
            reject(409, '/api/storage/remove', data=json.dumps(removal).encode())
            reject(409, '/api/storage/remove', data=json.dumps(dict(removal, serial='B', confirmed=True)).encode())
            volume.remove.assert_not_called()
            with call('/api/storage/remove', data=json.dumps(dict(removal, confirmed=True)).encode()) as response:
                self.assertEqual(json.load(response)['backup'], '/computer/backup/es')
            volume.remove.assert_called_once_with('SOUNDS/es', 'viewed-file')

            query = urllib.parse.urlencode(dict(identity, folder='SOUNDS/en', name='hello.wav'))
            with call('/api/storage/upload?' + query, data=b'voice') as response:
                self.assertTrue(json.load(response)['ok'])
            volume.upload.assert_called_once_with('SOUNDS/en', 'hello.wav', b'voice')
            self.assertFalse(session.snapshot()['running'])

        def start():
            try:
                verify_routes()
            except Exception as error:
                errors.append(error)

        class Closing:
            def __iadd__(self, _callback):
                return self

        window = types.SimpleNamespace(evaluate_js=lambda _: True, events=types.SimpleNamespace(closing=Closing()))
        webview = types.SimpleNamespace(create_window=Mock(return_value=window), start=start)
        with patch.dict(sys.modules, {'webview': webview}), \
                patch.dict('os.environ', {'APEXTX_UPDATER_WINDOW': '1'}), \
                patch.object(flasher, 'FlasherSession', return_value=session), \
                patch.object(flasher.RadioStorage, 'find', return_value=volume), \
                patch.object(flasher, 'webbrowser') as browser, patch('builtins.print'):
            flasher.serve()
        self.assertEqual(errors, [])
        browser.open.assert_not_called()


class LocalFirmwareWindow(unittest.TestCase):
    def test_local_image_from_maintenance_reports_conflicts_and_verifies_a_lost_connection(self):
        from nb4_flasher_session import FlasherSession
        from nb4_update_image import HEADER, update_package

        session = flasher.FlasherSession(client=Mock())
        session.resume_components = Mock()
        session.monitor = Mock()
        maintenance = dict(state='normal', maintenance=True, serial='A', target=1, model='NB4')
        ready = dict(state='ready', serial='A', target=1, model='NB4', bootloader=0)
        session.device = maintenance
        image = fixture()
        size, crc = HEADER.unpack_from(update_package(image))[3:5]
        errors = []

        class Closing:
            def __iadd__(self, _callback):
                return self

        window = types.SimpleNamespace(events=types.SimpleNamespace(closing=Closing()))
        webview = types.SimpleNamespace(create_window=Mock(return_value=window))

        def start():
            try:
                url = urllib.parse.urlsplit(webview.create_window.call_args.args[1])
                token = urllib.parse.parse_qs(url.query)['token'][0]

                def upload(serial, blob):
                    request = urllib.request.Request(f'http://{url.netloc}/api/update', data=blob,
                        headers={'X-ApexTX-Token': token, 'X-ApexTX-Serial': serial})
                    return urllib.request.urlopen(request, timeout=2)

                session.unavailable_recovery = 'pending-restore'
                for serial, blob, message in (
                    ('B', image, 'radio changed'),
                    ('A', fixture(b'nb4plus'), 'Noble model'),
                    ('A', image, 'Finish restoring'),
                ):
                    with self.assertRaises(urllib.error.HTTPError) as caught:
                        upload(serial, blob)
                    with caught.exception as response:
                        self.assertEqual(response.code, 409)
                        self.assertIn(message, json.load(response)['error'])
                write.assert_not_called()
                reboot.assert_not_called()

                session.unavailable_recovery = None
                with upload('A', image) as response:
                    self.assertEqual(response.status, 202)
                deadline = time.monotonic() + 2
                while session.snapshot()['running'] and time.monotonic() < deadline:
                    time.sleep(.01)
                self.assertFalse(session.snapshot()['running'])
                self.assertTrue(session.snapshot()['application_verification'])
                self.assertEqual((session.pending_recovery.serial, session.pending_recovery.target,
                                  session.pending_recovery.application), ('A', 1, (size, crc)))
                with self.assertRaises(urllib.error.HTTPError) as caught:
                    upload('A', image)
                with caught.exception as response:
                    self.assertEqual(response.code, 409)
                    self.assertIn('verify the installed firmware', json.load(response)['error'])
                session.reconcile_application(maintenance)
                self.assertFalse(session.snapshot()['application_verification'])
                self.assertEqual(session.snapshot()['message'], 'Installed firmware verified.')
            except Exception as error:
                errors.append(error)

        webview.start = start
        with patch.dict(sys.modules, {'webview': webview}), \
                patch.dict('os.environ', {'APEXTX_UPDATER_WINDOW': '1'}), \
                patch.object(flasher, 'FlasherSession', return_value=session), \
                patch.object(flasher.AppUpdateController, 'monitor'), \
                patch.object(usb_update, 'probe', return_value=maintenance), \
                patch('nb4_maintenance.connection', return_value=nullcontext(Mock())) as connect, \
                patch('nb4_rf_transfer.reboot_into_update') as reboot, \
                patch.object(session, 'wait_for_update_mode', return_value=ready), \
                patch.object(flasher, 'run_update', side_effect=usb_update.InstallationUnconfirmed) as write, \
                patch('nb4_maintenance.read_inventory', return_value={
                    'application': dict(valid=True, bytes=size, crc32=crc),
                }), patch('builtins.print'):
            flasher.serve()
        self.assertEqual(errors, [])
        connect.assert_called_once_with('A', 'nb4', verified=True)
        reboot.assert_called_once()
        write.assert_called_once()
        self.assertEqual(write.call_args.kwargs['serial'], 'A')


class AutomaticRecovery(unittest.TestCase):
    def test_waits_for_matching_bootloader_installation(self):
        session = flasher.FlasherSession(client=Mock())
        image = fixture()
        package = usb_update.update_package(image)
        size, crc = usb_update.HEADER.unpack_from(package)[3:5]
        device = dict(state='ready', serial='A', target=1)
        session.device = device
        session.begin('upgrade')
        session.wait_for_application_confirmation(device, image)
        session.finish()
        with patch.object(session, 'pinned_finder', return_value=Mock(return_value=object())), \
                patch('nb4_flasher_session.read_installation_status', return_value=(2, size, crc, 0, len(package))) as read:
            session.reconcile_application(dict(device, target=2))
            read.assert_not_called()
            session.reconcile_application(device)
            self.assertTrue(session.app_restart_blocked())
            self.assertEqual(session.recovery_notice()['reason'], 'recoveryWriting')
            self.assertFalse(session.can_retry_firmware(device))
            session.next_application_check = 0
            read.return_value = (3, size, crc, 0, len(package))
            session.reconcile_application(device)
        self.assertFalse(session.app_restart_blocked())
        self.assertEqual(session.snapshot()['recovery_result'], 'restart')

    def test_rom_verification_reads_only_the_original_radio(self):
        session = flasher.FlasherSession(client=Mock())
        image = fixture()
        device = dict(state='recovery', serial='A')
        session.device = device
        session.begin('recover')
        session.wait_for_application_confirmation(dict(device, target=1), image, rom=True)
        session.finish()
        def copy_image(path, _progress, serial):
            self.assertEqual(serial, 'A')
            path.write_bytes(image)
        with patch('nb4_rom_flash.backup_internal', side_effect=copy_image) as read:
            session.reconcile_application(dict(device, serial='B'))
            read.assert_not_called()
            session.reconcile_application(device)
            read.assert_called_once()
        self.assertFalse(session.app_restart_blocked())
        self.assertEqual(session.snapshot()['recovery_result'], 'rom_verified')


class GuidedBootloaderWindow(unittest.TestCase):
    def test_http_guidance_requires_explicit_install_and_checks_dfu_before_backup(self):
        from nb4_flasher_session import FlasherSession
        from tools.tests.test_nb4_releases import image
        firmware = image(version='0.1.0-alpha.5', bootloader=1)
        for failure in (None, 'swapped', 'backup'):
            with self.subTest(failure=failure), tempfile.TemporaryDirectory() as folder:
                session = flasher.FlasherSession(client=Mock())
                session.device = dict(state='ready',serial='A',target=1,model='NB4',version=None,bootloader=0)
                session.offer = dict(id=42,version='0.1.0-alpha.5',target=1,prerelease=True,url='https://github.com/',bootloader=1)
                session.client.download.return_value = firmware
                session.monitor = Mock()
                entered, finish = threading.Event(), threading.Event()
                errors = []
                class Closing:
                    def __iadd__(self, callback):
                        self.callback = callback
                        return self
                window = types.SimpleNamespace(evaluate_js=lambda script: True, events=types.SimpleNamespace(closing=Closing()))
                def install(data, progress, serial, *, on_write):
                    on_write()
                    self.assertEqual((data,serial),(firmware,'A'))
                    entered.set()
                    if not finish.wait(5): raise RuntimeError('Test did not finish')
                    progress('Installation complete and verified. The radio is starting automatically.',100)
                def backup(path, _progress, serial):
                    self.assertEqual(serial,'A')
                    if failure == 'backup': raise RuntimeError('Backup failed')
                    path.write_bytes(firmware)
                def wait_idle():
                    deadline = time.monotonic() + 3
                    while session.snapshot()['running'] and time.monotonic() < deadline: time.sleep(.01)
                    self.assertFalse(session.snapshot()['running'])
                def start():
                    try:
                        parsed = urllib.parse.urlparse(webview.create_window.call_args.args[1])
                        token = urllib.parse.parse_qs(parsed.query)['token'][0]
                        def call(path, data):
                            req = urllib.request.Request(f'http://{parsed.netloc}'+path,
                                data=json.dumps(data).encode(),headers={'X-ApexTX-Token':token})
                            return urllib.request.urlopen(req,timeout=3)
                        def rejected(path):
                            with self.assertRaises(urllib.error.HTTPError) as caught: call(path,choice)
                            self.assertEqual(caught.exception.code,409)
                            caught.exception.close()
                        choice = dict(serial='A',target=1,release_id=42)
                        rejected('/api/upgrade')
                        rejected('/api/bootloader/install')
                        with call('/api/bootloader/prepare',choice) as response: self.assertEqual(response.status,202)
                        wait_idle()
                        self.assertIsNotNone(session.snapshot()['bootloader_install'])
                        writer.assert_not_called()
                        saver.assert_not_called()
                        rejected('/api/bootloader/install')
                        session.device = dict(state='recovery',serial='B')
                        rejected('/api/bootloader/install')
                        session.device = dict(state='recovery',serial='A')
                        writer.assert_not_called()
                        with call('/api/bootloader/install',choice) as response: self.assertEqual(response.status,202)
                        if failure is None:
                            self.assertTrue(entered.wait(2))
                            self.assertFalse(window.events.closing.callback())
                            rejected('/api/bootloader/install')
                            finish.set()
                        wait_idle()
                        if failure:
                            self.assertTrue(session.snapshot()['error'])
                            writer.assert_not_called()
                            self.assertIsNotNone(session.snapshot()['bootloader_install'])
                            if failure == 'swapped': saver.assert_not_called()
                        else:
                            self.assertEqual(session.snapshot()['progress'],100)
                            self.assertIsNone(session.snapshot()['bootloader_install'])
                        self.assertEqual(window.events.closing.callback(), failure is None)
                        if failure:
                            # An unstarted guide can be cancelled safely after a pre-write failure.
                            with self.assertRaises(RuntimeError): session.reserve_app_update()
                            with call('/api/bootloader/cancel', {}) as response: self.assertEqual(response.status, 202)
                            with self.assertRaises(urllib.error.HTTPError) as caught:
                                call('/api/app-update/acknowledge-radio', {})
                            self.assertEqual(caught.exception.code, 409)
                            caught.exception.close()
                            self.assertTrue(window.events.closing.callback())
                    except Exception as error:
                        errors.append(error)
                    finally: finish.set()
                webview=types.SimpleNamespace(create_window=Mock(return_value=window),start=start)
                with patch.dict(sys.modules,{'webview':webview}),patch.dict('os.environ',{'APEXTX_UPDATER_WINDOW':'1'}), \
                        patch.object(flasher,'FlasherSession',return_value=session),patch.object(pathlib.Path,'home',return_value=pathlib.Path(folder)), \
                        patch.object(flasher.nb4_rom_flash,'discover_rom_dfu',return_value='B' if failure=='swapped' else 'A'), \
                        patch.object(flasher.nb4_rom_flash,'backup_internal',side_effect=backup) as saver, \
                        patch.object(flasher.nb4_rom_flash,'run_install',side_effect=install) as writer,patch('builtins.print'):
                    flasher.serve()
                self.assertEqual(errors,[])


class UpdatedAppStartup(unittest.TestCase):
    def test_failed_health_handshake_keeps_usb_blocked_but_allows_safe_window_close(self):
        session=flasher.FlasherSession(client=Mock())
        session.monitor=Mock()
        errors=[]
        class Closing:
            def __iadd__(self, callback):
                self.callback=callback
                return self
        window=types.SimpleNamespace(evaluate_js=lambda script: True, events=types.SimpleNamespace(closing=Closing()))
        def start():
            try:
                url=webview.create_window.call_args.args[1]
                parsed=urllib.parse.urlparse(url)
                token=urllib.parse.parse_qs(parsed.query)['token'][0]
                request=urllib.request.Request(f'http://{parsed.netloc}/api/status',headers={'X-ApexTX-Token':token})
                with urllib.request.urlopen(request,timeout=3) as response:
                    state=json.load(response)
                self.assertTrue(state['app_updating'])
                self.assertEqual(state['app_update']['state'],'error')
                session.monitor.assert_not_called()
                with self.assertRaises(RuntimeError): session.begin('upgrade')
                self.assertTrue(window.events.closing.callback(),'No radio was started; let the user close and recover')
            except Exception as error:
                errors.append(error)
        webview=types.SimpleNamespace(create_window=Mock(return_value=window),start=start)
        with patch.dict(sys.modules,{'webview':webview}),patch.dict('os.environ',{'APEXTX_UPDATER_WINDOW':'1'}), \
                patch.object(flasher,'FlasherSession',return_value=session),patch('builtins.print'):
            flasher.serve(startup_health=Mock(side_effect=RuntimeError('Helper confirmation failed')))
        self.assertEqual(errors,[])


if __name__ == '__main__':
    unittest.main()
