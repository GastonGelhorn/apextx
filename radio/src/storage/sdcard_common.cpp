/*
 * Copyright (C) EdgeTX
 *
 * Based on code named
 *   opentx - https://github.com/opentx/opentx
 *   th9x - http://code.google.com/p/th9x
 *   er9x - http://code.google.com/p/er9x
 *   gruvin9x - http://code.google.com/p/gruvin9x
 *
 * License GPLv2: http://www.gnu.org/licenses/gpl-2.0.html
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */

#include "edgetx.h"
#if defined(RADIO_NB4)
#include "nb4_audio_identity.h"
#endif
#include "storage.h"
#include "sdcard_common.h"
#include "sdcard_yaml.h"
#include "modelslist.h"
#include "model_init.h"
#include "nb4_model_compat.h"
#include "nb4_history.h"
#if defined(RADIO_NB4)
#include "nb4_rf_update.h"
#endif
#if defined(RADIO_NB4_FAMILY)
#include "nb4_home.h"
#endif
#include "tasks/mixer_task.h"

#include "hal/abnormal_reboot.h"

#if defined(COLORLCD)
  #include "theme_manager.h"
#endif

void getModelPath(char * path, const char * filename, const char* pathName)
{
  unsigned int len = strlen(pathName);
  strcpy(path, pathName);
  path[len] = '/';
  strcpy(&path[len + 1], filename);
}

#if defined(STORAGE_MODELSLIST)
static void forceSave()
{
  storageDirty(EE_GENERAL);
  storageDirty(EE_MODEL);
  storageCheck(true);
}
#endif

static void storageFormat()
{
  sdCheckAndCreateDirectory(RADIO_PATH);
  sdCheckAndCreateDirectory(MODELS_PATH);
  generalDefault();
  setModelDefaults();
}

#if defined(__wasm__)
extern bool simuCreateDefaultSettings;
#endif

static void storageEraseAll(bool showWarning = true)
{
  TRACE("storageEraseAll");

#if defined(COLORLCD)
  // the theme has not been loaded before
  ThemePersistance::instance()->loadDefaultTheme();
#endif

  // Init backlight mode before entering alert screens
  requiredBacklightBright = BACKLIGHT_FORCED_ON;

#if defined(PCBHORUS)
  g_eeGeneral.blOffBright = 20;
#endif

  if (showWarning) {
    ALERT(STR_STORAGE_WARNING, STR_BAD_RADIO_DATA, AU_BAD_RADIODATA);
    RAISE_ALERT(STR_STORAGE_WARNING, STR_STORAGE_FORMAT, STR_PRESS_ANY_KEY_TO_SKIP, AU_NONE);
  }

  storageFormat();
  if (!showWarning) g_eeGeneral.chkSum = evalChkSum();
  // setModelDefaults() marks the model dirty. Only write it to a new file.
#if defined(STORAGE_MODELSLIST)
  char path[sizeof(MODELS_PATH) + LEN_MODEL_FILENAME + 1];
  getModelPath(path, g_eeGeneral.currModelFilename, MODELS_PATH);
  FILINFO info;
  const bool modelMissing = f_stat(path, &info) == FR_NO_FILE;
#else
  const bool modelMissing = !modelExists(g_eeGeneral.currModel);
#endif
  if (modelMissing) {
#if defined(RADIO_NB4_FAMILY)
    nb4AcceptNewCarModel();
#endif
    storageDirty(EE_MODEL);
  } else {
    storageDirtyMsk &= ~EE_MODEL;
  }
  storageDirty(EE_GENERAL);
  storageCheck(true);
}

