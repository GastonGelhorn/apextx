# SPDX-License-Identifier: GPL-2.0-only
"""ApexTX's RAM-staged NB4 updater transport. Never writes a ROM DFU device."""
import errno
import re
import struct
import sys
import time
from collections import namedtuple
from pathlib import Path

from nb4_update_image import HEADER, VARIANTS, package_target, update_package
from nb4_releases import firmware_identity

STAGE = 0xc0200000
CONTROL = 0xc03f0000
TRANSFER = 4096
# USBD_IDX_CONFIG_STR in ST's standard string dispatcher. Some inherited
# class descriptors advertise iConfiguration=0 (HID/CDC) or 2 (DFU/product),
# so query the protocol's fixed slot rather than trusting that class field.
USB_INFO_STRING = 4
# The bootloader names the hardware it was built for, and so the only manifest
# target it installs (radio/src/bootloader/nb4_update_id.h). Bootloaders from
# before the NB4+ build option existed are all original NB4 bootloaders.
PRODUCTS = {'ApexTX NB4 Update': 1, 'ApexTX NB4+ Update': 2}
# Staging is 15 x 128 KiB. The first NB4 bootloaders advertised one sector more
# than they had; they are otherwise identical, so keep accepting them.
INTERFACES = {'ApexTX NB4 Update': ('@ApexTX NB4 Update /0xC0200000/015*128Kg',
                                    '@ApexTX NB4 Update /0xC0200000/016*128Kg'),
              'ApexTX NB4+ Update': ('@ApexTX NB4+ Update /0xC0200000/015*128Kg',)}

# A radio in update mode, and the manifest target its bootloader accepts.
Selection = namedtuple('Selection', 'device config interface alternate serial target')


class UpdateError(RuntimeError):
    pass


class IncompleteResponse(UpdateError):
    """A short USB read; only installation-status polling may retry it."""
    pass


class InstallationUnconfirmed(UpdateError):
    """A flash or restart command may have succeeded before USB stopped replying."""


def usb_string(util, device, index):
    try:
        return util.get_string(device, index)
    except (OSError, ValueError) as error:
        # The STM32 Update transport can stall on the list of language IDs
        # even when its English descriptors still work. PyUSB caches an empty
        # list after a USB read error and raises ValueError for the string read.
        if (device.idVendor, device.idProduct) != (0x0483, 0xdf11):
            raise
        if isinstance(error, OSError):
            if error.errno not in (errno.EIO, errno.EPIPE, errno.ETIMEDOUT, errno.EOVERFLOW):
                raise
        elif device.langids:
            raise
        return util.get_string(device, index, langid=0x0409)


