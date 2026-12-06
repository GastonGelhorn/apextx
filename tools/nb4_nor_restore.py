# SPDX-License-Identifier: GPL-2.0-only
"""Explicit complete external-NOR restoration; never writes internal flash."""
import hashlib
import io
import json
from pathlib import Path
import secrets
import struct
import time

from nb4_backup_agent import AgentTransport, discover, launch, memory_digest, read_info, validate_agent, verify
from nb4_rf_transfer import save_json
from nb4_rom_flash import RomFlashError, discover_rom_dfu

PRODUCT = 'ApexTX NOR Restore Agent'
INTERFACE = '@ApexTX NOR Restore /0x92000000/001*016Kg'
SECTOR = 4096
ERASED_SECTOR = b'\xff' * SECTOR
STATUS = struct.Struct('<IIII16s')
DIAGNOSTICS = struct.Struct('<8sI')
RESTORE_EXTENSION = b'APXNRDX1'
GIGADEVICE_GD25Q64 = 0xc84017
WINBOND_W25Q64 = 0xef4017
SUPPORTED_JEDEC = frozenset({GIGADEVICE_GD25Q64, WINBOND_W25Q64})
RESTORE_CAPABILITIES = struct.pack('<8sII', b'APXNCAP1', GIGADEVICE_GD25Q64, WINBOND_W25Q64)


def require_compatible_agent(image, expected_hash, jedec):
    validate_agent(image, expected_hash)
    if b'APXNOR1\0' not in image:
        raise RomFlashError('The selected package does not contain a NOR restore agent.')
    if jedec not in SUPPORTED_JEDEC:
        raise RomFlashError('This NOR chip has not been enabled for restoration.')
    # Older agents use the same protocol and can restore GigaDevice only.
    if jedec == WINBOND_W25Q64 and image.count(RESTORE_CAPABILITIES) != 1:
        raise RomFlashError('Winbond NOR restoration requires a newer complete ApexTX package.')


def identity_matches(current, backup):
    if any(current.get(key) != backup.get(key) for key in
           ('serial', 'uid', 'mcu', 'jedec', 'nor_bytes', 'internal_bytes')):
        raise RomFlashError('The restore agent and backup belong to different hardware. Nothing was restored.')
    if current['jedec'] not in SUPPORTED_JEDEC:
        raise RomFlashError('This NOR chip has not been enabled for restoration.')


def status(transport, nonce):
    raw = transport.read(0x92000200, STATUS.size)
    if len(raw) != STATUS.size:
        raise RomFlashError('The restore agent returned incomplete status.')
    phase, error, completed, changed, actual = STATUS.unpack(raw)
    if actual != nonce or phase > 8 or error > 5 or not 0 <= changed <= completed + 1 <= 2049:
        raise RomFlashError('The NOR restore operation identity or progress changed.')
    if error or phase == 8:
        raise RomFlashError(f'External-NOR restoration stopped (error {error}, sector {completed}). Keep the backup and restart restoration from ROM DFU.')
    return phase, completed, changed


def send(transport, address, data):
    transport.address(address)
    transport.download(2, data)


class SourceChanged(RomFlashError):
    """The live transmitter changed after its outgoing snapshot."""


class RestoreConnectionError(RomFlashError):
    """The USB transport failed while communicating with the NOR agent."""

    def __init__(self, cause):
        super().__init__('USB communication with the NOR restore agent was interrupted. '
                         'Try a short USB data cable and a direct USB port, then reconnect in ROM DFU. '
                         f'USB error: {cause}')


class RestoreTransport(AgentTransport):
    def out(self, request, value=0, data=b''):
        try:
            return super().out(request, value, data)
        except OSError as error:
            raise RestoreConnectionError(error) from error

    def incoming(self, request, size, value=0):
        try:
            return super().incoming(request, size, value)
        except OSError as error:
            raise RestoreConnectionError(error) from error


