# Changelog

All notable ApexTX changes are recorded here. The project follows
[Semantic Versioning](https://semver.org/) while it is developed independently
on top of a separately identified EdgeTX base release.

## [Unreleased]

- ApexTX Flasher 1.4.0-alpha.4 (build 14004): **Check for updates** opens the
  update dialog immediately and shows the check in progress, then the new
  version, "You're up to date" or a failure with **Try again**. The footer
  sentence about firmware never leaving the computer was removed.
- ApexTX Flasher 1.4.0-alpha.3 (build 14003): the desktop app now checks for
  its own updates at every launch and presents a new version in a dialog with
  the release notes, **Update and restart**, **Remind me later** and **Skip
  this version**, plus a link to the GitHub release. **Check for updates** moved
  to the top bar next to the language switcher and turns into an **Update
  available** badge when a version is waiting; the collapsible "App updates"
  panel is gone. The "Install in my user folder" option was removed: when the
  app cannot replace itself in place (disk image, Downloads or a read-only
  folder) it installs the update in the user folder automatically and reports
  the new location.

## ApexTX 2.0.7

- Reduce Home redraws on the NB4 and NB4+ in both orientations. The
  steering and throttle cards stay opaque over wallpapers. Static cards
  keep the selected theme opacity.
- Defer menu preloading until steering and throttle have returned to neutral
  for 1.5 seconds. Menus still open immediately on request.
- Include actual frame counts, UI passes, sample duration, gaps between
  passes and time spent checking settings in the performance capture.

## ApexTX 2.0.6

- New AFHDS3 bindings use 4096 nominal steps for CH1 and CH2 on the
  Noble NB4 and NB4+. Auxiliary channels keep their usual precision.
  Existing receivers keep their negotiated format until you bind again.
- Add optional Ultra Fast timing for cars using only CH1 and CH2 for
  steering and throttle. The mixer sends driving updates to the module
  every 2.5 ms instead of 5 ms. Tap the dimmed row to see the requirements.
- Keep the previous receiver record when a replacement bind times out or
  is cancelled, and when editing outputs in a different RF family.
- Save pending car and receiver changes before restarting into ApexTX
  Update. Stop the restart if a bind is in progress or settings cannot
  be saved.

## ApexTX 2.0.5

- Report completed storage work to the UI watchdog while switching cars.
  This prevents a false interface stall during a slow save and load.

## ApexTX 2.0.4

- End the Flasher connection when leaving the radio update page while it
  is waiting. Use **Cancel** to disconnect and stay on the page.
- Open the same waiting screen when selecting ApexTX Flasher from the
  USB menu. Keep the connection active once the update handoff starts.

## ApexTX 2.0.3

- Use one Flasher connection action in the radio update menu. The radio
  shows **Waiting for ApexTX Flasher** and explains how to start the
  update from the computer.

## ApexTX Flasher 1.5.2

- Verify interrupted radio updates automatically and show the next recovery step.
- Send a theme to the radio or download its ZIP from the editor toolbar.
- Continue the radio update when optional receiver files cannot be staged
  because the storage is busy.

## ApexTX 2.0.2

- Update the browser simulator to Svelte 5.60.2 and Vite 6.4.6, with devalue
  6.0.4, PostCSS 8.5.34, nanoid 3.3.20, and source-map-js 1.3.0.

## ApexTX 2.0.1

- Save a new car once with its final name and layout. Completed NOR operations
  report save progress to the UI watchdog. (#82)
- Update and draw the Home pages that intersect the viewport. Keep Lua widget
  background callbacks running for offscreen pages. (#74)

## Flasher 1.5.1

- Browse USB storage, check folder sizes and available space, and upload files.
  The Flasher verifies a backup on the computer before removing a file or
  subfolder. Cars and radio settings are available for browsing.
- Check space for optional receiver files and continue with the radio firmware
  when they do not fit. Copy the file for a selected receiver separately.
- Identify the mounted Noble volume through its USB connection on macOS.

## Flasher 1.5.0

- Load validated local firmware from Maintenance or ApexTX Update. Return the
  reason for a rejected request to the desktop window.
- Recover the update status after temporary USB transfer errors. Verify the
  installed image after reconnecting when the write could not be confirmed.
- Let users find internal trial firmware when preview releases are enabled in
  the internal build.

## ApexTX 2.0.0

- Add a browser simulator for the Noble NB4 and NB4+ with steering, throttle,
  trims and touch controls.
- Add per-car USB preferences, Lua model data, and control sources for output
  limits and subtrim.
- Add global variables to calculated telemetry, channel ranges to the Outputs
  widget, confirmation for input and mix deletion, and undefined-curve warnings.
- Free around 54 KiB of internal flash on both models by sharing control code
  and using single-precision formatting and parsing.

## [Flasher 1.4.0-beta.1] - 2026-12-07

- First public beta. Includes the ApexTX 0.1.0-beta.1 firmware preview and the
  guided FlySky backup, installation and restoration flow for both Noble models.

## [0.1.0-beta.1] - 2026-12-07

- Keep existing cars when `radio.yml` is missing or unreadable and write a
  valid checksum after a manual edit (#65).
- Preserve in-flight USB serial data and lay out widgets before their first
  frame (#66).
- Use CAS latency 2 and remove one read pipe cycle in the SDRAM controller on
  the NB4 and NB4+ (#67).

## [Flasher 1.4.0-alpha.15] - 2026-12-06

- Detect the Noble NB4 or NB4+ by its FlySky USB product during first
  installation, then download the matching package and verify the backup.
- Recognize the NB4+ FlySky 1.0.22 EU FCC factory image for full-unit backups.

## [Flasher 1.4.0-alpha.14] - 2026-12-06

- Find the connected radio's verified backup automatically. Offer a one-click
  FlySky backup ZIP and let users restore from that file if the local copy
  is missing. Keep confirmation separate from backup and download.

## [Flasher 1.4.0-alpha.13] - 2026-12-06

- Show restore stages and ROM DFU reconnect instructions, including help
  for interrupted USB transfers. Continue a saved restore with updated
  recovery agents from a matching package.

## [0.1.0-alpha.13] - 2026-12-06

- Include the NOR restore improvements tested on a Winbond NB4+ in #60.
  Correct agent timing races, skip redundant programming of erased pages
  and record reset flags in the recovery receipt.

## [Flasher 1.4.0-alpha.12] - 2026-12-05

- Fix installation and restoration on radios whose ROM DFU refuses the UID
  address. When the read is explicitly refused, compare the live ROM USB serial
  with the serial derived from the verified backup's UID.

## [Flasher 1.4.0-alpha.11] - 2026-12-05

- Retry RAM agent discovery on Windows while WinUSB binds (Semtex, PR #56).
- Check the restore agent's NOR support before a first installation or return
  to FlySky. Winbond radios require the full ApexTX 0.1.0-alpha.12 package.

## [0.1.0-alpha.12] - 2026-12-05

- Include a Winbond W25Q64 (`0xef4017`) NOR restore agent in the full
  Noble NB4 and NB4+ packages alongside existing GigaDevice support.

## [Flasher 1.4.0-alpha.10] - 2026-12-05

- Added the NB4+ FlySky 1.0.30std fingerprint, two NB4+ 1.0.31 EN
  variants and seven older NB4 stock applications.
- An unrecognized internal flash image retains its private readback and
  reports a candidate fingerprint for review while the RAM agent remains unloaded.

## [Flasher 1.4.0-alpha.9] - 2026-12-05

- Detect STM32 ROM DFU devices that report an extra space in the USB
  product name, as observed on Noble NB4+ in Windows.
- Keep saved component plans separate until their radio is identified.
  Opening a saved plan now reports completion.

## [Flasher 1.4.0-alpha.8] - 2026-12-05

- The FlySky switch wizard now downloads the matching release package and
  verifies a complete backup in one step after you choose your radio model.
  Installation still requires separate confirmation. You can also load a
  package from your computer and create the backup offline.

## [0.1.0-alpha.11] - 2026-12-05

- Fixed USB Serial and ApexTX Flasher mode on Windows for Noble NB4 and
  NB4+. Flasher 1.4.0-alpha.7 (build 14007) detects the Maintenance port
  through the Windows device inventory and can read installed components.
- Lua scripts can feed laps from an external timing gate into the radio's
  native timing and history. Pause and finish include laps already queued by
  the script. The radio suppresses its own lap feedback in external mode.
- The FlySky first-install and restore trial remains available on compatible
  Noble NB4 and NB4+ units.

## [0.1.0-alpha.10] - 2026-12-03

- ApexTX Flasher 1.4.0-alpha.6 (build 14006) adds a hardware trial for
  first installation from FlySky and restoration on compatible Noble NB4
  and NB4+ units.
- The Flasher saves the outgoing firmware and storage when switching systems.
  It keeps separate verified FlySky and ApexTX backups for each transmitter,
  checks the radio before writing, and compares both memories before startup.

## [0.1.0-alpha.9] - 2026-12-02

- Added FlySky/Kyosho FS-RM005 Mini-Z FHSS support, with per-car RF mode,
  binding, gyro gain and steering force. Mini-Z button functions can adjust
  both settings. A serial-loss bench test on an NB4+ verified the car stopped
  and recovered control automatically.
- Added the Personalization workspace to ApexTX Flasher 1.4.0-alpha.5
  (build 14005), with theme and screen editing, firmware preview, visual colour
  selection, backgrounds, undo and verified saves. Windows and macOS have an
  independent signed update, and the firmware release includes portable Linux.
- Added adaptable firmware widgets, expanded themes and custom-screen menu
  access. NB4+ remains experimental.

## [0.1.0-alpha.8] - 2026-10-29

- Refreshed the ApexTX Flasher desktop interface: a calmer layout that
  follows the system light or dark appearance, consistent buttons and
  collapsible sections, and wording written for radio owners rather than
  developers in English, Spanish, German and Simplified Chinese. Every flow
  is unchanged: one-click update from the radio's ApexTX Flasher USB mode,
  update and recovery, the Components wizard, voice packs and app updates.
- Replaced the desktop app icon with the ApexTX mark on a dark tile so it is
  visible in the Dock and taskbar on light and dark desktops. The icon is
  rendered by `tools/nb4-flasher-icon.py` and packaged on both platforms.
- Published ApexTX Flasher 1.4.0-alpha.2 (build 14002) as the first signed
  desktop release for the app's own update check.

## [0.1.0-alpha.7] - 2026-10-29

- Added RF module and receiver firmware updates from the radio. Verified
  images from the official NB4 2.0.116 and NB4+ 1.0.31 packages ship in a
  merged catalog for both radios (RF module, FGr4 V2, FGr4S V2, FGr8B,
  FGr4B, FGr12B, Mini-Z and INr4-GYB); the radio installs an image only when
  the connected component reports its product ID and the file hashes to the
  catalog, as the stock firmware does. After binding an older receiver a
  notice offers the update; System > Update shows progress and offers
  Recover after an interrupted write. Identity words are shown as
  diagnostics.
- Added **ApexTX Flasher** to the radio's USB menu. From that mode the
  desktop flasher stores the RF catalog on the card, restarts the radio into
  update mode and flashes the firmware in one confirmed step; it never writes
  an RF component itself.
- Added a shared RF transfer/recovery engine with checked external-storage
  staging and persistent unit-bound operation journals; transfer and recovery
  of the module and FGr4 V2 / FGr4S V2 images were exercised on the bench.
- Added an SRAM-only, read-only internal-flash/NOR backup agent and host-side
  two-pass verification, exercised on an original NB4. Added a separate
  sector-verified NOR restoration agent and UID-checked internal-firmware
  restoration. Physical restoration qualification remains pending.
- Added the experimental Components wizard and offline Linux CLI with a
  persistent dependency plan, exact-unit recovery backups, bootloader checks,
  reconnect verification and separate preparation/installation actions.
  Interrupted work survives app restarts and blocks desktop self-update.
- Added a unit-bound Maintenance-to-Storage handover, verified resource
  installation, resumable audio rollback and voice-pack receipts. Kept
  installed audio unless explicitly changed and preserved personal files.
- Added a cross-platform, read-only RF package preparer for reviewed
  installation packages that verifies pinned hashes and CRCs, rejects
  malformed bundles and can merge verified source bundles into one catalog.
- Added a component page under System > Update, a separate read-only USB
  inventory connection shared by the desktop app and Linux CLI, and bounded
  version checks after stable receiver connections without a visible editor.
- Added on-demand RF module version, receiver firmware and receiver model
  readouts. Diagnostic queries never wait in the live-channel transaction
  queue, have bounded retries, discard stale or malformed results, and are
  translated into all four NB4 interface languages.
- Corrected module and receiver application-version decoding from live
  measurements.
- Made audio installation resumable with a verified full-filesystem backup,
  preserved personal recordings and omitted assignable tracks, per-file
  integrity checks and settings-save headroom. Added Simplified Chinese to the
  desktop flasher and kept audio/text languages independent.
- Fixed false UI-stall recovery when waiting on a responsive startup dialog.
  Added a confirmed Restart normally action that clears the retained health
  fault while preserving cars and calibration.
- Corrected telemetry timer teardown and made USB control-state recovery bounded
  without repeating a firmware-install command.

## [0.1.0-alpha.6] - 2026-10-27

- Added complete Simplified Chinese interface coverage, compact CJK fonts and
  verified portrait/landscape captures for both display geometries.
- Published four independently selectable audio packs: English, Spanish,
  German and Mandarin Chinese, including the ApexTX welcome prompt. Interface
  and voice languages remain independent; install only one audio pack.
- Added guided bootloader upgrades through ROM DFU when a normal update needs
  a newer bootloader, retaining mandatory backup and image verification.
- Corrected battery indicators and live charging-status LED updates.
- Added per-model update metadata for compatible-release selection and made
  publication require both radio packages and all four audio packs.
- Retained experimental NB4+ status: LED flicker or incorrect colours remain
  under investigation in issues #19 and #20.

## [0.1.0-alpha.5] - 2026-10-24

- Updated the maintained EdgeTX base from 2.12.4 to 2.12.5, retaining the
  ApexTX NB4/NB4+ interface, AFHDS3 support and guarded update workflow.
- Refined the touch interface with consistent navigation, aligned icons,
  larger controls, readable input labels and improved Appearance dropdowns.
- Fixed USB host detection and session teardown while using the NB4 base pack.
- Added shared Windows and macOS flashers that detect the radio and installed
  version, find compatible releases, and download, verify and install updates.
  Local firmware loading remains available; newer releases can explicitly
  replace an older development build.
- Added complete firmware/bootloader recovery with mandatory backup, full-image
  verification, automatic startup and clear progress during the black-screen
  ROM installation. Fixed complete USB version reporting and transient status
  stalls during normal updates.
- Published direct NB4/NB4+ firmware binaries and Windows, Mac Apple Silicon
  and Mac Intel flasher downloads with checksums and build attestations.

## [0.1.0-alpha.4] - 2026-10-20

- Added separately named original-NB4 and experimental-NB4+ firmware packages
  to each release, with an explicit model table and cross-flash warning.
- Published the hardened Windows installer/recovery app with mandatory backup,
  exact model and DFU-layout checks, full-image read-back, and same-device
  verification immediately before writing.
- Corrected mismatched memory deallocation, a FlySky trace-buffer boundary,
  wrap-safe PWM detection timing, integer-size calculations and loop counters
  reported by CodeQL.
- Removed an unused legacy Python 2 CGI build endpoint inherited from OpenTX.
- Fixed inverted steering-trim direction and simplified adding a new car by
  bringing car creation, activation and binding into the same workflow.

## [0.1.0-alpha.3] - 2026-09-29

- Unified NB4 headers: every destination title now stays in the top bar with
  a fixed, legible font and the same icon as its Menu tile; long titles clip
  at the trailing edge. Navigation modals retain the ApexTX logo and preserve
  room for their vertically centred section title.
- Moved user voice-track assignments to a focused, radio-wide **Sound &
  alerts > Voice assignments** editor with trigger, track preview, repeat and
  active state. Changing cars no longer changes these assignments.
- Added separate, reproducible English and Spanish NB4 audio packages. Each
  contains every system prompt, the ApexTX welcome prompt, and as many useful
  assignable sounds as fit safely; an installer verifies, backs up, replaces,
  and verifies the selected single-language pack.
- Added a control-latency figure to System > Diagnostics: the time from
  sampling the wheel and trigger to handing the frame that carries them to the
  module, as minimum, average and maximum microseconds. docs/nb4/LATENCY.md
  says what it covers and what it leaves to an oscilloscope.

## [0.1.0-alpha.1] - 2026-09-15

First public build for the original FlySky Noble NB4.

- Car-focused interface in portrait and landscape, with live steering,
  throttle, brake and trim, race timing, telemetry and audio.
- Configurable physical-control assignments and navigation actions, and one
  route to each setting.
- AFHDS3 receiver support over the NB4's internal module: persistent binding,
  receiver voltage, link quality, and link-loss handling.
- Ten car widgets for user-built home screens.
- Boot warnings that explain what happened and open the setting that fixes it.
- Update mode: install a new build over USB from the radio's own menu, with a
  desktop updater, without opening the case.
- Expanded external-NOR filesystem, controlled USB transitions, and verified
  MCU backup and single-write DFU flashing tools.
- English and Spanish interface, switchable on the radio.
- Build, validation, packaging, compatibility and installation documentation.

[Unreleased]: https://github.com/GastonGelhorn/apextx/compare/v0.1.0-beta.1...HEAD
[Flasher 1.4.0-beta.1]: https://github.com/GastonGelhorn/apextx/releases/tag/flasher-v1.4.0-beta.1
[0.1.0-beta.1]: https://github.com/GastonGelhorn/apextx/compare/v0.1.0-alpha.13...v0.1.0-beta.1
[Flasher 1.4.0-alpha.13]: https://github.com/GastonGelhorn/apextx/releases/tag/flasher-v1.4.0-alpha.13
[0.1.0-alpha.13]: https://github.com/GastonGelhorn/apextx/compare/v0.1.0-alpha.12...v0.1.0-alpha.13
[Flasher 1.4.0-alpha.12]: https://github.com/GastonGelhorn/apextx/releases/tag/flasher-v1.4.0-alpha.12
[Flasher 1.4.0-alpha.11]: https://github.com/GastonGelhorn/apextx/releases/tag/flasher-v1.4.0-alpha.11
[0.1.0-alpha.12]: https://github.com/GastonGelhorn/apextx/compare/v0.1.0-alpha.11...v0.1.0-alpha.12
[0.1.0-alpha.10]: https://github.com/GastonGelhorn/apextx/compare/v0.1.0-alpha.9...v0.1.0-alpha.10
[0.1.0-alpha.9]: https://github.com/GastonGelhorn/apextx/compare/v0.1.0-alpha.8...v0.1.0-alpha.9
[0.1.0-alpha.8]: https://github.com/GastonGelhorn/apextx/compare/v0.1.0-alpha.7...v0.1.0-alpha.8
[0.1.0-alpha.7]: https://github.com/GastonGelhorn/apextx/compare/v0.1.0-alpha.6...v0.1.0-alpha.7
[0.1.0-alpha.6]: https://github.com/GastonGelhorn/apextx/compare/v0.1.0-alpha.5...v0.1.0-alpha.6
[0.1.0-alpha.5]: https://github.com/GastonGelhorn/apextx/compare/v0.1.0-alpha.4...v0.1.0-alpha.5
[0.1.0-alpha.4]: https://github.com/GastonGelhorn/apextx/compare/v0.1.0-alpha.3...v0.1.0-alpha.4
[0.1.0-alpha.3]: https://github.com/GastonGelhorn/apextx/compare/v0.1.0-alpha.1...v0.1.0-alpha.3
[0.1.0-alpha.1]: https://github.com/GastonGelhorn/apextx/releases/tag/v0.1.0-alpha.1
