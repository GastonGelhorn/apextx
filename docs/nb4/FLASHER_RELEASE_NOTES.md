ApexTX Flasher 1.4.0-alpha.10 recognizes FlySky 1.0.30std on the NB4+ EU,
both NB4+ 1.0.31 EN variants, and seven older NB4 stock applications. When
an application is unrecognized, **Details** shows a candidate fingerprint
and where the private internal backup was retained. The model check is
required before the RAM agent starts.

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
[walkthrough](https://github.com/GastonGelhorn/apextx/blob/flasher-v1.4.0-alpha.10/docs/nb4/INTEGRATED_UPDATE.md#switch-between-flysky-and-apextx).

This signed update is available on macOS 15 or later and 64-bit Windows 10
build 17763 or later. A portable Linux x64 build is available with the firmware
release.
