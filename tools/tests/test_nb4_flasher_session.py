# SPDX-License-Identifier: GPL-2.0-only
"""Read-only USB identity and the automatic update transaction's device pin."""
import pathlib
import sys
import types
import unittest
from unittest.mock import Mock, patch

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'tools/tests'))
import nb4_usb_update as usb
import nb4_flasher_session as sessions
from tools.tests.test_nb4_updater import radio


class Probe(unittest.TestCase):
    def device(self, product='ApexTX NB4 Update', info='DFU Config', interface=None, config_index=2):
        interface = interface or '@ApexTX NB4 Update /0xC0200000/015*128Kg'
        d = Mock(idVendor=0x0483, idProduct=0xdf11, iProduct=2, iSerialNumber=3)
        i = types.SimpleNamespace(bInterfaceClass=0xfe,bInterfaceSubClass=1,bInterfaceProtocol=2,iInterface=6)
        config = Mock(iConfiguration=config_index)
        config.__iter__ = Mock(return_value=iter([i]))
        d.__iter__ = Mock(return_value=iter([config]))
        d.strings = {0:None,2:product,3:'A',4:info,6:interface}
        return d

    def probe(self, *devices, windows=None, platform='linux'):
        util = Mock(get_string=lambda d,i:d.strings[i])
        core = Mock(find=Mock(return_value=devices))
        with patch.object(usb, 'usb_modules', return_value=(core,util,None)), \
                patch.object(usb.sys, 'platform', platform), \
                patch.object(usb, 'windows_serial_radios', return_value=windows or []) as listed:
            result = usb.probe()
        if platform != 'win32':
            listed.assert_not_called()
        for d in devices:
            d.set_configuration.assert_not_called()
            d.ctrl_transfer.assert_not_called()
        util.claim_interface.assert_not_called()
        self.assertEqual(util.dispose_resources.call_count, len(devices))
        return result

    def test_original_plus_and_installed_application_version(self):
        for model, hw, target in [('NB4','nb4',1),('NB4+','nb4plus',2)]:
            info=f'APXINFO1;{hw};apextx-nb4-2.12.5-apextx-0.1.0-alpha.4 (123456789)'
            result=self.probe(self.device(f'ApexTX {model} Update',info,f'@ApexTX {model} Update /0xC0200000/015*128Kg'))
            self.assertEqual((result['target'],result['version'],result['state']),(target,'0.1.0-alpha.4','ready'))

    def test_legacy_version_is_unknown_and_old_normal_model_is_ambiguous(self):
        self.assertIsNone(self.probe(self.device())['version'])
        normal=self.probe(self.device('ApexTX NB4 Joystick'))
        self.assertEqual(normal['state'],'normal')
        self.assertIsNone(normal['target'])

    def test_only_update_mode_reports_the_installed_bootloader_generation(self):
        stamp = 'apextx-nb4-2.12.5-apextx-0.1.0-alpha.5 (123456789)'
        for generation in (1, 2):
            info = f'APXINFO{generation};nb4;{stamp}'
            self.assertEqual(self.probe(self.device(info=info))['bootloader'], generation)
            normal = self.probe(self.device('ApexTX NB4 Joystick', info=info))
            self.assertIsNone(normal['bootloader'])
        self.assertEqual(self.probe(self.device())['bootloader'], 0)
        for prefix in ('APXINFO0', 'APXINFO01', 'APXINFO-1', 'APXINFO10000'):
            with self.assertRaises(usb.UpdateError): self.probe(self.device(info=f'{prefix};nb4;{stamp}'))
        self.assertEqual(self.probe(self.device('STM32 BOOTLOADER'))['serial'], 'A')

    def test_info_slot_works_with_inherited_dfu_hid_and_cdc_configuration_indices(self):
        import re
        library = ROOT / 'radio/src/thirdparty/STM32_USB_Device_Library'
        definition = (library / 'Core/Inc/usbd_def.h').read_text()
        index = int(re.search(r'#define\s+USBD_IDX_CONFIG_STR\s+0x([0-9A-F]+)', definition)[1], 16)
        self.assertEqual(usb.USB_INFO_STRING, index)
        # Use the actual shipped class fields, including DFU's product slot
        # and HID/CDC's absent string. None of those points to the info slot.
        for mode, product in [('DFU','Update'),('HID','Joystick'),('CDC','Serial Port')]:
            source = (library / f'Class/{mode}/Src/usbd_{mode.lower()}.c').read_text()
            config_index = int(re.search(r'0x([0-9A-Fa-f]+),\s*/\* iConfiguration:', source)[1], 16)
            info = 'APXINFO1;nb4;apextx-nb4-2.12.5-apextx-0.1.0-alpha.4 (123456789)'
            result = self.probe(self.device(f'ApexTX NB4 {product}',info,config_index=config_index))
            self.assertEqual(result['version'], '0.1.0-alpha.4')

    def test_absent_recovery_multiple_and_mismatched_identity(self):
        self.assertEqual(self.probe()['state'],'absent')
        self.assertEqual(self.probe(self.device('STM32 BOOTLOADER'))['state'],'recovery')
        self.assertEqual(self.probe(self.device(),self.device())['state'],'multiple')
        with self.assertRaises(usb.UpdateError): self.probe(self.device(info='APXINFO1;nb4plus;'))

    def test_rom_dfu_accepts_the_actual_stm32_product_spacing_on_windows(self):
        serial = '000000000001'
        for product in ('STM32 BOOTLOADER', 'STM32  BOOTLOADER'):
            with self.subTest(product=product):
                boot = self.device(product)
                boot.strings[3] = serial
                self.assertEqual(self.probe(boot, platform='win32'),
                                 {'state':'recovery', 'serial':serial})
        unrelated = self.device('STM32  BOOTLOADER')
        unrelated.idProduct = 0x5740
        self.assertEqual(self.probe(unrelated, platform='win32')['state'], 'absent')


