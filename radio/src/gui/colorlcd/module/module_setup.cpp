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

#include "module_setup.h"
#if defined(RADIO_NB4)
#include "targets/pl18/nb4_rf_controller.h"
#include "nb4_rf_update.h"
#include "tasks/mixer_task.h"
#endif
#if defined(RADIO_NB4_FAMILY) && defined(AFHDS3)
#include "dialog.h"
#include "pulses/afhds3.h"
#include "mainview/nb4_help.h"
#include "nb4_routes.h"
#endif

#include "bind_menu_d16.h"
#include "button.h"
#include "channel_range.h"
#include "choice.h"
#include "custom_failsafe.h"
#include "form.h"
#include "mixer_scheduler.h"
#include "edgetx.h"
#include "ppm_settings.h"
#include "storage/modelslist.h"
#include "etx_lv_theme.h"
#include "os/sleep.h"

#if defined(EXTERNAL_ANTENNA)
#include "ext_antenna_settings.h"
#endif

#if defined(PXX2)
#include "access_settings.h"
#endif

#if defined(CROSSFIRE)
#include "crossfire_settings.h"
#include "telemetry/crossfire.h"
#endif

#if defined(AFHDS2)
#include "afhds2a_settings.h"
#endif

#if defined(AFHDS3)
#include "afhds3_settings.h"
#endif

#if defined(AFHDS2)
#include "pulses/flysky.h"
#endif

#if defined(MULTIMODULE)
#include "io/multi_protolist.h"
#include "mpm_settings.h"
#include "multi_rfprotos.h"
#endif

#if defined(DSMP)
#include "dsmp_settings.h"
#endif

#define SET_DIRTY() storageDirty(EE_MODEL)

#define ETX_STATE_UNIQUE_ID_WARN LV_STATE_USER_1

static const lv_coord_t col_dsc[] = {LV_GRID_FR(1), LV_GRID_FR(2),
                                     LV_GRID_TEMPLATE_LAST};

struct FailsafeChoice : public Window {
  FailsafeChoice(Window* parent, uint8_t moduleIdx) :
      Window(parent, rect_t{}), moduleIdx(moduleIdx)
  {
    padAll(PAD_TINY);
    setFlexLayout(LV_FLEX_FLOW_ROW, PAD_SMALL, LV_SIZE_CONTENT);

    auto md = &g_model.moduleData[moduleIdx];
    new Choice(this, rect_t{}, STR_VFAILSAFE, 0, FAILSAFE_LAST,
              GET_DEFAULT(md->failsafeMode), [=](int32_t newValue) {
                md->failsafeMode = newValue;
                optsBtn->show(newValue == FAILSAFE_CUSTOM);
                SET_DIRTY();
              });

    optsBtn = new TextButton(this, rect_t{}, STR_SET, [=]() -> uint8_t {
      new FailSafePage(moduleIdx);
      return 0;
    });
    optsBtn->show(md->failsafeMode == FAILSAFE_CUSTOM);
  }

  void update() const
  {
    optsBtn->show(g_model.moduleData[moduleIdx].failsafeMode == FAILSAFE_CUSTOM);
  }

 private:
  uint8_t moduleIdx;
  TextButton* optsBtn;
};