void storageCheck(bool immediately)
{
  // Don't write anything to SD card if in EM
  if (UNEXPECTED_SHUTDOWN()) return;

#if defined(RADIO_NB4_FAMILY)
  if (!immediately && nb4StorageStarted()) {
    // Remove only the edits being sampled. A trim/function can mark a newer
    // edit during serialization; that mark must survive until the next save.
    const auto pending = __atomic_exchange_n(&storageDirtyMsk, 0, __ATOMIC_RELAXED);
    const auto queued = nb4QueueSettings(pending);
    __atomic_fetch_or(&storageDirtyMsk, uint8_t(pending & ~queued), __ATOMIC_RELAXED);
    return;
  }
  nb4FlushSettings();
#endif

  static constexpr uint8_t retryLimit = 10;

  static uint8_t retryRadioCount = 0;
  if (storageDirtyMsk & EE_GENERAL) {
    if (retryRadioCount < retryLimit) {
      TRACE("SD card write radio settings");
      const char * error = writeGeneralSettings();
      if (error) {
        TRACE("writeGeneralSettings error=%s", error);
        retryRadioCount += 1;
      } else {
        storageDirtyMsk &= ~EE_GENERAL;
        retryRadioCount = 0;
      }
    } else {
      // Reset timeout to next check
      storageDirtyTime10ms = get_tmr10ms();
      retryRadioCount = retryLimit / 2; // Retry again after timeout; but fewer times
      // TODO: provide some mechanism to alert user that SD card has serious error
    }
  }

#if defined(STORAGE_MODELSLIST)
  static uint8_t retryLabelsCount = 0;
  if (storageDirtyMsk & EE_LABELS) {
    if (retryLabelsCount < retryLimit) {
      TRACE("SD card write labels");
      const char * error = modelslist.save();
      if (error) {
        TRACE("writeLabels error=%s", error);
        retryLabelsCount += 1;
      } else {
        storageDirtyMsk &= ~EE_LABELS;
        retryLabelsCount = 0;
      }
    } else {
      // Reset timeout to next check
      storageDirtyTime10ms = get_tmr10ms();
      retryLabelsCount = retryLimit / 2; // Retry again after timeout; but fewer times
      // TODO: provide some mechanism to alert user that SD card has serious error
    }
  }
#endif

  static uint8_t retryModelCount = 0;
  if (storageDirtyMsk & EE_MODEL) {
    if (retryModelCount < retryLimit) {
      TRACE("SD card write model settings");
      const char * error = writeModel();
#if defined(STORAGE_MODELSLIST)
      modelslist.updateCurrentModelCell();
#endif
      if (error) {
        TRACE("writeModel error=%s", error);
        retryModelCount += 1;
      } else {
        storageDirtyMsk &= ~EE_MODEL;
        retryModelCount = 0;
      }
    } else {
      // Reset timeout to next check
      storageDirtyTime10ms = get_tmr10ms();
      retryModelCount = retryLimit / 2; // Retry again after timeout; but fewer times
      // TODO: provide some mechanism to alert user that SD card has serious error
    }
  }
}

#if defined(STORAGE_MODELSLIST)
const char * createModel(const char* name)
{
  preModelLoad();

  char filename[LEN_MODEL_FILENAME+1];
  memset(filename, 0, sizeof(filename));
  strcpy(filename, MODEL_FILENAME_PATTERN);

  int index = findNextFileIndex(filename, LEN_MODEL_FILENAME, MODELS_PATH);
  if (index > 0) {
    setModelDefaults(index);
    if (name) strncpy(g_model.header.name, name, LEN_MODEL_NAME);
    memcpy(g_eeGeneral.currModelFilename, filename, sizeof(g_eeGeneral.currModelFilename));
#if defined(RADIO_NB4_FAMILY)
    nb4AcceptNewCarModel();
#endif
    if (!name) forceSave();
  }

  postModelLoad(false);

  if (index > 0 && name) {
    // A named car has its final name and default layout before its first save.
    modelslist.updateCurrentModelCell();
    forceSave();
  }

  return g_eeGeneral.currModelFilename;
}
#endif