class WindowsSerialModes(unittest.TestCase):
    """Windows binds Serial and Maintenance to usbser, which libusb cannot open."""
    SERIAL = '394230543133'

    def instance(self, suffix=''):
        return f'USB\\VID_0483&PID_5740{suffix}\\{self.SERIAL}'

    def test_maintenance_and_serial_are_identified_from_the_reported_product(self):
        found = usb.windows_serial_radios([(self.instance(), 'ApexTX NB4+ Maintenance'),
                                           (self.instance().lower(), 'ApexTX NB4+ Serial Port')])
        self.assertEqual([(r['mode'], r['maintenance'], r['target'], r['serial'], r['state'])
                          for r in found],
                         [('maintenance', True, 2, self.SERIAL, 'normal'),
                          ('serial', False, 2, self.SERIAL.lower(), 'normal')])
        self.assertIsNone(found[0]['version'])
        self.assertIsNone(found[0]['bootloader'])

    def test_only_the_original_nb4_serial_port_name_stays_ambiguous(self):
        # Maintenance was added after the NB4+ USB name, so it names its model.
        maintenance, serial = usb.windows_serial_radios([
            (self.instance(), 'ApexTX NB4 Maintenance'), (self.instance(), 'ApexTX NB4 Serial Port')])
        self.assertEqual((maintenance['maintenance'], maintenance['target'], maintenance['model']),
                         (True, 1, 'NB4'))
        self.assertIsNone(serial['target'])
        self.assertEqual(serial['model'], 'NB4 / NB4+')

    def test_composite_halves_foreign_products_and_other_ids_are_ignored(self):
        self.assertEqual(usb.windows_serial_radios([
            ('USB\\VID_0483&PID_5740&MI_00\\B&2F9BC3CB&0&0000', 'ApexTX NB4+ Maintenance'),
            (self.instance(), 'STM32 Virtual ComPort'),
            (self.instance(), 'ApexTX NB4+ Mass Storage'),
            (f'USB\\VID_0483&PID_5720\\{self.SERIAL}', 'ApexTX NB4+ Maintenance'),
            (f'USB\\VID_0483&PID_5740\\{self.SERIAL}\\extra', 'ApexTX NB4+ Maintenance'),
        ]), [])

    def test_an_unavailable_device_list_finds_nothing(self):
        with patch.object(usb, '_windows_usb_products', side_effect=OSError('no cfgmgr32')):
            self.assertEqual(usb.windows_serial_radios(), [])

    def test_probe_adds_them_only_on_windows_and_never_twice(self):
        maintenance, = usb.windows_serial_radios([(self.instance(), 'ApexTX NB4+ Maintenance')])
        probe = Probe()
        result = probe.probe(windows=[maintenance], platform='win32')
        self.assertEqual((result['mode'], result['target']), ('maintenance', 2))
        self.assertEqual(probe.probe(windows=[maintenance])['state'], 'absent')
        seen = probe.device('ApexTX NB4+ Maintenance')
        seen.strings[3] = self.SERIAL
        self.assertEqual(probe.probe(seen, windows=[maintenance], platform='win32')['mode'],
                         'maintenance')
        other = dict(maintenance, serial='another')
        self.assertEqual(probe.probe(windows=[maintenance, other], platform='win32')['state'],
                         'multiple')