def probe():
    """Read standard USB descriptors only; never claim, configure, or reset."""
    core, util, backend = usb_modules()
    radios, recovery, unreadable = [], [], 0
    ids = {(0x0483, 0xdf11), (0x0483, 0x5720),
           (0x0483, 0x5740), (0x1209, 0x4f54)}
    for device in core.find(find_all=True, backend=backend,
                            custom_match=lambda d: (d.idVendor, d.idProduct) in ids):
        try:
            product = usb_string(util, device, device.iProduct)
            # The STM32F4 ROM reports 'STM32  BOOTLOADER' (two spaces) on
            # some units, so compare with whitespace normalised.
            if ((device.idVendor, device.idProduct) == (0x0483, 0xdf11) and
                    ' '.join((product or '').split()) == 'STM32 BOOTLOADER'):
                serial = usb_string(util, device, device.iSerialNumber)
                if not serial:
                    raise UpdateError('The DFU device did not provide its USB serial number.')
                recovery.append(dict(state='recovery', serial=serial))
                continue
            normal = {f'ApexTX {model} {mode}': target
                      for target, model in VARIANTS.items()
                      for mode in ('Joystick', 'Serial Port', 'Mass Storage', 'Maintenance')}
            target = PRODUCTS.get(product, normal.get(product))
            if target is None:
                continue
            serial = usb_string(util, device, device.iSerialNumber)
            if not serial:
                raise UpdateError('The radio did not provide its USB serial number.')
            ready, info = False, None
            try:
                value = usb_string(util, device, USB_INFO_STRING) or ''
            except Exception:
                value = ''
            generation = 0
            if value.startswith('APXINFO'):
                fields = value.split(';', 2)
                expected = 'nb4' if target == 1 else 'nb4plus'
                identity = re.fullmatch(r'APXINFO([1-9][0-9]{0,3})', fields[0])
                if len(fields) != 3 or fields[1] != expected or not identity:
                    raise UpdateError('The USB model and firmware identity disagree. Nothing was written.')
                info = firmware_identity(fields[2])
                generation = int(identity[1])
            for config in device:
                if product in PRODUCTS:
                    ready = ready or any(
                        (i.bInterfaceClass, i.bInterfaceSubClass, i.bInterfaceProtocol) == (0xfe, 1, 2)
                        and usb_string(util, device, i.iInterface) in INTERFACES[product] for i in config)
            if product in PRODUCTS and not ready:
                raise UpdateError('The radio has an unrecognized update interface. Nothing was written.')
            # Older NB4+ applications used the original NB4 product name.
            # Only Update or the new descriptor establishes that model.
            identified = ready or info is not None or 'NB4+' in product
            radios.append(dict(state='ready' if ready else 'normal', serial=serial,
                               maintenance=product.endswith(' Maintenance'),
                               mode=('update' if ready else 'storage' if product.endswith(' Mass Storage') else
                                     'maintenance' if product.endswith(' Maintenance') else
                                     'serial' if product.endswith(' Serial Port') else 'joystick'),
                               target=target if identified else None,
                               model=VARIANTS[target] if identified else 'NB4 / NB4+',
                               bootloader=generation if ready else None,
                               **(info or firmware_identity(''))))
        except UpdateError:
            raise
        except Exception:
            if (device.idVendor, device.idProduct) == (0x0483, 0xdf11):
                unreadable += 1
        finally:
            util.dispose_resources(device)
    if sys.platform == 'win32':
        known = {radio['serial'] for radio in radios}
        radios += [radio for radio in windows_serial_radios() if radio['serial'] not in known]
    if len(radios) + len(recovery) > 1:
        return dict(state='multiple')
    if radios:
        return radios[0]
    if recovery:
        return recovery[0]
    if unreadable:
        raise UpdateError('A USB update device could not be read. Close other USB tools; '
                          'on Windows, check its WinUSB driver.')
    return dict(state='absent')


def serial_radio(product, serial):
    """Describe a radio found by its serial-mode product name alone.

    Without the info string there is no firmware identity. Older NB4+
    applications used the original NB4 name, so a Serial Port name only
    establishes NB4+. Maintenance was added after the NB4+ name, so its
    name identifies either model.
    """
    for target, model in VARIANTS.items():
        for mode, key in ((' Maintenance', 'maintenance'), (' Serial Port', 'serial')):
            if product == f'ApexTX {model}{mode}' and serial:
                identified = key == 'maintenance' or 'NB4+' in product
                return dict(state='normal', serial=serial, maintenance=key == 'maintenance',
                            mode=key, target=target if identified else None,
                            model=VARIANTS[target] if identified else 'NB4 / NB4+',
                            bootloader=None, **firmware_identity(''))
    return None


# DEVPKEY_Device_BusReportedDeviceDesc: the iProduct string the device reported.
_BUS_REPORTED_DESC = ('{540b947e-8b40-45bc-a8a2-6a0b894cbda2}', 4)
_SERIAL_INSTANCE = re.compile(r'USB\\VID_0483&PID_5740\\([^\\&]+)', re.IGNORECASE)


