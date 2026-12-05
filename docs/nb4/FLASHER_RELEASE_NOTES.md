ApexTX Flasher 1.4.0-alpha.12 fixes installation and rollback on radios whose
STM32 ROM DFU refuses to read the MCU UID. If the ROM explicitly refuses the
address, the Flasher checks the connected radio's USB serial against the
serial derived from the verified backup's UID. Thanks to Semtex for testing
this on the Winbond NB4+. [Issue #58](https://github.com/GastonGelhorn/apextx/issues/58)

To try the FlySky switch on a compatible Noble NB4 or NB4+, connect the radio
in ROM DFU, open **Install or recover** then **Switch between FlySky and
ApexTX**, and select your model. **Download
package and create backup** prepares the matching ApexTX package and verifies
the 2 MiB internal flash and 8 MiB external NOR backup in one step. Review and
confirm installation separately after the backup. A local package remains
available for offline use.

Use the complete ApexTX 0.1.0-alpha.12 package for Winbond W25Q64 external
storage (`0xef4017`). Before the first install or a system restore, the
Flasher verifies that the package's restore agent supports the radio's NOR.
The Winbond round trip is part of the hardware trial.

For hardware reports, record the FlySky version before and after the restore,
the verification result, the backup hashes and whether a test model retains
its receiver link and failsafe. Keep the memory images private. See the
[walkthrough](https://github.com/GastonGelhorn/apextx/blob/flasher-v1.4.0-alpha.12/docs/nb4/INTEGRATED_UPDATE.md#switch-between-flysky-and-apextx).

This signed update is available on macOS 15 or later and 64-bit Windows 10
build 17763 or later. This release also includes a portable Linux x64 build.