#if defined(RADIO_NB4_FAMILY) && defined(AFHDS3)
// The NB4 progress bar counts completed bind stages, never UART packets or
// elapsed time. Only receiver data plus a confirmed link complete two-way bind.
class Nb4BindDialog : public BaseDialog
{
 public:
  Nb4BindDialog(uint8_t moduleIdx, std::function<void()> onDone) :
      BaseDialog(STR_NB4_BIND_RECEIVER, false),
      moduleIdx(moduleIdx),
      onDone(std::move(onDone))
  {
    // Explicit width lets instructions wrap in both screen orientations.
#if defined(RADIO_NB4)
    new DynamicText(form, rect_t{0, 0, LV_PCT(100), 0}, [moduleIdx]() {
      using afhds3::BindPhase;
      const char* title = "";
      switch (afhds3::getBindPhase(moduleIdx)) {
        case BindPhase::Preparing: title = STR_NB4_1_3_PREPARING_RADIO; break;
        case BindPhase::Searching: title = STR_NB4_2_3_SEARCHING_FOR_RECEIVER; break;
        case BindPhase::Confirming: title = STR_NB4_3_3_CONFIRMING_CONNECTION; break;
        // Mini-Z reports nothing back, so there is no step the radio can count.
        case BindPhase::ManualFinish: title = afhds3::nb4MiniZSelected()
            ? STR_NB4_MINIZ_BIND_TITLE : STR_NB4_3_3_FINISH_BINDING; break;
        case BindPhase::Connected: title = STR_NB4_RECEIVER_CONNECTED; break;
        case BindPhase::Failed: title = STR_NB4_BINDING_NOT_COMPLETED; break;
      }
      return std::string(title);
    }, COLOR_THEME_PRIMARY1_INDEX, FONT(BOLD) | CENTERED);

    progress = lv_bar_create(form->getLvObj());
    lv_obj_set_size(progress, LV_PCT(100), 8);
    lv_obj_set_style_border_width(progress, 0, 0);
    lv_obj_set_style_anim_time(progress, 0, 0);
    etx_solid_bg(progress, COLOR_THEME_SECONDARY2_INDEX);
    etx_solid_bg(progress, COLOR_THEME_FOCUS_INDEX, LV_PART_INDICATOR);
    lv_bar_set_range(progress, 0, 3);
    lv_bar_set_value(progress, 0, LV_ANIM_OFF);
    if (afhds3::nb4MiniZSelected()) lv_obj_add_flag(progress, LV_OBJ_FLAG_HIDDEN);

    new DynamicText(form, rect_t{0, 0, LV_PCT(100), 0}, [this, moduleIdx]() {
      using afhds3::BindPhase;
      const char* text = "";
      switch (afhds3::getBindPhase(moduleIdx)) {
        case BindPhase::Preparing:
          text = STR_NB4_PREPARING_COMMUNICATION_WITH_THE_RECEIVE; break;
        case BindPhase::Searching:
          text = STR_NB4_POWER_THE_RECEIVER_WHILE_HOLDING_ITS; break;
        case BindPhase::Confirming:
          text = staged ? STR_NB4_DRIVE_CONFIRMING
                        : STR_NB4_RECEIVER_SAVED_WAITING_FOR_CONNECTION_CO;
          break;
        case BindPhase::ManualFinish:
          text = afhds3::nb4MiniZSelected() ? STR_NB4_MINIZ_BIND_HINT
                                            : STR_NB4_ONE_WAY_PRESS_FINISH_WHEN_THE;
          break;
        case BindPhase::Connected:
          text = staged ? STR_NB4_RF_SAVING_RECEIVER
                        : STR_NB4_CONNECTION_CONFIRMED_AND_SAVED_IN_THIS;
          break;
        case BindPhase::Failed: {
          char msg[64] = "";
          getModuleStatusString(moduleIdx, msg);
          return std::string(msg) + STR_NB4_CLOSE_AND_BIND_AGAIN;
        }
      }
      return std::string(text);
    }, COLOR_THEME_PRIMARY3_INDEX, CENTERED);
#else
    new StaticText(form, rect_t{0, 0, LV_PCT(100), 0},
                   STR_NB4_POWER_THE_RECEIVER_WHILE_HOLDING_ITS,
                   COLOR_THEME_PRIMARY1_INDEX, CENTERED);
    new StaticText(form, rect_t{0, 0, LV_PCT(100), 0}, STR_NB4_STATUS,
                   COLOR_THEME_PRIMARY3_INDEX, CENTERED);
    new DynamicText(form, rect_t{0, 0, LV_PCT(100), 0}, [moduleIdx]() {
      char msg[64] = "";
      getModuleStatusString(moduleIdx, msg);
      return std::string(msg);
    }, COLOR_THEME_PRIMARY1_INDEX, FONT(BOLD) | CENTERED);
    if (!g_model.moduleData[moduleIdx].afhds3.telemetry)
      new StaticText(form, rect_t{0, 0, LV_PCT(100), 0},
                     STR_NB4_ONE_WAY_FINISH_WHEN_THE_LED,
                     COLOR_THEME_PRIMARY3_INDEX, CENTERED);
#endif
    bool manual = !g_model.moduleData[moduleIdx].afhds3.telemetry;
#if defined(RADIO_NB4)
    manual = (manual || afhds3::nb4MiniZSelected()) && !staged;
#endif
    action = new TextButton(form, rect_t{0, 0, LV_PCT(100), 0},
                            manual ? STR_NB4_FINISH : STR_NB4_CANCEL, [this]() {
      // A one-way receiver has no link confirmation. Only an explicit
      // Finish after learning its identity can commit the new record.
#if defined(RADIO_NB4)
      close(staged &&
            lastPhase == afhds3::BindPhase::ManualFinish);
#else
      close(false);
#endif
      return 0;
    });
  }

  void onCancel() override { close(false); }

  void checkEvents() override
  {
    BaseDialog::checkEvents();
    if (deleted()) return;

#if defined(RADIO_NB4)
    const auto phase = afhds3::getBindPhase(moduleIdx);
    if (phase != lastPhase) {
      using afhds3::BindPhase;
      if (staged)
        action->setText(phase == BindPhase::ManualFinish ? STR_NB4_FINISH : STR_NB4_CANCEL);
      if (phase != BindPhase::Failed) {
        const int completed = phase == BindPhase::Connected ? 3 :
          (phase == BindPhase::Confirming || phase == BindPhase::ManualFinish) ? 2 :
          phase == BindPhase::Searching ? 1 : 0;
        lv_bar_set_value(progress, completed, LV_ANIM_OFF);
      }
      etx_bg_color(progress, phase == BindPhase::Failed ? COLOR_THEME_WARNING_INDEX :
                   phase == BindPhase::Connected ? COLOR_THEME_EDIT_INDEX : COLOR_THEME_FOCUS_INDEX,
                   LV_PART_INDICATOR);
      lastPhase = phase;
    }
    const bool connected = phase == afhds3::BindPhase::Connected;
#else
    const bool connected = afhds3::isConnected(moduleIdx);
#endif
    if (connected) {
      // Require a continuous link throughout the confirmation screen.
      // Closing early discards a staged replacement.
      if (!connectedShown) {
        connectedShown = true;
        connectedSince = get_tmr10ms();
      }
      else if ((tmr10ms_t)(get_tmr10ms() - connectedSince) > 80) close(true);
    } else {
      connectedShown = false;
    }
  }

 private:
  uint8_t moduleIdx;
  std::function<void()> onDone;
  TextButton* action = nullptr;
  tmr10ms_t connectedSince = 0;
  bool connectedShown = false;
#if defined(RADIO_NB4)
  const bool staged = afhds3::nb4ReplacingReceiver();
  lv_obj_t* progress = nullptr;
  afhds3::BindPhase lastPhase = afhds3::BindPhase::Preparing;
#endif

  void close(bool bound)
  {

#if defined(RADIO_NB4)
    if (staged) {
      mixerTaskLock();
      bound = afhds3::nb4FinishBind(bound);
      mixerTaskUnlock();
    } else
#endif
    if (moduleState[moduleIdx].mode == MODULE_MODE_BIND)
      moduleState[moduleIdx].mode = MODULE_MODE_NORMAL;
    if (bound) AUDIO_PLAY(AU_SPECIAL_SOUND_CHEEP);
    if (onDone) onDone();
    deleteLater();
  }
};
#endif

class ModuleWindow : public Window
{
 public:
  ModuleWindow(Window* parent, uint8_t moduleIdx) :
      Window(parent, rect_t{}), moduleIdx(moduleIdx)
  {
    setFlexLayout();
    updateModule();
    lv_obj_add_event_cb(lvobj, ModuleWindow::mw_refresh_cb, LV_EVENT_REFRESH, this);
  }

