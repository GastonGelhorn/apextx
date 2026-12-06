# SPDX-License-Identifier: GPL-2.0-only
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch
import sys
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
import nb4_nor_restore as restore
from nb4_backup_agent import RAM, RAM_CAPACITY
from test_nb4_rom_flash import full_image


class Port:
    def __init__(self,wrong=False,lost_commit=False,*,jedec=0xc84017, transitional_status=False):
        self.commands=[]; self.nonce=bytes(16); self.completed=0; self.changed=0
        self.wrong=wrong; self.lost_commit=lost_commit
        self.jedec=jedec
        self.transitional_status=transitional_status
        self.nor=bytearray(b'\x33'*8388608)
        self.internal=full_image()
    def address(self,address): self.at=address
    def download(self,number,data):
        assert number==2
        self.commands.append(self.at)
        if self.at==0x92000000:
            self.nonce=data[-16:]
        elif self.at==0x92000100:
            assert struct.unpack_from('<I',data,24)[0]==self.completed
            if data[:8] == b'APXFFR1\0':
                self.block = restore.ERASED_SECTOR
                assert hashlib.sha256(self.block).digest() == data[28:]
        elif self.at==0x92001000:
            self.block=data
        elif self.at==0x92000180:
            start=self.completed*4096
            self.changed+=self.nor[start:start+4096]!=self.block
            self.nor[start:start+4096]=self.block; self.completed+=1
            if self.lost_commit: raise OSError('lost after committing')
        else: raise AssertionError(self.at)
    def read(self,address,size):
        if address==0x91000000:
            return struct.pack('<8s10I',b'APXNOR1',4,0x10016419,1,0x12340000,3 if self.wrong else 2,
                               self.jedec,8388608,2097152,0,0)
        if address==0x91000030:
            return restore.DIAGNOSTICS.pack(restore.RESTORE_EXTENSION, 0x20000000)
        if address==0x92000200:
            if self.completed == 1 and self.transitional_status:
                self.transitional_status = False
                return restore.STATUS.pack(6,0,self.completed,self.changed,self.nonce)
            return restore.STATUS.pack(7 if self.completed==2048 else 1,0,self.completed,self.changed,self.nonce)
        if address < 0x90000000:
            offset = address - 0x08000000
            return self.internal[offset:offset+size]
        return bytes(self.nor[address-0x90000000:address-0x90000000+size])


