# SPDX-License-Identifier: GPL-2.0-only
"""Browse a verified radio mount and manage its optional files."""

import datetime
import json
import os
from pathlib import Path, PurePosixPath
import plistlib
import re
import shutil
import subprocess
import uuid

from nb4_editor_files import safe_path, write_durable
from nb4_maintenance import unique_object
from nb4_storage_backup import MAX_BYTES, MAX_FILES, backup_storage, file_hash, snapshot_tree, sync_directory


EDITABLE_FOLDERS = frozenset(('SOUNDS', 'THEMES', 'IMAGES', 'FIRMWARE', 'SCRIPTS', 'LOGS', 'SCREENSHOTS'))
RESERVED_NAMES = frozenset(('CON', 'PRN', 'AUX', 'NUL', *(f'{prefix}{i}' for prefix in ('COM', 'LPT') for i in range(1, 10))))
BACKUP_ROOT = Path.home() / 'ApexTX-Backups' / 'removed-files'


class StorageBrowserError(ValueError):
    pass


def macos_storage_identity(path):
    """Pin the mounted disk to its USB parent even if macOS owns the descriptors."""
    path = safe_path(path)

    def read_plist(command):
        try:
            return plistlib.loads(subprocess.check_output(command, timeout=5, stderr=subprocess.DEVNULL))
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            raise StorageBrowserError('The mounted radio identity could not be read.') from error

    disk = read_plist(['/usr/sbin/diskutil', 'info', '-plist', str(path)])
    if not isinstance(disk, dict):
        raise StorageBrowserError('The mounted radio identity could not be read.')
    bsd = disk.get('DeviceIdentifier', '')
    if (disk.get('MountPoint') != str(path) or disk.get('Internal') is not False or
            disk.get('BusProtocol') != 'USB' or not isinstance(bsd, str) or not re.fullmatch(r'disk\d+(?:s\d+)?', bsd)):
        raise StorageBrowserError('Select the mounted USB storage of a compatible radio.')

    def contains_disk(node):
        return isinstance(node, dict) and (node.get('BSD Name') == bsd or any(
            contains_disk(child) for child in node.get('IORegistryEntryChildren', ())))

    devices = read_plist(['/usr/sbin/ioreg', '-a', '-l', '-w0', '-p', 'IOService', '-r', '-c', 'IOUSBHostDevice'])
    products = {'ApexTX NB4 Mass Storage': 'nb4', 'ApexTX NB4+ Mass Storage': 'nb4plus'}
    identities = []
    for device in devices if isinstance(devices, list) else [devices]:
        if not isinstance(device, dict):
            continue
        serial = device.get('USB Serial Number')
        target = products.get(device.get('USB Product Name'))
        if (target and isinstance(serial, str) and re.fullmatch('[0-9A-F]{12}', serial) and
                (device.get('idVendor'), device.get('idProduct')) == (0x0483, 0x5720) and contains_disk(device)):
            identities.append(dict(serial=serial, target=target))
    if len(identities) != 1:
        raise StorageBrowserError('The mounted USB disk does not belong to an identified ApexTX radio.')

    marker = safe_path(path / 'APEXTX-EDITOR.json')
    if not marker.is_file() or marker.stat().st_size > 262144:
        raise StorageBrowserError('The radio storage is missing its identity descriptor.')
    descriptor = json.loads(marker.read_bytes(), object_pairs_hook=unique_object)
    identity = identities[0]
    if (not isinstance(descriptor, dict) or descriptor.get('format') != 'apextx-editor-1' or
            type(descriptor.get('protocol')) is not int or descriptor['protocol'] != 1 or
            any(descriptor.get(key) != value for key, value in identity.items())):
        raise StorageBrowserError('The storage descriptor does not match the mounted radio.')
    return identity


def path_parts(value, *, root=False):
    if value == '' and root:
        return ()
    if (not isinstance(value, str) or not value or len(value) > 240 or
            any(ord(c) < 32 or c in '\\:*?"<>|' for c in value)):
        raise StorageBrowserError('Select a valid radio file or folder.')
    path = PurePosixPath(value)
    if (path.is_absolute() or path.as_posix() != value or len(path.parts) > 16 or
            any(part.startswith('.') or part.endswith((' ', '.')) or part.split('.')[0].upper() in RESERVED_NAMES
                for part in path.parts)):
        raise StorageBrowserError('Select a valid radio file or folder.')
    return path.parts


