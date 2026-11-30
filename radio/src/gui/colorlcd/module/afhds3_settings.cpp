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

#include "afhds3_settings.h"

#include "afhds3_options.h"
#include "edgetx.h"

static const char* const _afhds3_region[] = {"CE", "FCC"};

#if !defined(RADIO_NB4)
static const char* const _afhds3_phy_mode[] = {
    // V0
    "Classic 18ch",
    "C-Fast 10ch",
    // V1
    "Routine 18ch",
    "Fast 8ch",
    "Lora 12ch",
};
#endif

#include "pulses/afhds3.h"
#include "pulses/afhds3_config.h"
#include "pulses/flysky.h"

#define SET_DIRTY() storageDirty(EE_MODEL)

AFHDS3Settings::AFHDS3Settings(Window* parent, const FlexGridLayout& g,
                               uint8_t moduleIdx) :
    Window(parent, rect_t{}),
    moduleIdx(moduleIdx),
    md(&g_model.moduleData[moduleIdx]),
    grid(g)
{
  setFlexLayout(LV_FLEX_FLOW_COLUMN, PAD_TINY);

  FormLine* line;

  // Status
  line = newLine(grid);
  afhds3StatusLabel = new StaticText(line, rect_t{}, STR_MODULE_STATUS);
  afhds3StatusText = new DynamicText(line, rect_t{}, [=] {
    char msg[64] = "";
    getModuleStatusString(moduleIdx, msg);
    return std::string(msg);
  });

  // TYPE
  line = newLine(grid);
  afhds3TypeLabel =
      new StaticText(line, rect_t{}, STR_TYPE);

  afhds3TypeForm = new Window(line, rect_t{});
  afhds3TypeForm->padAll(PAD_TINY);
  afhds3TypeForm->setFlexLayout(LV_FLEX_FLOW_ROW_WRAP, PAD_TINY);
  lv_obj_set_style_grid_cell_x_align(afhds3TypeForm->getLvObj(),
                                     LV_GRID_ALIGN_STRETCH, 0);

#if defined(RADIO_NB4)
  afhds3PhyMode = new Choice(afhds3TypeForm, rect_t{},
      std::vector<std::string>{STR_NB4_PHY_CLASSIC, STR_NB4_PHY_ENHANCED}, 0, 1,
      [=]() { return md->afhds3.phyMode >= afhds3::ROUTINE_FLCR1_18CH ? 1 : 0; },
      [=](int32_t value) {
        md->afhds3.phyMode = value ? afhds3::ROUTINE_FLCR1_18CH : afhds3::CLASSIC_FLCR1_18CH;
        SET_DIRTY();
      });
#else
  afhds3PhyMode =
      new Choice(afhds3TypeForm, rect_t{}, _afhds3_phy_mode, 0,
                 afhds3::PHYMODE_MAX, GET_SET_DEFAULT(md->afhds3.phyMode));

#endif

#if defined(RADIO_NB4)
  // The internal NB4 dialect preserves the module's stock regional RF data.
  // Do not expose the legacy FRM region byte as if it controlled these pages.
#elif defined(RADIO_NB4_FAMILY)

  afhds3Emi = new Choice(afhds3TypeForm, rect_t{},
                         std::vector<std::string>{STR_NB4_REGION_UNSET,
                                                  STR_NB4_REGION_CE,
                                                  STR_NB4_REGION_FCC},
                         afhds3::LNK_ES_FREE, afhds3::LNK_ES_FCC,
                         GET_SET_DEFAULT(md->afhds3.emi));
  afhds3Emi->setAvailableHandler(
      [](int value) { return value != afhds3::LNK_ES_FREE; });
#else
  afhds3Emi =
      new Choice(afhds3TypeForm, rect_t{}, _afhds3_region, afhds3::LNK_ES_CE,
                 afhds3::LNK_ES_FCC, GET_SET_DEFAULT(md->afhds3.emi));
#endif

  new TextButton(afhds3TypeForm, rect_t{}, STR_MODULE_OPTIONS, [=]() {
    afhds3::applyModelConfig(moduleIdx);
    new AFHDS3_Options(moduleIdx);
    return 0;
  });

  new TextButton(afhds3TypeForm, rect_t{}, STR_TELEMETRY_SENSORS, [=]() {
    new AFHDS3_Sensors(moduleIdx);
    return 0;
  });

#if defined(RADIO_NB4)
  const char* const miniZNames[] = {STR_NB4_MINIZ_STEERING_FORCE, STR_NB4_MINIZ_GYRO_GAIN};
  for (int i = 0; i < 2; ++i) {
    const auto level = afhds3::Nb4MiniZLevel(i);
    miniZLines[i] = line = newLine(grid);
    new StaticText(line, rect_t{}, miniZNames[i]);
    auto edit = new NumberEdit(line, rect_t{}, 0, afhds3::NB4_MINIZ_LEVEL_MAX,
        [=]() { return afhds3::nb4MiniZLevel(level); },
        [=](int32_t value) { afhds3::nb4SetMiniZLevel(level, value); });
    // The gyro gain can also be changed by a control, see Assignments.
    if (level == afhds3::NB4_MINIZ_GYRO_GAIN) gyroEdit = edit;
  }
#endif

  bool hasPowerOption = false;
  int maxPower;
  if (moduleIdx == INTERNAL_MODULE) {
  #if defined(RADIO_PL18U) || defined(PCBPA01)
    hasPowerOption = true;
    maxPower = AFHDS3_POWER_500;
  #if  defined(PCBPA01)
    md->afhds3.rfPower = afhds3::get_current_rfpower_level(moduleIdx);
  #endif
  #endif
  } else if (moduleIdx == EXTERNAL_MODULE) {
    hasPowerOption = true;
    maxPower = AFHDS3_FRM303_POWER_MAX;
    md->afhds3.rfPower = afhds3::get_current_rfpower_level(moduleIdx);
  }

  if (hasPowerOption) {
    line = newLine(grid);
    auto cfg = afhds3::getConfig(moduleIdx);
    new StaticText(line, rect_t{}, STR_MULTI_RFPOWER);
    afhds3RfPower = new Choice(
        line, rect_t{}, STR_AFHDS3_POWERS, 0, maxPower,
        GET_DEFAULT(md->afhds3.rfPower), [=](int32_t newValue) {
          md->afhds3.rfPower = newValue;
          cfg->others.dirtyFlag |= (uint32_t)1
                                   << afhds3::DirtyConfig::DC_RX_CMD_TX_PWR;
          SET_DIRTY();
        });
  }

  hideAFHDS3Options();
}