class NorRestoreTests(unittest.TestCase):
    def setUp(self):
        self.temporary=tempfile.TemporaryDirectory(); self.addCleanup(self.temporary.cleanup)
        self.root=Path(self.temporary.name); self.backup=self.root/'backup'; self.backup.mkdir()
        files={'internal.bin':full_image(),'nor.bin':b'\x33'*8388608}
        self.metadata=dict(format='apextx-full-unit-backup-1',raw_nor=True,target='NB4',
            identity=dict(serial='000000031234',uid=[1,0x12340000,2],mcu=0x10016419,jedec=0xc84017,
                          nor_bytes=8388608,internal_bytes=2097152),files={})
        for name,data in files.items():
            (self.backup/name).write_bytes(data)
            self.metadata['files'][name]=dict(bytes=len(data),sha256=hashlib.sha256(data).hexdigest())
        (self.backup/'backup.json').write_text(json.dumps(self.metadata))

    def test_complete_restore_is_read_back_and_identical_sectors_need_no_write(self):
        port=Port(); port.nor[:4096]=b'\x55'*4096
        result=restore.restore_connected(port,self.backup,self.root/'operation',confirmed=True)
        self.assertEqual(result['state'],'complete'); self.assertTrue(result['readback_verified'])
        self.assertEqual((result['completed'],result['changed']),(2048,1))

    def test_interrupted_status_query_is_retried_without_replaying_commit(self):
        for persistent in (False, True):
            with self.subTest(persistent=persistent):
                port = Port()
                read = port.read
                interruptions = 0

                def flaky_status(address, size):
                    nonlocal interruptions
                    if address == 0x92000200 and port.completed == 1 and (persistent or not interruptions):
                        interruptions += 1
                        raise restore.RestoreConnectionError(OSError('connection interrupted'))
                    return read(address, size)

                port.read = flaky_status
                operation = self.root/f'usb-error-{persistent}'
                if persistent:
                    with self.assertRaisesRegex(restore.RestoreConnectionError, 'short USB data cable'):
                        restore.restore_connected(port,self.backup,operation,confirmed=True,pause=lambda _: None)
                    receipt = json.loads((operation/'restore.json').read_text())
                    self.assertEqual(receipt['state'], 'recovery_required')
                    self.assertEqual(receipt['sector'], 0)
                    self.assertTrue(receipt['write_started'])
                    self.assertEqual(port.commands.count(0x92000180), 1)
                    self.assertEqual(interruptions, 2)
                else:
                    receipt = restore.restore_connected(port,self.backup,operation,confirmed=True,pause=lambda _: None)
                    self.assertTrue(receipt['readback_verified'])
                    self.assertEqual(port.commands.count(0x92000180), 2048)
                    self.assertEqual(interruptions, 1)

    def test_erased_sector_skips_the_data_transfer_and_records_reset_flags(self):
        image = restore.ERASED_SECTOR + (self.backup/'nor.bin').read_bytes()[restore.SECTOR:]
        (self.backup/'nor.bin').write_bytes(image)
        self.metadata['files']['nor.bin']['sha256'] = hashlib.sha256(image).hexdigest()
        (self.backup/'backup.json').write_text(json.dumps(self.metadata))

        port = Port(transitional_status=True)
        result = restore.restore_connected(port,self.backup,self.root/'operation',confirmed=True,extended=True)
        self.assertEqual(port.commands[:3], [0x92000000, 0x92000100, 0x92000180])
        self.assertEqual(port.commands.count(0x92001000), 2047)
        self.assertEqual(bytes(port.nor), image)
        self.assertEqual(result['agent_reset_flags'], '0x20000000')
        self.assertTrue(result['readback_verified'])

        legacy = Port()
        result = restore.restore_connected(legacy,self.backup,self.root/'legacy',confirmed=True)
        self.assertEqual(legacy.commands.count(0x92001000), 2048)
        self.assertTrue(result['readback_verified'])

    def test_winbond_restore_with_same_unit_and_complete_readback(self):
        self.metadata['identity']['jedec'] = 0xef4017
        (self.backup/'backup.json').write_text(json.dumps(self.metadata))
        with self.assertRaisesRegex(RuntimeError, 'different hardware'):
            restore.restore_connected(Port(), self.backup, self.root/'operation', confirmed=True)
        port = Port(jedec=0xef4017)
        port.nor[-1] = 0x55
        result = restore.restore_connected(port, self.backup, self.root/'operation', confirmed=True)
        self.assertTrue(result['readback_verified'])
        self.assertEqual((result['completed'], result['changed']), (2048, 1))

    def test_legacy_agent_is_rejected_before_usb_for_winbond(self):
        self.metadata['identity']['jedec'] = 0xef4017
        (self.backup/'backup.json').write_text(json.dumps(self.metadata))
        image = bytearray(512)
        struct.pack_into('<II', image, 0, RAM + RAM_CAPACITY, RAM + 0x101)
        image[64:72] = b'APXNOR1\0'
        agent = self.root/'legacy-agent.bin'
        agent.write_bytes(image)
        with patch.object(restore, 'discover_rom_dfu') as discover, patch.object(restore, 'launch') as launch:
            with self.assertRaisesRegex(RuntimeError, 'Winbond.*newer complete ApexTX package'):
                restore.run(agent, hashlib.sha256(image).hexdigest(), self.backup, self.root/'operation',
                            '000000031234', confirmed=True)
            discover.assert_not_called()
            launch.assert_not_called()

    def test_unrecognized_nor_is_rejected_before_arming_even_with_matching_backup(self):
        self.metadata['identity']['jedec'] = 0xc22017
        (self.backup/'backup.json').write_text(json.dumps(self.metadata))
        port = Port(jedec=0xc22017)
        with self.assertRaisesRegex(RuntimeError, 'not been enabled for restoration'):
            restore.restore_connected(port, self.backup, self.root/'operation', confirmed=True)
        self.assertEqual(port.commands, [])

    def test_wrong_unit_or_changed_backup_cannot_arm(self):
        port=Port(wrong=True)
        with self.assertRaisesRegex(RuntimeError,'identity changed|different hardware'):
            restore.restore_connected(port,self.backup,self.root/'operation',confirmed=True)
        self.assertEqual(port.commands,[])
        (self.backup/'nor.bin').write_bytes(b'bad')
        with self.assertRaisesRegex(RuntimeError,'checksum'):
            restore.restore_connected(port,self.backup,self.root/'operation',confirmed=True)
        self.assertEqual(port.commands,[])

    def test_outgoing_nor_changed_after_backup_cannot_arm(self):
        port = Port()
        port.nor[0] = 0xff
        with self.assertRaisesRegex(restore.SourceChanged, 'changed after the backup'):
            restore.restore_connected(port, self.backup, self.root/'operation', confirmed=True,
                                      expected_source=self.metadata)
        self.assertEqual(port.commands, [])
        self.assertFalse((self.root/'operation').exists())

    def test_outgoing_internal_flash_changed_after_backup_cannot_arm(self):
        port = Port()
        port.internal = bytes([port.internal[0] ^ 1]) + port.internal[1:]
        with self.assertRaisesRegex(restore.SourceChanged, 'changed after the backup'):
            restore.restore_connected(port, self.backup, self.root/'operation', confirmed=True,
                                      expected_source=self.metadata)
        self.assertEqual(port.commands, [])

    def test_ambiguous_commit_retains_intent_and_is_not_repeated(self):
        port=Port(lost_commit=True)
        with self.assertRaises(OSError):
            restore.restore_connected(port,self.backup,self.root/'operation',confirmed=True)
        record=json.loads((self.root/'operation/restore.json').read_text())
        self.assertTrue(record['write_started']); self.assertEqual(record['state'],'recovery_required')
        self.assertEqual(port.commands.count(0x92000180),1)
        with self.assertRaises(FileExistsError):
            restore.restore_connected(Port(),self.backup,self.root/'operation',confirmed=True)

    def test_no_confirmation_and_invalid_progress_never_authorize_a_write(self):
        port=Port()
        with self.assertRaisesRegex(RuntimeError,'Confirm'):
            restore.restore_connected(port,self.backup,self.root/'operation')
        self.assertEqual(port.commands,[])
        with self.assertRaisesRegex(RuntimeError,'identity or progress'):
            restore.status(port,b'x'*16)

    def test_internal_restoration_checks_the_full_rom_uid_before_writing(self):
        import nb4_rom_flash as rom
        from types import SimpleNamespace
        def answer(command,**_):
            Path(command[-1]).write_bytes(struct.pack('<3I',1,0x12340000,2))
            return SimpleNamespace(returncode=0,stdout='')
        with patch.object(rom,'dfu_util_path',return_value='dfu-util'),patch.object(rom,'discover_rom_dfu',return_value='000000031234'),patch.object(rom,'_run',side_effect=answer),patch.object(rom,'_write_verified_image') as write:
            rom.restore_internal_backup(self.backup,lambda *_:None,'000000031234',confirmed=True)
            write.assert_called_once()
        with patch.object(rom,'dfu_util_path',return_value='dfu-util'),patch.object(rom,'discover_rom_dfu',return_value='000000031234'),patch.object(rom,'_run',return_value=SimpleNamespace(returncode=1,stdout='failed')),patch.object(rom,'_write_verified_image') as write:
            with self.assertRaisesRegex(RuntimeError,'ROM hardware identity'):
                rom.restore_internal_backup(self.backup,lambda *_:None,'000000031234',confirmed=True)
            write.assert_not_called()

    def test_internal_restoration_accepts_live_backup_serial_after_uid_address_refusal(self):
        import nb4_rom_flash as rom
        from types import SimpleNamespace
        from test_nb4_rom_flash import listing
        serial = self.metadata['identity']['serial']

        def dfu(command, **_):
            if command[-1] == '-l':
                return SimpleNamespace(returncode=0, stdout=listing(serial))
            return SimpleNamespace(returncode=1, stdout='dfu-util: SET_ADDRESS not correctly executed\n')

        with patch.object(rom, 'dfu_util_path', return_value='dfu-util'), \
                patch.object(rom, '_run', side_effect=dfu), \
                patch.object(rom, '_write_verified_image') as write:
            rom.restore_internal_backup(self.backup, lambda *_: None, serial, confirmed=True, stay_in_dfu=True)
            write.assert_called_once_with((self.backup/'internal.bin').read_bytes(), unittest.mock.ANY,
                                          serial, None, stay_in_dfu=True)

if __name__=='__main__': unittest.main()