class Session(unittest.TestCase):
    def setup_session(self):
        session=sessions.FlasherSession(client=Mock())
        session.device=dict(state='ready',serial='A',target=1,model='NB4',version=None)
        session.offer=dict(id=42,target=1,version='0.1.0-alpha.4',prerelease=True,url='https://github.com/')
        return session

    def test_offer_is_bound_to_the_detected_serial_model_and_release(self):
        s=self.setup_session()
        for serial,target,release_id in [('B',1,42),('A',2,42),('A',1,43)]:
            with self.assertRaises(usb.UpdateError): s.choice(serial,target,release_id)
        self.assertEqual(s.choice('A',1,42)[0]['serial'],'A')
        for version,development in [('0.1.0-alpha.4',False),('0.1.0-alpha.5',False),('0.1.0-alpha.4',True)]:
            s.device.update(version=version,development=development)
            with self.assertRaises(usb.UpdateError): s.choice('A',1,42)

    def test_download_failure_and_device_swap_never_start_writing(self):
        for swap in (False,True):
            s=self.setup_session()
            s.client.download.side_effect=RuntimeError('bad download')
            s.begin('upgrade')
            with patch.object(sessions,'discover',return_value=radio(serial='B' if swap else 'A')), \
                    patch.object(sessions,'release'),patch.object(sessions,'run_update') as write:
                s.automatic(s.device,s.offer)
            write.assert_not_called()
            self.assertFalse(s.snapshot()['running'])
            self.assertTrue(s.snapshot()['error'])
            if swap: s.client.download.assert_not_called()

    def test_development_build_can_explicitly_upgrade_to_a_newer_release(self):
        s = self.setup_session()
        s.device.update(version='0.1.0-alpha.4', development=True)
        s.offer.update(version='0.1.0-alpha.5')
        device, offer = s.choice('A', 1, 42)
        self.assertEqual(device['version'], '0.1.0-alpha.4')
        self.assertEqual(offer['version'], '0.1.0-alpha.5')
        s.client.download.assert_not_called()
        self.assertFalse(s.snapshot()['running'])

    def test_full_download_passes_a_serial_pinned_finder_and_maps_progress(self):
        s=self.setup_session()
        s.client.download.return_value=b'validated image'
        s.begin('upgrade')
        def update(image,progress,**kwargs):
            self.assertEqual(image,b'validated image')
            self.assertEqual(kwargs['serial'],'A')
            self.assertEqual(kwargs['wait_seconds'],0)
            progress('finished',100)
        with patch.object(sessions,'discover',return_value=radio()),patch.object(sessions,'release'), \
                patch.object(sessions,'run_update',side_effect=update): s.automatic(s.device,s.offer)
        self.assertEqual(s.snapshot()['progress'],100)
        self.assertFalse(s.snapshot()['error'])

    def test_radio_replaced_after_download_is_rejected_before_transport_opens(self):
        from tools.tests.test_nb4_releases import image
        s = self.setup_session()
        s.client.download.return_value = image()
        s.begin('upgrade')
        with patch.object(sessions, 'discover', side_effect=[radio(), radio(serial='B')]), \
                patch.object(sessions, 'release'), \
                patch.object(usb, 'usb_modules', side_effect=AssertionError('Transport must not open')):
            s.automatic(s.device, s.offer)
        s.client.download.assert_called_once()
        self.assertTrue(s.snapshot()['error'])
        self.assertIn('radio changed', s.snapshot()['message'])

    def test_probe_pauses_while_busy_and_network_check_is_cached(self):
        s=self.setup_session()
        with patch.object(sessions,'probe',return_value=s.device) as probe:
            s.begin('manual')
            s.scan()
            probe.assert_not_called()
            with self.assertRaises(usb.UpdateError): s.begin('upgrade')
            s.finish()
            s.scan(); s.scan()
            s.client.latest.assert_called_once_with(1,True)
            s.refresh(False); s.scan()
            self.assertEqual(s.client.latest.call_args.args,(1,False))

    def test_completion_survives_detach_but_is_not_shown_for_another_radio(self):
        s = self.setup_session()
        s.client.latest.return_value = None
        s.begin('upgrade')
        s.progress('Verified', 100)
        s.finish()
        with patch.object(sessions, 'probe', return_value={'state': 'absent'}):
            s.scan()
        self.assertEqual(s.snapshot()['progress'], 100)
        other = dict(state='ready', serial='B', target=2, model='NB4+', version=None)
        with patch.object(sessions, 'probe', return_value=other):
            s.scan()
        self.assertIsNone(s.snapshot()['operation'])
        self.assertEqual(s.snapshot()['progress'], 0)

    def maintenance_session(self):
        s=self.setup_session()
        s.device=dict(state='normal',maintenance=True,mode='maintenance',serial='A',target=1,model='NB4',version='0.1.0-alpha.3')
        s.client.download.return_value=b'validated image'; s.client.latest.return_value=dict(s.offer)
        return s

    def one_click(self,s,probes,peer,updates,**options):
        from test_nb4_rf_transfer import Radio
        from itertools import count
        peer=peer or Radio()
        manager=Mock(); manager.__enter__=Mock(return_value=peer); manager.__exit__=Mock(return_value=False)
        def update(image,progress,**kwargs):
            updates.append(dict(kwargs,image=image,assets=sorted(peer.assets),rebooted=peer.reboot_requested))
            progress('Firmware verified.',100)
        ticks=count()
        s.begin('upgrade')
        with patch.object(sessions,'probe',side_effect=probes),patch.object(sessions,'connection',return_value=manager), \
                patch.object(sessions,'discover',return_value=radio()),patch.object(sessions,'release'), \
                patch.object(sessions,'run_update',side_effect=update):
            s.automatic(s.device,s.offer,clock=lambda:next(ticks),sleep=lambda _:None,**options)
        return peer

    def test_only_update_mode_or_the_flasher_connection_can_choose_an_offer(self):
        s=self.maintenance_session()
        self.assertEqual(s.choice('A',1,42)[0]['mode'],'maintenance')
        for mode in ('joystick','storage','serial'):
            s.device.update(mode=mode,maintenance=False)
            with self.assertRaises(usb.UpdateError): s.choice('A',1,42)
        self.assertIn('ApexTX Flasher on the radio',sessions.REPLUG)

    def test_one_click_update_stores_the_catalog_then_reboots_and_flashes_the_same_radio(self):
        from nb4_maintenance import ASSET_BEGIN,ASSET_DATA,REBOOT_UPDATE,PREPARE,START
        from nb4_rf_catalog import IMAGES
        s=self.maintenance_session(); updates=[]
        with patch.object(sessions,'probe',return_value=s.device),patch.object(sessions,'connection',side_effect=AssertionError('scanning must not open the port')):
            s.scan()  # Detection alone never publishes or restarts anything.
        absent=dict(state='absent'); ready=dict(state='ready',serial='A',target=1,model='NB4',bootloader=1,version=None)
        peer=self.one_click(s,[s.device,s.device,absent,usb.UpdateError('re-enumerating'),ready],None,updates)
        self.assertFalse(s.snapshot()['error'],s.snapshot()['message'])
        self.assertEqual(s.snapshot()['progress'],100)
        self.assertEqual(updates[0]['serial'],'A'); self.assertEqual(updates[0]['image'],b'validated image')
        self.assertEqual(updates[0]['assets'],[0,1,2,7,8,9,10,11]); self.assertTrue(updates[0]['rebooted'])
        self.assertEqual(peer.commands[-1],REBOOT_UPDATE)
        self.assertLess(peer.commands.index(ASSET_BEGIN),peer.commands.index(REBOOT_UPDATE))
        self.assertFalse({PREPARE,START}&set(peer.commands))
        self.assertEqual(peer.commands.count(ASSET_DATA),sum((IMAGES[i]['bytes']+511)//512 for i in (0,1,2,7,8,9,10,11)))

    def test_one_click_stops_before_the_reboot_when_an_asset_is_rejected(self):
        from test_nb4_rf_transfer import Radio
        s=self.maintenance_session(); updates=[]
        peer=Radio(); peer.corrupt_asset=True
        self.one_click(s,[s.device,s.device],peer,updates)
        self.assertTrue(s.snapshot()['error']); self.assertIn('asset_verification_failed',s.snapshot()['message'])
        self.assertFalse(peer.reboot_requested); self.assertEqual(updates,[]); self.assertEqual(peer.assets,{})

    def test_one_click_updates_the_application_when_optional_assets_lack_space(self):
        from nb4_maintenance import ASSET_BEGIN, PREPARE, START
        from test_nb4_rf_transfer import Radio

        session = self.maintenance_session()
        updates = []
        peer = Radio()
        peer.asset_without_headroom = 1
        ready = dict(state='ready', serial='A', target=1, model='NB4', bootloader=1, version=None)
        self.one_click(session, [session.device, session.device, ready], peer, updates)

        status = session.snapshot()
        self.assertFalse(status['error'], status['message'])
        self.assertEqual(status['progress'], 100)
        self.assertTrue(status['rf_assets_skipped_for_space'])
        self.assertEqual(len(updates), 1)
        self.assertTrue(updates[0]['rebooted'])
        self.assertEqual(updates[0]['serial'], 'A')
        self.assertEqual(updates[0]['assets'], [0])
        self.assertEqual(peer.commands.count(ASSET_BEGIN), 2)
        self.assertFalse({PREPARE, START} & set(peer.commands))

        session.begin('upgrade')
        self.assertFalse(session.snapshot()['rf_assets_skipped_for_space'])

    def test_explicit_firmware_only_update_skips_optional_receiver_files(self):
        from nb4_maintenance import ASSET_BEGIN
        session = self.maintenance_session()
        ready = dict(state='ready', serial='A', target=1, model='NB4', bootloader=1, version=None)
        updates = []
        peer = self.one_click(session, [session.device, session.device, ready], None, updates,
                              copy_rf_assets=False)
        self.assertEqual(len(updates), 1)
        self.assertNotIn(ASSET_BEGIN, peer.commands)
        self.assertEqual(session.snapshot()['progress'], 100)

    def test_standalone_receiver_copy_keeps_the_radio_in_maintenance(self):
        from nb4_maintenance import REBOOT_UPDATE, START
        from test_nb4_rf_transfer import Radio

        session = self.maintenance_session()
        files = session.snapshot()['receiver_files']
        self.assertNotIn(0, [item['index'] for item in files])
        selected = files[0]['index']
        with self.assertRaisesRegex(usb.UpdateError, 'supported'):
            session.receiver_file_choice('A', 1, 0)
        with self.assertRaisesRegex(usb.UpdateError, 'original radio'):
            session.receiver_file_choice('B', 1, selected)

        peer = Radio()
        manager = Mock()
        manager.__enter__ = Mock(return_value=peer)
        manager.__exit__ = Mock(return_value=False)
        session.begin('receiver_file')
        with patch.object(sessions, 'probe', return_value=session.device), \
                patch.object(sessions, 'connection', return_value=manager):
            session.copy_receiver_file(*session.receiver_file_choice('A', 1, selected))
        self.assertEqual(list(peer.assets), [selected])
        self.assertFalse({REBOOT_UPDATE, START} & set(peer.commands))
        self.assertEqual(session.snapshot()['progress'], 100)

    def test_one_click_gives_up_when_the_radio_does_not_return_or_another_one_appears(self):
        s=self.maintenance_session(); updates=[]
        probes=iter([s.device,s.device]+[dict(state='absent')]*60)
        peer=self.one_click(s,lambda:next(probes),None,updates)
        self.assertTrue(peer.reboot_requested); self.assertEqual(updates,[])
        self.assertIn('did not return',s.snapshot()['message'])
        s=self.maintenance_session(); updates=[]
        other=dict(state='ready',serial='B',target=1,model='NB4',bootloader=1,version=None)
        self.one_click(s,[s.device,s.device,other],None,updates)
        self.assertIn('different radio',s.snapshot()['message']); self.assertEqual(updates,[])

    def test_one_click_requires_the_same_radio_in_flasher_mode_before_touching_it(self):
        s=self.maintenance_session(); updates=[]
        joystick=dict(s.device,maintenance=False,mode='joystick')
        peer=self.one_click(s,[joystick],None,updates)
        self.assertIn('Unplug USB',s.snapshot()['message']); self.assertEqual(peer.commands,[]); self.assertEqual(updates,[])
        s.client.download.assert_not_called()

    def test_embedded_catalog_is_verified_and_pinned_to_the_radio(self):
        from nb4_rf_catalog import IMAGES,image_name
        s=self.maintenance_session()
        images=s.catalog_images(s.device,s.offer)
        self.assertEqual(len(images[image_name(IMAGES[0])]),IMAGES[0]['bytes'])
        with patch.object(sessions.Path,'is_file',return_value=False):
            with self.assertRaisesRegex(usb.UpdateError,'missing'): s.catalog_images(s.device,s.offer)
        from nb4_rf_catalog import FGR8B_NB4, FGR8B_NB4PLUS, LATEST_RECEIVER_IMAGES
        s.device.update(target=2)
        plus=s.catalog_images(s.device,s.offer)
        # Both radios carry the latest verified receiver images; older variants are not shipped.
        for catalog in (images,plus):
            self.assertTrue(all(image_name(i) in catalog for i in LATEST_RECEIVER_IMAGES))
            self.assertIn(image_name(FGR8B_NB4PLUS),catalog); self.assertNotIn(image_name(FGR8B_NB4),catalog)

    def prepare(self, target=1):
        from tools.tests.test_nb4_releases import image
        s = self.setup_session()
        s.device.update(target=target, model='NB4+' if target == 2 else 'NB4', bootloader=0)
        s.offer.update(target=target, version='0.1.0-alpha.5', bootloader=1)
        s.client.download.return_value = image(target, '0.1.0-alpha.5', 1)
        device, offer = s.choice('A', target, 42, bootloader=True)
        s.begin('prepare_bootloader')
        s.prepare_bootloader(device, offer)
        self.assertFalse(s.snapshot()['error'])
        return s

    def test_old_bootloader_cannot_use_the_normal_automatic_or_manual_transport(self):
        from tools.tests.test_nb4_releases import image
        s = self.setup_session()
        s.offer.update(bootloader=1)
        with self.assertRaisesRegex(usb.UpdateError, 'bootloader update'): s.choice('A',1,42)
        with self.assertRaisesRegex(usb.UpdateError, 'new bootloader'): s.check_bootloader(s.device, image(bootloader=1))
        s.device.update(bootloader=1)
        s.check_bootloader(s.device, image(bootloader=1))
        with self.assertRaises(usb.UpdateError): s.choice('A',1,42,bootloader=True)

    def test_prepared_image_survives_dfu_reconnection_without_starting_a_write(self):
        for target in (1,2):
            s = self.prepare(target)
            for device in (dict(state='absent'),dict(state='recovery',serial='B'),dict(state='multiple')):
                with patch.object(sessions,'probe',return_value=device): s.scan()
                self.assertFalse(s.snapshot()['bootloader_install']['ready'])
                with self.assertRaises(usb.UpdateError): s.bootloader_choice('A',target,42)
            with patch.object(sessions,'probe',return_value=dict(state='recovery',serial='A')): s.scan()
            self.assertTrue(s.snapshot()['bootloader_install']['ready'])
            data, model, serial = s.bootloader_choice('A',target,42)
            self.assertEqual((model,serial),('NB4+' if target == 2 else 'NB4','A'))
            self.assertEqual(data,s.client.download.return_value)
            self.assertFalse(s.snapshot()['running'])
            self.assertLess(s.snapshot()['progress'],100)
            for serial,target_id,release_id in [('B',target,42),('A',3-target,42),('A',target,43)]:
                with self.assertRaises(usb.UpdateError): s.bootloader_choice(serial,target_id,release_id)

    def test_cancellation_and_failure_release_the_prepared_image(self):
        s = self.prepare()
        with self.assertRaises(usb.UpdateError): s.refresh(False)
        s.begin('bootloader')
        with self.assertRaises(usb.UpdateError): s.cancel_bootloader()
        s.finish()
        s.cancel_bootloader()
        self.assertIsNone(s.snapshot()['bootloader_install'])
        self.assertIsNone(s.snapshot()['operation'])
        s.client.download.side_effect=RuntimeError('Download failed')
        s.begin('prepare_bootloader')
        s.prepare_bootloader(s.device,s.offer)
        self.assertIsNone(s.snapshot()['bootloader_install'])
        self.assertTrue(s.snapshot()['error'])

    def test_fresh_bootloader_check_prevents_a_stale_compatible_choice_from_writing(self):
        from tools.tests.test_nb4_releases import image
        s = self.setup_session()
        s.device.update(bootloader=1)
        s.offer.update(bootloader=1)
        s.client.download.return_value=image(bootloader=1)
        s.begin('upgrade')
        with patch.object(sessions,'discover',return_value=radio()),patch.object(sessions,'release'), \
                patch.object(sessions,'probe',return_value=dict(s.device,bootloader=0)), \
                patch.object(sessions,'run_update') as write:
            s.automatic(s.device,s.offer)
        write.assert_not_called()
        self.assertTrue(s.snapshot()['error'])


class BootUsbIdentity(unittest.TestCase):
    def test_bootloader_reports_installed_application_not_its_own_version(self):
        import shutil
        import subprocess
        import tempfile
        from tools.tests.test_stm32_usart_tx_mode import function
        if not shutil.which('c++'):
            self.skipTest('Native C++ compiler is unavailable')
        source=(ROOT/'radio/src/bootloader/boot_nb4_update.cpp').read_text()
        actual=function(source,'static void cacheUsbInfo(')
        setup=r'''
#include <cstdio>
#include <cstring>
#include <cassert>
#include "bootloader/nb4_update_id.h"
static char usbInfo[126] = NB4_USB_INFO_PREFIX;
static bool mayExit = true;
static const char* application = "apextx-nb4-2.12.5-apextx-0.1.0-alpha.4 (123456789)";
const char* getFirmwareVersion(const unsigned char*) { return application; }
'''
        scenario=r'''
int main() {
 cacheUsbInfo();
 assert(!strcmp(usbInfo, NB4_USB_INFO_PREFIX "apextx-nb4-2.12.5-apextx-0.1.0-alpha.4 (123456789)"));
 mayExit=false; cacheUsbInfo();
 assert(!strcmp(usbInfo, NB4_USB_INFO_PREFIX));
 mayExit=true; application=nullptr; cacheUsbInfo();
 assert(!strcmp(usbInfo, NB4_USB_INFO_PREFIX));
 char unbounded[100]; memset(unbounded,'x',sizeof(unbounded));
 application=unbounded; cacheUsbInfo();
 assert(!strcmp(usbInfo, NB4_USB_INFO_PREFIX));
}
'''
        with tempfile.TemporaryDirectory() as folder:
            path=pathlib.Path(folder)/'identity.cpp'
            path.write_text(setup+actual+scenario)
            for flags in ([],['-DRADIO_NB4PLUS_HW']):
                exe=pathlib.Path(folder)/'identity'
                subprocess.run(['c++','-std=c++17','-I',str(ROOT/'radio/src'),*flags,str(path),'-o',str(exe)],check=True,capture_output=True)
                subprocess.run([str(exe)],check=True)


if __name__ == '__main__':
    unittest.main()