  void updateModule()
  {
    FlexGridLayout grid(col_dsc, PAD_TINY);
    clear();

    modOpts = nullptr;
    chRange = nullptr;
    rxID = nullptr;
    idUnique = nullptr;
    bindButton = nullptr;
    rangeButton = nullptr;
    registerButton = nullptr;
    fsLine = nullptr;
    fsChoice = nullptr;
    rfPower = nullptr;

    // Module parameters
    ModuleData* md = &g_model.moduleData[moduleIdx];

    if (md->type == MODULE_TYPE_NONE) {
      return;
    }
  #if defined(CROSSFIRE)
    else if (isModuleCrossfire(moduleIdx)) {
      modOpts = new CrossfireSettings(this, grid, moduleIdx);
    }
  #endif
  #if defined(AFHDS2)
    else if (isModuleAFHDS2A(moduleIdx)) {
      modOpts = new AFHDS2ASettings(this, grid, moduleIdx);
    }
  #endif
  #if defined(AFHDS3)
    else if (isModuleAFHDS3(moduleIdx)) {
      modOpts = new AFHDS3Settings(this, grid, moduleIdx);
    }
  #endif
  #if defined(MULTIMODULE)
    else if (isModuleMultimodule(moduleIdx)) {
      modOpts = new MultimoduleSettings(this, grid, moduleIdx);
    }
  #endif
  #if defined(DSMP)
    else if (isModuleDSMP(moduleIdx)) {
      modOpts = new DSMPSettings(this, grid, moduleIdx);
    }
  #endif

  #if defined(EXTERNAL_ANTENNA)
    if (moduleIdx == INTERNAL_MODULE &&
        g_eeGeneral.antennaMode == ANTENNA_MODE_PER_MODEL) {
      bool antennaModuleOk = isModuleXJT(moduleIdx);
    #if defined(INTMODULE_ANTSEL_GPIO)
      antennaModuleOk = true;
    #endif
      if (antennaModuleOk) {
        new ExtAntennaSettings(this, grid, moduleIdx);
      }
    }
  #endif

    // With the Mini-Z module only what it can do is listed: its four channels
    // are fixed, and it has no receiver record, failsafe or update here.
#if defined(RADIO_NB4) && defined(AFHDS3)
    const bool miniZ = moduleIdx == INTERNAL_MODULE && afhds3::nb4MiniZSelected();
#else
    constexpr bool miniZ = false;
#endif

    // Channel Range
    if (!miniZ) {
      auto line = newLine(grid);
      new StaticText(line, rect_t{}, STR_CHANNELRANGE);
      chRange = new ModuleChannelRange(line, moduleIdx);
#if defined(RADIO_NB4) && defined(AFHDS3)
      if (moduleIdx == INTERNAL_MODULE && isModuleAFHDS3(moduleIdx)) {
        auto fastRow = newLine(grid);
        auto fastLabel = new StaticText(fastRow, rect_t{}, STR_NB4_DRIVE_FAST);
        auto fast = new TextButton(fastRow, rect_t{}, STR_OFFON[0]);
        // Keep both tap targets live so an unavailable setting can explain why.
        lv_obj_add_flag(fastLabel->getLvObj(), LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(fastLabel->getLvObj(), [](lv_event_t* e) {
          lv_event_send(static_cast<lv_obj_t*>(lv_event_get_user_data(e)), LV_EVENT_CLICKED, nullptr);
        }, LV_EVENT_CLICKED, fast->getLvObj());
        fast->setCheckHandler([fast, fastRow]() {
          const bool available = afhds3::nb4CanUseUltraFast();
          auto row = fastRow->getLvObj();
          const auto opacity = available ? LV_OPA_COVER : LV_OPA_50;
          if (lv_obj_get_style_opa(row, LV_PART_MAIN) != opacity)
            lv_obj_set_style_opa(row, opacity, LV_PART_MAIN);
          fast->setText(STR_OFFON[g_model.nb4UltraFast && available]);
        });
        fast->setPressHandler([]() {
          if (!afhds3::nb4CanUseUltraFast()) {
            new MessageDialog(STR_NB4_DRIVE_FAST, STR_NB4_DRIVE_TWO_ONLY);
          } else if (g_model.nb4UltraFast) {
            afhds3::nb4SetUltraFast(false);
          } else {
            new ConfirmDialog(STR_NB4_DRIVE_FAST, STR_NB4_DRIVE_FAST_PROMPT, []() {
              afhds3::nb4SetUltraFast(true);
            });
          }
          return 0;
        });
        auto resolutionRow = newLine(grid);
        new StaticText(resolutionRow, rect_t{}, STR_NB4_DRIVE_RESOLUTION);
        new DynamicText(resolutionRow, rect_t{}, []() {
          return std::string(afhds3::nb4ReplacingReceiver() && !g_model.nb4HighResolution
              ? STR_NB4_DRIVE_REBIND : "4096 (CH1/2)");
        });
      }
#endif
    }

    // Failsafe
    fsLine = newLine(grid);
    new StaticText(fsLine, rect_t{}, STR_FAILSAFE);
    fsChoice = new FailsafeChoice(fsLine, moduleIdx);

#if defined(RADIO_NB4_FAMILY) && defined(AFHDS3)
    // Read-only firmware version of the RF module and the connected receiver
    // (NB4 internal module). Labels follow the UI language.
    if (moduleIdx == INTERNAL_MODULE && isModuleAFHDS3(moduleIdx)) {
      auto mvLine = newLine(grid);
      new StaticText(mvLine, rect_t{},
                     STR_NB4_RF_MODULE_VERSION);
      new DynamicText(mvLine, rect_t{}, [this]() {
        // LVGL may keep hidden editors alive. Merely reading cached values
        // must not trigger RF traffic from those parked screens.
        if (lv_obj_is_visible(lvobj)) afhds3::requestVersionInfo(INTERNAL_MODULE);
        // Normalizes the 26-byte layout before displaying its application word.
        return afhds3::nb4ModuleVersionText();
      });
      if (!miniZ) {
      auto modelLine = newLine(grid);
      new StaticText(modelLine, rect_t{}, STR_NB4_RF_RECEIVER_MODEL);
      new DynamicText(modelLine, rect_t{}, []() {
        const auto v = afhds3::getReceiverVersionInfo(INTERNAL_MODULE);
        if (!v.valid) return std::string(STR_NB4_RF_VERSION_UNAVAILABLE);
        if (const auto name = afhds3::receiverModelName(v.productNumber))
          return std::string(name);
        char b[16];
        snprintf(b, sizeof(b), "0x%lX", (unsigned long)v.productNumber);
        return std::string(b);
      });
      auto rvLine = newLine(grid);
      new StaticText(rvLine, rect_t{},
                     STR_NB4_RF_RECEIVER_VERSION);
      new DynamicText(rvLine, rect_t{}, []() {
        const auto v = afhds3::getReceiverVersionInfo(INTERNAL_MODULE);
        if (!v.valid)
          return std::string(!afhds3::isConnected(INTERNAL_MODULE)
              ? STR_NB4_RF_STATE_DISCONNECTED
              : v.unavailable || !g_model.moduleData[INTERNAL_MODULE].afhds3.telemetry
                  ? STR_NB4_RF_VERSION_UNAVAILABLE : STR_NB4_LOADING);
        char b[16];
        snprintf(b, sizeof(b), "0x%X", unsigned(v.firmwareVersion));
        return std::string(b);
      });
      auto updateLine = newLine(grid);
      new TextButton(updateLine, rect_t{}, STR_NB4_UPDATE, [] {
        nb4OpenRoute("settings/system/update");
        return 0;
      });
      }
    }
#endif

    // PPM modules
    if (isModulePPM(moduleIdx)) {
      // PPM frame
      auto line = newLine(grid);
      new StaticText(line, rect_t{}, STR_PPMFRAME);
      auto obj = new PpmFrameSettings<PpmModule>(line, &md->ppm);

      // copy pointer to frame len edit object to channel range
      chRange->setPpmFrameLenEditObject(obj->getPpmFrameLenEditObject());
    }

    // Generic module parameters

    // Bind and Range buttons
    if (!isModuleRFAccess(moduleIdx) && (isModuleModelIndexAvailable(moduleIdx) ||
                                        isModuleBindRangeAvailable(moduleIdx))) {
      // Is Reciever ID Unique
      if (isModuleModelIndexAvailable(moduleIdx)) {
        auto line = newLine(grid);
        new StaticText(line, rect_t{}, "");
        idUnique = new StaticText(line, rect_t{}, "");
        etx_txt_color(idUnique->getLvObj(), COLOR_THEME_WARNING_INDEX,
                      ETX_STATE_UNIQUE_ID_WARN);
        updateIDStaticText(moduleIdx);
      }

      auto line = newLine(grid);
      new StaticText(line, rect_t{}, STR_RECEIVER);

      auto box = new Window(line, rect_t{});
      box->padAll(PAD_TINY);
      box->setFlexLayout(LV_FLEX_FLOW_ROW, PAD_MEDIUM, LV_SIZE_CONTENT);

      // Model index
      auto modelId = &g_model.header.modelId[moduleIdx];
      rxID = new NumberEdit(box, {0, 0, EdgeTxStyles::EDIT_FLD_WIDTH_NARROW, 0}, 0, getMaxRxNum(moduleIdx),
                            GET_DEFAULT(*modelId), [=](int32_t newValue) {
                              if (newValue != *modelId) {
                                *modelId = newValue;
                                modelslist.updateCurrentModelCell();
                                updateIDStaticText(moduleIdx);
  #if defined(CROSSFIRE)
                                if (isModuleCrossfire(moduleIdx)) {
                                  moduleState[moduleIdx].counter =
                                      CRSF_FRAME_MODELID;
                                }
  #endif
                                SET_DIRTY();
                              }
                            });

      if (isModuleBindRangeAvailable(moduleIdx) || isModuleCrossfire(moduleIdx)) {
#if defined(RADIO_NB4_FAMILY)

        bindButton = new TextButton(box, rect_t{}, STR_NB4_BIND);
#else
        bindButton = new TextButton(box, rect_t{}, STR_MODULE_BIND);
#endif
        bindButton->setPressHandler([=]() -> uint8_t {
          if (moduleState[moduleIdx].mode == MODULE_MODE_RANGECHECK) {
            if (rangeButton) rangeButton->check(false);
          }
          if (moduleState[moduleIdx].mode == MODULE_MODE_BIND) {
            moduleState[moduleIdx].mode = MODULE_MODE_NORMAL;
  #if defined(MULTIMODULE)
            if (isModuleMultimodule(moduleIdx)) {
              setMultiBindStatus(moduleIdx, MULTI_BIND_NONE);
            }
  #endif
  #if defined(AFHDS2)
            if (isModuleAFHDS2A(moduleIdx)) resetPulsesAFHDS2();
  #endif
            if (isModuleDSMP(moduleIdx)) restartModule(moduleIdx);
            return 0;
          } else {
            if (isModuleR9MNonAccess(moduleIdx) || isModuleD16(moduleIdx) ||
                IS_R9_MULTI(moduleIdx)) {
              new BindChoiceMenu(
                  moduleIdx, [=]() { bindButton->check(true); },
                  [=]() { bindButton->check(false); });
              return 0;
            }
  #if defined(MULTIMODULE)
            if (isModuleMultimodule(moduleIdx)) {
              setMultiBindStatus(moduleIdx, MULTI_BIND_INITIATED);
            }
  #endif
#if defined(RADIO_NB4_FAMILY) && defined(AFHDS3)

            if (isModuleAFHDS3(moduleIdx)) {
              auto beginBind = [=]() {
#if defined(RADIO_NB4)
                if (nb4RfUpdateDrivingLocked() || nb4RfUpdateStorageOwned()) {
                  new MessageDialog(STR_NB4_BIND, STR_NB4_RF_MODULE_NOT_READY);
                  return;
                }
                if (nb4::Nb4RfController::getFault() != nb4::Nb4RfFault::None)
                  restartModuleAsync(moduleIdx, 3);
#endif
                setModuleMode(moduleIdx, MODULE_MODE_BIND);
                new Nb4BindDialog(moduleIdx, [=]() { bindButton->check(false); });
              };
#if defined(RADIO_NB4)
              if (afhds3::nb4ReplacingReceiver() && !g_model.nb4HighResolution) {
                new ConfirmDialog(STR_NB4_BIND, STR_NB4_DRIVE_FINE_BIND, beginBind);
                return 0;
              }
#endif
              beginBind();
              return getModuleMode(moduleIdx) == MODULE_MODE_BIND;
            }
#endif
            moduleState[moduleIdx].mode = MODULE_MODE_BIND;
            if (isModuleELRS(moduleIdx))
              AUDIO_PLAY(AU_SPECIAL_SOUND_CHEEP); // Since ELRS bind is just one frame, we need to play the sound manually
  #if defined(AFHDS2)
            if (isModuleAFHDS2A(moduleIdx)) {
              resetPulsesAFHDS2();
            }
  #endif
            return 1;
          }
          return 0;
        });
        bindButton->setCheckHandler([=]() {
          if (moduleState[moduleIdx].mode != MODULE_MODE_BIND) {
            if (bindButton->checked()) {
              bindButton->check(false);
            }
          }
  #if defined(MULTIMODULE)
          if (isModuleMultimodule(moduleIdx) &&
              getMultiBindStatus(moduleIdx) == MULTI_BIND_FINISHED) {
            setMultiBindStatus(moduleIdx, MULTI_BIND_NONE);
            moduleState[moduleIdx].mode = MODULE_MODE_NORMAL;
            bindButton->check(false);
          }
  #endif
        });

        if (isModuleRangeAvailable(moduleIdx)) {
#if defined(RADIO_NB4_FAMILY)
          rangeButton = new TextButton(box, rect_t{}, STR_NB4_RANGE);
#else
          rangeButton = new TextButton(box, rect_t{}, STR_MODULE_RANGE);
#endif
          rangeButton->setPressHandler([=]() -> uint8_t {
            if (moduleState[moduleIdx].mode == MODULE_MODE_BIND) {
              bindButton->check(false);
              moduleState[moduleIdx].mode = MODULE_MODE_NORMAL;
            }
            if (moduleState[moduleIdx].mode == MODULE_MODE_RANGECHECK) {
              moduleState[moduleIdx].mode = MODULE_MODE_NORMAL;
              return 0;
            } else {
              moduleState[moduleIdx].mode = MODULE_MODE_RANGECHECK;
  #if defined(AFHDS2)
              if (isModuleAFHDS2A(moduleIdx)) {
                resetPulsesAFHDS2();
              }
  #endif
              startRSSIDialog([=]() {
  #if defined(AFHDS2)
                if (isModuleAFHDS2A(moduleIdx)) {
                  resetPulsesAFHDS2();
                }
  #endif
              });
              return 1;
            }
          });
        }

  #if defined(PXX2)
        if (isModuleISRM(moduleIdx)) {
          auto options = new TextButton(box, rect_t{}, LV_SYMBOL_SETTINGS);
          options->setPressHandler([=]() {
            new pxx2::ModuleOptions(moduleIdx);
            return 0;
          });
        }
  #endif
      }
    }
  #if defined(PXX2)
    else if (isModuleRFAccess(moduleIdx)) {

      // Register and Range buttons
      auto line = newLine(grid);
      new StaticText(line, rect_t{}, STR_MODULE);

      auto box = new Window(line, rect_t{});
      box->padAll(PAD_TINY);
      box->setFlexLayout(LV_FLEX_FLOW_ROW, PAD_LARGE);

      registerButton = new TextButton(box, rect_t{}, STR_REGISTER);
      registerButton->setPressHandler([=]() -> uint8_t {
        new pxx2::RegisterDialog(moduleIdx);
        return 0;
      });

      rangeButton = new TextButton(box, rect_t{}, STR_MODULE_RANGE);
      rangeButton->setPressHandler([=]() -> uint8_t {
        if (moduleState[moduleIdx].mode == MODULE_MODE_RANGECHECK) {
          moduleState[moduleIdx].mode = MODULE_MODE_NORMAL;
          return 0;
        } else {
          moduleState[moduleIdx].mode = MODULE_MODE_RANGECHECK;
          startRSSIDialog();
          return 1;
        }
      });

      auto options = new TextButton(box, rect_t{}, LV_SYMBOL_SETTINGS);
      options->setPressHandler([=]() {
        new pxx2::ModuleOptions(moduleIdx);
        return 0;
      });

      // Model index
      line = newLine(grid);
      new StaticText(line, rect_t{}, STR_RECEIVER_NUM);
      auto modelId = &g_model.header.modelId[moduleIdx];
      new NumberEdit(line, rect_t{}, 0, getMaxRxNum(moduleIdx),
                    GET_SET_DEFAULT(*modelId));
    }
  #endif

    // R9M Power
    if (isModuleR9MNonAccess(moduleIdx)) {
      auto line = newLine(grid);
      new StaticText(line, rect_t{}, STR_RF_POWER);
      rfPower = new Choice(line, rect_t{}, 0, 0, GET_SET_DEFAULT(md->pxx.power));
      line = newLine(grid);
      new StaticText(line, rect_t{}, STR_MODULE_TELEMETRY);
      new DynamicText(line, rect_t{}, [=]() {
        if (modulePortHasRx(moduleIdx)) {
          return std::string(STR_MODULE_TELEM_ON);
        } else {
          return std::string(STR_DISABLE_INTERNAL);
        }
      });
    }

  #if defined(PXX2)
    // Receivers
    if (isModuleRFAccess(moduleIdx)) {
      for (uint8_t receiverIdx = 0; receiverIdx < PXX2_MAX_RECEIVERS_PER_MODULE;
          receiverIdx++) {
        char label[40];
        char* s = strAppend(label, STR_RECEIVER);
        strAppendUnsigned(s, receiverIdx + 1);

        auto line = newLine(grid);
        new StaticText(line, rect_t{}, label);
        new pxx2::ReceiverButton(line, rect_t{}, moduleIdx, receiverIdx);
      }
    }
  #endif
    // SBUS refresh rate
    if (isModuleSBUS(moduleIdx)) {
      auto line = newLine(grid);
      new StaticText(line, rect_t{}, STR_REFRESHRATE);

      auto box = new Window(line, rect_t{});
      box->padAll(PAD_TINY);
      box->setFlexLayout(LV_FLEX_FLOW_ROW, PAD_SMALL);

      auto edit = new NumberEdit(
          box, rect_t{}, SBUS_MIN_PERIOD, SBUS_MAX_PERIOD,
          GET_DEFAULT((int16_t)md->sbus.refreshRate * SBUS_STEPSIZE +
                      SBUS_DEF_PERIOD),
          SET_VALUE(md->sbus.refreshRate,
                    (newValue - SBUS_DEF_PERIOD) / SBUS_STEPSIZE),
          PREC1);
      edit->setSuffix(STR_MS);
      edit->setStep(SBUS_STEPSIZE);
      new Choice(box, rect_t{}, STR_SBUS_INVERSION_VALUES, 0, 1,
                GET_SET_DEFAULT(md->sbus.noninverted));
  #if defined(RADIO_TX16S)
      new StaticText(this, rect_t{}, STR_WARN_5VOLTS);
  #endif
    }

    if (isModuleGhost(moduleIdx)) {
      auto line = newLine(grid);
      new StaticText(line, rect_t{}, "Raw 12 bits");
      new ToggleSwitch(line, rect_t{}, GET_SET_DEFAULT(md->ghost.raw12bits));
    }

    updateSubType();
  }

  void updateSubType()
  {
    if (modOpts) modOpts->update();
    if (chRange) chRange->update();

    updateRxID();
    updateFailsafe();

    if (rfPower) {
      if (isModuleR9M_LBT(moduleIdx)) {
        rfPower->setMax(R9M_LBT_POWER_MAX);
        rfPower->setValues(STR_R9M_LBT_POWER_VALUES);
      } else {
        rfPower->setMax(R9M_FCC_POWER_MAX);
        rfPower->setValues(STR_R9M_FCC_POWER_VALUES);
      }
      rfPower->update();
    }
  }

  void updateRxID()
  {
    if (rxID) {
      if (isModuleModelIndexAvailable(moduleIdx)) {
        rxID->show();
        rxID->update();
      } else {
        rxID->hide();
      }
    }
  }

  void updateFailsafe()
  {
    if (fsLine) {
      if (isModuleFailsafeAvailable(moduleIdx)) {
        fsLine->show();
        fsChoice->update();
      } else {
        fsLine->hide();
      }
    }
  }

  void updateLayout()
  {
    if (isModuleISRM(moduleIdx))
      updateModule();
    else
      updateSubType();

    pulsesModuleSettingsUpdate(moduleIdx);
  }

  uint8_t getModuleIdx() const { return moduleIdx; }

 protected:
  uint8_t moduleIdx;

  ModuleOptions* modOpts = nullptr;
  ChannelRange* chRange = nullptr;
  NumberEdit* rxID = nullptr;
  TextButton* bindButton = nullptr;
  TextButton* rangeButton = nullptr;
  TextButton* registerButton = nullptr;
  Window* fsLine = nullptr;
  FailsafeChoice* fsChoice = nullptr;
  Choice* rfPower = nullptr;
  StaticText* idUnique = nullptr;

  void startRSSIDialog(std::function<void()> closeHandler = nullptr)
  {
    auto rssiDialog = new DynamicMessageDialog(
        STR_RANGE_TEST,
        [=]() {
          return std::to_string((int)TELEMETRY_RSSI()) + getRxStatLabels()->unit;
        },
        getRxStatLabels()->label, 50,
        COLOR_THEME_SECONDARY1_INDEX, CENTERED | FONT(XL));

    rssiDialog->setCloseHandler([this, closeHandler]() {
      rangeButton->check(false);
      moduleState[moduleIdx].mode = MODULE_MODE_NORMAL;
      if (closeHandler) closeHandler();
    });
  }

  void updateIDStaticText(int mdIdx)
  {
    if (idUnique == nullptr) return;
    char buffer[50];
    std::string idStr = STR_MODELIDUNIQUE;
    if (!modelslist.isModelIdUnique(mdIdx, buffer, sizeof(buffer))) {
      idStr = STR_MODELIDUSED;
      idStr = idStr + buffer;
      lv_obj_add_state(idUnique->getLvObj(), ETX_STATE_UNIQUE_ID_WARN);
    } else {
      lv_obj_clear_state(idUnique->getLvObj(), ETX_STATE_UNIQUE_ID_WARN);
    }
    idUnique->setText(idStr);
  }

  void checkEvents() override
  {
    if (bindButton != nullptr) {
      if (TELEMETRY_STREAMING() && isModuleELRS(moduleIdx))
        bindButton->setText(STR_MODULE_UNBIND);
      else if (isModuleELRS(moduleIdx))
        bindButton->setText(STR_MODULE_BIND);

      bindButton->show(isModuleBindRangeAvailable(moduleIdx));
    }
    Window::checkEvents();
  }

  static void mw_refresh_cb(lv_event_t* e)
  {
    auto mw = (ModuleWindow*)lv_event_get_user_data(e);
    if (mw) {
      mw->updateRxID();
      mw->updateFailsafe();
    }
  }
};

class ModuleSubTypeChoice : public Choice
{
 public:
  ModuleSubTypeChoice(Window* parent, uint8_t moduleIdx) :
      Choice(parent, rect_t{}, 0, 0,
            [=]() { return getSubTypeValue(); },
            [=](int32_t newValue) { setSubTypeValue(newValue); }),
      moduleIdx(moduleIdx)
  {
  }