const char* loadModel(const char* filename, bool alarms, const char* filePath)
{
#if defined(RADIO_NB4)
  if (nb4RfUpdateDrivingLocked()) return STR_NB4_NOT_AVAILABLE_WITH_THE_CURRENT_RADIO;
#endif
  preModelLoad();

#if defined(RADIO_NB4_FAMILY)
  char checkedPath[256];
  getModelPath(checkedPath, filename, filePath);
  auto compatibilityError = nb4ValidateModelFile(checkedPath);
  if (compatibilityError && nb4ModelBlocked()) {
    TRACE("Model compatibility: %s", nb4ModelCompatibilityIssue());
    // Keep original data on disk and the existing model in RAM. RF remains
    // inhibited by getRequiredProtocol until a compatible model is loaded.
    storageDirtyMsk &= ~EE_MODEL;
    if (mixerTaskStarted()) pulsesStart();
    return compatibilityError;
  }
#endif
  const char* error = readModel(filename, (uint8_t*)&g_model, sizeof(g_model), filePath);
  if (error) {
    TRACE("loadModel error=%s", error);

    // just get some clean memory state in "g_model"
    // so the mixer can run safely
    memset(&g_model, 0, sizeof(g_model));
    applyDefaultTemplate();

    storageCheck(true);
  }

#if defined(RADIO_NB4_FAMILY)
  if (!error) nb4MigrateHome(checkedPath);
#endif
  postModelLoad(error ? false : alarms);
  return error;
}

void storageReadAll()
{
  TRACE("storageReadAll");

  memset(&g_eeGeneral, 0, sizeof(g_eeGeneral));

#if defined(STORAGE_MODELSLIST)
  // Wipe models list in case
  // it's being reloaded after USB connection
  modelslist.clear();
#endif

  // Some radio defaults overriden by config loading:
  // - screens disabled by default:
  g_eeGeneral.modelCustomScriptsDisabled = true;
  
  if (loadRadioSettings() != nullptr) {
#if defined(__wasm__)
    storageEraseAll(!simuCreateDefaultSettings);
#else
    storageEraseAll();
#endif
  }
#if defined(__wasm__)
  simuCreateDefaultSettings = false;
#endif
#if !defined(STORAGE_MODELSLIST)
  loadModelHeaders();
#endif

  if (g_eeGeneral.uiLanguage[0] == 0)
    generalDefaultUILanguage();
#if defined(RADIO_NB4)
  nb4AudioIdentityLoad();
#endif
  currentLanguagePackIdx = getLanguageId(g_eeGeneral.ttsLanguage);
  currentLanguagePack = languagePacks[currentLanguagePackIdx];
#if defined(ALL_LANGS)
  uint8_t uiLangIdx = getLanguageId(g_eeGeneral.uiLanguage);
  currentLangStrings = langStrings[uiLangIdx];
  extern void setLanguageFont(int n);
  setLanguageFont(uiLangIdx);
#endif

#if defined(STORAGE_MODELSLIST)
  // and reload the list
  modelslist.load();

  // Current model filename is empty...
  // Let's fix it!
  if (strlen(g_eeGeneral.currModelFilename) == 0) {

    // sizeof(currModelFilename) == LEN_MODEL_FILENAME + 1
    // make sure it is terminated (see doc for strncpy())
    strncpy(g_eeGeneral.currModelFilename, DEFAULT_MODEL_FILENAME, LEN_MODEL_FILENAME);
    g_eeGeneral.currModelFilename[LEN_MODEL_FILENAME] = '\0';

    storageDirty(EE_GENERAL);
    storageCheck(true);
  }

  if (loadModel(g_eeGeneral.currModelFilename, false) != nullptr) {
    TRACE("No current model or SD card error");
  }
#else
  if (loadModel(g_eeGeneral.currModel, false) != nullptr) {
    TRACE("No current model or SD card error");
  }
#endif
}

#if !defined(COLORLCD)
void checkModelIdUnique(uint8_t index, uint8_t module)
{
  //TODO
}
#endif
