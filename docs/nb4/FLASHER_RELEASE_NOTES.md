ApexTX Flasher 1.4.0-alpha.6 opens an installation and restoration trial for
compatible Noble NB4+ radios. In **Install or recover**, choose **Switch
between FlySky and ApexTX** and use the complete NB4+ package from ApexTX
0.1.0-alpha.10. The original NB4 can make a complete backup and awaits its own
hardware qualification.

The Flasher verifies the 2 MiB internal flash and 8 MiB external NOR backup
before installation. Each later switch saves the outgoing system, including
the settings in both memories. Keep both backups and use the same plan to
restore either system. The Flasher verifies both memories before you boot
the restored system.

For hardware reports, record the FlySky version before and after the restore,
the verification result, the backup hashes and whether a test model retains
its receiver link and failsafe. Keep the memory images private. See the
[walkthrough](https://github.com/GastonGelhorn/apextx/blob/flasher-v1.4.0-alpha.6/docs/nb4/INTEGRATED_UPDATE.md#switch-between-flysky-and-apextx).

This signed update is available on macOS 15 or later and 64-bit Windows 10
build 17763 or later. A portable Linux x64 build is available with the firmware
release.
