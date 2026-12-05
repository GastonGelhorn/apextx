ApexTX Flasher 1.4.0-alpha.11 retries discovery while Windows finishes binding
WinUSB to the backup and restore agents. Thanks to Semtex for the fix and
for verifying the complete stock NB4+ backup.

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
[walkthrough](https://github.com/GastonGelhorn/apextx/blob/flasher-v1.4.0-alpha.11/docs/nb4/INTEGRATED_UPDATE.md#switch-between-flysky-and-apextx).

This signed update is available on macOS 15 or later and 64-bit Windows 10
build 17763 or later. A portable Linux x64 build is available with the firmware
release.
