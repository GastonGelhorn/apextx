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

#include "output_edit.h"

#if defined(RADIO_NB4_FAMILY)
#include "nb4_params.h"
#include "nb4_ui.h"
#include "sourcechoice.h"
#endif

#include "channel_bar.h"
#include "curveedit.h"
#include "curve_param.h"
#include "gvar_numberedit.h"
#include "edgetx.h"
#include "etx_lv_theme.h"
#include "pagegroup.h"

#define SET_DIRTY() storageDirty(EE_MODEL)

#define ETX_STATE_MINMAX_HIGHLIGHT LV_STATE_USER_1

class OutputEditStatusBar : public Window
{
 public:
  OutputEditStatusBar(Window *parent, const rect_t &rect, int8_t channel,
                      bool inHeader = true) :
      Window(parent, rect), _channel(channel)
  {
    channelBar = new ComboChannelBar(
        this,
        {OUTPUT_EDIT_STATUS_BAR_MARGIN, 0,
         rect.w - (OUTPUT_EDIT_STATUS_BAR_MARGIN * 2), rect.h},
        channel, inHeader);
  }

  static LAYOUT_SIZE_SCALED(OUTPUT_EDIT_STATUS_BAR_MARGIN, 3, 0)

 protected:
  ComboChannelBar *channelBar;
  int8_t _channel;
};

OutputEditWindow::OutputEditWindow(uint8_t channel) :
    Page(ICON_MODEL_OUTPUTS), channel(channel)
{
  std::string title2(getSourceDisplayString(MIXSRC_FIRST_CH + channel));
  header->setTitle(STR_MENULIMITS);
  header->setTitle2(title2);

#if !defined(RADIO_NB4_FAMILY)
  buildHeader(header);
#endif
  buildBody(body);
}

void OutputEditWindow::checkEvents()
{
  int newValue = channelOutputs[channel];
  if (value != newValue) {
    value = newValue;

    int chanVal = calcRESXto100(ex_chans[channel]);

    if (chanVal < -DEADBAND) {
      lv_obj_add_state(minText->getLvObj(), ETX_STATE_MINMAX_HIGHLIGHT);
      lv_obj_add_state(minEdit->getLvObj(), ETX_STATE_MINMAX_HIGHLIGHT);
    } else {
      lv_obj_clear_state(minText->getLvObj(), ETX_STATE_MINMAX_HIGHLIGHT);
      lv_obj_clear_state(minEdit->getLvObj(), ETX_STATE_MINMAX_HIGHLIGHT);
    }

    if (chanVal > DEADBAND) {
      lv_obj_add_state(maxText->getLvObj(), ETX_STATE_MINMAX_HIGHLIGHT);
      lv_obj_add_state(maxEdit->getLvObj(), ETX_STATE_MINMAX_HIGHLIGHT);
    } else {
      lv_obj_clear_state(maxText->getLvObj(), ETX_STATE_MINMAX_HIGHLIGHT);
      lv_obj_clear_state(maxEdit->getLvObj(), ETX_STATE_MINMAX_HIGHLIGHT);
    }
  }

  Window::checkEvents();
}

void OutputEditWindow::buildHeader(Window *window)
{
  statusBar = new OutputEditStatusBar(
      window,
      {window->getRect().w - OUTPUT_EDIT_STATUS_BAR_WIDTH - PageGroup::PAGE_GROUP_BACK_BTN_W,
       0, OUTPUT_EDIT_STATUS_BAR_WIDTH, EdgeTxStyles::MENU_HEADER_HEIGHT},
      channel);
}

#if !NARROW_LAYOUT
static const lv_coord_t col_dsc[] = {LV_GRID_FR(1), LV_GRID_FR(2),
                                     LV_GRID_FR(1), LV_GRID_FR(2),
                                     LV_GRID_TEMPLATE_LAST};
static const lv_coord_t row_dsc[] = {LV_GRID_CONTENT, LV_GRID_TEMPLATE_LAST};
#else
static const lv_coord_t col_dsc[] = {LV_GRID_FR(2), LV_GRID_FR(3),
                                     LV_GRID_TEMPLATE_LAST};
