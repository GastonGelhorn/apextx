# SPDX-License-Identifier: GPL-2.0-only
import copy
import hashlib
import io
import json
from pathlib import Path
import shutil
import struct
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch,Mock
import zipfile
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
import nb4_integrated_update as integrated
from nb4_backup_agent import RAM,RAM_CAPACITY
from nb4_nor_restore import RESTORE_CAPABILITIES, RESTORE_EXTENSION
from test_nb4_backup_agent import stock_image
from test_nb4_rom_flash import full_image, listing
from test_nb4_maintenance import inventory


def make_package(root, hardware='nb4', *, winbond=False, diagnostic=False):
    root.mkdir(); files={'firmware.bin':full_image(hardware.encode()),'resources/THEMES/ApexTXDark/theme.yml':b'theme'}
    for name,kind,magic in (('backup','apextx-backup-agent-1',b'APXBKP3\0'),('nor-restore','apextx-nor-restore-agent-1',b'APXNOR1\0')):
        data=bytearray(512); struct.pack_into('<II',data,0,RAM+RAM_CAPACITY,RAM+0x101); data[64:72]=magic
        if name == 'nor-restore' and winbond:
            data[72:72+len(RESTORE_CAPABILITIES)] = RESTORE_CAPABILITIES
        if name == 'nor-restore' and diagnostic:
            data[100:100+len(RESTORE_EXTENSION)] = RESTORE_EXTENSION
        files[f'recovery/nb4-{name}-agent.bin']=bytes(data)
        files[f'recovery/{name}-agent.json']=json.dumps(dict(format=kind,sha256=hashlib.sha256(data).hexdigest())).encode()
    model = {'nb4': 'NB4', 'nb4plus': 'NB4+'}[hardware]
    manifest=dict(formatVersion=3,target=model,hardware=hardware,release='0.1.0-alpha.6',files={})
    for name,data in files.items():
        path=root/name; path.parent.mkdir(parents=True,exist_ok=True); path.write_bytes(data)
        manifest['files'][name]=dict(bytes=len(data),sha256=hashlib.sha256(data).hexdigest())
    (root/'manifest.json').write_text(json.dumps(manifest))
    return root


