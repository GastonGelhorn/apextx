ApexTX Flasher 1.5.0 supports ApexTX 2.0.0 on the Noble NB4 and NB4+.

- Open a local firmware image while the radio is in ApexTX Flasher maintenance
  mode. The app checks the selected radio, enters ApexTX Update and verifies
  the installation. Rejected requests show a reason in the window.
- Recover from temporary USB status errors during a write. If the result
  remains uncertain, reconnect in ApexTX Flasher mode. The app checks the
  installed application's size and CRC before offering another update.
- **Install or recover** identifies your radio and verifies a complete backup
  before replacing FlySky. **Download FlySky backup (.zip)** saves a portable
  copy. Use **Restore FlySky from backup** or **Restore from file** to return.

[Installation and restoration guide](https://github.com/GastonGelhorn/apextx/blob/main/docs/nb4/INTEGRATED_UPDATE.md#switch-between-flysky-and-apextx)

This signed update is available on macOS 15 or later and 64-bit Windows 10
build 17763 or later. A portable Linux x64 package is also available.