  int getSubTypeValue()
  {
    if (isModuleXJT(moduleIdx) || isModuleDSM2(moduleIdx) ||
        isModuleR9MNonAccess(moduleIdx) || isModuleSBUS(moduleIdx)
#if defined(PPM)
        || isModulePPM(moduleIdx)
#endif
#if defined(PXX2)
        || isModuleISRM(moduleIdx)
#endif
    ) {
      return g_model.moduleData[moduleIdx].subType;
    } else {
      return g_model.moduleData[moduleIdx].multi.rfProtocol;
    }
  }

  void setSubTypeValue(int32_t newValue)
  {
    if (isModuleXJT(moduleIdx) || isModuleDSM2(moduleIdx) ||
        isModuleR9MNonAccess(moduleIdx) || isModuleSBUS(moduleIdx)
#if defined(PPM)
        || isModulePPM(moduleIdx)
#endif
#if defined(PXX2)
        || isModuleISRM(moduleIdx)
#endif
    ) {
      if (isModuleXJT(moduleIdx)) {
        g_model.moduleData[moduleIdx].channelsStart = 0;
        g_model.moduleData[moduleIdx].channelsCount = defaultModuleChannels_M8(moduleIdx);
      }
      g_model.moduleData[moduleIdx].subType = newValue;
      SET_DIRTY();
    } else {
#if defined(MULTIMODULE)
      g_model.moduleData[moduleIdx].multi.rfProtocol = newValue;
      g_model.moduleData[moduleIdx].subType = 0;
      resetMultiProtocolsOptions(moduleIdx);

      MultiModuleStatus& status = getMultiModuleStatus(moduleIdx);
      status.invalidate();

      uint32_t startUpdate = time_get_ms();
      while (!status.isValid() && (time_get_ms() - startUpdate < 250))
        sleep_ms(1);

      SET_DIRTY();
#endif
    }

    if (moduleWindow)
      moduleWindow->updateLayout();
  }

