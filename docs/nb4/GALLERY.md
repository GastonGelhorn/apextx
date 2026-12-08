# Interface gallery

These images are rendered by the native LVGL test target from the same source
used to build the radio firmware. The model, controls, lap times, receiver
voltage, and telemetry values are deterministic simulated data. No layout is a
separate design mockup.

## Racing home

| Portrait | Landscape |
| --- | --- |
| ![Racing home in portrait orientation](images/home-portrait.png) | ![Racing home in landscape orientation](images/home-landscape.png) |

The selectable ApexTX Racing layout keeps steering, throttle and brake, trims,
RF status, both batteries, and race timing visible together. Its four instrument
zones are editable; navigation and status indicators remain fixed. It can rotate
at runtime without changing the model.

These Home captures intentionally have no receiver connected. Missing RF and
receiver-battery readings are shown explicitly rather than filled with defaults.

## Interface languages

The gallery shows the English interface. The radio also supports Spanish,
German and Simplified Chinese. Text and voice languages can be chosen
independently. See [Audio packs](AUDIO.md) for voice downloads.

## Home editing and display

| Screens list | Home editor |
| --- | --- |
| ![Explicit screen list](images/screens.png) | ![Editable Racing Home](images/home-editor.png) |

| Editable zones | Appearance |
| --- | --- |
| ![Four Racing zones](images/home-zones.png) | ![Radio appearance preferences](images/appearance.png) |

Home always opens its own editor, even while another screen is visible.
Restore ApexTX design asks for confirmation and affects only that screen.

## Context and personalization

| Quick-access configuration | Help index |
| --- | --- |
| ![Ordered quick-access slots](images/quick-editor.png) | ![Help by category](images/help.png) |

| Templates | Shared curve |
| --- | --- |
| ![Template manager and empty state](images/templates-en.png) | ![Affected inputs and mixes](images/shared-curve-en.png) |

## Vehicle setup

| Steering | Throttle and brake |
| --- | --- |
| ![Steering travel setup](images/steering.png) | ![Throttle and brake travel setup](images/throttle.png) |

Travel, direction, centre, speed, curves, brake behaviour, and engine controls
are grouped around the two primary axes of a surface transmitter.

## My cars

| Portrait | Landscape |
| --- | --- |
| ![Unified car manager in portrait orientation](images/cars-en.png) | ![Unified car manager in landscape orientation](images/cars-en-landscape.png) |

The former Car and Cars entries are now a single stable destination. It keeps
the current-car settings, Receiver & RF, templates, car creation, and the saved
car list together. Creating a car asks for its name first and then offers to
bind its receiver immediately.

## Current car, startup checks and receiver/RF

| Car details | Startup checks with inline explanations |
| --- | --- |
| ![Name and labels without duplicated settings](images/car-details.png) | ![Startup checks explained under each control](images/safety-en.png) |

| Vehicle presets | Race setup |
| --- | --- |
| ![Optional electric and nitro defaults explained before applying](images/car-presets-en.png) | ![Lap control, spoken times and finish target](images/race-setup-en.png) |

| Receiver | Receiver header help |
| --- | --- |
| ![Receiver with surface-radio icon and header help](images/receiver.png) | ![Field-by-field receiver explanation](images/receiver-help.png) |

General is now Car details; Starting point is now Vehicle presets. Receiver,
timers, trims and startup checks are not repeated in Car details. A preset is optional
and requires confirmation. The ? control is in the header; closing help returns
to the same editor, and decorative icons do not act as hidden Back buttons.

## Throttle and brake curve

| Portrait | Landscape |
| --- | --- |
| ![Throttle and brake curve in portrait orientation](images/throttle.png) | ![Throttle and brake curve in landscape orientation](images/throttle-landscape.png) |

The same response curve and live input marker adapt to both orientations. Gas
and brake keep independent travel and direction controls around a shared
neutral point.

## Racing and telemetry

| Timers and laps | Live telemetry |
| --- | --- |
| ![Timers, lap controls and race history](images/race-timing.png) | ![Live receiver-voltage telemetry graph](images/telemetry.png) |

Lap timing includes the current run, best and last laps, delta, undo, pit
tracking, and persistent history. Telemetry pages show live values and graphs
for sensors reported by the receiver.

## Navigation and assignments

| Menu | Physical controls |
| --- | --- |
| ![Car-oriented Menu](images/settings.png) | ![Physical control assignments](images/assignments.png) |

