ApexTX Flasher 1.4.0-alpha.13 labels the external storage and internal flash
steps of a full restore. An interrupted restore shows how to reconnect in
ROM DFU and continue from the same backups. Select a newer recovery package
for an existing plan to use the updated RAM agents.

To try the FlySky switch on a compatible Noble NB4 or NB4+, connect the radio
in ROM DFU, open **Install or recover** then **Switch between FlySky and
ApexTX**, and select your model. **Download
package and create backup** prepares the matching ApexTX package and verifies
the 2 MiB internal flash and 8 MiB external NOR backup in one step. Review and
confirm installation separately after the backup. A local package remains
available for offline use.

Use the complete ApexTX 0.1.0-alpha.13 package for your model. The Winbond
NB4+ round trip was verified on hardware using a short USB-A to USB-C
cable connected directly to a motherboard port. Thanks to Semtex for
testing both directions and the diagnostic agent. [Issue #60](https://github.com/GastonGelhorn/apextx/issues/60)

For hardware reports, record the FlySky version before and after the restore,
the verification result, the backup hashes and whether a test model retains
its receiver link and failsafe. Keep the memory images private. See the
[walkthrough](https://github.com/GastonGelhorn/apextx/blob/flasher-v1.4.0-alpha.13/docs/nb4/INTEGRATED_UPDATE.md#switch-between-flysky-and-apextx).

This signed update is available on macOS 15 or later and 64-bit Windows 10
build 17763 or later. This release also includes a portable Linux x64 build.