  void updateLayout()
  {
    if (isModuleXJT(moduleIdx)) {
      setMin(MODULE_SUBTYPE_PXX1_ACCST_D16);
      setMax(MODULE_SUBTYPE_PXX1_LAST);
      setValues(STR_XJT_ACCST_RF_PROTOCOLS);
      setTextHandler(nullptr);
    } else if (isModuleDSM2(moduleIdx)) {
      setMin(DSM2_PROTO_LP45);
      setMax(DSM2_PROTO_DSMX);
      setValues(STR_DSM_PROTOCOLS);
      setTextHandler(nullptr);
    }
    else if (isModuleSBUS(moduleIdx)) {
      setMin(SBUS_PROTO_TLM_NONE);
      setMax(SBUS_PROTO_TLM_SPORT);
      setValues(STR_SBUS_PROTOCOLS);
      setTextHandler(nullptr);
    }
#if defined(PPM)
    else if (isModulePPM(moduleIdx)) {
      setMin(PPM_PROTO_TLM_NONE);
      setMax(PPM_PROTO_TLM_SPORT);
      setValues(STR_PPM_PROTOCOLS);
      setTextHandler(nullptr);
    }
#endif
    else if (isModuleR9MNonAccess(moduleIdx)) {
      setMin(MODULE_SUBTYPE_R9M_FCC);
      setMax(MODULE_SUBTYPE_R9M_LAST);
      setValues(STR_R9M_REGION);
      setTextHandler(nullptr);
    }
#if defined(PXX2)
    else if (isModuleISRM(moduleIdx)) {
      setMin(MODULE_SUBTYPE_ISRM_PXX2_ACCESS);
      setMax(MODULE_SUBTYPE_ISRM_PXX2_ACCST_D16);
      setValues(STR_ISRM_RF_PROTOCOLS);
      setTextHandler(nullptr);
    }
#endif
#if defined(MULTIMODULE)
    else if (isModuleMultimodule(moduleIdx)) {
      setMin(0);
      setMax(0);
      values.clear();

      auto protos = MultiRfProtocols::instance(moduleIdx);
      protos->triggerScan();

      if (protos->isScanning()) {
        new RfScanDialog(protos, [=]() { updateLayout(); });
      } else {
        TRACE("!protos->isScanning()");
      }

      setTextHandler([=](int value) { return protos->getProtoLabel(value); });
    }
#endif
    else {
      hide();
      return;
    }

    update();
    show();
  }

