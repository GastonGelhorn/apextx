ApexTX Flasher identifies a Noble NB4 or NB4+ from the installed FlySky USB
product during first installation. Connect in ROM DFU, open **Install or
recover**, then choose **Detect radio and create backup**. Flasher downloads
the matching package and verifies the 2 MiB internal flash and 8 MiB external
NOR backup before asking you to confirm installation.

- The radio model and MCU UID are checked before firmware writes. If the
  model cannot be verified, Flasher keeps the internal read on your computer
  and stops before loading the backup agent.
- FlySky 1.0.22 EU FCC for NB4+ is recognized for full-unit backups.
- **Download FlySky backup (.zip)** saves the verified backup to Downloads.
  To return to FlySky, use **Restore FlySky from backup**, or open the ZIP
  with **Restore from file** if the local copy is missing.

Use the complete ApexTX 0.1.0-alpha.13 firmware package. See the
[installation and restoration guide](https://github.com/GastonGelhorn/apextx/blob/flasher-v1.4.0-alpha.15/docs/nb4/INTEGRATED_UPDATE.md#switch-between-flysky-and-apextx).

This signed update is available on macOS 15 or later and 64-bit Windows 10
build 17763 or later. This release also includes a portable Linux x64 build.
