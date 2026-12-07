# SPDX-License-Identifier: GPL-2.0-only
"""Read-only RAM-agent launch and verified full-unit backups."""
import hashlib
from contextlib import contextmanager
import datetime
import json
import os
from pathlib import Path
import re
import struct
import tempfile
import time
import zipfile

from nb4_rom_flash import (FLASH_SIZE, RomFlashError, discover_rom_dfu, dfu_util_path, _device_args,
                           _run, _stream_dfu, validate_full_image, backup_internal, write_backup_metadata,
                           rom_serial_from_uid, verify_rom_identity)
from nb4_usb_update import Selection, Transport, usb_modules
from nb4_storage_backup import sync_directory
from nb4_update_image import update_package, package_target, VARIANTS

RAM = 0x20010000
RAM_CAPACITY = 128 * 1024 - 512  # Retained radio health record is outside this range.
PRODUCT = 'ApexTX Read-only Backup Agent'
INTERFACE = '@ApexTX Backup /0x90000000/008*1024Ka'
INFO = struct.Struct('<8s10I')
READ_SIZE = 4096
FLYSKY_APP_OFFSET = 0x8000
# Compatibility fallback for factory images whose USB descriptor layout is
# unavailable. Recognize current stock images by product rather than version.
APPLICATIONS = (
    # NB4 2.0.78, 2.0.79, 2.0.83, 2.0.85 FCC/STD and 2.0.93 high-power/standard.
    ('NB4', 428042, '47863c4516c882843db3dd3f822051d2448ceae6cb6a3a2d5e062043fa5a2b33'),
    ('NB4', 432950, '2faf6d817faba8da8da8a9e79d2b461a7219063aa1dcc566b9ba3ca0085ae8c9'),
    ('NB4', 452554, 'd1bba73143f2c21fa82dd0ead6c5c100482a72f7f0668aa0b41f997972dbaa2b'),
    ('NB4', 452546, '810967a050834cd935437aee455b7e86f25f8a1ecce2b83b09658e86bf05a3ea'),
    ('NB4', 452582, '6259538d9743ae5b9f5de2603e75a66d282bccd2a0ea1374d91ccf27b0c001d0'),
    ('NB4', 572522, '2edb3e641feb74a41f3f8cc75c91c986a517021cc5448bf5d60f81d3bdb5dc5c'),
    ('NB4', 572574, '88457ff3f32b7906085f6b4f8c1922ad4c38062633f97561872d460f57744d6c'),
    # NB4 2.0.116 FCC/STD.
    ('NB4', 742066, '60129d8020ade66b5965a74fd0206c5847d819c28a58ae85f8d01bd072c72b2b'),
    ('NB4', 742122, '9bdc9775082abc4ee080bd915771e450378c5d183f1802788d7d15a6ddc303e2'),
    # NB4+ 1.0.22 EU FCC, matching the internal flash read of a 1.0.22 unit.
    ('NB4+', 891634, 'b457d183a27d732cc742f96cbbafe515bfc1ae98867b6931b8c82830da4c77bf'),
    # NB4+ 1.0.30std EU, from an internal flash read reported in issue #52.
    ('NB4+', 893982, 'd0f7be633ea04fbf8749bcf6b589a0776a21115f1ac00fd72afda23a96809b10'),
    # NB4+ 1.0.31 EU FCC/STD and EN FCC/STD.
    ('NB4+', 894566, 'd6a17790bd6da52118f9a586104dfa607af00cc5824276ed9f3ae2a70c34ce54'),
    ('NB4+', 894650, '750c9eac7689785e88910ce5ceb72bde2e07d26f019b00c54e8c6cace27e4f1c'),
    ('NB4+', 894558, 'c9646dc26f9d342413f5886c0f5b37788d21be60468331c41d53d3b7c2c69d07'),
    ('NB4+', 894642, '5ef71813b509e2905d3e4efe8cd3a163e845d64fd1ba529e64b201f9c158df36'),
)


class UnrecognizedApplication(RomFlashError):
    """The internal flash was read, but its hardware target is unverified."""