def windows_serial_radios(devices=None):
    """Find radios in Serial or Maintenance mode on Windows without libusb.

    Windows binds these modes to its usbser driver, which libusb cannot open,
    so probe() never sees them there. Windows keeps the product string the
    device reported, so read it from the device node instead. Only present,
    non-composite 0483:5740 devices are considered; nothing is opened.
    """
    if devices is None:
        try:
            devices = list(_windows_usb_products())
        except OSError:
            return []
    radios = []
    for instance, product in devices:
        match = _SERIAL_INSTANCE.fullmatch(instance)
        radio = match and serial_radio(product, match[1])
        if radio:
            radios.append(radio)
    return radios


def _windows_usb_products():
    """Yield (instance id, bus-reported product) for present USB devices."""
    import ctypes
    import uuid
    from ctypes import wintypes

    class DEVPROPKEY(ctypes.Structure):
        _fields_ = [('fmtid', ctypes.c_ubyte * 16), ('pid', wintypes.ULONG)]

    cfgmgr = ctypes.WinDLL('cfgmgr32')
    flags = 0x101  # CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT
    size = wintypes.ULONG()
    if cfgmgr.CM_Get_Device_ID_List_SizeW(ctypes.byref(size), 'USB', flags):
        raise OSError('The Windows device list is unavailable.')
    names = ctypes.create_unicode_buffer(size.value)
    if cfgmgr.CM_Get_Device_ID_ListW('USB', names, size, flags):
        raise OSError('The Windows device list is unavailable.')
    key = DEVPROPKEY()
    key.fmtid[:] = uuid.UUID(_BUS_REPORTED_DESC[0]).bytes_le
    key.pid = _BUS_REPORTED_DESC[1]
    for instance in names[:size.value].split('\0'):
        if not _SERIAL_INSTANCE.fullmatch(instance):
            continue
        node = wintypes.DWORD()
        if cfgmgr.CM_Locate_DevNodeW(ctypes.byref(node), instance, 0):
            continue
        kind, length = wintypes.ULONG(), wintypes.ULONG(512)
        value = ctypes.create_string_buffer(length.value)
        if cfgmgr.CM_Get_DevNode_PropertyW(node, ctypes.byref(key), ctypes.byref(kind),
                                           value, ctypes.byref(length), 0):
            continue
        if kind.value != 0x12:  # DEVPROP_TYPE_STRING
            continue
        yield instance, value.raw[:length.value].decode('utf-16-le').rstrip('\0')


def connection_lost(phase, cause):
    """A dropped USB connection means something different in every phase."""
    if phase == 'installing':
        advice = ('The radio was writing flash memory. It finishes on its own, so do '
                  'not switch it off: watch its display, and hold the power button to '
                  'restart once it reports the firmware verified.')
    elif phase == 'verified':
        advice = ('The firmware was already written and verified. Hold the power '
                  'button on the radio to restart it.')
    else:
        advice = 'No flash memory had been written yet. Reconnect the radio and try again.'
    error_type = InstallationUnconfirmed if phase in ('installing', 'verified') else UpdateError
    return error_type(f'The USB connection to the radio was lost. {advice} ({cause})')


def usb_modules():
    try:
        import usb.core
        import usb.util
        import usb.backend.libusb1
    except ImportError as error:
        raise UpdateError('Install the dependencies listed in tools/requirements-updater.txt.') from error
    if getattr(sys, 'frozen', False):
        # Finder/Explorer launches do not inherit a developer's library paths.
        # Load our own runtime explicitly instead of a host-installed libusb.
        folder = Path(getattr(sys, '_MEIPASS', Path(__file__).resolve().parent))
        name = {'darwin': 'libusb-1.0.0.dylib', 'win32': 'libusb-1.0.dll',
                'linux': 'libusb-1.0.so.0'}.get(sys.platform)
        if name is None:
            raise UpdateError('This app bundle does not support the current platform.')
        library = folder / name
        if not library.is_file():
            raise UpdateError('The app is missing its bundled libusb runtime. Download a complete copy of ApexTX Flasher.')
        backend = usb.backend.libusb1.get_backend(find_library=lambda _: str(library))
    else:
        backend = usb.backend.libusb1.get_backend()
    if backend is None and not getattr(sys, 'frozen', False):
        # Homebrew libraries may not be in the GUI process's loader path.
        for location in ['/opt/homebrew/lib/libusb-1.0.dylib', '/usr/local/lib/libusb-1.0.dylib']:
            if Path(location).is_file():
                backend = usb.backend.libusb1.get_backend(find_library=lambda _: location)
                if backend:
                    break
    if backend is None:
        raise UpdateError('The libusb 1.0 backend is unavailable. See docs/nb4/UPDATE.md for platform setup instructions.')
    return usb.core, usb.util, backend