void AFHDS3Settings::hideAFHDS3Options()
{
  afhds3StatusLabel->hide();
  afhds3StatusText->hide();
  afhds3TypeLabel->hide();
  afhds3TypeForm->hide();
  for (auto miniZLine : miniZLines)
    if (miniZLine) miniZLine->hide();
}

void AFHDS3Settings::showAFHDS3Options()
{
  afhds3StatusLabel->show();
  afhds3StatusText->show();
  afhds3TypeLabel->show();
  afhds3TypeForm->show();
  afhds3PhyMode->update();
#if defined(RADIO_NB4)
  // Receiver outputs and telemetry do not exist in Mini-Z FHSS.
  const bool miniZ = afhds3::nb4MiniZSelected();
  afhds3TypeLabel->show(!miniZ);
  afhds3TypeForm->show(!miniZ);
  for (auto miniZLine : miniZLines) miniZLine->show(miniZ);
#endif
  if (afhds3Emi) afhds3Emi->update();
  if (moduleIdx == EXTERNAL_MODULE) {
    afhds3RfPower->update();
  }
  if (afhds3::getConfig(moduleIdx)->others.isConnected) {
    afhds3PhyMode->disable();
    if (afhds3Emi) afhds3Emi->disable();
  } else {
    afhds3PhyMode->enable();
    if (afhds3Emi) afhds3Emi->enable();
  }
}

void AFHDS3Settings::checkEvents()
{
  if (afhds3::getConfig(moduleIdx)->others.lastUpdated > lastRefresh) {
    update();
  }
#if defined(RADIO_NB4)
  // Follow a control that changes the gain while the page is open.
  if (gyroEdit && afhds3::nb4MiniZLevel(afhds3::NB4_MINIZ_GYRO_GAIN) != gyroShown) {
    gyroShown = afhds3::nb4MiniZLevel(afhds3::NB4_MINIZ_GYRO_GAIN);
    gyroEdit->update();
  }
#endif
  Window::checkEvents();
}

void AFHDS3Settings::update()
{
  lastRefresh = get_tmr10ms();

  if (isModuleAFHDS3(moduleIdx)) {
    showAFHDS3Options();
  } else {
    hideAFHDS3Options();
  }
}