  void openMenu() override
  {
#if defined(MULTIMODULE)
    if (isModuleMultimodule(moduleIdx)) {
      auto menu = new Menu();

      if (menuTitle) menu->setTitle(menuTitle);
      menu->setCloseHandler([=]() { setEditMode(false); });

      setEditMode(true);

      auto protos = MultiRfProtocols::instance(moduleIdx);
      protos->fillList([=](const MultiRfProtocols::RfProto& p) {
        addValue(p.label.c_str());
        menu->addLine(p.label.c_str(), [=]() {
          setValue(p.proto);
        });
      });

      ModuleData* md = &g_model.moduleData[moduleIdx];
      int idx = protos->getIndex(md->multi.rfProtocol);
      if (idx >= 0) menu->select(idx);
    } else
#endif
    {
      Choice::openMenu();
    }
  }

  void setModuleWindow(ModuleWindow* w) { moduleWindow = w; }

 protected:
  uint8_t moduleIdx;
  ModuleWindow* moduleWindow = nullptr;
};

#if defined(RADIO_NB4_FAMILY)

static const Nb4HelpEntry _rf_help[] = {
    {NB4_STR(MODE_5032), NB4_STR(THE_PROTOCOL_THE_RADIO_USES_TO_TALK_TO_T)},

    {NB4_STR(MODULE_STATUS), NB4_STR(WHAT_THE_LINK_IS_DOING_RIGHT_NOW_CONNECT)},

    {NB4_STR(TYPE), NB4_STR(CHOOSE_THE_FAMILY_SUPPORTED_BY_YOUR_RECE)},

    {NB4_STR(MODULE_OPTIONS), NB4_STR(HOW_THE_RECEIVER_DRIVES_ITS_PINS_PWM_ONE)},

    {NB4_STR(SENSORS), NB4_STR(THE_TELEMETRY_THE_RECEIVER_SENDS_BACK_PA)},

    {NB4_STR(CHANNELS), NB4_STR(WHICH_OF_THE_RADIO_S_CHANNELS_ARE_SENT_T)},

    {NB4_STR(FAILSAFE), NB4_STR(WHAT_THE_CAR_DOES_WHEN_THE_SIGNAL_IS_LOS)},

#if defined(RADIO_NB4)
    {NB4_STR(DRIVE_FAST), NB4_STR(DRIVE_TWO_ONLY)},
    {NB4_STR(DRIVE_RESOLUTION), NB4_STR(DRIVE_FINE_HELP)},
    {NB4_STR(RECEIVER), NB4_STR(RECEIVER_DATA_IS_DETECTED_DURING_BINDING)},

    {NB4_STR(BIND), NB4_STR(PAIRS_RADIO_AND_RECEIVER_THE_DIALOG_SHOW)},
#else
    {NB4_STR(RECEIVER), NB4_STR(THE_NUMBER_IDENTIFIES_THIS_MODEL_INSIDE)},

    {NB4_STR(BIND), NB4_STR(PAIRS_RADIO_AND_RECEIVER_A_DIALOG_OPENS)},
#endif

    {NB4_STR(RANGE), NB4_STR(DELIBERATELY_DROPS_THE_POWER_SO_YOU_CAN)},
};
#endif

ModulePage::ModulePage(uint8_t moduleIdx) : Page(
#if defined(RADIO_NB4_FAMILY)
  ICON_RADIO
#else
  ICON_MODEL_SETUP
#endif
)
{
  const char* title2 =
      moduleIdx == INTERNAL_MODULE ? STR_INTERNALRF : STR_EXTERNALRF;
  header->setTitle(STR_MAIN_MENU_MODEL_SETTINGS);
  header->setTitle2(title2);
#if defined(RADIO_NB4_FAMILY)
  header->setTitle(STR_NB4_RECEIVER);
#if defined(RADIO_NB4) && defined(AFHDS3)
  header->setTitle2(afhds3::nb4MiniZSelected() ? STR_NB4_PHY_MINIZ_FHSS : "AFHDS 3");
#else
  header->setTitle2("AFHDS 3");
#endif
#endif

  body->setFlexLayout();

  FlexGridLayout grid(col_dsc, PAD_TINY);

  // Module Type
  auto line = body->newLine(grid);
  new StaticText(line, rect_t{}, STR_MODE);

  auto box = new Window(line, rect_t{});
  box->padAll(PAD_TINY);
  box->setFlexLayout(LV_FLEX_FLOW_ROW, PAD_SMALL, LV_SIZE_CONTENT);

  ModuleData* md = &g_model.moduleData[moduleIdx];
#if defined(RADIO_NB4) && defined(AFHDS3)
  // One slot, two modules: the internal AFHDS3 one or the Mini-Z one in the
  // grip. As in the stock menu both are always listed; the status line tells
  // whether the chosen one answers.
  auto moduleChoice = new Choice(
      box, rect_t{},
      std::vector<std::string>{STR_MODULE_PROTOCOLS[MODULE_TYPE_NONE],
                               STR_MODULE_PROTOCOLS[MODULE_TYPE_FLYSKY_AFHDS3],
                               STR_NB4_PHY_MINIZ_FHSS},
      0, 2, []() { return int(afhds3::nb4RfMode()); });
  moduleChoice->setAvailableHandler([](int mode) {
    return afhds3::nb4CanSelectRfMode(afhds3::Nb4RfMode(mode)) &&
           (mode != afhds3::NB4_RF_AFHDS3 ||
            isInternalModuleAvailable(MODULE_TYPE_FLYSKY_AFHDS3));
  });
  (void)md;
#else
  auto moduleChoice =
      new Choice(box, rect_t{}, STR_MODULE_PROTOCOLS, MODULE_TYPE_NONE,
                 MODULE_TYPE_COUNT - 1, GET_DEFAULT(md->type));

  moduleChoice->setAvailableHandler([=](int8_t moduleType) {
    if (moduleType == MODULE_TYPE_NONE) return true;
    return moduleIdx == INTERNAL_MODULE ? isInternalModuleAvailable(moduleType)
                                        : isExternalModuleAvailable(moduleType);
  });
#endif

  auto subTypeChoice = new ModuleSubTypeChoice(box, moduleIdx);
  auto moduleWindow = new ModuleWindow(body, moduleIdx);

  subTypeChoice->setModuleWindow(moduleWindow);

  // This needs to be after moduleWindow has been created
  moduleChoice->setSetValueHandler([=](int32_t newValue) {
#if defined(RADIO_NB4) && defined(AFHDS3)
    if (!afhds3::nb4SelectRfMode(afhds3::Nb4RfMode(newValue))) {
      new MessageDialog(STR_NB4_RECEIVER, STR_TURN_OFF_RECEIVER);
      return;
    }
    header->setTitle2(afhds3::nb4MiniZSelected() ? STR_NB4_PHY_MINIZ_FHSS : "AFHDS 3");
#else
    setModuleType(moduleIdx, newValue);
#endif

    moduleWindow->updateModule();
    subTypeChoice->updateLayout();

    SET_DIRTY();
  });

#if defined(RADIO_NB4_FAMILY)

  nb4AddHelp(body, STR_NB4_RF_AND_RECEIVER, _rf_help,
             sizeof(_rf_help) / sizeof(_rf_help[0]) -
                 (isModuleRangeAvailable(moduleIdx) ? 0 : 1));
#endif

  // Call this last in case it opens the 'Scanning' popup.
  subTypeChoice->updateLayout();
}