def discover(serial=None):
    core, util, backend = usb_modules()
    found = []
    unreadable = 0
    for device in core.find(find_all=True, idVendor=0x0483, idProduct=0xdf11, backend=backend):
        try:
            # Do not claim, reset, detach, or configure an unidentified device.
            try:
                product = usb_string(util, device, device.iProduct)
                identity = usb_string(util, device, device.iSerialNumber)
            except Exception:
                # Reading a descriptor needs the device open, which fails when
                # no libusb-compatible driver is bound to it or another process
                # holds it. Skip it rather than abandoning the search: it may
                # not even be the radio.
                unreadable += 1
                continue
            if product not in PRODUCTS:
                continue
            if serial and serial != identity:
                continue
            for config in device:
                for interface in config:
                    if ((interface.bInterfaceClass, interface.bInterfaceSubClass,
                         interface.bInterfaceProtocol) == (0xfe, 1, 2) and
                            usb_string(util, device, interface.iInterface) in INTERFACES[product]):
                        found.append(Selection(device, config.bConfigurationValue,
                                               interface.bInterfaceNumber, interface.bAlternateSetting,
                                               identity, PRODUCTS[product]))
        finally:
            if not any(entry[0] is device for entry in found):
                util.dispose_resources(device)
    if len(found) > 1:
        for entry in found:
            util.dispose_resources(entry[0])
        raise UpdateError('Multiple ApexTX radios were detected. Connect one radio or select it with --serial.')
    if not found and unreadable:
        raise UpdateError('A USB device was found but could not be read. Install a '
                          'compatible USB driver for the update interface, or close '
                          'other software using it. See docs/nb4/UPDATE.md.')
    return found[0] if found else None