def _has_vectors(data, offset, end):
    stack, reset = struct.unpack_from('<II', data, offset)
    if stack % 4 or not (0x20000000 < stack <= 0x20030000 or 0x10000000 < stack <= 0x10010000):
        return False
    address = (reset & ~1) - 0x08000000
    return reset & 1 and offset + 8 <= address <= end - 2 and data[address:address + 2] not in (
        b'\x00\x00', b'\xff\xff')


def _thumb_call(data, offset):
    first, second = struct.unpack_from('<HH', data, offset)
    if first & 0xf800 != 0xf000 or second & 0xd000 != 0xd000:
        return None
    sign = (first >> 10) & 1
    high = ((second >> 13) & 1) ^ sign ^ 1
    low = ((second >> 11) & 1) ^ sign ^ 1
    displacement = (high << 23) | (low << 22) | ((first & 0x3ff) << 12) | ((second & 0x7ff) << 1)
    return offset + 4 + displacement - (sign << 24)


# FlySky emits adjacent Thumb getters for the USB manufacturer and product
# strings. Both load their inline ASCII literal (ADR r0), call the same USB
# string builder and return the same SRAM buffer. Only the BL displacement and
# the RAM buffer address vary between the checked releases. The shorter
# prologue also occurs in the Noble Pro+; parse it to reject competing models.
_USB_GETTERS = (
    (bytes.fromhex('70b505460c462246024903a0'), bytes.fromhex('004870bd')),
    (bytes.fromhex('10b50a46024903a0'), bytes.fromhex('004810bd')),
)
_USB_MANUFACTURER = b'Flysky\x00\x00'
_STOCK_MODELS = {
    b'Flysky Noble NB4': 'NB4',
    b'Flysky Noble+': 'NB4+',
    b'Flysky Noble+ EU': 'NB4+',
    b'Flysky Noble+ EN': 'NB4+',
    b'Flysky Noble+ CN': 'NB4+',
}


def _flysky_usb_products(application):
    products = set()
    for match in re.finditer(rb'Flysky [ -~]{1,39}\x00', application):
        product = match.start()
        if product % 4:
            continue
        for prefix, suffix in _USB_GETTERS:
            length = len(prefix) + 12  # BL, return sequence and SRAM address
            product_getter = product - length
            vendor = product_getter - len(_USB_MANUFACTURER)
            vendor_getter = vendor - length
            if vendor_getter < 8 or application[vendor:product_getter] != _USB_MANUFACTURER:
                continue
            # The manufacturer's getter ends right before its inline string;
            # the product getter starts right after that string.
            if any(application[start:start + len(prefix)] != prefix or
                   application[end - 8:end - 4] != suffix
                   for start, end in ((product_getter, product), (vendor_getter, vendor))):
                continue
            buffer, = struct.unpack_from('<I', application, product - 4)
            if not (0x20000000 <= buffer < 0x20030000 and buffer % 4 == 0 and
                    application[product - 4:product] == application[vendor - 4:vendor]):
                continue
            builder = _thumb_call(application, product_getter + len(prefix))
            if (builder is None or not 8 <= builder < vendor_getter or
                    builder != _thumb_call(application, vendor_getter + len(prefix)) or
                    application[builder:builder + 2] in (b'\x00\x00', b'\xff\xff')):
                continue
            products.add(match.group()[:-1])
            break
    return products


def identify_flash(data):
    if not isinstance(data, bytes) or len(data) != FLASH_SIZE:
        raise RomFlashError('Read the complete internal flash before loading the backup agent.')
    try:
        # A normal update intentionally preserves an older installed bootloader.
        # Validate the complete application manifest/CRC and target here; the
        # full download-image digest need not match that preserved bootloader.
        return VARIANTS[package_target(update_package(data))]
    except (ValueError, KeyError):
        pass
    application = data[FLYSKY_APP_OFFSET:]
    if _has_vectors(data, 0, FLYSKY_APP_OFFSET) and _has_vectors(data, FLYSKY_APP_OFFSET, len(data)):
        products = _flysky_usb_products(application)
        if len(products) == 1:
            model = _STOCK_MODELS.get(next(iter(products)))
            if model:
                return model
    matches = {target for target, size, digest in APPLICATIONS
               if hashlib.sha256(application[:size]).hexdigest() == digest}
    if len(matches) != 1:
        raise UnrecognizedApplication('The installed image does not identify supported hardware. No RAM agent was loaded.')
    return matches.pop()