The Menu hierarchy is organised for car use. Physical buttons,
switches, and four-way trims can also be assigned by choosing an action and
pressing the desired control.

## Sound and voice assignments

| Radio-wide list | Voice-track editor |
| --- | --- |
| ![Radio-wide voice assignments](images/voice-assignments-en.png) | ![Voice-track assignment editor](images/voice-assignment-editor-en.png) |

Voice assignments belong to the transmitter rather than the current car. Each
entry selects a trigger, a WAV track, repeat behaviour and enabled state; the
editor can preview the selected track before it is saved.

## Menu and quick access

| Menu: portrait | Quick access: portrait |
| --- | --- |
| ![Menu modal in portrait orientation](images/settings.png) | ![Quick access in portrait orientation](images/quick-access.png) |

| Menu: landscape | Quick access: landscape |
| --- | --- |
| ![Menu modal in landscape orientation](images/settings-modal-landscape.png) | ![Quick access in landscape orientation](images/quick-access-landscape.png) |

The two main modal headers use the compact ApexTX wordmark. Section titles and
touch targets remain consistent in both layouts, and the grids reflow without
clipping their labels.
Navigation grids omit the ? button; contextual help remains in editors, and
the complete index is available in System > Help.
Quick access opens the same editor without hiding its permanent Menu entry.
Steering and Throttle/brake open their editor directly, without a grid of tabs.
The default race-oriented set uses Pit; existing Receiver shortcuts are retained.

## Stable menu review

| Display & interface | Race order and reset separator |
| --- | --- |
| ![Wider submenu options](images/display-menu-en.png) | ![Session tasks before configuration and resets](images/race-menu-en.png) |

| Navigation buttons, saved per car | Usage statistics, mixed radio/session data |
| --- | --- |
| ![Navigation-only shared button editor with scope](images/navigation-en.png) | ![Explained usage counters and car timers](images/usage-statistics.png) |

| Manual backup | Separate scoped resets |
| --- | --- |
| ![Manual USB file-copy instructions](images/manual-backup-en.png) | ![Radio, this car or both, with confirmation](images/reset-settings-en.png) |

Scope stays visible below the header. Wide submenu tiles avoid splitting long
names; compact root/quick-access grids retain their existing arrangement.

## Performance diagnostics

![Control and touch latency diagnostics](images/performance-diagnostics.png)

Diagnostics retain the stable control-latency minimum/average/maximum, expose
discarded stalls and their raw maximum, and measure touch interrupt to first
presented frame. Values are microseconds; [LATENCY.md](LATENCY.md) defines the
measurement boundaries.

## Desktop theme and screen editor

ApexTX Flasher can design themes and screens offline. The
[Flasher guide](FLASHER.md#theme-and-screen-editor) shows the theme editor,
the ready-made designs and the firmware-rendered preview.

## Regenerating the images

The gallery must stay tied to a tested build. Generate the source frames with:

```sh
mkdir -p build/nb4-gallery
NB4_SCREENSHOT_DIR="$PWD/build/nb4-gallery" \
  build/nb4-device/native/gtests-radio \
  --gtest_filter='Nb4Ux.RacingHomeIsARealFourZoneLayoutWithIndependentScreenEditors:Nb4Ux.EveryAvailableRouteActuallyOpensSomethingAndComesBack:Nb4Ux.HeaderHelpReturnsToItsOwnerAndDoesNotCreateDuplicateEditors:Nb4Ux.RouteScopesAndNavigationOnlyEditorInBothLanguagesAndOrientations:Nb4Ux.MenuTilesHaveLegibleFirstFrameFocusAndFitLongNames:Nb4Ux.CarsIsOneMenuEntryWithCurrentCarReceiverTemplatesAndCreation:Nb4Ux.ContextualCurveEditorListsSharedInputsAndMixes:Nb4Ux.AssignmentsAreReadableAndSaveOnlyWhenRequested:Nb4Ux.RoutedTitlesUseRouteIconsAndModalsKeepApexBranding:Nb4Ux.VoiceAssignmentsAreRadioWideAndAudioOnly:Nb4RacingUi.AllDestinationsAndEditorsInBothLanguagesAndOrientations'
```

The tests write lossless PPM framebuffer captures. Convert only the selected
English `ApexTX Dark` frames to the PNG files in `docs/nb4/images`
and inspect them before committing.