class Transport:
    def __init__(self, selection):
        self.device, config, self.interface, alternate, self.serial, _ = selection
        _, self.util, _ = usb_modules()
        try:
            current = self.device.get_active_configuration().bConfigurationValue
        except Exception:
            current = None
        try:
            if current != config:
                self.device.set_configuration(config)
            self.util.claim_interface(self.device, self.interface)
            self.device.set_interface_altsetting(interface=self.interface, alternate_setting=alternate)
            self.idle()
        except Exception:
            self.close()
            raise

    def close(self):
        self.util.dispose_resources(self.device)

    def out(self, request, value=0, data=b''):
        return self.device.ctrl_transfer(0x21, request, value, self.interface, data, timeout=5000)

    def incoming(self, request, size, value=0):
        return bytes(self.device.ctrl_transfer(0xa1, request, value, self.interface, size, timeout=5000))

    def status(self):
        result = self.incoming(3, 6)
        if len(result) != 6:
            raise IncompleteResponse('The radio returned an incomplete USB response.')
        return result[0], int.from_bytes(result[1:4], 'little') / 1000, result[4]

    def idle(self):
        error, delay, state = self.status()
        if error or state == 10:
            self.out(4)  # CLRSTATUS
            error, delay, state = self.status()
        deadline = time.monotonic() + 10
        while True:
            if error:
                raise UpdateError(f'The radio is not ready: USB state {state}, error {error}.')
            if state == 2:
                return
            if state in (3, 5, 6, 9):
                # ABORT only changes the DFU transaction state; it neither
                # rewrites staging nor repeats APXSTART. A stalled control
                # transaction can leave the first subsequent status at IDLE
                # for the preceding download. Require the actual DFU idle.
                self.out(6)
            elif state != 4:
                raise UpdateError(f'The radio is not ready: USB state {state}, error {error}.')
            # ABORT is ignored in DNLOAD_BUSY. Let GETSTATUS finish the
            # pending transaction, then abort from a state that accepts it.
            if time.monotonic() >= deadline:
                raise IncompleteResponse(f'The radio did not return to USB idle (state {state}).')
            time.sleep(min(max(delay, .01), .25))
            error, delay, state = self.status()

    def download(self, block, data):
        self.out(1, block, data)
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline:
            error, delay, state = self.status()
            if error:
                raise UpdateError(f'The radio rejected the transfer: USB error {error}.')
            if state == 5:
                return
            if state not in (3, 4):
                raise UpdateError(f'Unexpected USB state: {state}.')
            time.sleep(min(max(delay, .001), 2))
        raise UpdateError('The radio did not acknowledge the data block within the allowed time.')

    def address(self, address):
        self.idle()
        self.download(0, b'\x21' + struct.pack('<I', address))
        self.idle()

    def read(self, address, size):
        self.address(address)
        result = bytearray()
        for offset in range(0, size, TRANSFER):
            count = min(TRANSFER, size - offset)
            block = self.incoming(2, count, 2 + offset // TRANSFER)
            if len(block) != count:
                raise IncompleteResponse('The verification read returned fewer bytes than expected.')
            result.extend(block)
        return bytes(result)

    def command(self, command):
        self.address(CONTROL)
        self.download(2, command)


def release(selection):
    """Let go of a discovered device that is not going to be used."""
    device = getattr(selection, 'device', None)
    if device is not None:
        _, util, _ = usb_modules()
        util.dispose_resources(device)


def read_installation_status(selection):
    """Read the bootloader result without staging, installing or restarting."""
    transport = Transport(selection)
    try:
        magic, state, progress, size, crc, error, received = struct.unpack('<8s6I', transport.read(CONTROL, 32))
        if magic != b'APXSTAT1' or state > 5 or progress > 100:
            raise UpdateError('Invalid firmware installation status.')
        return state, size, crc, error, received
    finally:
        transport.close()


def run_update(image, progress, serial=None, wait_seconds=90, transport_factory=Transport,
               finder=discover):
    package = update_package(image)  # Validate before any USB operation.
    _, _, _, size, crc, _, _ = HEADER.unpack(package[:32])
    wanted = package_target(package)
    progress('Waiting for ApexTX Update. Connect the radio and select Settings > System > Update.', 0)
    deadline = time.monotonic() + wait_seconds
    selection = finder(serial)
    while selection is None and time.monotonic() < deadline:
        time.sleep(.5)
        selection = finder(serial)
    if selection is None:
        raise UpdateError('ApexTX Update was not detected. Confirm that a compatible bootloader is installed and the radio displays ApexTX Update.')
    radio = getattr(selection, 'target', None)
    if radio != wanted:
        # Refuse before claiming the device: nothing has been sent, so there is
        # nothing to undo. The bootloader would refuse the image too, but only
        # after the whole transfer, and with a far less useful message.
        release(selection)
        if radio not in VARIANTS:
            raise UpdateError('The connected radio did not say which model it is. Nothing was written.')
        raise UpdateError(f'This firmware is for the Noble {VARIANTS[wanted]}, but the connected '
                          f'radio is a Noble {VARIANTS[radio]}. Nothing was written. Download the '
                          'firmware for this radio.')
    transport = transport_factory(selection)
    # How far the radio has got, so a lost connection can be explained.
    reached = ['transfer']

    def install():
        for attempt in range(2):
            sending = 'Transferring firmware...' if not attempt else 'Retrying installation setup (1/1)...'
            progress(sending, 2)
            transport.address(STAGE)
            for offset in range(0, len(package), TRANSFER):
                transport.download(2 + offset // TRANSFER, package[offset:offset + TRANSFER])
                progress(sending, 2 + (offset + min(TRANSFER, len(package) - offset)) * 43 // len(package))
            progress('Verifying the transfer...', 46)
            if transport.read(STAGE, len(package)) != package:
                raise UpdateError('Transfer verification failed. Flash memory has not been written in this attempt.')
            reached[0] = 'installing'
            try:
                transport.command(b'APXSTART')
            except IncompleteResponse as error:
                raise connection_lost('installing', error) from error
            deadline = time.monotonic() + 180
            read_failures, last_progress = 0, 50
            while True:
                try:
                    status = transport.read(CONTROL, 32)
                except (OSError, IncompleteResponse) as error:
                    # Internal-flash writes can briefly stall the control pipe.
                    # Only retry status reads: never restage/restart an install
                    # whose outcome is unknown, and never infer success from a
                    # disconnect. A genuine removal (ENODEV) still fails at once.
                    if ((not isinstance(error, IncompleteResponse) and
                         error.errno not in (errno.EIO, errno.EPIPE, errno.ETIMEDOUT, errno.EOVERFLOW)) or
                            read_failures >= 30 or time.monotonic() >= deadline):
                        raise connection_lost('installing', error) from error
                    read_failures += 1
                    progress('Waiting for the radio to finish writing flash...', last_progress)
                    time.sleep(1)
                    continue
                read_failures = 0
                magic, state, percent, actual_size, actual_crc, error, received = struct.unpack('<8s6I', status)
                if (magic != b'APXSTAT1' or actual_size != size or actual_crc != crc or
                        received != len(package) or percent > 100):
                    raise UpdateError('The radio response does not match the current firmware image.')
                if state == 4 and error == 2 and percent == 0 and attempt == 0:
                    # A bench run rejected the first erase; a complete retry
                    # succeeded. HAL clears pending flash error flags on failure.
                    # Retry only this initial failure, once, with both checks.
                    reached[0] = 'transfer'
                    break
                if state == 4 or error:
                    raise UpdateError(f'Installation failed (code {error}). Keep the radio in update mode and try again.')
                if state == 3:
                    reached[0] = 'verified'
                    break
                if state not in (1, 2) or time.monotonic() > deadline:
                    raise UpdateError('Installation could not be confirmed. Check the radio display and reconnect the updater.')
                last_progress = 50 + percent * 47 // 100
                progress('Installing and verifying firmware...', last_progress)
                time.sleep(.5)
            if state == 3:
                break
        progress('Firmware verified. Restarting the radio...', 98)
        try:
            transport.command(b'APXRESET')
        except IncompleteResponse as error:
            raise connection_lost('verified', error) from error

    try:
        try:
            install()
        except UpdateError as error:
            if reached[0] == 'transfer' or isinstance(error, InstallationUnconfirmed):
                raise
            raise InstallationUnconfirmed(str(error)) from error
        except Exception as error:
            # Whatever the USB stack raises here, a pulled cable above all, has
            # to say what state the radio is in rather than surface an errno.
            raise connection_lost(reached[0], error) from error
    finally:
        transport.close()
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        try:
            selection = finder(serial)
        except UpdateError:
            # The radio is detaching, and a device being torn down stops
            # answering descriptor reads. A radio still sitting in update mode
            # answers them, as it did throughout the transfer, so a read that
            # fails here means it left rather than that anything is wrong.
            selection = None
        if selection is None:
            progress('Firmware verified. Confirm that the radio has returned to the home screen.', 100)
            return
        release(selection)
        time.sleep(.5)
    # The firmware is written and verified; only the restart did not happen.
    # That is a finished update with an instruction, not a failure.
    progress('Firmware verified, but the radio is still in update mode. Hold the '
             'power button on the radio to restart it.', 100)