def validate_agent(data, expected_sha256):
    if (not isinstance(data, bytes) or not 512 <= len(data) <= RAM_CAPACITY - 16384 or
            not isinstance(expected_sha256, str) or len(expected_sha256) != 64 or
            hashlib.sha256(data).hexdigest() != expected_sha256):
        raise RomFlashError('The RAM backup agent checksum is invalid.')
    stack, reset = struct.unpack_from('<II', data)
    if stack != RAM + RAM_CAPACITY or not reset & 1 or not RAM <= reset < RAM + len(data):
        raise RomFlashError('The backup agent must execute entirely from its reserved SRAM range.')


def launch(agent, expected_sha256, installed_flash, serial, progress, *, restore=False):
    target = identify_flash(installed_flash)
    validate_agent(agent, expected_sha256)
    if discover_rom_dfu(serial) != serial:
        raise RomFlashError('The identified radio is no longer in ROM DFU. Nothing was written.')
    exe = dfu_util_path()
    with tempfile.TemporaryDirectory(prefix='apextx-ram-agent-') as directory:
        image, check = Path(directory) / 'agent.bin', Path(directory) / 'readback.bin'
        image.write_bytes(agent)
        progress('Loading the NOR restore agent into RAM' if restore else 'Loading the read-only backup agent into RAM', 1)
        # The ROM advertises internal flash, not SRAM, in its DfuSe map.
        # Permit that one validated SRAM range explicitly. No erase,
        # unprotect, option-byte or flash address is ever sent here.
        result = _run([exe, *_device_args(serial), '-a', '0', '-s', f'{hex(RAM)}:force', '-D', str(image)], timeout=30)
        if result.returncode:
            raise RomFlashError('The RAM agent transfer failed. Internal flash and NOR were not written. ' +
                                result.stdout[-2000:])
        result = _run([exe, *_device_args(serial), '-a', '0', '-s', f'{hex(RAM)}:{len(agent)}:force', '-U', str(check)], timeout=30)
        if result.returncode or not check.is_file() or check.read_bytes() != agent:
            raise RomFlashError('The RAM agent readback failed. It was not executed.')
        progress('Read-only RAM agent transfer independently verified', 3)
        try:
            _run([exe, *_device_args(serial), '-a', '0', '-s', f'{hex(RAM)}:force:leave'], timeout=15)
        except Exception:
            # A disconnect during Leave is not evidence of success. The caller
            # must rediscover the distinct agent and verify its identity.
            pass
    return target


def discover(serial, *, product=PRODUCT, interface_name=INTERFACE):
    core, util, backend = usb_modules()
    found = []
    try:
        for device in core.find(find_all=True, backend=backend, idVendor=0x0483, idProduct=0xdf11):
            keep = False
            try:
                if (util.get_string(device, device.iProduct) != product or
                        util.get_string(device, device.iSerialNumber) != serial):
                    continue
                for config in device:
                    for interface in config:
                        if ((interface.bInterfaceClass, interface.bInterfaceSubClass, interface.bInterfaceProtocol) == (0xfe, 1, 2) and
                                util.get_string(device, interface.iInterface) == interface_name):
                            found.append(Selection(device, config.bConfigurationValue,
                                interface.bInterfaceNumber, interface.bAlternateSetting, serial, 0))
                            keep = True
            except (OSError, ValueError, NotImplementedError):
                # A ROM-to-agent detach can expose an incomplete descriptor
                # briefly. Never select it; the caller has a bounded retry.
                # On Windows libusb reports NOT_SUPPORTED until WinUSB binds.
                continue
            finally:
                if not keep:
                    util.dispose_resources(device)
        if len(found) > 1:
            raise RomFlashError('Multiple matching backup agents were detected.')
        return found[0] if found else None
    except Exception:
        for selection in found:
            util.dispose_resources(selection.device)
        raise