class RadioStorage:
    def __init__(self, path, identity, identify):
        self.root = safe_path(path)
        self.identity = identity
        self.identify = identify
        self.mount = self.mount_identity()

    @classmethod
    def find(cls, targets, identify):
        matches = []
        for target in targets:
            path = Path(target['path'])
            if not target['radio'] or not path.is_mount() or path.is_symlink():
                continue
            try:
                matches.append(cls(path, identify(str(path)), identify))
            except (OSError, ValueError, RuntimeError):
                continue
        if len(matches) != 1:
            raise StorageBrowserError('Connect one compatible radio in USB Storage mode.')
        return matches[0]

    def mount_identity(self):
        info = self.root.stat()
        return info.st_dev, info.st_ino

    def recheck(self):
        if (not safe_path(self.root).is_mount() or self.mount_identity() != self.mount or
                self.identify(str(self.root)) != self.identity):
            raise StorageBrowserError('The selected radio volume changed. Open Storage again.')

    def resolve(self, parts):
        return safe_path(self.root.joinpath(*parts))

    @staticmethod
    def editable(parts):
        return len(parts) >= 2 and parts[0] in EDITABLE_FOLDERS

    @staticmethod
    def stamp(info):
        return f'{info.st_ino}:{info.st_size}:{info.st_mtime_ns}'

    def list(self, folder):
        parts = path_parts(folder, root=True)
        directory = self.resolve(parts)
        if not directory.is_dir():
            raise StorageBrowserError('That folder is no longer on the radio.')
        entries = []
        visited = 0

        def contents_size(folder, depth=0):
            nonlocal visited
            if depth >= 16:
                raise StorageBrowserError('The radio contains too many nested folders.')
            total = 0
            for entry in folder.iterdir():
                visited += 1
                if visited > MAX_FILES:
                    raise StorageBrowserError('The radio contains too many files to display.')
                if entry.is_symlink() or entry.stat().st_dev != self.mount[0]:
                    continue
                if entry.is_dir():
                    total += contents_size(entry, depth + 1)
                elif entry.is_file():
                    total += entry.stat().st_size
            return total

        for path in directory.iterdir():
            if len(entries) >= MAX_FILES:
                raise StorageBrowserError('The radio contains too many files to display.')
            if path.name.startswith('.') or path.is_symlink():
                continue
            info = path.stat()
            is_folder = path.is_dir()
            if info.st_dev != self.mount[0] or not (is_folder or path.is_file()):
                continue
            relative = path.relative_to(self.root).as_posix()
            try:
                path_parts(relative)
            except StorageBrowserError:
                continue
            entries.append(dict(name=path.name, path=relative, folder=is_folder,
                                bytes=contents_size(path) if is_folder else info.st_size,
                                editable=self.editable((*parts, path.name)), stamp=self.stamp(info)))
        total, _, free = shutil.disk_usage(self.root)
        self.recheck()
        return dict(path=folder, parent='/'.join(parts[:-1]), total=total, free=free,
                    radio=self.identity, can_upload=bool(parts and parts[0] in EDITABLE_FOLDERS),
                    entries=sorted(entries, key=lambda e: (not e['folder'], e['name'].casefold())))

    def require_editable(self, relative):
        parts = path_parts(relative)
        if not self.editable(parts):
            raise StorageBrowserError('Radio settings, cars and top-level folders are protected.')
        self.recheck()
        return self.resolve(parts)

    def upload(self, folder, name, data):
        if len(path_parts(name)) != 1 or not 1 <= len(data) <= MAX_BYTES:
            raise StorageBrowserError('Select one file that fits on the radio.')
        path = self.require_editable(f'{folder}/{name}')
        if not path.parent.is_dir() or path.parent.stat().st_dev != self.mount[0] or path.exists():
            raise StorageBrowserError('Choose an existing folder and a file name that is available.')
        if shutil.disk_usage(self.root).free < len(data):
            raise StorageBrowserError('There is not enough free space for this file.')
        write_durable(path, data, expected_hash=None)
        self.recheck()

    def remove(self, relative, stamp, *, backup_root=None):
        path = self.require_editable(relative)
        info = path.stat()
        if info.st_dev != self.mount[0] or stamp != self.stamp(info) or not (path.is_dir() or path.is_file()):
            raise StorageBrowserError('This entry changed. Refresh the folder before removing it.')
        stamp = datetime.datetime.now().strftime('%Y%m%d-%H%M%S') + '-' + uuid.uuid4().hex[:8]
        backup = safe_path((backup_root or BACKUP_ROOT) / stamp / path.name)
        if backup.resolve().is_relative_to(self.root.resolve()):
            raise StorageBrowserError('The removed files backup must be on the computer.')
        if path.is_dir():
            for entry in path.rglob('*'):
                if entry.is_symlink() or entry.stat().st_dev != self.mount[0]:
                    raise StorageBrowserError('The folder contains a link or a separate mount.')
            saved = backup_storage(path, backup)
            self.recheck()
            if snapshot_tree(path) != saved['files']:
                raise StorageBrowserError('The folder changed while making its backup.')
            shutil.rmtree(path)
        else:
            if info.st_size > MAX_BYTES:
                raise StorageBrowserError('This file exceeds the radio backup limit.')
            original = file_hash(path)
            backup.parent.mkdir(mode=0o700, parents=True, exist_ok=False)
            write_durable(backup, path.read_bytes())
            self.recheck()
            if file_hash(backup) != original or file_hash(path) != original:
                raise StorageBrowserError('The file changed while making its backup.')
            path.unlink()
        sync_directory(path.parent)
        self.recheck()
        return str(backup)