class IntegratedTests(unittest.TestCase):
    def setUp(self):
        self.temporary=tempfile.TemporaryDirectory(); self.addCleanup(self.temporary.cleanup)
        self.root=Path(self.temporary.name); self.source=make_package(self.root/'package')
        self.plan=integrated.IntegratedUpdate.create(self.source,'000000000001',1,self.root/'session')
        self.device=dict(state='normal',maintenance=True,mode='maintenance',serial='000000000001',target=1)
        self.inv=inventory()
        fields=integrated.HEADER.unpack(self.plan.package.image[-32:])
        self.inv['application']=dict(valid=True,bytes=fields[3],crc32=fields[4])
        self.inv['module'].update(product=0x10003,hardware=0x10003,firmware=0x10021,rf_library=0x30000,write_supported=False)
        self.inv['receiver'].update(product=0x12340006,identity_words=[0x104,0x104,0x107,0x111,0x301],firmware=0x111,write_supported=False)

    def read(self):
        with patch.object(integrated,'probe',return_value=self.device),patch.object(integrated,'read_inventory',return_value=copy.deepcopy(self.inv)):
            self.plan.inventory()

    def ready(self):
        self.plan.record['backup']=str(self.root/'backup')
        (self.root/'backup').mkdir(exist_ok=True); (self.root/'backup/internal.bin').write_bytes(full_image())
        self.plan.approve()
        return patch.object(integrated,'verify_backup',return_value=dict(identity=dict(serial='000000000001'),target='NB4'))

    def test_unknown_disconnected_and_changed_application_are_never_complete(self):
        self.read(); self.assertEqual(self.plan.record['steps']['application']['state'],'current')
        self.assertEqual(self.plan.record['steps']['receiver']['state'],'current')
        self.inv['connected']=False; self.inv['receiver']['valid']=False; self.inv['application']['crc32']^=1
        self.read()
        self.assertEqual(self.plan.record['steps']['receiver']['state'],'pending')
        self.assertEqual(self.plan.record['steps']['application']['state'],'ready')
        self.assertEqual(self.plan.outcome(),'partial')

    def test_plan_changes_invalidate_confirmation_and_wrong_transmitter_never_writes(self):
        self.read(); self.plan.approve()
        self.plan.select(dict(self.plan.record['selected'],audio=False))
        self.assertFalse(self.plan.record['approved'])
        with self.ready(),patch.object(integrated,'probe',return_value=dict(self.device,serial='another')),patch.object(integrated,'run_update') as write:
            with self.assertRaises(RuntimeError): self.plan.application(lambda *_:None)
            write.assert_not_called()

    def test_dependencies_and_recovery_stop_following_phases(self):
        self.read()
        self.plan.record['steps']['module']['state']='recovery_required'
        self.assertEqual(self.plan.outcome(),'recovery_required','Recovery takes priority over a pending bootloader or other failure.')
        with self.ready(),patch.object(integrated,'probe',return_value=self.device),patch.object(integrated,'connection') as port:
            with self.assertRaisesRegex(RuntimeError,'module'): self.plan.rf('receiver','install',lambda *_:None)
            with self.assertRaisesRegex(RuntimeError,'Recover'): self.plan.prepare_storage()
            port.assert_not_called()

    def test_loading_an_interrupted_application_does_not_replay_it(self):
        self.plan.record['steps']['application']['state']='running'; self.plan.save()
        with patch.object(integrated,'run_update') as write:
            reopened=integrated.IntegratedUpdate.load(self.plan.root)
            self.assertEqual(reopened.record['steps']['application']['state'],'recovery_required')
            write.assert_not_called()

    def test_lost_usb_status_is_verified_on_reconnect_without_repeating_the_write(self):
        from nb4_flasher_session import FlasherSession

        update = dict(self.device, state='ready', bootloader=1)
        self.plan.record['bootloader']['state'] = 'current'
        with self.ready(), patch.object(integrated, 'probe', return_value=update), \
                patch.object(integrated, 'run_update', side_effect=integrated.InstallationUnconfirmed('USB stall')) as write:
            self.plan.application(Mock())
        write.assert_called_once()
        self.assertEqual(self.plan.record['steps']['application']['state'], 'verifying')

        for matching_crc in (False, True):
            with self.subTest(matching_crc=matching_crc):
                session = FlasherSession()
                session.integrated = integrated.IntegratedUpdate.load(self.plan.root)
                session.integrated_view = session.integrated.snapshot()
                result = copy.deepcopy(self.inv)
                if not matching_crc:
                    result['application']['crc32'] ^= 1
                with patch.object(integrated, 'probe', return_value=self.device), \
                        patch.object(integrated, 'read_inventory', return_value=result) as read, \
                        patch.object(integrated, 'run_update') as retry:
                    session.reconcile_application(dict(self.device, serial='000000000002'))
                    read.assert_not_called()
                    session.reconcile_application(self.device)
                    read.assert_called_once()
                    retry.assert_not_called()
                state = session.integrated.record['steps']['application']['state']
                self.assertEqual(state, 'current' if matching_crc else 'ready')
                self.assertEqual(session.snapshot()['error'], not matching_crc)
                self.plan.save()

    def factory_backup(self, *, captured=True, jedec=0xc84017, stock=None):
        source = self.root / 'factory'
        source.mkdir()
        nor = b'\x47' * 8388608
        model = self.plan.package.manifest['target']
        if stock is None:
            stock = b'STK\0' * (2097152 // 4)
            fingerprint = (model, 512, hashlib.sha256(stock[0x8000:0x8200]).hexdigest())
            patcher = patch('nb4_backup_agent.APPLICATIONS', (fingerprint,))
            patcher.start()
            self.addCleanup(patcher.stop)
        files = {}
        for name, image in (('internal.bin', stock), ('nor.bin', nor)):
            (source / name).write_bytes(image)
            files[name] = dict(bytes=len(image), sha256=hashlib.sha256(image).hexdigest())
        metadata = dict(format='apextx-full-unit-backup-1', raw_nor=True, target=model, files=files,
                        identity=dict(serial='000000000001', uid=[0, 0x10000, 0], mcu=0x10016419,
                                      jedec=jedec, nor_bytes=len(nor), internal_bytes=len(stock)))
        (source / 'backup.json').write_text(json.dumps(metadata))
        self.plan.attach_backup(source, captured=captured)
        self.plan.approve()
        self.rom = dict(state='recovery', serial=self.plan.record['serial'])
        return source

    def test_trial_requires_a_verified_apextx_checkpoint_and_restores_both_memories(self):
        manifest = self.source / 'manifest.json'
        manifest.write_text(json.dumps(dict(json.loads(manifest.read_text()), trial=True)))
        self.plan = integrated.IntegratedUpdate.create(self.source, self.device['serial'], 1, self.root / 'trial')
        self.assertTrue(self.plan.snapshot()['trial'])
        with self.assertRaisesRegex(RuntimeError, 'application only'):
            self.plan.select(dict(self.plan.record['selected'], resources=True))
        self.plan.approve()
        with self.assertRaisesRegex(RuntimeError, 'complete recovery backup'):
            self.plan.application(lambda *_: None)
        checkpoint = self.factory_backup(stock=full_image())
        uid = [0, 0x10000, 0]

        def capture(path, digest, output, backup, backup_hash, serial, progress):
            shutil.copytree(checkpoint, output)
            manifest = output / 'backup.json'
            metadata = json.loads(manifest.read_text())
            metadata['format'] = 'apextx-trial-preimage-1'
            damaged = bytes(2 << 20)
            (output / 'internal.bin').write_bytes(damaged)
            metadata['files']['internal.bin']['sha256'] = hashlib.sha256(damaged).hexdigest()
            manifest.write_text(json.dumps(metadata))

        def restore_nor(agent, digest, backup, directory, serial, **kwargs):
            self.assertEqual(Path(backup), checkpoint.resolve())
            self.assertIsNotNone(kwargs['expected_source'])
            directory.mkdir()
            result = dict(format='apextx-nor-restoration-1', serial=serial, target='NB4', state='complete',
                          readback_verified=True, backup_sha256=kwargs['backup_sha256'])
            (directory / 'restore.json').write_text(json.dumps(result))
            return result

        with patch.object(integrated, 'probe', return_value=self.rom), \
                patch.object(integrated.nb4_rom_flash, 'verify_rom_identity') as verify_uid, \
                patch.object(integrated, 'capture_trial_preimage', side_effect=capture), \
                patch('nb4_nor_restore.run', side_effect=restore_nor) as nor, \
                patch.object(integrated.nb4_rom_flash, 'restore_internal_backup') as internal, \
                patch.object(integrated, 'verify_restored_unit') as verify:
            with self.assertRaisesRegex(RuntimeError, 'previous ApexTX checkpoint'):
                self.plan.restore_factory(lambda *_: None)
            verify_uid.side_effect = RuntimeError('UID does not match')
            with self.assertRaisesRegex(RuntimeError, 'UID does not match'):
                self.plan.restore_factory(lambda *_: None, destination=integrated.TRIAL_DESTINATION)
            nor.assert_not_called()
            internal.assert_not_called()
            verify_uid.side_effect = None
            self.plan.restore_factory(lambda *_: None, destination=integrated.TRIAL_DESTINATION)
            self.assertEqual(self.plan.record['factory_restoration']['state'], 'reconnect_for_nor')
            self.plan.restore_factory(lambda *_: None, destination=integrated.TRIAL_DESTINATION)
            nor.assert_called_once()
            self.plan = integrated.IntegratedUpdate.load(self.plan.root)
            self.plan.restore_factory(lambda *_: None, destination=integrated.TRIAL_DESTINATION)
            verify_uid.assert_called_with(self.device['serial'], uid)
            internal.assert_called_once()
            verify.assert_called_once()
            self.assertEqual(self.plan.outcome(), 'apextx_restored')

    def test_detected_stock_image_still_checks_the_live_uid_and_model_before_install(self):
        stock = stock_image(b'Flysky Noble NB4')
        other_model = stock_image(b'Flysky Noble+ EU')
        with patch('nb4_backup_agent.APPLICATIONS', ()):
            self.factory_backup(stock=stock)
            with patch.object(integrated, 'probe', return_value=self.rom), \
                    patch.object(integrated.nb4_rom_flash, 'verify_rom_identity') as verify_uid, \
                    patch.object(integrated.nb4_rom_flash, 'backup_internal') as read, \
                    patch.object(integrated.nb4_rom_flash, 'run_install') as write:
                verify_uid.side_effect = integrated.nb4_rom_flash.RomFlashError('The UID does not match')
                with self.assertRaisesRegex(RuntimeError, 'UID does not match'):
                    self.plan.application(lambda *_: None)
                verify_uid.assert_called_once_with(self.rom['serial'], [0, 0x10000, 0])
                read.assert_not_called()
                write.assert_not_called()

                verify_uid.side_effect = None
                read.side_effect = lambda path, *_: path.write_bytes(other_model)
                with self.assertRaisesRegex(RuntimeError, 'differs from the factory backup'):
                    self.plan.application(lambda *_: None)
                write.assert_not_called()

                read.side_effect = lambda path, *_: path.write_bytes(stock)
                self.plan.application(lambda *_: None)
                self.assertEqual(write.call_args.args[0], self.plan.package.image)
                self.assertEqual(write.call_args.args[2], self.rom['serial'])

    def test_factory_install_requires_qualification_fresh_backup_and_matching_rom_image(self):
        backup = self.factory_backup()
        self.assertFalse(self.plan.record['selected']['module'])
        self.assertFalse(self.plan.record['selected']['receiver'])

        def dfu(command, **_):
            if command[-1] == '-l':
                return SimpleNamespace(returncode=0, stdout=listing(self.rom['serial']))
            self.assertIn(self.rom['serial'], command)
            self.assertIn('-U', command)
            return SimpleNamespace(returncode=1, stdout='dfu-util: SET_ADDRESS not correctly executed\n')

        with patch.object(integrated, 'probe', return_value=self.rom), \
                patch.object(integrated.nb4_rom_flash, 'dfu_util_path', return_value='dfu-util'), \
                patch.object(integrated.nb4_rom_flash, '_run', side_effect=dfu) as usb, \
                patch.object(integrated.nb4_rom_flash, 'backup_internal') as read, \
                patch.object(integrated.nb4_rom_flash, 'run_install') as write:
            with patch.object(integrated, 'FACTORY_PREVIEW_MODELS', frozenset()):
                self.assertFalse(self.plan.snapshot()['factory_preview'])
                with self.assertRaisesRegex(RuntimeError, 'physical validation'):
                    self.plan.application(lambda *_: None)
            usb.assert_not_called()
            write.assert_not_called()
            with patch.object(integrated, 'FACTORY_PREVIEW_MODELS', frozenset({1, 2})):
                self.plan.record['factory_backup_captured'] = False
                with self.assertRaisesRegex(RuntimeError, 'fresh factory backup'):
                    self.plan.application(lambda *_: None)
                self.plan.record['factory_backup_captured'] = True
                read.side_effect = lambda path, *_: path.write_bytes(b'changed')
                with self.assertRaisesRegex(RuntimeError, 'differs from the factory backup'):
                    self.plan.application(lambda *_: None)
                write.assert_not_called()
                read.side_effect = lambda path, *_: path.write_bytes((backup / 'internal.bin').read_bytes())
                self.plan.application(lambda *_: None)
                self.assertEqual(sum('-U' in args[0] for args, _ in usb.call_args_list), 2)
                write.assert_called_once()
                self.assertEqual(self.plan.record['steps']['application']['state'], 'verifying')

    def test_winbond_factory_flow_requires_new_package_before_install_or_restore(self):
        source = self.factory_backup(jedec=0xef4017)
        with patch.object(integrated, 'FACTORY_PREVIEW_MODELS', frozenset({1, 2})), \
                patch.object(integrated, 'probe', return_value=self.rom), \
                patch.object(integrated.nb4_rom_flash, 'verify_rom_identity') as verify, \
                patch.object(integrated.nb4_rom_flash, 'backup_internal') as read, \
                patch.object(integrated.nb4_rom_flash, 'run_install') as write, \
                patch('nb4_nor_restore.run') as restore:
            for operation in (self.plan.application, self.plan.restore_factory):
                with self.assertRaisesRegex(RuntimeError, 'Winbond.*newer complete ApexTX package'):
                    operation(lambda *_: None)
            verify.assert_not_called()
            read.assert_not_called()
            write.assert_not_called()
            restore.assert_not_called()

            package = make_package(self.root/'winbond-package', winbond=True)
            plan = integrated.IntegratedUpdate.create(package, self.rom['serial'], 1, self.root/'winbond-session')
            plan.attach_backup(source, captured=True)
            plan.approve()
            read.side_effect = lambda path, *_: path.write_bytes((source/'internal.bin').read_bytes())
            plan.application(lambda *_: None)
            verify.assert_called_once_with(self.rom['serial'], [0, 0x10000, 0])
            write.assert_called_once()

    def test_factory_restore_journals_nor_first_and_never_completes_on_unverified_readback(self):
        from nb4_flasher_session import FlasherSession
        plus = make_package(self.root / 'plus-package', 'nb4plus', winbond=True)
        self.plan = integrated.IntegratedUpdate.create(plus, '000000000001', 2, self.root / 'plus-session')
        replacement = integrated.Package(make_package(self.root/'new-package', 'nb4plus',
                                                      winbond=True, diagnostic=True))
        factory = self.factory_backup(captured=False, jedec=0xef4017)
        events = []
        active = 'apextx'
        config = {'apextx': b'A', 'flysky': b'F'}
        snapshots = {}

        def capture(agent, digest, path, serial, progress, *, expected_target):
            events.append('backup')
            path.mkdir()
            metadata = json.loads((factory / 'backup.json').read_text())
            internal = full_image(b'nb4plus') if active == 'apextx' else (factory / 'internal.bin').read_bytes()
            nor = config[active] * (8 << 20)
            for name, image in (('internal.bin', internal), ('nor.bin', nor)):
                (path / name).write_bytes(image)
                metadata['files'][name]['sha256'] = hashlib.sha256(image).hexdigest()
            (path / 'backup.json').write_text(json.dumps(metadata))
            snapshots[active] = path

        def restore_nor(agent, digest, backup, directory, serial, *, backup_sha256, expected_source, **kwargs):
            events.append('nor')
            if expected_source:
                self.assertEqual(expected_source['files']['nor.bin']['sha256'],
                                 hashlib.sha256(config[active] * (8 << 20)).hexdigest())
            directory.mkdir()
            receipt = dict(format='apextx-nor-restoration-1', serial=serial, target='NB4+',
                           state='complete', readback_verified=True, write_started=True,
                           backup_sha256=backup_sha256)
            (directory / 'restore.json').write_text(json.dumps(receipt))
            return receipt

        def restore_internal(backup, progress, serial, *, confirmed, stay_in_dfu, backup_sha256):
            self.assertTrue(confirmed and stay_in_dfu)
            self.assertEqual(backup_sha256, self.plan.record['factory_restoration']['backup_sha256'])
            events.append('internal')

        def verify(*args, **kwargs):
            events.append('verify')

        with patch.object(integrated, 'FACTORY_PREVIEW_MODELS', frozenset({1, 2})), \
                patch.object(integrated, 'probe', return_value=self.rom), \
                patch.object(integrated.nb4_rom_flash, 'verify_rom_identity'), \
                patch.object(integrated, 'full_backup', side_effect=capture) as backup_agent, \
                patch('nb4_nor_restore.run', side_effect=restore_nor) as writer, \
                patch.object(integrated.nb4_rom_flash, 'restore_internal_backup', side_effect=restore_internal), \
                patch.object(integrated, 'verify_restored_unit', side_effect=OSError('disconnected')) as check:
            self.assertTrue(self.plan.snapshot()['factory_preview'])
            self.assertFalse(self.plan.snapshot()['factory_qualified'])
            with self.assertRaisesRegex(RuntimeError, 'continue a saved restoration'):
                self.plan.restore_factory(lambda *_: None, recovery_package=replacement)
            self.plan.restore_factory(lambda *_: None)
            self.assertEqual(events, ['backup'])
            self.assertEqual(self.plan.outcome(), 'recovery_required')
            self.assertEqual(self.plan.record['factory_restoration']['state'], 'reconnect_for_nor')
            with self.assertRaisesRegex(RuntimeError, 'in-progress restore'):
                self.plan.restore_factory(lambda *_: None, destination='apextx')
            with self.assertRaisesRegex(RuntimeError, 'another transmitter model'):
                self.plan.restore_factory(lambda *_: None, recovery_package=integrated.Package(self.source))
            self.plan.restore_factory(lambda *_: None)
            self.assertEqual(events, ['backup', 'nor'])
            self.plan = integrated.IntegratedUpdate.load(self.plan.root)
            self.assertEqual(self.plan.record['factory_restoration']['state'], 'reconnect_rom')
            session = FlasherSession()
            session.integrated = self.plan
            with self.assertRaisesRegex(RuntimeError, 'factory backup'):
                session.begin('recover')
            with self.assertRaisesRegex(OSError, 'disconnected'):
                self.plan.restore_factory(lambda *_: None)
            self.assertEqual(events, ['backup', 'nor', 'internal'])
            self.assertEqual(self.plan.outcome(), 'recovery_required')
            self.assertEqual(self.plan.record['factory_restoration']['interrupted_phase'], 'restoring_internal')
            self.assertFalse(self.plan.record['approved'])
            saved_restore = copy.deepcopy(self.plan.record['factory_restoration'])
            self.plan.set_recovery_package(replacement)
            self.plan = integrated.IntegratedUpdate.load(self.plan.root)
            self.assertEqual(self.plan.record['factory_restoration'], saved_restore)
            self.assertEqual(self.plan.snapshot()['recovery_package_version'], replacement.manifest['release'])
            self.assertFalse(self.plan.record['approved'])
            self.plan.approve()
            check.side_effect = verify
            self.plan.restore_factory(lambda *_: None)
            args, kwargs = writer.call_args
            agent = 'recovery/nb4-nor-restore-agent.bin'
            self.assertEqual(args[:2], (self.plan.recovery_package.root/agent, replacement.manifest['files'][agent]['sha256']))
            self.assertEqual(Path(args[2]), factory.resolve())
            self.assertIsNone(kwargs['expected_source'])
            self.plan.restore_factory(lambda *_: None)
            self.assertEqual(events, ['backup', 'nor', 'internal', 'nor', 'internal', 'verify'])
            self.assertEqual(self.plan.outcome(), 'factory_restored')
            active = 'flysky'
            self.plan.approve()
            for _ in range(3):
                self.plan.restore_factory(lambda *_: None, destination='apextx')
            self.assertEqual(backup_agent.call_args.args[0],
                             self.plan.recovery_package.root/'recovery/nb4-backup-agent.bin')
            self.assertEqual(events[-4:], ['backup', 'nor', 'internal', 'verify'])
            self.assertEqual(self.plan.outcome(), 'apextx_restored')
            self.assertEqual(self.plan.record['system_backups']['flysky']['path'], str(snapshots['flysky'].resolve()))
            self.assertEqual(self.plan.record['factory_restoration']['target_snapshot']['path'],
                             str(snapshots['apextx'].resolve()))
            self.assertEqual(Path(self.plan.record['backup']), factory.resolve())
            previous_apextx = snapshots['apextx']
            latest_flysky = snapshots['flysky']
            active = 'apextx'
            config[active] = b'B'
            self.plan.approve()
            self.plan.restore_factory(lambda *_: None)
            self.assertEqual(self.plan.record['factory_restoration']['target_snapshot']['path'],
                             str(latest_flysky.resolve()))
            self.assertEqual((previous_apextx / 'nor.bin').read_bytes()[:1], b'A')
            self.assertEqual((snapshots['apextx'] / 'nor.bin').read_bytes()[:1], b'B')

    def test_factory_restore_rejects_replaced_backup_and_changed_receipt_before_mcu_write(self):
        source = self.factory_backup()
        original = (source / 'backup.json').read_text()
        (source / 'backup.json').write_text(original + '\n')
        with patch.object(integrated, 'FIRST_INSTALL_QUALIFIED', frozenset({1})), \
                patch.object(integrated, 'probe', return_value=self.rom), \
                patch.object(integrated.nb4_rom_flash, 'verify_rom_identity'), \
                patch.object(integrated.nb4_rom_flash, 'restore_internal_backup') as internal, \
                patch('nb4_nor_restore.run') as nor:
            with self.assertRaisesRegex(RuntimeError, 'changed after review'):
                self.plan.restore_factory(lambda *_: None)
            nor.assert_not_called()
            (source / 'backup.json').write_text(original)
            self.plan.record['factory_restoration'] = dict(state='reconnect_rom',
                operation='factory-restore-'+'1'*32, backup_sha256=self.plan.record['backup_sha256'])
            with self.assertRaisesRegex(RuntimeError, 'receipt is missing'):
                self.plan.restore_factory(lambda *_: None)
            internal.assert_not_called()
            self.assertEqual(self.plan.outcome(), 'recovery_required')

    def test_current_rf_is_not_reinstalled_and_bench_reinstall_still_needs_qualification(self):
        from test_nb4_rf_transfer import Radio
        from nb4_maintenance import START,PREPARE
        peer=Radio(); peer.inventory=copy.deepcopy(self.inv); self.read()
        manager=Mock(); manager.__enter__=Mock(return_value=peer); manager.__exit__=Mock(return_value=False)
        with self.ready(),patch.object(integrated,'probe',return_value=self.device),patch.object(integrated,'connection',return_value=manager):
            self.plan.rf('receiver','install',lambda *_:None)
            with self.assertRaisesRegex(RuntimeError,'not qualified'):
                self.plan.rf('receiver','install',lambda *_:None,reinstall=True)
        self.assertNotIn(START,peer.commands); self.assertNotIn(PREPARE,peer.commands)

    def test_radio_reported_write_support_enables_a_confirmed_install_from_the_shipped_catalog(self):
        from test_nb4_rf_transfer import Radio
        import nb4_rf_transfer as rf
        from nb4_maintenance import START,PREPARE,UPLOAD
        data=(Path(__file__).resolve().parents[1]/'rf-catalog/nb4.zip').read_bytes()
        manifest=json.loads((self.source/'manifest.json').read_text())
        catalog=self.source/'rf/catalog.zip'; catalog.parent.mkdir(); catalog.write_bytes(data)
        manifest['files']['rf/catalog.zip']=dict(bytes=len(data),sha256=hashlib.sha256(data).hexdigest())
        (self.source/'manifest.json').write_text(json.dumps(manifest))
        self.plan=integrated.IntegratedUpdate.create(self.source,'000000000001',1,self.root/'session-rf')
        self.assertTrue(self.plan.record['rf_assets'])
        self.inv['receiver']['write_supported']=True; self.read()
        step=self.plan.record['steps']['receiver']
        self.assertEqual((step['state'],step['image'],step['write_supported']),('current',2,True))
        peer=Radio(); peer.can_write=True; peer.installed=0x111; peer.inventory=copy.deepcopy(self.inv)
        manager=Mock(); manager.__enter__=Mock(return_value=peer); manager.__exit__=Mock(return_value=False)
        (self.root/'backup').mkdir(exist_ok=True)
        (self.root/'backup/device.json').write_text(json.dumps(dict(serial='000000000001',target='nb4')))
        (self.root/'backup/storage.json').write_text('{}')
        with self.ready(),patch.object(rf,'verify_backup',return_value={}),patch.object(rf.time,'sleep',lambda _:None), \
                patch.object(integrated,'probe',return_value=self.device),patch.object(integrated,'connection',return_value=manager):
            self.plan.rf('receiver','install',lambda *_:None,reinstall=True)
        self.assertEqual(self.plan.record['steps']['receiver']['state'],'complete')
        self.assertEqual(peer.commands.count(START),1); self.assertIn(PREPARE,peer.commands)
        self.assertEqual(peer.data,self.plan.package.images[integrated.image_name(integrated.IMAGES[2])])
        self.assertEqual(peer.commands.count(UPLOAD),(len(peer.data)+999)//1000)

    def test_package_is_copied_offline_and_tampering_or_wrong_hardware_is_rejected(self):
        (self.source/'firmware.bin').write_bytes(b'changed')
        self.assertEqual(len(integrated.IntegratedUpdate.load(self.plan.root).package.image),2097152)
        with self.assertRaises(RuntimeError): integrated.Package(self.source)
        with self.assertRaises(RuntimeError): integrated.IntegratedUpdate.create(self.plan.package.root,'000000000001',2,self.root/'wrong')
        (self.plan.package.root/'firmware.bin').write_bytes(b'changed')
        with self.assertRaises(RuntimeError): integrated.IntegratedUpdate.load(self.plan.root)

    def test_other_transmitter_catalog_is_rejected_even_with_a_valid_firmware_image(self):
        manifest=json.loads((self.source/'manifest.json').read_text()); data=b'synthetic catalog'
        catalog=self.source/'rf/catalog.zip'; catalog.parent.mkdir(); catalog.write_bytes(data)
        manifest['files']['rf/catalog.zip']=dict(bytes=len(data),sha256=hashlib.sha256(data).hexdigest())
        (self.source/'manifest.json').write_text(json.dumps(manifest))
        with patch.object(integrated,'verify_bundle',return_value=(dict(radio='nb4plus'),{})):
            with self.assertRaisesRegex(RuntimeError,'different hardware'): integrated.Package(self.source)

    def test_release_voice_download_prepares_one_pack_without_usb_and_rejects_wrong_language(self):
        from nb4_flasher_session import FlasherSession
        from test_nb4_audio_packs import Nb4AudioPacksTest
        archive=Nb4AudioPacksTest().make_pack(self.root/'voice')
        with zipfile.ZipFile(archive) as source:
            files={name:source.read(name) for name in source.namelist()}
        manifest=json.loads(files['APEXTX-AUDIO.json']); manifest['release']=self.plan.package.manifest['release']
        files['APEXTX-AUDIO.json']=json.dumps(manifest).encode(); output=io.BytesIO()
        with zipfile.ZipFile(output,'w') as target:
            for name,data in files.items(): target.writestr(name,data)
        client=Mock(); client.download_asset.return_value=output.getvalue()
        session=FlasherSession(client); session.integrated=self.plan
        offer=dict(version=manifest['release'],audio_assets=dict(es={'name':'es'},en={'name':'en'}))
        session.begin('components'); session.download_component_audio(self.device,offer,self.plan.record['id'],'es')
        self.assertFalse(session.status['error']); self.assertTrue(self.plan.record['selected']['audio'])
        self.assertEqual(self.plan.record['steps']['audio']['language'],'es')
        previous=self.plan.record['steps']['audio']['sha256']
        session.begin('components'); session.download_component_audio(self.device,offer,self.plan.record['id'],'en')
        self.assertTrue(session.status['error']); self.assertEqual(previous,self.plan.record['steps']['audio']['sha256'])
        client.download_asset.reset_mock()
        session.begin('components'); session.download_component_audio(self.device,offer,'changed-plan','es')
        client.download_asset.assert_not_called()

    def test_guided_rom_download_backs_up_only_the_selected_radio_and_saves_the_plan(self):
        import nb4_flasher_session as flasher

        plus = make_package(self.root / 'plus-package', 'nb4plus')
        serial = self.plan.record['serial']
        self.plan = integrated.IntegratedUpdate.create(plus, serial, 2, self.root / 'fixture-plan')
        factory = self.factory_backup()
        output = io.BytesIO()
        with zipfile.ZipFile(output, 'w') as archive:
            for path in plus.rglob('*'):
                if path.is_file():
                    archive.write(path, path.relative_to(plus))
        rom = dict(state='recovery', serial=serial, target=None)
        offer = dict(package_asset={'name': 'apextx-nb4plus.zip'})

        scenarios = ('complete', 'detected', 'unknown', 'local-package', 'swapped', 'swapped-after-detection',
                     'wrong-model', 'interrupted', 'prepare-only')
        for scenario in scenarios:
            with self.subTest(scenario=scenario):
                client = Mock()
                client.latest.return_value = offer
                client.download_asset.return_value = output.getvalue()
                session = flasher.FlasherSession(client)
                session.device = rom
                session.begin('components')
                connected = dict(rom, serial='000000000002') if scenario == 'swapped' else rom
                selected_model = 1 if scenario == 'wrong-model' else 2
                automatic = scenario in ('detected', 'unknown', 'swapped-after-detection')
                internal = stock_image() if scenario == 'unknown' else stock_image(b'Flysky Noble+ EU')
                has_plan = scenario not in ('swapped', 'wrong-model', 'swapped-after-detection', 'unknown')
                after_detection = dict(rom, serial='000000000002')
                connection_changes = [rom, after_detection] if scenario == 'swapped-after-detection' else None

                def capture(agent, digest, path, selected_serial, progress, *, expected_target, installed_flash):
                    self.assertTrue(session.snapshot()['running'])
                    self.assertEqual((selected_serial, expected_target), (serial, 'NB4+'))
                    self.assertEqual(hashlib.sha256(agent.read_bytes()).hexdigest(), digest)
                    self.assertEqual(installed_flash, internal if automatic else None)
                    if scenario == 'interrupted':
                        raise RuntimeError('USB disconnected while reading NOR')
                    shutil.copytree(factory, path)
                    progress('Complete firmware and NOR backup verified.', 100)

                with patch.object(flasher, 'probe', return_value=connected, side_effect=connection_changes), \
                        patch.object(integrated, 'probe', return_value=connected), \
                        patch.object(Path, 'home', return_value=self.root), \
                        patch('nb4_backup_agent.backup_internal',
                              side_effect=lambda path, *_: path.write_bytes(internal)) as rom_read, \
                        patch.object(integrated, 'full_backup', side_effect=capture) as backup, \
                        patch.object(integrated.IntegratedUpdate, 'application') as install:
                    if scenario == 'local-package':
                        session.prepare_components(output.getvalue(), rom['serial'], create_backup=True)
                    else:
                        session.download_components(rom, None, None if automatic else selected_model,
                                                    create_backup=scenario != 'prepare-only')
                    if has_plan:
                        reopened = flasher.FlasherSession()
                        reopened.resume_components()
                        self.assertEqual(reopened.integrated_view, session.integrated_view)
                    install.assert_not_called()
                    self.assertEqual(rom_read.call_count, int(automatic))

                if scenario in ('local-package', 'unknown'):
                    client.latest.assert_not_called()
                    client.download_asset.assert_not_called()
                else:
                    client.latest.assert_called_once_with(selected_model, True)
                self.assertFalse(session.status['running'])
                self.assertEqual(session.status['error'], scenario in ('swapped', 'wrong-model', 'interrupted',
                                                                       'swapped-after-detection', 'unknown'))
                if not has_plan:
                    self.assertIsNone(session.integrated)
                else:
                    self.assertFalse(session.integrated_view['approved'])
                    self.assertEqual(bool(session.integrated_view.get('factory_backup_captured')),
                                     scenario in ('complete', 'detected', 'local-package'))
                self.assertEqual(backup.call_count, int(scenario in ('complete', 'detected', 'local-package', 'interrupted')))

    def test_bootloader_is_read_in_update_mode_and_incomplete_session_blocks_app_restart(self):
        from nb4_flasher_session import FlasherSession
        with patch.object(integrated,'probe',return_value=dict(self.device,state='ready',bootloader=1)),patch.object(integrated,'read_inventory') as serial:
            result=self.plan.inventory()
            self.assertEqual(result['bootloader']['state'],'current'); serial.assert_not_called()
        self.plan.record['steps']['application']['state']='running'; self.plan.save()
        with patch.object(Path,'home',return_value=self.root):
            previous=FlasherSession(); previous.integrated=self.plan; previous.remember_components()
            reopened=FlasherSession()
            with patch.object(integrated,'probe',side_effect=AssertionError('resume must not access USB')):
                reopened.resume_components()
            self.assertEqual(reopened.integrated_view['outcome'],'recovery_required')
            with self.assertRaises(RuntimeError): reopened.reserve_app_update()

    def test_open_saved_session_file_checks_the_connected_radio_and_does_not_restore(self):
        import nb4_flasher_session as flasher

        self.factory_backup()
        with patch.object(Path, 'home', return_value=self.root), \
                patch.object(flasher, 'probe', return_value=self.rom), \
                patch.object(integrated.IntegratedUpdate, 'restore_factory') as restore:
            session = flasher.FlasherSession()
            session.device = self.rom
            session.begin('components')
            session.open_components(str(self.plan.root / 'session.json'), self.rom['serial'])
            self.assertFalse(session.status['error'])
            self.assertEqual(session.status['progress'], 100)
            self.assertEqual(session.integrated_view, self.plan.snapshot())
            session.begin('components')
            session.open_components(str(self.plan.root / 'session.json'), '000000000002')
            self.assertTrue(session.status['error'])
            self.assertEqual(session.integrated_view, self.plan.snapshot())
            restore.assert_not_called()
        self.assertFalse(session.status['running'])

    def test_find_verified_backup_for_each_radio_without_an_active_record(self):
        import nb4_flasher_session as flasher

        self.factory_backup()
        serial = self.rom['serial']
        root = self.root / 'ApexTX-updates'
        local = root / serial / 'old'
        local.parent.mkdir(parents=True)
        self.plan.root.rename(local)
        draft = integrated.IntegratedUpdate.create(self.source, serial, 1, root / serial / 'newer')
        other = integrated.IntegratedUpdate.create(self.source, '000000000002', 1, root / '000000000002' / 'different')
        wrong_model = integrated.IntegratedUpdate.create(make_package(self.root / 'plus', 'nb4plus'),
                                                         serial, 2, root / serial / 'other-target')
        session = flasher.FlasherSession(client=Mock())
        with patch.object(Path, 'home', return_value=self.root), \
                patch.object(flasher, 'probe', return_value=self.rom) as probe, \
                patch.object(integrated.IntegratedUpdate, 'restore_factory') as restore:
            session.scan()
            self.assertEqual(session.saved_backup, 'found')
            self.assertEqual(session.integrated.record['id'], self.plan.record['id'])
            probe.return_value = dict(self.rom, serial='000000000002')
            session.scan()
            self.assertEqual(session.saved_backup, 'missing')
            self.assertEqual(session.integrated.record['id'], other.record['id'])
            probe.return_value = dict(self.rom, target=2)
            session.scan()
            self.assertEqual(session.integrated.record['id'], wrong_model.record['id'])
            self.assertEqual(session.saved_backup, 'missing')
            probe.return_value = self.rom
            session.scan()
            self.assertEqual(session.integrated.record['id'], self.plan.record['id'])
            self.assertNotEqual(session.integrated.record['id'], draft.record['id'])
            restore.assert_not_called()
            session.client.latest.assert_not_called()

    def test_missing_interrupted_backup_does_not_switch_to_another_session(self):
        from nb4_flasher_session import FlasherSession

        backup = self.factory_backup()
        root = self.root / 'ApexTX-updates' / self.rom['serial']
        local = root / 'interrupted'
        local.parent.mkdir(parents=True)
        self.plan.record['factory_restoration'] = {'state': 'reconnect_rom'}
        self.plan.save()
        self.plan.root.rename(local)
        other = integrated.IntegratedUpdate.create(self.source, self.rom['serial'], 1, root / 'other')
        intact = self.root / 'intact'
        shutil.copytree(backup, intact)
        other.attach_backup(intact)
        (backup / 'nor.bin').write_bytes(b'damaged')
        with patch.object(Path, 'home', return_value=self.root):
            session = FlasherSession()
            session.device = self.rom
            session.find_saved_components(self.rom)
            self.assertEqual(session.saved_backup, 'unavailable')
            self.assertIsNone(session.integrated)
            with self.assertRaisesRegex(RuntimeError, 'original saved recovery'):
                session.require_replaceable_components()

    def test_export_and_import_verified_factory_backup_from_another_location(self):
        import nb4_flasher_session as flasher

        backup = self.factory_backup()
        destination = self.root / 'Downloads'
        output = io.BytesIO()
        with zipfile.ZipFile(output, 'w') as archive:
            for path in self.source.rglob('*'):
                if path.is_file():
                    archive.write(path, path.relative_to(self.source))
        client = Mock()
        client.latest.return_value = {'package_asset': {'name':'complete.zip'}}
        client.download_asset.return_value = output.getvalue()
        with patch.object(Path, 'home', return_value=self.root), \
                patch.object(flasher, 'downloads_directory', return_value=destination), \
                patch.object(flasher, 'probe', return_value=self.rom), \
                patch.object(integrated.IntegratedUpdate, 'restore_factory') as restore:
            session = flasher.FlasherSession(client)
            session.integrated = self.plan
            session.device = {'state': 'absent'}
            session.begin('components')
            session.export_factory_backup(self.plan.record['id'])
            self.assertFalse(session.status['error'])
            self.assertEqual(session.status['serial'], self.rom['serial'])
            self.assertEqual(session.device['state'], 'absent')
            exported = Path(session.integrated_view['exported_backup'])
            self.assertEqual(exported.parent, destination)
            with zipfile.ZipFile(exported) as archive:
                for name in ('backup.json', 'internal.bin', 'nor.bin'):
                    self.assertEqual((backup / name).read_bytes(), archive.read(name))

            imported = flasher.FlasherSession(client)
            imported.device = self.rom
            imported.begin('components')
            imported.open_components(str(exported), self.rom['serial'])
            self.assertFalse(imported.status['error'], imported.status['message'])
            self.assertEqual(imported.saved_backup, 'found')
            self.assertTrue(imported.integrated.record['first_installation'])
            self.assertFalse(imported.integrated.record['factory_backup_captured'])
            self.assertFalse(imported.integrated.record['approved'])
            self.assertEqual(imported.integrated.record['backup_sha256'], self.plan.record['backup_sha256'])
            exported.unlink()
            imported.integrated.checked_backup()
            restore.assert_not_called()

    def test_import_never_extracts_foreign_paths_from_backup_zip(self):
        from nb4_backup_agent import extract_backup_archive

        archive = self.root / 'bad.zip'
        output = self.root / 'extract'
        output.mkdir()
        with zipfile.ZipFile(archive, 'w') as package:
            package.writestr('../outside', b'should not be written')
        with self.assertRaisesRegex(RuntimeError, 'complete ApexTX Flasher backup'):
            extract_backup_archive(archive, output)
        self.assertEqual(list(output.iterdir()), [])

    def test_open_copied_session_finds_backups_moved_with_it(self):
        backup = self.factory_backup()
        local_backup = self.plan.root / 'backup-test'
        backup.rename(local_backup)
        self.plan.attach_backup(local_backup, captured=True)
        moved = self.root / 'Moved to another computer'
        self.plan.root.rename(moved)
        opened = integrated.IntegratedUpdate.load(moved)
        self.assertEqual(Path(opened.record['backup']), (moved / 'backup-test').resolve())
        opened.checked_backup()

    def test_archive_paths_links_and_multiple_packages_are_rejected(self):
        for name,mode in (('../outside',0o100644),('link',0o120777)):
            data=io.BytesIO()
            with zipfile.ZipFile(data,'w') as archive:
                entry=zipfile.ZipInfo(name); entry.external_attr=mode<<16; archive.writestr(entry,b'bad')
            with self.subTest(name=name),self.assertRaises(RuntimeError):
                integrated.unpack_package(data.getvalue(),self.root/('out'+str(mode)))
        self.assertFalse((self.root/'outside').exists())

if __name__=='__main__': unittest.main()