class AgentTransport(Transport):
    def exit(self):
        self.address(0x91000100)
        self.download(2, b'APXEXIT1')

    def read(self, address, size):
        if type(size) is not int or not 0 < size <= 65536:
            raise RomFlashError('Invalid backup read length.')
        self.address(address)
        result = bytearray()
        for offset in range(0, size, READ_SIZE):
            count = min(READ_SIZE, size - offset)
            chunk = self.incoming(2, count, 2 + offset // READ_SIZE)
            if len(chunk) != count:
                raise RomFlashError('The backup agent returned an incomplete read.')
            result.extend(chunk)
        return bytes(result)


def read_info(transport, serial, *, restore=False):
    data = transport.read(0x91000000, INFO.size)
    if len(data) != INFO.size:
        raise RomFlashError('Invalid backup agent information.')
    magic, protocol, mcu, a, b, c, jedec, nor, internal, entry_ipsr, entry_scr = INFO.unpack(data)
    uid = [a, b, c]
    if magic != (b'APXNOR1\0' if restore else b'APXBKP3\0') or protocol != (4 if restore else 3):
        raise RomFlashError('The RAM agent returned an unsupported information protocol.')
    if mcu & 0xfff != 0x419:
        raise RomFlashError(f'The RAM agent returned an unexpected MCU ID: 0x{mcu:08x}.')
    if rom_serial_from_uid(uid) != serial:
        raise RomFlashError('The RAM agent unit identity changed. No backup was accepted.')
    if nor != 8388608 or internal != 2097152 or jedec & 255 != 0x17:
        raise RomFlashError(f'The RAM agent memory information is unexpected: JEDEC=0x{jedec:06x}, '
                            f'NOR={nor}, internal={internal}. No backup was accepted.')
    return dict(serial=serial, uid=uid, mcu=mcu, jedec=jedec,
                entry_ipsr=entry_ipsr, entry_scr=entry_scr,
                nor_bytes=nor, internal_bytes=internal)


def matching_recovery_identity(actual, expected):
    fields = ('serial', 'uid', 'mcu', 'jedec', 'internal_bytes', 'nor_bytes')
    if any(actual[key] != expected[key] for key in fields):
        raise RomFlashError('The recovery state belongs to another radio.')


def capture(transport, installed_flash, serial, directory, progress=lambda *_: None, *, recovery_reference=None):
    target = recovery_reference['target'] if recovery_reference else identify_flash(installed_flash)
    identity = read_info(transport, serial)
    if recovery_reference:
        matching_recovery_identity(identity, recovery_reference['identity'])
    directory = Path(directory)
    directory.mkdir(mode=0o700, parents=True, exist_ok=False)
    files = {}
    memories = (('internal.bin', 0x08000000, identity['internal_bytes'], 'internal firmware'),
                ('nor.bin', 0x90000000, identity['nor_bytes'], 'external storage'))
    total, completed = sum(item[2] for item in memories) * 2, 0
    for name, base, size, label in memories:
        digest = hashlib.sha256()
        path = directory / name
        with path.open('xb') as stream:
            for offset in range(0, size, 65536):
                block = transport.read(base + offset, min(65536, size - offset))
                if len(block) != min(65536, size - offset):
                    raise RomFlashError('The full-unit backup read was truncated.')
                if name == 'internal.bin' and block != installed_flash[offset:offset + len(block)]:
                    raise RomFlashError('The radio firmware changed after its identity was checked.')
                stream.write(block); digest.update(block)
                completed += len(block)
                progress('Reading ' + label, completed * 99 // total)
            stream.flush(); os.fsync(stream.fileno())
        # A second physical read verifies the complete NOR, not just the
        # checksum of the file already copied to the computer.
        check = hashlib.sha256()
        for offset in range(0, size, 65536):
            block = transport.read(base + offset, min(65536, size - offset))
            check.update(block)
            completed += len(block)
            progress('Verifying ' + label, completed * 99 // total)
        if check.digest() != digest.digest() or hashlib.sha256(path.read_bytes()).digest() != digest.digest():
            raise RomFlashError('Backup verification failed. Do not replace or format any radio storage.')
        files[name] = dict(bytes=size, sha256=digest.hexdigest())
    if read_info(transport, serial) != identity:
        raise RomFlashError('The backup device identity changed.')
    format_name = 'apextx-trial-preimage-1' if recovery_reference else 'apextx-full-unit-backup-1'
    metadata = dict(format=format_name, raw_nor=True,
                    target=target, identity=identity, files=files)
    with (directory / 'backup.json').open('x', encoding='utf-8') as stream:
        json.dump(metadata, stream, indent=2, sort_keys=True)
        stream.flush(); os.fsync(stream.fileno())
    sync_directory(directory); sync_directory(directory.parent)
    verify(directory, recovery_reference=recovery_reference)
    progress('Complete firmware and NOR backup verified. Keep it private.', 100)
    return metadata


def verify(directory, *, expected_sha256=None, recovery_reference=None):
    root = Path(directory)
    manifest = root / 'backup.json'
    if root.is_symlink() or manifest.is_symlink() or not manifest.is_file() or manifest.stat().st_size > 4096:
        raise RomFlashError('Invalid full-unit backup manifest.')
    from nb4_maintenance import unique_object
    raw = manifest.read_bytes()
    if expected_sha256 is not None and hashlib.sha256(raw).hexdigest() != expected_sha256:
        raise RomFlashError('The factory backup manifest changed after review.')
    data = json.loads(raw, object_pairs_hook=unique_object)
    format_name = 'apextx-trial-preimage-1' if recovery_reference else 'apextx-full-unit-backup-1'
    if (not isinstance(data, dict) or data.get('format') != format_name or
            data.get('raw_nor') is not True):
        raise RomFlashError('This is not a complete internal-flash and NOR backup.')
    identity = data.get('identity')
    if (not isinstance(identity, dict) or
            not isinstance(identity.get('serial'), str) or
            not re.fullmatch('[0-9A-F]{12}', identity['serial']) or
            not isinstance(identity.get('uid'), list) or len(identity['uid']) != 3 or
            any(type(n) is not int or not 0 <= n <= 0xffffffff for n in identity['uid']) or
            type(identity.get('mcu')) is not int or identity['mcu'] & 0xfff != 0x419 or
            type(identity.get('jedec')) is not int or identity['jedec'] & 255 != 0x17 or
            identity.get('nor_bytes') != 8388608 or identity.get('internal_bytes') != 2097152):
        raise RomFlashError('The full-unit backup identity is incomplete or invalid.')
    if identity['serial'] != rom_serial_from_uid(identity['uid']):
        raise RomFlashError('The backup serial and hardware identity disagree.')
    if not isinstance(data.get('files'), dict) or set(data['files']) != {'internal.bin', 'nor.bin'}:
        raise RomFlashError('The full-unit backup is incomplete.')
    for name, size in (('internal.bin',2097152), ('nor.bin',8388608)):
        path = root / name
        if (not isinstance(data['files'][name], dict) or
                path.is_symlink() or not path.is_file() or path.stat().st_size != size or
                data['files'][name].get('bytes') != size or
                hashlib.sha256(path.read_bytes()).hexdigest() != data['files'][name].get('sha256')):
            raise RomFlashError('Full-unit backup checksum verification failed.')
    if recovery_reference:
        matching_recovery_identity(identity, recovery_reference['identity'])
        if data.get('target') != recovery_reference['target']:
            raise RomFlashError('The recovery state identifies another model.')
    elif identify_flash((root / 'internal.bin').read_bytes()) != data.get('target'):
        raise RomFlashError('Full-unit backup target identification failed.')
    return data


BACKUP_FILES = {'backup.json': 4096, 'internal.bin': 2097152, 'nor.bin': 8388608}


def extract_backup_archive(path, directory):
    """Unpack the three backup files, with no arbitrary paths or expanded data."""
    path, directory = Path(path), Path(directory)
    if path.is_symlink() or not path.is_file() or path.stat().st_size > 11 * 1024 * 1024:
        raise RomFlashError('Select a complete ApexTX Flasher backup.')
    try:
        with zipfile.ZipFile(path) as archive:
            entries = archive.infolist()
            if len(entries) != len(BACKUP_FILES) or {item.filename for item in entries} != set(BACKUP_FILES):
                raise RomFlashError('The ZIP must contain one complete ApexTX Flasher backup.')
            for item in entries:
                limit = BACKUP_FILES[item.filename]
                if (item.flag_bits & 1 or item.external_attr >> 16 & 0o170000 not in (0, 0o100000) or
                        not 0 < item.file_size <= limit or (item.filename != 'backup.json' and item.file_size != limit)):
                    raise RomFlashError('The ZIP must contain one complete ApexTX Flasher backup.')
                with archive.open(item) as source, (directory / item.filename).open('xb') as destination:
                    data = source.read(limit + 1)
                    if len(data) != item.file_size:
                        raise RomFlashError('The ZIP backup is incomplete.')
                    destination.write(data)
    except (zipfile.BadZipFile, NotImplementedError) as error:
        raise RomFlashError('The ZIP must contain one complete ApexTX Flasher backup.') from error


def export_backup_archive(source, path, digest):
    """Publish a verified, portable backup without leaving a partial ZIP."""
    source, path = Path(source), Path(path)
    verify(source, expected_sha256=digest)
    with tempfile.TemporaryDirectory(prefix='.apextx-backup-', dir=path.parent) as work:
        staged = Path(work) / path.name
        with zipfile.ZipFile(staged, 'w', compression=zipfile.ZIP_DEFLATED) as archive:
            for name in BACKUP_FILES:
                archive.write(source / name, name)
        extract_backup_archive(staged, work)
        verify(work, expected_sha256=digest)
        with staged.open('rb+') as backup:
            os.fsync(backup.fileno())
        staged.rename(path)
    sync_directory(path.parent)


@contextmanager
def read_only_agent(agent, expected_hash, installed, serial, progress):
    launch(agent, expected_hash, installed, serial, progress)
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        selected = discover(serial)
        if selected:
            break
        time.sleep(.25)
    else:
        raise RomFlashError('The read-only RAM agent did not enumerate. No MCU or NOR writes were sent. Confirm the radio state before retrying.')
    transport = AgentTransport(selected)
    try:
        yield transport
    finally:
        try:
            transport.exit()
        except (OSError, RuntimeError):
            progress('Agent exit was not confirmed. Release Power, then hold it for two seconds to switch off.', 0)
        transport.close()


def memory_digest(transport, address, size, on_read=lambda *_: None):
    digest = hashlib.sha256()
    for offset in range(0, size, 65536):
        length = min(65536, size - offset)
        block = transport.read(address + offset, length)
        if len(block) != length:
            raise RomFlashError('The memory readback was incomplete.')
        digest.update(block)
        on_read(length)
    return digest.hexdigest()


def verify_restored_unit(agent, expected_hash, backup, serial, progress, *, backup_sha256=None):
    """Compare both live memories with the private backup before booting."""
    metadata = verify(backup, expected_sha256=backup_sha256)
    if metadata['identity']['serial'] != serial:
        raise RomFlashError('The restoration backup belongs to another radio.')
    installed = (Path(backup) / 'internal.bin').read_bytes()
    with read_only_agent(Path(agent).read_bytes(), expected_hash, installed, serial, progress) as transport:
        expected = metadata['identity']
        fields = ('serial', 'uid', 'mcu', 'jedec', 'internal_bytes', 'nor_bytes')
        identity = read_info(transport, serial)
        if any(identity[key] != expected[key] for key in fields):
            raise RomFlashError('The restored radio does not match the saved hardware identity.')
        total = expected['internal_bytes'] + expected['nor_bytes']
        completed = 0

        def report(length):
            nonlocal completed
            completed += length
            progress('Verifying both restored memories', completed * 99 // total)

        for name, address, size in (('internal.bin', 0x08000000, expected['internal_bytes']),
                                    ('nor.bin', 0x90000000, expected['nor_bytes'])):
            if memory_digest(transport, address, size, report) != metadata['files'][name]['sha256']:
                raise RomFlashError(f'The restored {name} did not match the factory backup.')
        if read_info(transport, serial) != identity:
            raise RomFlashError('The radio identity changed during the final restore readback.')


def read_identified_flash(directory, serial, progress):
    """Keep the live ROM DFU read even if model identification fails."""
    directory = Path(directory)
    stamp = datetime.datetime.now(datetime.timezone.utc).strftime('%Y%m%d-%H%M%S-%f')
    preflight = directory.with_name(directory.name + '-before-agent-' + stamp)
    preflight.mkdir(mode=0o700, parents=True, exist_ok=False)
    internal = preflight / 'internal.bin'
    backup_internal(internal, progress, serial)
    installed = internal.read_bytes()
    try:
        target = identify_flash(installed)
    except UnrecognizedApplication as error:
        write_backup_metadata(internal, None, serial)
        candidate = installed[FLYSKY_APP_OFFSET:].rstrip(b'\xff')
        raise UnrecognizedApplication(
            f'{error}\nPrivate internal backup retained at {internal}\n'
            f'Internal image SHA-256 {hashlib.sha256(installed).hexdigest()}\n'
            f'Candidate application at 0x{FLYSKY_APP_OFFSET:x}, {len(candidate)} bytes after trimming trailing FF\n'
            f'Candidate application SHA-256 {hashlib.sha256(candidate).hexdigest()}'
        ) from error
    write_backup_metadata(internal, target, serial)
    progress(f'Internal firmware backup retained at {preflight}', 22)
    return target, installed


def full_backup(agent, expected_hash, directory, serial=None, progress=lambda *_: None, *,
                expected_target=None, installed_flash=None):
    serial = discover_rom_dfu(serial)
    if not serial:
        raise RomFlashError('Connect the radio in STM32 ROM DFU. ApexTX Update cannot launch a RAM agent.')
    image = Path(agent).read_bytes()
    validate_agent(image, expected_hash)
    directory = Path(directory)
    if directory.exists() or directory.is_symlink():
        raise RomFlashError('Choose a new backup directory. Existing backups are preserved.')
    if installed_flash is None:
        target, installed_flash = read_identified_flash(directory, serial, progress)
    else:
        # A first-install session can pass its live ROM DFU preflight from
        # before the package download. Capture compares the attached radio's
        # complete internal flash with this read before accepting a backup.
        target = identify_flash(installed_flash)
    if expected_target is not None and target != expected_target:
        raise RomFlashError('The installed firmware identifies a different radio model. No RAM agent was loaded.')
    def report_launch(message, percent):
        progress(message, 22 + percent if percent else 0)

    with read_only_agent(image, expected_hash, installed_flash, serial, report_launch) as transport:
        result = capture(transport, installed_flash, serial, directory,
                         lambda message, percent: progress(message, 25 + percent * 74 // 100))
    progress('Complete firmware and NOR backup verified. Keep it private. Reconnect in ROM DFU to continue.', 100)
    return result


def capture_trial_preimage(agent, expected_hash, directory, checkpoint, checkpoint_hash, serial, progress):
    """Preserve a trial's outgoing state even if the application has been interrupted."""
    reference = verify(checkpoint, expected_sha256=checkpoint_hash)
    if reference['identity']['serial'] != serial:
        raise RomFlashError('The verified checkpoint belongs to another radio.')
    verify_rom_identity(serial, reference['identity']['uid'])
    agent_image = Path(agent).read_bytes()
    validate_agent(agent_image, expected_hash)
    with tempfile.TemporaryDirectory(prefix='apextx-trial-preimage-') as folder:
        source = Path(folder) / 'internal.bin'
        backup_internal(source, progress, serial)
        installed = source.read_bytes()
        if len(installed) != FLASH_SIZE:
            raise RomFlashError('The current radio firmware read was incomplete.')
    # The intact checkpoint proves the model. The live UID above and the
    # agent's UID/MCU/JEDEC bind the captured bytes to that exact radio.
    identification = (Path(checkpoint) / 'internal.bin').read_bytes()
    with read_only_agent(agent_image, expected_hash, identification, serial, progress) as transport:
        return capture(transport, installed, serial, directory, progress, recovery_reference=reference)