static const lv_coord_t row_dsc[] = {LV_GRID_CONTENT, LV_GRID_CONTENT,
                                     LV_GRID_TEMPLATE_LAST};
#endif

void OutputEditWindow::buildBody(Window *form)
{
  FlexGridLayout grid(col_dsc, row_dsc, PAD_TINY);
  form->setFlexLayout();

#if defined(RADIO_NB4_FAMILY)
  // The NB4 header reserves its right edge for Help and Back. Keep the live
  // output readout in the first body row rather than covering those actions.
  statusBar = new OutputEditStatusBar(
      form, {0, 0, form->width() - PAD_SMALL * 2, Nb4Ui::Touch}, channel, false);
#endif

  LimitData *output = limitAddress(channel);

  // Name
  auto line = form->newLine(grid);
  new StaticText(line, rect_t{}, STR_NAME);
  new ModelTextEdit(line, rect_t{}, output->name, sizeof(output->name));

  // Offset
  new StaticText(line, rect_t{}, STR_LIMITS_HEADERS_SUBTRIM);
#if defined(RADIO_NB4_FAMILY)

  nb4ParamControl(line, rect_t{}, Nb4Param::ChannelSubtrim, {(uint8_t)channel});
#else
  int limit = (g_model.extendedLimits ? LIMIT_EXT_MAX : LIMIT_STD_MAX);
  auto off = new GVarNumberEdit(line, -LIMIT_STD_MAX, +LIMIT_STD_MAX,
                                GET_SET_DEFAULT(output->offset), PREC1);
  off->setFastStep(20);
  off->setAccelFactor(16);
  off->setDisplayHandler([=](int value) {
    if (g_eeGeneral.ppmunit == PPM_US)
      value = value * 128 / 25;
    return formatNumberAsString(value, PREC1);
  });
#endif

  // Min
  line = form->newLine(grid);
  minText = new StaticText(line, rect_t{}, STR_MIN);
  etx_solid_bg(minText->getLvObj(), COLOR_THEME_ACTIVE_INDEX, ETX_STATE_MINMAX_HIGHLIGHT);
  etx_font(minText->getLvObj(), FONT_BOLD_INDEX, ETX_STATE_MINMAX_HIGHLIGHT);
#if defined(RADIO_NB4_FAMILY)
  minEdit = (GVarNumberEdit*)nb4ParamControl(line, rect_t{}, Nb4Param::ChannelTravelMin,
                                             {(uint8_t)channel});
  etx_font(minEdit->getLvObj(), FONT_BOLD_INDEX, ETX_STATE_MINMAX_HIGHLIGHT);
#else
  minEdit = new GVarNumberEdit(line, -limit, 0,
                               GET_SET_DEFAULT(output->min), PREC1,
                               -LIMIT_STD_MAX, -limit);
  etx_font(minEdit->getLvObj(), FONT_BOLD_INDEX, ETX_STATE_MINMAX_HIGHLIGHT);
  minEdit->setFastStep(20);
  minEdit->setAccelFactor(16);
  minEdit->setDisplayHandler([=](int value) {
    if (g_eeGeneral.ppmunit == PPM_US)
      value = value * 128 / 25;
    return formatNumberAsString(value, PREC1);
  });
#endif

  // Max
  maxText = new StaticText(line, rect_t{}, STR_MAX);
  etx_solid_bg(maxText->getLvObj(), COLOR_THEME_ACTIVE_INDEX, ETX_STATE_MINMAX_HIGHLIGHT);
  etx_font(maxText->getLvObj(), FONT_BOLD_INDEX, ETX_STATE_MINMAX_HIGHLIGHT);
#if defined(RADIO_NB4_FAMILY)
  maxEdit = (GVarNumberEdit*)nb4ParamControl(line, rect_t{}, Nb4Param::ChannelTravelMax,
                                             {(uint8_t)channel});
  etx_font(maxEdit->getLvObj(), FONT_BOLD_INDEX, ETX_STATE_MINMAX_HIGHLIGHT);
#else
  maxEdit = new GVarNumberEdit(line, 0, +limit,
                               GET_SET_DEFAULT(output->max), PREC1,
                               +LIMIT_STD_MAX, limit);
  etx_font(maxEdit->getLvObj(), FONT_BOLD_INDEX, ETX_STATE_MINMAX_HIGHLIGHT);
  maxEdit->setFastStep(20);
  maxEdit->setAccelFactor(16);
  maxEdit->setDisplayHandler([=](int value) {
    if (g_eeGeneral.ppmunit == PPM_US)
      value = value * 128 / 25;
    return formatNumberAsString(value, PREC1);
  });
#endif

#if defined(RADIO_NB4_FAMILY)
  // Selecting none uses the numeric value above. Keep that value as a fallback.
  struct SourceField {
    const char* label;
    int16_t Nb4OutputSources::*member;
  };
  for (const auto& field : {SourceField{STR_LIMITS_HEADERS_SUBTRIM, &Nb4OutputSources::subtrim},
                            SourceField{STR_MIN, &Nb4OutputSources::minimum},
                            SourceField{STR_MAX, &Nb4OutputSources::maximum}}) {
    line = form->newLine(grid);
    new StaticText(line, rect_t{}, std::string(field.label) + " (" + STR_SOURCE + ")");
    auto* choice = new SourceChoice(line, rect_t{}, MIXSRC_NONE, MIXSRC_LAST,
        [channel = channel, member = field.member] {
          int16_t source = g_model.nb4OutputSources[channel].*member;
          return nb4OutputSourceSupported(source) ? source : int16_t(MIXSRC_NONE);
        },
        [channel = channel, member = field.member](int16_t source) {
          g_model.nb4OutputSources[channel].*member = source;
          SET_DIRTY();
        }, true);
    choice->setAvailableHandler([](int source) {
      return source == MIXSRC_NONE ||
             (nb4OutputSourceSupported(source) && isSourceAvailable(source));
    });
  }
#endif

  // Direction
  line = form->newLine(grid);
  new StaticText(line, rect_t{}, STR_INVERTED);
#if defined(RADIO_NB4_FAMILY)
  nb4ParamControl(line, rect_t{}, Nb4Param::ChannelReverse, {(uint8_t)channel});
#else
  new ToggleSwitch(line, rect_t{}, GET_DEFAULT(output->revert),
                   [output, this](uint8_t newValue) {
                     output->revert = newValue;
                     SET_DIRTY();
                   });
#endif

  // Curve
  new StaticText(line, rect_t{}, STR_CURVE);
  new CurveChoice(line, GET_SET_DEFAULT(output->curve), nullptr, channel + MIXSRC_FIRST_CH);

  // PPM center
  line = form->newLine(grid);
  auto label = new StaticText(line, rect_t{}, STR_LIMITS_HEADERS_PPMCENTER);
  lv_label_set_long_mode(label->getLvObj(), LV_LABEL_LONG_WRAP);
  lv_obj_set_style_grid_cell_x_align(label->getLvObj(), LV_GRID_ALIGN_STRETCH,
                                     0);

  auto center = new NumberEdit(
      line, rect_t{}, PPM_CENTER - PPM_CENTER_MAX, PPM_CENTER + PPM_CENTER_MAX,
      GET_VALUE(output->ppmCenter + PPM_CENTER),
      SET_VALUE(output->ppmCenter, newValue - PPM_CENTER));
  center->setFastStep(20);
  center->setAccelFactor(8);
  center->setDefault(PPM_CENTER);

  // Subtrims mode
  label = new StaticText(line, rect_t{}, STR_LIMITS_HEADERS_SUBTRIMMODE);
  lv_label_set_long_mode(label->getLvObj(), LV_LABEL_LONG_WRAP);
  lv_obj_set_style_grid_cell_x_align(label->getLvObj(), LV_GRID_ALIGN_STRETCH,
                                     0);

  new Choice(line, rect_t{}, STR_SUBTRIMMODES, 0, 1,
             GET_SET_DEFAULT(output->symetrical));
}