def restore_connected(transport, backup, directory, *, confirmed=False,
                      progress=lambda *_: None, clock=time.monotonic, pause=time.sleep,
                      backup_sha256=None, expected_source=None, extended=False):
    if not confirmed:
        raise RomFlashError('Confirm the exact unit and complete external-storage replacement first.')
    backup = Path(backup)
    metadata = verify(backup, expected_sha256=backup_sha256)
    image = (backup/'nor.bin').read_bytes()
    if (len(image) != metadata['identity']['nor_bytes'] or
            hashlib.sha256(image).hexdigest() != metadata['files']['nor.bin']['sha256']):
        raise RomFlashError('The verified backup changed before restoration.')
    serial = metadata['identity']['serial']
    current = read_info(transport, serial, restore=True)
    identity_matches(current, metadata['identity'])
    reset_flags = None
    if extended:
        raw = transport.read(0x91000030, DIAGNOSTICS.size)
        if len(raw) != DIAGNOSTICS.size or raw[:8] != RESTORE_EXTENSION:
            raise RomFlashError('The NOR restore agent diagnostics did not match the loaded agent.')
        _, reset_flags = DIAGNOSTICS.unpack(raw)
    if expected_source is not None:
        identity_matches(current, expected_source['identity'])
        progress('Checking the saved state of the radio before writing', 0)
        for name, address in (('internal.bin', 0x08000000), ('nor.bin', 0x90000000)):
            entry = expected_source['files'][name]
            if memory_digest(transport, address, entry['bytes']) != entry['sha256']:
                raise SourceChanged('The radio changed after the backup. Capture its current state again before restoring.')
    directory = Path(directory)
    directory.mkdir(mode=0o700, parents=True, exist_ok=False)
    nonce = secrets.token_bytes(16)
    record = dict(format='apextx-nor-restoration-1', serial=serial, target=metadata['target'],
                  backup=str(backup.resolve()),
                  backup_sha256=backup_sha256 or hashlib.sha256((backup/'backup.json').read_bytes()).hexdigest(),
                  nonce=nonce.hex(), state='arming', write_started=False, completed=0, changed=0)
    if reset_flags is not None:
        record['agent_reset_flags'] = f'0x{reset_flags:08x}'
    receipt = directory/'restore.json'
    save_json(receipt, record)
    try:
        arm = struct.pack('<8s5I32s16s', b'APXNOR1', *current['uid'], current['jedec'],
                          current['nor_bytes'], bytes.fromhex(metadata['files']['nor.bin']['sha256']), nonce)
        send(transport, 0x92000000, arm)
        if status(transport, nonce) != (1, 0, 0):
            raise RomFlashError('The agent did not start an empty restoration.')
        with io.BytesIO(image) as stream:
            for index in range(current['nor_bytes']//SECTOR):
                block = stream.read(SECTOR)
                if len(block) != SECTOR:
                    raise RomFlashError('The verified backup changed during restoration.')
                erased = block == ERASED_SECTOR
                compact = extended and erased
                send(transport, 0x92000100, struct.pack('<8s16sI32s', b'APXFFR1' if compact else b'APXBLK1', nonce,
                                                      index, hashlib.sha256(block).digest()))
                if not compact:
                    send(transport, 0x92001000, block)
                # A lost COMMIT response can mean an erase already began.
                # Record that intent first; never blindly replay COMMIT.
                record.update(state='restoring', write_started=True, sector=index, target_erased=erased)
                save_json(receipt, record)
                send(transport, 0x92000180, struct.pack('<8s16s', b'APXCMT1', nonce))
                deadline = clock() + 8
                retry_available = True
                while True:
                    try:
                        phase, completed, changed = status(transport, nonce)
                    except RestoreConnectionError:
                        if not retry_available or clock() >= deadline:
                            raise
                        # Query the same live operation once more. Never
                        # resend the write or accept a different nonce.
                        retry_available = False
                        pause(.1)
                        continue
                    if phase in (1, 7) and completed == index + 1:
                        break
                    # The USB IRQ can read the incremented counter just before
                    # the main loop publishes Ready or Complete for this sector.
                    if completed not in (index, index + 1) or clock() >= deadline:
                        raise RomFlashError('The restore sector was not independently verified. Restart from ROM DFU; do not assume it completed.')
                    pause(.01)
                record.update(completed=completed, changed=changed)
                save_json(receipt, record)
                progress('Restoring and verifying external storage', completed * 85 // 2048)
        if status(transport, nonce)[0] != 7:
            raise RomFlashError('The restore agent did not verify the complete NOR hash.')
        record['state'] = 'verifying'; save_json(receipt, record)
        check = hashlib.sha256()
        for offset in range(0, current['nor_bytes'], 65536):
            block = transport.read(0x90000000+offset,65536)
            if len(block) != 65536: raise RomFlashError('The restored NOR readback was truncated.')
            check.update(block)
            progress('Independently reading restored external storage', 85+(offset+65536)*14//current['nor_bytes'])
        if check.hexdigest() != metadata['files']['nor.bin']['sha256']:
            raise RomFlashError('The restored NOR checksum does not match the private backup.')
        identity_matches(read_info(transport,serial,restore=True), current)
        record.update(state='complete', readback_verified=True)
        save_json(receipt,record)
        progress('Complete external storage restored and independently verified',100)
        return record
    except Exception as error:
        record['state'] = 'recovery_required' if record['write_started'] else 'failed_before_write'
        record['error'] = str(error)
        save_json(receipt,record)
        raise


def run(agent, expected_hash, backup, directory, serial, *, confirmed=False,
        progress=lambda *_: None, backup_sha256=None, expected_source=None):
    if not confirmed:
        raise RomFlashError('Confirm the exact unit before loading the restore agent.')
    metadata = verify(backup, expected_sha256=backup_sha256)
    if metadata['identity']['serial'] != serial:
        raise RomFlashError('The backup belongs to another transmitter.')
    image = Path(agent).read_bytes()
    require_compatible_agent(image, expected_hash, metadata['identity']['jedec'])
    if discover_rom_dfu(serial) != serial:
        raise RomFlashError('Connect the selected transmitter in ROM DFU for complete storage restoration.')
    # Loading SRAM does not erase either memory. The actual UID/MCU/JEDEC is
    # checked again by the host and agent before a sector can be committed.
    launch(image,expected_hash,(Path(backup)/'internal.bin').read_bytes(),serial,progress,restore=True)
    deadline = time.monotonic()+15
    selected = None
    while time.monotonic() < deadline:
        selected = discover(serial,product=PRODUCT,interface_name=INTERFACE)
        if selected: break
        time.sleep(.25)
    if not selected: raise RomFlashError('The NOR restore agent did not enumerate; no NOR write was requested.')
    try:
        transport = RestoreTransport(selected)
    except OSError as error:
        raise RestoreConnectionError(error) from error
    try:
        return restore_connected(transport, backup, directory, confirmed=True, progress=progress,
                                 backup_sha256=backup_sha256, expected_source=expected_source,
                                 extended=RESTORE_EXTENSION in image)
    finally:
        try: transport.exit()
        except (OSError,RuntimeError): pass
        try: transport.close()
        except (OSError,RuntimeError): pass
