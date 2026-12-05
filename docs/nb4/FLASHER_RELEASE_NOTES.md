ApexTX Flasher 1.4.0-alpha.9 detects STM32 ROM DFU devices that report an extra
space in **STM32 BOOTLOADER**, as seen on the Noble NB4+ in Windows. The
Components and FlySky switch screens keep saved plans available for their
original radios and show the plan when its radio is identified.

To try the FlySky switch on a compatible Noble NB4 or NB4+, connect the radio
in ROM DFU, open **Install or recover** then **Switch between FlySky and
ApexTX**, and select your model. **Download
package and create backup** prepares the matching ApexTX package and verifies
the 2 MiB internal flash and 8 MiB external NOR backup in one step. Review and
confirm installation separately after the backup. A local package remains
available for offline use.

This Flasher works with the existing ApexTX 0.1.0-alpha.11 firmware packages.

For hardware reports, record the FlySky version before and after the restore,
the verification result, the backup hashes and whether a test model retains
its receiver link and failsafe. Keep the memory images private. See the
[walkthrough](https://github.com/GastonGelhorn/apextx/blob/flasher-v1.4.0-alpha.9/docs/nb4/INTEGRATED_UPDATE.md#switch-between-flysky-and-apextx).

This signed update is available on macOS 15 or later and 64-bit Windows 10
build 17763 or later. A portable Linux x64 build is available with the firmware
release.
