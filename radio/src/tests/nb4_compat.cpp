/* Copyright (C) Gaston Gelhorn
 * Copyright (C) EdgeTX
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "gtests.h"
#include "location.h"
#if defined(RADIO_NB4_FAMILY)
#include "crc.h"
#include "layer.h"
#include "model_init.h"
#include "nb4_model_compat.h"
#include "nb4_car_state.h"
#include "nb4_maintenance.h"
#include "nb4_rf_update.h"
#include "nb4_racing.h"
#include "nb4_home.h"
#include "nb4_routes.h"
#include "storage/sdcard_yaml.h"
#include "storage/sdcard_common.h"
#include "storage/modelslist.h"
#include "storage/yaml/yaml_datastructs.h"
#include "storage/yaml/yaml_tree_walker.h"
#include <filesystem>
#include <fstream>
#include <unistd.h>

namespace {
std::string readRaw(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

struct ScopedFatfsRoot {
  explicit ScopedFatfsRoot(const char* name) :
    root(std::filesystem::temp_directory_path() /
         (std::string(name) + "-" + std::to_string(getpid()))),
    path(root.string())
  {
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    simuFatfsSetPaths(path.c_str(), nullptr);
  }

  ~ScopedFatfsRoot()
  {
    simuFatfsSetPaths(TESTS_PATH, nullptr);
    std::filesystem::remove_all(root);
  }

  std::filesystem::path root;
  std::string path;
};

// The storage reader waits for acknowledgements on the firmware UI thread.
// Supply input and acknowledge LCD transfers without a simulator frontend.
struct ScopedStorageAlertDisplay {
  ScopedStorageAlertDisplay() : previousLayer(Layer::back()),
                                driver(lv_disp_get_default()->driver), flush(driver->flush_cb)
  {
    driver->flush_cb = [](lv_disp_drv_t* drv, const lv_area_t*, lv_color_t*) {
      lv_disp_flush_ready(drv);
    };
    lv_disp_flush_ready(driver);
    lv_indev_drv_init(&input);
    input.type = LV_INDEV_TYPE_KEYPAD;
    input.user_data = this;
    input.read_cb = [](lv_indev_drv_t* drv, lv_indev_data_t*) {
      auto& display = *static_cast<ScopedStorageAlertDisplay*>(drv->user_data);
      if (auto layer = Layer::back(); layer && layer != display.previousLayer) {
        layer->onEvent(EVT_KEY_BREAK(KEY_ENTER));
      }
    };
    device = lv_indev_drv_register(&input);
  }

  ~ScopedStorageAlertDisplay()
  {
    lv_indev_delete(device);
    driver->flush_cb = flush;
  }

  Window* previousLayer;
  lv_disp_drv_t* driver;
  decltype(lv_disp_drv_t::flush_cb) flush;
  lv_indev_drv_t input;
  lv_indev_t* device;
};

void expectCleanRadioYaml()
{
  RadioData data{};
  YamlTreeWalker tree;
  tree.reset(get_radiodata_nodes(), reinterpret_cast<uint8_t*>(&data));
  ChecksumResult checksum = ChecksumResult::None;
  EXPECT_EQ(readYamlFile(RADIO_SETTINGS_YAML_PATH,
                        YamlTreeWalker::get_parser_calls(), &tree, &checksum), nullptr);
  EXPECT_EQ(checksum, ChecksumResult::Success);
  EXPECT_FALSE(data.manuallyEdited);
}
}

TEST(Nb4Compatibility, MissingOrCorruptRadioSettingsPreserveCars)
{
  for (bool corrupt : {false, true}) {
    SCOPED_TRACE(corrupt ? "corrupt radio.yml" : "missing radio.yml");
    ScopedFatfsRoot fatfs("nb4-missing-radio-settings");
    std::filesystem::create_directories(fatfs.root / "RADIO");
    std::filesystem::create_directories(fatfs.root / "MODELS");
    SYSTEM_RESET(); MODEL_RESET(); nb4AcceptNewCarModel();

    setModelDefaults(1);
    memset(g_model.header.name, 0, sizeof(g_model.header.name));
    memcpy(g_model.header.name, "Touring", 7);
    ASSERT_EQ(writeModelYaml(DEFAULT_MODEL_FILENAME), nullptr);
    setModelDefaults(2);
    ASSERT_EQ(writeModelYaml("spare.yml"), nullptr);
    const auto touring = (fatfs.root / "MODELS" / DEFAULT_MODEL_FILENAME).string();
    const auto spare = (fatfs.root / "MODELS/spare.yml").string();
    const auto originalTouring = readRaw(touring);
    const auto originalSpare = readRaw(spare);
    ASSERT_FALSE(originalTouring.empty());
    ASSERT_FALSE(originalSpare.empty());
    if (corrupt) {
      std::ofstream(fatfs.root / "RADIO/radio.yml") << "checksum: 1234\nbacklightBright: 43\n";
    }

    ScopedStorageAlertDisplay display;
    storageReadAll();

    EXPECT_EQ(readRaw(touring), originalTouring);
    EXPECT_EQ(readRaw(spare), originalSpare);
    EXPECT_STREQ(g_model.header.name, "Touring");
    expectCleanRadioYaml();
  }
}

TEST(Nb4Compatibility, EmptyStorageCreatesDefaultCarAndRadioSettings)
{
  ScopedFatfsRoot fatfs("nb4-blank-settings");
  SYSTEM_RESET(); MODEL_RESET();
  ScopedStorageAlertDisplay display;
  storageReadAll();
  EXPECT_FALSE(readRaw((fatfs.root / "MODELS" / DEFAULT_MODEL_FILENAME).string()).empty());
  expectCleanRadioYaml();
}

TEST(Nb4Compatibility, ManualRadioEditFlagClearsAndBothSavePathsValidate)
{
  ScopedFatfsRoot fatfs("nb4-manual-radio-settings");
  std::filesystem::create_directories(fatfs.root / "RADIO");
  SYSTEM_RESET();
  const std::string body = "nb4UiVersion: " + std::to_string(NB4_UI_VERSION) +
                           "\r\nmanuallyEdited: 1\r\n";
  const auto checksum = crc16(0, reinterpret_cast<const uint8_t*>(body.data()),
                              body.size(), 0xffff);
  ASSERT_NE(checksum, 0);
  std::ofstream(fatfs.root / "RADIO/radio.yml", std::ios::binary)
      << "checksum: " << checksum << "\r\n" << body;

  g_eeGeneral.manuallyEdited = false;
  storageDirtyMsk = 0;
  ASSERT_EQ(loadRadioSettingsYaml(false), nullptr);
  ASSERT_TRUE(g_eeGeneral.manuallyEdited);
  ASSERT_EQ(loadRadioSettingsYaml(true), nullptr);
  EXPECT_FALSE(g_eeGeneral.manuallyEdited);
  EXPECT_NE(storageDirtyMsk & EE_GENERAL, 0);

  g_eeGeneral.manuallyEdited = true;
  ASSERT_EQ(writeGeneralSettings(), nullptr);
  expectCleanRadioYaml();
  g_eeGeneral.manuallyEdited = true;
  ASSERT_EQ(nb4QueueSettings(EE_GENERAL), EE_GENERAL);
  nb4FlushSettings();
  expectCleanRadioYaml();
}

TEST(Nb4Compatibility, RadioMigrationBacksUpRawYamlAndPreservesCalibration)
{
  const auto root = std::filesystem::temp_directory_path() / ("nb4-radio-migration-" + std::to_string(getpid()));
  ASSERT_FALSE(std::filesystem::exists(root));
  std::filesystem::create_directories(root / "RADIO");
  struct Cleanup {
    std::filesystem::path root;
    ~Cleanup() { simuFatfsSetPaths(TESTS_PATH, nullptr); std::filesystem::remove_all(root); }
  } cleanup{root};
  auto path = root.string(); simuFatfsSetPaths(path.c_str(), nullptr);
  SYSTEM_RESET();
  g_eeGeneral.nb4UiVersion = 0;
  g_eeGeneral.templateSetup = 1;
  g_eeGeneral.calib[0].mid = 1789;
  strAppend(g_eeGeneral.currModelFilename, "my-car.yml", LEN_MODEL_FILENAME);
  ASSERT_EQ(writeGeneralSettings(), nullptr);
  auto original = readRaw((root / "RADIO/radio.yml").string());
  ASSERT_EQ(loadRadioSettingsYaml(true), nullptr);
  EXPECT_EQ(g_eeGeneral.nb4UiVersion, NB4_UI_VERSION);
  EXPECT_EQ(g_eeGeneral.nb4Home, NB4_HOME_INSTRUMENTS);
  EXPECT_EQ(g_eeGeneral.nb4Orientation, 0);
  EXPECT_EQ(g_eeGeneral.templateSetup, 0);
  EXPECT_EQ(g_eeGeneral.calib[0].mid, 1789);
  EXPECT_STREQ(g_eeGeneral.currModelFilename, "my-car.yml");
  EXPECT_EQ(readRaw((root / "RADIO/radio-pre-car-ui.yml").string()), original);
  const auto current = readRaw((root / "RADIO/radio.yml").string());
  simuFatfsSetFaults(0, 0); // A short checksum-header write must not replace radio.yml.
  EXPECT_NE(writeGeneralSettings(), nullptr);
  simuFatfsSetFaults(0);
  EXPECT_EQ(readRaw((root / "RADIO/radio.yml").string()), current);
  g_eeGeneral.nb4Home = NB4_HOME_ESSENTIAL;
  g_eeGeneral.nb4Orientation = 1;
  ASSERT_EQ(writeGeneralSettings(), nullptr);
  ASSERT_EQ(loadRadioSettingsYaml(true), nullptr);
  EXPECT_EQ(g_eeGeneral.nb4Home, NB4_HOME_ESSENTIAL);
  EXPECT_EQ(g_eeGeneral.nb4Orientation, 1);
  EXPECT_EQ(g_eeGeneral.calib[0].mid, 1789);
  EXPECT_EQ(readRaw((root / "RADIO/radio-pre-car-ui.yml").string()), original);
  EXPECT_EQ(readRaw((root / "RADIO/radio.yml.previous").string()), original);
  // Interrupted promotion: restore the last complete settings, including calibration.
  std::filesystem::remove(root / "RADIO/radio.yml");
  EXPECT_EQ(loadRadioSettingsYaml(true), nullptr);
  EXPECT_EQ(g_eeGeneral.calib[0].mid, 1789);
  EXPECT_EQ(readRaw((root / "RADIO/radio.yml").string()), original);
}

TEST(Nb4Compatibility, RacingMigrationPreservesV1AppearanceAndDefersOnBackupFailure)
{
  const auto root = std::filesystem::temp_directory_path() / ("nb4-racing-migration-" + std::to_string(getpid()));
  std::filesystem::create_directories(root / "RADIO");
  struct Cleanup {
    std::filesystem::path root;
    ~Cleanup() { simuFatfsSetFaults(0); simuFatfsSetPaths(TESTS_PATH, nullptr); std::filesystem::remove_all(root); }
  } cleanup{root};
  simuFatfsSetPaths(root.c_str(), nullptr); SYSTEM_RESET();
  g_eeGeneral.nb4UiVersion = 1; g_eeGeneral.nb4Home = NB4_HOME_PIT;
  g_eeGeneral.nb4Orientation = 1; g_eeGeneral.nb4Accent = 7;
  g_eeGeneral.calib[0].mid = 1827;
  strAppend(g_eeGeneral.selectedTheme, "ApexTX Light", SELECTED_THEME_NAME_LEN);
  strAppend(g_eeGeneral.currModelFilename, "my-car.yml", LEN_MODEL_FILENAME);
  ASSERT_EQ(writeGeneralSettings(), nullptr);
  const auto original = readRaw((root / "RADIO/radio.yml").string());
  simuFatfsSetFaults(0, 0);
  ASSERT_EQ(loadRadioSettingsYaml(true), nullptr);
  EXPECT_EQ(g_eeGeneral.nb4UiVersion, 1);
  EXPECT_EQ(readRaw((root / "RADIO/radio.yml").string()), original);
  simuFatfsSetFaults(0); ASSERT_EQ(loadRadioSettingsYaml(true), nullptr);
  EXPECT_EQ(g_eeGeneral.nb4UiVersion, NB4_UI_VERSION);
  EXPECT_EQ(g_eeGeneral.nb4Home, NB4_HOME_INSTRUMENTS);
  EXPECT_EQ(g_eeGeneral.nb4Orientation, 1); EXPECT_EQ(g_eeGeneral.nb4Accent, 7);
  EXPECT_EQ(g_eeGeneral.calib[0].mid, 1827);
  EXPECT_STREQ(g_eeGeneral.selectedTheme, "ApexTX Light");
  EXPECT_STREQ(g_eeGeneral.currModelFilename, "my-car.yml");
  EXPECT_EQ(readRaw((root / "RADIO/radio-pre-racing-ui-v2.yml").string()), original);
  ASSERT_EQ(writeGeneralSettings(), nullptr); ASSERT_EQ(loadRadioSettingsYaml(true), nullptr);
  EXPECT_EQ(readRaw((root / "RADIO/radio-pre-racing-ui-v2.yml").string()), original);
}

#if defined(RADIO_NB4)
TEST(Nb4Compatibility, UpdateSavesTheNewestPairingAndRefusesFailedWrites)
{
  nb4FlushSettings();
  ScopedFatfsRoot fatfs("nb4-update-binding");
  std::filesystem::create_directories(fatfs.root / "RADIO");
  std::filesystem::create_directories(fatfs.root / "MODELS");
  SYSTEM_RESET(); MODEL_RESET(); nb4AcceptNewCarModel();
  nb4RfUpdateTestReset();
  struct Reset {
    ~Reset() {
      simuFatfsSetFaults(0);
      nb4MaintenanceStopUsb();
      nb4FlushSettings();
      storageDirtyMsk = 0;
      setModuleMode(0, MODULE_MODE_NORMAL);
    }
  } reset;
  strAppend(g_eeGeneral.currModelFilename, "drive.yml", LEN_MODEL_FILENAME);
  g_model.nb4RfSettings[0] = g_model.nb4RfSettings[1] = 1;
  g_model.nb4RfSettings[66] = 0x44;
  ASSERT_EQ(writeModelYaml("drive.yml"), nullptr);
  ASSERT_EQ(writeModelYaml("spare.yml"), nullptr);
  const auto spare = readRaw((fatfs.root / "MODELS/spare.yml").string());
  const auto prior = readRaw((fatfs.root / "MODELS/drive.yml").string());
  ASSERT_TRUE(nb4MaintenanceEnable());
  auto request = [] {
    char response[1024]{};
    EXPECT_GT(nb4MaintenanceTestExchange(24, nullptr, 0, response, sizeof(response)), 0u);
    return std::string(response);
  };
  setModuleMode(0, MODULE_MODE_BIND);
  EXPECT_EQ(request(), R"({"error":"binding_active"})");
  EXPECT_FALSE(nb4MaintenanceTestRebootRequested());
  setModuleMode(0, MODULE_MODE_NORMAL);
  g_model.nb4RfSettings[66] = 0x77;
  storageDirtyMsk = 0;
  storageDirty(EE_MODEL);
  simuFatfsSetFaults(0, 0);
  EXPECT_EQ(request(), R"({"error":"settings_not_saved"})");
  EXPECT_FALSE(nb4MaintenanceTestRebootRequested());
  EXPECT_NE(storageDirtyMsk & EE_MODEL, 0);
  EXPECT_EQ(readRaw((fatfs.root / "MODELS/drive.yml").string()), prior);
  simuFatfsSetFaults(0);
  ASSERT_NE(nb4QueueSettings(EE_MODEL) & EE_MODEL, 0);
  g_model.nb4RfSettings[66] = 0x89;
  g_model.nb4HighResolution = 1;
  g_model.nb4UltraFast = 1;
  storageDirty(EE_MODEL | EE_GENERAL);
  ASSERT_EQ(request(), R"({"reboot_update":true})");
  EXPECT_FALSE(nb4SettingsPending());
  EXPECT_EQ(storageDirtyMsk & (EE_MODEL | EE_GENERAL), 0);
  // An edit between the acknowledgement and the reset must also survive.
  g_model.failsafeChannels[0] = -321;
  storageDirty(EE_MODEL);
  const auto expected = g_model;
  EXPECT_TRUE(nb4MaintenanceTestRebootRequested());
  expectCleanRadioYaml();
  MODEL_RESET();
  ASSERT_EQ(readModelYaml("drive.yml", reinterpret_cast<uint8_t*>(&g_model), sizeof(g_model)), nullptr);
  EXPECT_EQ(memcmp(expected.nb4RfSettings, g_model.nb4RfSettings, sizeof(g_model.nb4RfSettings)), 0);
  EXPECT_TRUE(g_model.nb4HighResolution);
  EXPECT_TRUE(g_model.nb4UltraFast);
  EXPECT_EQ(g_model.failsafeChannels[0], -321);
  EXPECT_EQ(readRaw((fatfs.root / "MODELS/spare.yml").string()), spare);
}

TEST(Nb4Compatibility, DeferredSettingsSaveImmutableBytesAndKeepNewEditsAndFailedWrites)
{
  nb4FlushSettings();
  ScopedFatfsRoot fatfs("nb4-deferred-settings");
  std::filesystem::create_directories(fatfs.root / "RADIO");
  std::filesystem::create_directories(fatfs.root / "MODELS");
  SYSTEM_RESET(); MODEL_RESET(); nb4AcceptNewCarModel();
  strAppend(g_eeGeneral.currModelFilename, "model1.yml", LEN_MODEL_FILENAME);
  g_eeGeneral.nb4UiVersion = NB4_UI_VERSION;
  g_eeGeneral.nb4TonesOnly = 0;
  ASSERT_EQ(writeGeneralSettings(), nullptr);
  const auto original = readRaw((fatfs.root / "RADIO/radio.yml").string());
  g_eeGeneral.nb4TonesOnly = 1;
  const auto queued = nb4QueueSettings(EE_GENERAL | EE_MODEL | EE_LABELS);
  EXPECT_EQ(queued, EE_GENERAL | EE_MODEL | EE_LABELS);
  EXPECT_TRUE(nb4SettingsPending());
  EXPECT_EQ(nb4QueueSettings(EE_GENERAL | EE_MODEL | EE_LABELS), 0);
  const auto expectedLabels = modelslist.serialize();
  EXPECT_EQ(readRaw((fatfs.root / "RADIO/radio.yml").string()), original);
  g_eeGeneral.nb4TonesOnly = 0; // a newer edit must not alter the pending snapshot
  storageDirty(EE_GENERAL);
  nb4WritePendingSettings(); nb4PollSettings();
  EXPECT_FALSE(nb4SettingsPending());
  EXPECT_EQ(readRaw((fatfs.root / "MODELS/labels.yml").string()), expectedLabels);
  EXPECT_NE(storageDirtyMsk & EE_GENERAL, 0);
  EXPECT_EQ(readRaw((fatfs.root / "RADIO/radio.yml.previous").string()), original);
  EXPECT_NE(readRaw((fatfs.root / "RADIO/radio.yml").string()).find("nb4TonesOnly: 1"), std::string::npos);
  const auto saved = readRaw((fatfs.root / "RADIO/radio.yml").string());
  EXPECT_EQ(nb4QueueSettings(EE_GENERAL), EE_GENERAL);
  simuFatfsSetFaults(0, 0);
  nb4WritePendingSettings();
  simuFatfsSetFaults(0);
  storageDirtyMsk = 0;
  nb4PollSettings();
  EXPECT_NE(storageDirtyMsk & EE_GENERAL, 0);
  EXPECT_EQ(readRaw((fatfs.root / "RADIO/radio.yml").string()), saved);
  ASSERT_EQ(writeGeneralSettings(), nullptr);
  ASSERT_EQ(loadRadioSettingsYaml(true), nullptr);
  EXPECT_EQ(g_eeGeneral.nb4TonesOnly, 0);
}

TEST(Nb4Compatibility, AudioPreferencePersistsWithoutChangingAdjacentSettings)
{
  ScopedFatfsRoot fatfs("nb4-audio-settings");
  std::filesystem::create_directories(fatfs.root / "RADIO");
  SYSTEM_RESET();
  EXPECT_EQ(g_eeGeneral.nb4TonesOnly, 0);
  g_eeGeneral.nb4UiVersion = NB4_UI_VERSION;
  g_eeGeneral.nb4TonesOnly = 1;
  g_eeGeneral.keyLockEnabled = 1;
  g_eeGeneral.nb4NoAddress = 1;
  g_eeGeneral.pwrOffIfInactive = 7;
  ASSERT_EQ(writeGeneralSettings(), nullptr);
  SYSTEM_RESET();
  ASSERT_EQ(loadRadioSettingsYaml(true), nullptr);
  EXPECT_EQ(g_eeGeneral.nb4TonesOnly, 1);
  EXPECT_EQ(g_eeGeneral.keyLockEnabled, 1);
  EXPECT_EQ(g_eeGeneral.nb4NoAddress, 1);
  EXPECT_EQ(g_eeGeneral.pwrOffIfInactive, 7);
  g_eeGeneral.nb4TonesOnly = 0;
  ASSERT_EQ(writeGeneralSettings(), nullptr);
  SYSTEM_RESET();
  ASSERT_EQ(loadRadioSettingsYaml(true), nullptr);
  EXPECT_EQ(g_eeGeneral.nb4TonesOnly, 0);
}

#if defined(AUDIO)
TEST(Nb4Compatibility, VoiceModePlaysPcmAndTonesModeKeepsAlarmsAndCountdownAudible)
{
  extern uint32_t simuTestNonSilentAudioSamples;
  const auto oldVolume = currentSpeakerVolume;
  {
    ScopedFatfsRoot fatfs("nb4-audio-playback");
    SYSTEM_RESET(); MODEL_RESET();
    memcpy(g_eeGeneral.ttsLanguage, "en", 2);
    const auto dir = fatfs.root / "SOUNDS/en/SYSTEM";
    std::filesystem::create_directories(dir);
    // A short PCM16 mono 8 kHz fixture exercises the installed pack's decoder.
    std::ofstream wav(dir / "telemko.wav", std::ios::binary);
    auto u16 = [&](unsigned v) { wav.put(v & 255); wav.put((v >> 8) & 255); };
    auto u32 = [&](unsigned v) { u16(v & 65535); u16(v >> 16); };
    wav.write("RIFF", 4); u32(36 + 1600); wav.write("WAVEfmt ", 8);
    u32(16); u16(1); u16(1); u32(8000); u32(16000); u16(2); u16(16);
    wav.write("data", 4); u32(1600);
    for (unsigned i = 0; i < 800; ++i) u16(i % 8 < 4 ? 8192 : uint16_t(-8192));
    wav.close();
    referenceSystemAudioFiles();
    currentSpeakerVolume = VOLUME_LEVEL_MAX;
    g_eeGeneral.beepMode = e_mode_all;
    audioQueue.stopAll();
    simuTestNonSilentAudioSamples = 0;
    audioEvent(AU_TELEMETRY_LOST);
    EXPECT_TRUE(audioQueue.isPlaying(ID_PLAY_PROMPT_BASE + AU_TELEMETRY_LOST));
    audioQueue.wakeup();
    EXPECT_GT(simuTestNonSilentAudioSamples, 0u);

    audioQueue.playFile("/SOUNDS/en/SYSTEM/telemko.wav", 0, 42);
    EXPECT_FALSE(audioQueue.pauseFiles());
    audioQueue.wakeup();
    EXPECT_TRUE(audioQueue.pauseFiles());
    EXPECT_FALSE(audioQueue.isPlaying(42));
    audioQueue.playFile("/SOUNDS/en/SYSTEM/telemko.wav", 0, 42);
    EXPECT_FALSE(audioQueue.isPlaying(42));
    audioQueue.resumeFiles();
    audioQueue.playFile("/SOUNDS/en/SYSTEM/telemko.wav", 0, 42);
    EXPECT_TRUE(audioQueue.isPlaying(42));

    audioQueue.stopAll();
    g_eeGeneral.nb4TonesOnly = 1;
    audioQueue.playFile("/SOUNDS/en/SYSTEM/telemko.wav", 0, 42);
    EXPECT_FALSE(audioQueue.isPlaying(42));
    for (const auto event : {AU_TELEMETRY_LOST, AU_TELEMETRY_BACK}) {
      audioQueue.stopAll(); simuTestNonSilentAudioSamples = 0;
      audioEvent(event);
      EXPECT_FALSE(audioQueue.isPlaying(ID_PLAY_PROMPT_BASE + event));
      audioQueue.wakeup();
      EXPECT_GT(simuTestNonSilentAudioSamples, 0u);
    }
    audioQueue.stopAll(); simuTestNonSilentAudioSamples = 0;
    g_model.timers[0].countdownBeep = COUNTDOWN_VOICE;
    audioTimerCountdown(0, 0);
    audioQueue.wakeup();
    EXPECT_GT(simuTestNonSilentAudioSamples, 0u);
    EXPECT_EQ(g_model.timers[0].countdownBeep, COUNTDOWN_VOICE);
    for (unsigned tonesOnly = 0; tonesOnly < 2; ++tonesOnly) {
      audioQueue.stopAll(); simuTestNonSilentAudioSamples = 0;
      g_eeGeneral.nb4TonesOnly = tonesOnly;
      g_eeGeneral.beepMode = e_mode_quiet;
      audioEvent(AU_TELEMETRY_LOST);
      audioTimerCountdown(0, 0);
      audioQueue.wakeup();
      EXPECT_EQ(simuTestNonSilentAudioSamples, 0u);
    }
    audioQueue.stopAll();
  }
  currentSpeakerVolume = oldVolume;
  SYSTEM_RESET();
  referenceSystemAudioFiles();
}
#endif
#endif

TEST(Nb4Compatibility, RealYamlRoundTripPreservesCarSettingsAndRawBackup)
{
  ScopedFatfsRoot fatfs("nb4-real-roundtrip");
  SYSTEM_RESET(); MODEL_RESET(); nb4AcceptNewCarModel();
  g_model.resetScreenData();
  nb4RacingDefaults(g_model.nb4Racing);
  g_model.moduleData[0].type = MODULE_TYPE_FLYSKY_AFHDS3;
  g_model.limitData[7].min = 217;
  g_model.limitData[1].revert = 1;
  g_model.failsafeChannels[1] = -734;
  g_model.nb4Racing.homeTimer = NB4_HOME_TIMER_2;
  g_model.mixData[0].destCh = 7;
  g_model.mixData[0].srcRaw = MIXSRC_FIRST_STICK;
  g_model.flightModeData[0].gvars[0] = 43;
  g_model.setScreenLayoutId(0, "Layout1x1");
  g_model.setScreenLayoutId(1, "Layout2x1");
  const char* filename = "nb4_compat_roundtrip_test.yml";
  char path[256]; getModelPath(path, filename);
  std::string real = simuFatfsGetRealPath(path);
  ASSERT_FALSE(std::filesystem::exists(real));
  std::filesystem::create_directories(std::filesystem::path(real).parent_path());
  ASSERT_EQ(writeModelYaml(filename), nullptr);
  auto original = readRaw(real);
#if !defined(SIMU_DISKIO)
  simuFatfsSetFaults(0, 0); // FatFS can report FR_OK with a short write
  EXPECT_NE(writeModelYaml(filename), nullptr);
  simuFatfsSetFaults(0);
  EXPECT_EQ(readRaw(real), original);
  // Exercise slow metadata/I/O during backup, validation and deserialization.
  simuFatfsSetFaults(2);
  struct ResetFaults { ~ResetFaults() { simuFatfsSetFaults(0); } } resetFaults;
#endif
  auto error = nb4ValidateModelFile(path);
  EXPECT_EQ(error, nullptr);
  EXPECT_FALSE(nb4ModelBlocked());
  EXPECT_EQ(readRaw(real + ".pre-car-ui"), original);
  g_model.limitData[7].min = 0;
  g_model.failsafeChannels[1] = 0;
  ASSERT_EQ(readModelYaml(filename, reinterpret_cast<uint8_t*>(&g_model), sizeof(g_model)), nullptr);
  EXPECT_EQ(g_model.limitData[7].min, 217);
  EXPECT_EQ(g_model.limitData[1].revert, 1);
  EXPECT_EQ(g_model.failsafeChannels[1], -734);
  EXPECT_EQ(g_model.nb4Racing.homeTimer, NB4_HOME_TIMER_2);
  EXPECT_EQ(g_model.mixData[0].destCh, 7);
  EXPECT_EQ(g_model.mixData[0].srcRaw, MIXSRC_FIRST_STICK);
  EXPECT_EQ(g_model.flightModeData[0].gvars[0], 43);
  EXPECT_STREQ(g_model.getScreenLayoutId(0), "Layout1x1");
  EXPECT_STREQ(g_model.getScreenLayoutId(1), "Layout2x1");
  EXPECT_EQ(nb4ValidateModelFile(path), nullptr);
  EXPECT_EQ(readRaw(real + ".pre-car-ui"), original);
  g_model.limitData[7].min = 99;
  EXPECT_EQ(writeModelYaml(filename), nullptr);
  EXPECT_EQ(readRaw(real + ".previous"), original);
  // Power interruption after renaming the old file, before promoting .tmp.
  std::filesystem::remove(real);
  EXPECT_EQ(nb4ValidateModelFile(path), nullptr);
  EXPECT_EQ(readRaw(real), original);
  std::filesystem::remove(real); std::filesystem::remove(real + ".pre-car-ui");
  std::filesystem::remove(real + ".previous");
}

TEST(Nb4Compatibility, IncompatibleModelCannotBeOverwritten)
{
  ScopedFatfsRoot fatfs("nb4-incompatible-model");
  const char* filename = "nb4_compat_blocked_test.yml";
  char path[256]; getModelPath(path, filename);
  std::string real = simuFatfsGetRealPath(path);
  ASSERT_FALSE(std::filesystem::exists(real));
  std::filesystem::create_directories(std::filesystem::path(real).parent_path());
  const char* content = "header:\n  name: Old car\nmixData:\n  0:\n    destCh: 31\n";
  { std::ofstream file(real); file << content; }
  EXPECT_NE(nb4ValidateModelFile(path), nullptr);
  EXPECT_TRUE(nb4ModelBlocked());
  EXPECT_NE(writeModelYaml(filename), nullptr);
  EXPECT_EQ(readRaw(real), content);
  EXPECT_FALSE(std::filesystem::exists(real + ".pre-car-ui"));
  { std::ofstream file(real, std::ios::trunc); }
  EXPECT_NE(nb4ValidateModelFile(path), nullptr);
  EXPECT_TRUE(nb4ModelBlocked());
  EXPECT_NE(writeModelYaml(filename), nullptr);
  EXPECT_EQ(readRaw(real), "");
  std::filesystem::remove(real);
  nb4AcceptNewCarModel();
  EXPECT_FALSE(nb4ModelBlocked());
}

TEST(Nb4Compatibility, AcceptsCarModelsAndNamesThatLookLikeSources)
{
  const char* text = "header:\n  name: FM2\nmoduleData:\n  0:\n    type: TYPE_FLYSKY_AFHDS3\n    channelsStart: 0\n    channelsCount: 8\nflightModeData:\n  0:\n    name: Base\nnb4Racing:\n  version: 2\n  steeringChannel: 0\n  throttleChannel: 1\nmixData:\n  0:\n    destCh: 7\n    srcRaw: ch(0)\n    flightModes: 000000000\n";
  EXPECT_EQ(nb4ValidateModelText(text, strlen(text)), nullptr);
  const char* range = "moduleData:\n  0:\n    channelsStart: 0\n    channelsCount: 2\n";
  EXPECT_EQ(nb4ValidateModelText(range, strlen(range)), nullptr);
}

TEST(Nb4Compatibility, DetectsUnsupportedDataBeforeDeserialization)
{
  const char* files[] = {
    "nb4ScreenVersion: 2\n",
    "moduleData:\n  0:\n    type: TYPE_CROSSFIRE\n",
    "moduleData:\n  0:\n    type: TYPE_FLYSKY_AFHDS3\n    channelsCount: 12\n",
#if defined(RADIO_NB4)
    "moduleData:\n  0:\n    type: TYPE_FLYSKY_AFHDS3\n    channelsCount: 1\n",
#endif
    "moduleData:\n  0:\n    channelsStart: 1\n    channelsCount: 8\n",
    "flightModeData:\n  1:\n    name: Air\n",
    "swashR:\n  type: 1\n",
    "trainerData:\n  mode: 1\n",
    "varioData:\n  source: 1\n",
    "mixData:\n  0:\n    destCh: 8\n",
    "mixData:\n  0:\n    srcRaw: ch(8)\n",
    "mixData:\n  0:\n    flightModes: 010000000\n",
    "nb4Racing:\n  steeringChannel: 12\n",
    "nb4Racing:\n  version: 4\n",
    "limitData:\n  31:\n    name: Extra\n"
    ,"usbJoystickCh:\n  8:\n    mode: CH_AXIS\n"
    ,"mixData:\n  0:\n    destCh: -1\n"
    ,"moduleData:\n  0:\n    channelsStart: 1\n"
    ,"customFn:\n  0:\n    func: OVERRIDE_CHANNEL\n    def: 8,-100,1\n"
    ,"customFn:\n  0:\n    def: -1,-100,1\n    func: OVERRIDE_CHANNEL\n"
  };
  for (auto text : files) EXPECT_NE(nb4ValidateModelText(text, strlen(text)), nullptr);
}

TEST(Nb4Compatibility, HomeMigrationBacksUpHiddenScreenAndNeverChangesOtherScreens)
{
  nb4FlushSettings();
  ScopedFatfsRoot fatfs("nb4-home-migration");
  std::filesystem::create_directories(fatfs.root / "MODELS");
  SYSTEM_RESET(); MODEL_RESET(); nb4AcceptNewCarModel();
  g_model.resetScreenData();
  g_model.setScreenLayoutId(0, "Layout1x1");
  g_model.getScreenLayoutData(0)->setWidgetName(0, "Value");
  g_model.setScreenLayoutId(1, "Layout2x1");
  g_model.getScreenLayoutData(1)->setWidgetName(1, "NB4Battery");
  g_model.limitData[0].min = 321;
  ASSERT_EQ(writeModelYaml("old.yml"), nullptr);
  const auto original = readRaw((fatfs.root / "MODELS/old.yml").string());
  simuFatfsSetFaults(0, 0);
  EXPECT_FALSE(nb4MigrateHome("/MODELS/old.yml"));
  simuFatfsSetFaults(0);
  EXPECT_EQ(g_model.nb4ScreenVersion, 0);
  EXPECT_STREQ(g_model.getScreenLayoutId(0), "Layout1x1");
  EXPECT_FALSE(std::filesystem::exists(fatfs.root / "MODELS/old.yml.pre-apextx-home"));

  {
    std::ofstream conflicting(fatfs.root / "MODELS/old.yml.pre-apextx-home");
    conflicting << "unrelated backup";
  }
  EXPECT_FALSE(nb4MigrateHome("/MODELS/old.yml"));
  EXPECT_EQ(g_model.nb4ScreenVersion, 0);
  std::filesystem::remove(fatfs.root / "MODELS/old.yml.pre-apextx-home");

  simuFatfsSetRenameFault(1);
  EXPECT_FALSE(nb4MigrateHome("/MODELS/old.yml"));
  simuFatfsSetRenameFault(0);
  EXPECT_EQ(g_model.nb4ScreenVersion, 0);
  EXPECT_TRUE(nb4MigrateHome("/MODELS/old.yml"));
  EXPECT_EQ(readRaw((fatfs.root / "MODELS/old.yml.pre-apextx-home").string()), original);
  EXPECT_EQ(g_model.nb4ScreenVersion, 1);
  EXPECT_STREQ(g_model.getScreenLayoutId(0), "ApexTXRacing");
  EXPECT_STREQ(g_model.getScreenLayoutData(0)->getWidgetName(0), "ApexSteering");
  EXPECT_STREQ(g_model.getScreenLayoutId(1), "Layout2x1");
  EXPECT_STREQ(g_model.getScreenLayoutData(1)->getWidgetName(1), "NB4Battery");
  EXPECT_EQ(g_model.limitData[0].min, 321);

  // Reopening a migrated model must retain customized/empty zones.
  g_model.getScreenLayoutData(0)->clearZone(1);
  ASSERT_EQ(writeModelYaml("old.yml"), nullptr);
  MODEL_RESET(); g_model.resetScreenData();
  ASSERT_EQ(readModelYaml("old.yml", reinterpret_cast<uint8_t*>(&g_model), sizeof(g_model)), nullptr);
  EXPECT_TRUE(nb4MigrateHome("/MODELS/old.yml"));
  EXPECT_FALSE(g_model.getScreenLayoutData(0)->hasWidget(1));
  EXPECT_STREQ(g_model.getScreenLayoutId(1), "Layout2x1");
  EXPECT_EQ(readRaw((fatfs.root / "MODELS/old.yml.pre-apextx-home").string()), original);
}

TEST(Nb4Compatibility, QuickAccessPersistsStableIdsOrderEmptySlotsAndLegacyPreferences)
{
  nb4FlushSettings();
  ScopedFatfsRoot fatfs("nb4-quick-roundtrip");
  std::filesystem::create_directories(fatfs.root / "RADIO");
  SYSTEM_RESET();
  g_eeGeneral.nb4UiVersion = NB4_UI_VERSION;
  g_eeGeneral.nb4Cards[0] = 17;
  nb4QuickAccessReset();
  ASSERT_TRUE(nb4QuickAccessSet(2, 0));
  const auto original0 = g_eeGeneral.nb4QuickAccess[0];
  const auto original1 = g_eeGeneral.nb4QuickAccess[1];
  nb4QuickAccessMove(0, 1);
  ASSERT_EQ(writeGeneralSettings(), nullptr);
  SYSTEM_RESET();
  ASSERT_EQ(loadRadioSettingsYaml(true), nullptr);
  nb4QuickAccessNormalize();
  EXPECT_EQ(g_eeGeneral.nb4QuickAccessVersion, 2);
  EXPECT_EQ(g_eeGeneral.nb4QuickAccess[0], original1);
  EXPECT_EQ(g_eeGeneral.nb4QuickAccess[1], original0);
  EXPECT_EQ(g_eeGeneral.nb4QuickAccess[2], 0u);
  EXPECT_EQ(g_eeGeneral.nb4Cards[0], 17);
}

TEST(Nb4Compatibility, FavoriteOverridesStayWithTheirModel)
{
  nb4FlushSettings();
  ScopedFatfsRoot fatfs("nb4-favorites-roundtrip");
  std::filesystem::create_directories(fatfs.root / "MODELS");
  SYSTEM_RESET();
  nb4QuickAccessReset();
  const auto radioFirst = nb4QuickAccessId(0, false);
  const auto radioSecond = nb4QuickAccessId(1, false);
  ASSERT_TRUE(radioFirst && radioSecond);

  ASSERT_TRUE(nb4QuickAccessSet(0, 0, true));
  EXPECT_FALSE(nb4QuickAccessInherited(0));
  ASSERT_TRUE(nb4QuickAccessSet(1, radioFirst, true));
  ASSERT_EQ(writeModelYaml("first.yml"), nullptr);

  MODEL_RESET();
  ASSERT_EQ(writeModelYaml("second.yml"), nullptr);
  ASSERT_EQ(readModelYaml("first.yml", reinterpret_cast<uint8_t*>(&g_model), sizeof(g_model)), nullptr);
  EXPECT_FALSE(nb4QuickAccessInherited(0));
  EXPECT_EQ(nb4QuickAccessId(0, true), 0u);
  EXPECT_EQ(nb4QuickAccessId(1, true), radioFirst);

  MODEL_RESET();
  ASSERT_EQ(readModelYaml("second.yml", reinterpret_cast<uint8_t*>(&g_model), sizeof(g_model)), nullptr);
  EXPECT_TRUE(nb4QuickAccessInherited(0));
  EXPECT_TRUE(nb4QuickAccessInherited(1));
  EXPECT_EQ(nb4QuickAccessId(0, true), radioFirst);
  EXPECT_EQ(nb4QuickAccessId(1, true), radioSecond);
}

TEST(Nb4Compatibility, UsbPreferenceAndLuaDataStayWithTheirCar)
{
  nb4FlushSettings();
  ScopedFatfsRoot fatfs("nb4-car-user-data");
  std::filesystem::create_directories(fatfs.root / "MODELS");
  SYSTEM_RESET();
  g_model.usbMode = USBMODE_JOYSTICK;
  g_model.nb4OutputSources[0].maximum = MIXSRC_FIRST_GVAR;
  ASSERT_TRUE(g_model.setUserData("Telemetry|warning", int32_t(370)));
  ASSERT_TRUE(g_model.setUserData("Timing|label", "A\0B", 3));
  ASSERT_FALSE(g_model.setUserData("Timing|oversized", std::string(256, 'x').c_str()));
  ASSERT_EQ(writeModelYaml("first.yml"), nullptr);

  MODEL_RESET();
  ASSERT_EQ(g_model.usbMode, USBMODE_GLOBAL);
  g_model.usbMode = USBMODE_STORAGE;
  ASSERT_TRUE(g_model.setUserData("Telemetry|warning", int32_t(420)));
  ASSERT_EQ(writeModelYaml("second.yml"), nullptr);

  ASSERT_EQ(readModelYaml("first.yml", reinterpret_cast<uint8_t*>(&g_model), sizeof(g_model)), nullptr);
  EXPECT_EQ(g_model.usbMode, USBMODE_JOYSTICK);
  EXPECT_EQ(g_model.nb4OutputSources[0].maximum, MIXSRC_FIRST_GVAR);
  ASSERT_NE(g_model.getUserData("Telemetry|warning"), nullptr);
  EXPECT_EQ(g_model.getUserData("Telemetry|warning")->value, "370");
  ASSERT_NE(g_model.getUserData("Timing|label"), nullptr);
  EXPECT_EQ(g_model.getUserData("Timing|label")->value, std::string("A\0B", 3));
  PartialModel header{};
  ASSERT_EQ(readModelYaml("second.yml", reinterpret_cast<uint8_t*>(&header), sizeof(header)), nullptr);
  EXPECT_EQ(g_model.getUserDataCount(), 2);

  ASSERT_EQ(readModelYaml("second.yml", reinterpret_cast<uint8_t*>(&g_model), sizeof(g_model)), nullptr);
  EXPECT_EQ(g_model.usbMode, USBMODE_STORAGE);
  EXPECT_EQ(g_model.nb4OutputSources[0].maximum, MIXSRC_NONE);
  EXPECT_EQ(g_model.getUserData("Timing|label"), nullptr);
  ASSERT_NE(g_model.getUserData("Telemetry|warning"), nullptr);
  EXPECT_EQ(g_model.getUserData("Telemetry|warning")->value, "420");
}

TEST(Nb4Compatibility, DynamicOutputLimitsAreOptInAndPreserveSafeFallbacks)
{
  SYSTEM_RESET();
  const int32_t full = RESX * 256;
  EXPECT_EQ(applyLimits(0, -full), -RESX);
  EXPECT_EQ(applyLimits(0, full), RESX);

  GVAR_VALUE(0, 0) = 60;
  g_model.nb4OutputSources[0].minimum = -MIXSRC_FIRST_GVAR;
  g_model.nb4OutputSources[0].maximum = MIXSRC_FIRST_GVAR;
  EXPECT_EQ(nb4ResolveOutputLimits(0).minimum, -600);
  EXPECT_EQ(nb4ResolveOutputLimits(0).maximum, 600);
  EXPECT_EQ(applyLimits(0, full), calc1000toRESX(600));
  EXPECT_EQ(applyLimits(1, full), RESX);

  g_model.nb4OutputSources[0].maximum = MIXSRC_FIRST_CH;
  EXPECT_EQ(applyLimits(0, full), RESX);
  g_model.nb4OutputSources[0].maximum = MIXSRC_FIRST_GVAR;
  GVAR_VALUE(0, 0) = 130;
  EXPECT_EQ(applyLimits(0, full), RESX);
}

TEST(Nb4CarState, SeparatesDrivingCommandFromReversedServoOutput)
{
  SYSTEM_RESET();
  nb4RacingDefaults(g_model.nb4Racing);
  g_model.mixData[0].destCh = 1;
  g_model.mixData[0].srcRaw = MIXSRC_FIRST_STICK + 1;
  channelOutputs[1] = RESX / 2;
  ex_chans[1] = -RESX / 2;
  const auto& state = nb4ReadCarState();
  EXPECT_EQ(state.channels[1].command.value, -50);
  EXPECT_EQ(state.channels[1].output.value, 50);
  EXPECT_EQ(state.channels[0].output.validity, Nb4Validity::Absent);
  EXPECT_EQ(state.channels[2].output.validity, Nb4Validity::Absent);
  EXPECT_EQ(state.timer.validity, Nb4Validity::Absent);
}
#endif
