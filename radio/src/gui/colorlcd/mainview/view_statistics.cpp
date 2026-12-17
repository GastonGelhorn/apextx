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

#include "view_statistics.h"
#include "os/task.h"

#include "edgetx.h"
#include "tasks.h"
#include "tasks/mixer_task.h"
#include "mixer_scheduler.h"
#if defined(RADIO_NB4_FAMILY)
#include "nb4_health.h"
#include "nb4_latency.h"
#include "nb4_ui_perf.h"
#include "nb4_i18n.h"
#include "dialog.h"
#endif
#include "lua/lua_states.h"
#include "quick_menu.h"

static const lv_coord_t col_dsc[] = {LV_GRID_FR(1), LV_GRID_FR(1),
                                     LV_GRID_FR(1), LV_GRID_FR(1),
                                     LV_GRID_TEMPLATE_LAST};

#if LANDSCAPE
static const lv_coord_t dbg_4col_dsc[] = {LV_GRID_FR(2), LV_GRID_FR(3),
                                          LV_GRID_FR(3), LV_GRID_FR(3),
                                          LV_GRID_TEMPLATE_LAST};
#else
static const lv_coord_t dbg_2col_dsc[] = {LV_GRID_FR(1), LV_GRID_FR(1),
                                          LV_GRID_TEMPLATE_LAST};
static const lv_coord_t dbg_3col_dsc[] = {LV_GRID_FR(1), LV_GRID_FR(1),
                                          LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
#endif

static LAYOUT_ORIENTATION(DBG_COL_CNT, 4, 3)
#if defined(RADIO_NB4_FAMILY)
// One grid column: the figures sit three or four to a row.
static LAYOUT_ORIENTATION(DBG_B_WIDTH, (LCD_W - 20) / 4, (LCD_W - 20) / 3)
#else
static LAYOUT_ORIENTATION(DBG_B_WIDTH, (LCD_W - 20) / 4, (LCD_W - 20) / 2)
#endif
static LAYOUT_VAL_SCALED(DBG_B_HEIGHT, 20)
static LAYOUT_ORIENTATION(CV_SCALE, 3, 4)
#define CV_WIDTH MAXTRACE
#define CV_HEIGHT (CV_SCALE * EdgeTxStyles::UI_ELEMENT_HEIGHT + PAD_SMALL + 1)
#if defined(RADIO_NB4_FAMILY)
static constexpr coord_t RST_BTN_H = 44;
#else
static LAYOUT_VAL_SCALED(RST_BTN_H, 24)
#endif

class DebugInfoNumber : public Window
{
 public:
  DebugInfoNumber(DNType type, Window* parent, const rect_t& rect,
                  std::function<uint32_t()> numberHandler,
                  const char* prefix = nullptr) :
      Window(parent, rect)
  {
    coord_t prefixSize = 0;
#if defined(RADIO_NB4_FAMILY)
    // A small caption, then a gap, then the figure: "AVERAGE 2786", not
    // "AVERAGE2786", and three of them still fit one grid row.
    if (prefix != nullptr) {
      prefixSize = getTextWidth(prefix, 0, FONT(XXS)) + PAD_SMALL;
      new StaticText(this, {0, 3, prefixSize, rect.h}, prefix, COLOR_THEME_PRIMARY3_INDEX, FONT(XXS));
    }
#else
    if (prefix != nullptr) {
      prefixSize = getTextWidth(prefix, 0, FONT(XS));
      new StaticText(this, {0, 1, prefixSize, rect.h}, prefix, COLOR_THEME_PRIMARY1_INDEX, FONT(XS));
    }
#endif
    new DynamicNumber(type, this,
                                {prefixSize, 0, rect.w - prefixSize, rect.h},
                                numberHandler);
  }
};

class ThrottleCurveWindow : public Window
{
 public:
  ThrottleCurveWindow(Window* parent, const rect_t& rect) : Window(parent, rect)
  {
    lv_coord_t x, h = height();
    int i;

    axis[0] = {0, 0};
    axis[1] = {0, (lv_coord_t)(h - PAD_THREE)};
    axis[2] = {(lv_coord_t)width(), (lv_coord_t)(h - PAD_THREE)};
    auto axisLine = lv_line_create(lvobj);
    etx_obj_add_style(axisLine, styles->div_line_black, LV_PART_MAIN);
    lv_line_set_points(axisLine, axis, 3);

    for (x = 0, i = 0; x < width(); x += 6, i += 2) {
      ticks[i] = {x, (lv_coord_t)(h - PAD_SMALL - 1)};
      ticks[i + 1] = {x, h};
      auto tick = lv_line_create(lvobj);
      lv_line_set_points(tick, &ticks[i], 2);
      etx_obj_add_style(tick, styles->div_line_black, LV_PART_MAIN);
    }

    line = lv_line_create(lvobj);
    etx_obj_add_style(line, styles->graph_line, LV_PART_MAIN);
  }

  void checkEvents() override
  {
    Window::checkEvents();
    // Copy current value as mixer may update it
    uint16_t traceWr = s_traceWr;
    if (previousTraceWr != traceWr) {
      previousTraceWr = traceWr;

      graphSize = 0;
      uint16_t traceRd = traceWr > width() ? traceWr % width() : 0;
      for (lv_coord_t x = 0; x < width() && traceRd < traceWr; x += 1) {
        uint8_t h = s_traceBuf[traceRd];
        lv_coord_t y = height() - PAD_THREE - CV_SCALE * h;
        graph[x] = {x, y};
        graphSize += 1;
        traceRd += 1;
        if (traceRd >= width()) traceRd = 0;
      }
      lv_line_set_points(line, graph, graphSize);
    }
  }

 protected:
  unsigned previousTraceWr = 0;
  lv_point_t graph[MAXTRACE];
  lv_point_t axis[3];
  lv_point_t ticks[((MAXTRACE + 3) / 6) * 2];
  lv_obj_t* line = nullptr;
  int16_t graphSize = 0;
};

StatisticsViewPage::StatisticsViewPage(PageDef& pageDef) :
    PageGroupItem(pageDef)
{
}

void StatisticsViewPage::build(Window* window)
{
  window->setFlexLayout(LV_FLEX_FLOW_COLUMN, PAD_ZERO);
  window->padLeft(PAD_SMALL);
  window->padRight(PAD_SMALL);
#if defined(RADIO_NB4_FAMILY)
  new StaticText(window, {0, 0, LV_PCT(100), LV_SIZE_CONTENT},
    STR_NB4_UX_HELP_STATS, COLOR_THEME_PRIMARY3_INDEX, FONT(XS));
#endif

  FlexGridLayout grid(col_dsc, PAD_ZERO);

  auto line = window->newLine(grid);
  line->padAll(PAD_ZERO);

  // Session data
  new StaticText(line, rect_t{}, STR_SESSION);
  new DynamicText(
      line, rect_t{}, [] { return getTimerString(sessionTimer); });

  // Battery data
  new StaticText(line, rect_t{}, STR_BATT_LABEL);
  new DynamicText(
      line, rect_t{},
      [] { return getTimerString(g_eeGeneral.globalTimer + sessionTimer); });

  line = window->newLine(grid);
  line->padAll(PAD_ZERO);

  // Throttle
  new StaticText(line, rect_t{}, STR_THROTTLE_LABEL);
  new DynamicText(
      line, rect_t{}, [] { return getTimerString(s_timeCumThr); });

  // Throttle %  data
  new StaticText(line, rect_t{}, STR_THROTTLE_PERCENT_LABEL);
  new DynamicText(
      line, rect_t{}, [] { return getTimerString(s_timeCum16ThrP / 16); });

  line = window->newLine(grid);
  line->padAll(PAD_ZERO);

  // Timers
  new StaticText(line, rect_t{}, STR_TIMER_LABEL);
  for (int i = 0; i < TIMERS; i += 1)
    new DynamicText(
        line, rect_t{}, [=] { return getTimerString(timersStates[i].val); });

  line = window->newLine(grid);
  line->padAll(PAD_ZERO);
  line->padTop(3);

  // Throttle curve
  auto curve = new ThrottleCurveWindow(line, {0, 0, CV_WIDTH, CV_HEIGHT});

  lv_obj_set_grid_cell(curve->getLvObj(), LV_GRID_ALIGN_CENTER, 0, 4,
                       LV_GRID_ALIGN_CENTER, 0, 1);

  line = window->newLine(grid);
  line->padAll(PAD_SMALL);

  // Reset
  auto btn = new TextButton(line, rect_t{0, 0, 0, RST_BTN_H}, STR_MENUTORESET,
                            [=]() -> uint8_t {
#if defined(RADIO_NB4_FAMILY)
                              new ConfirmDialog(STR_NB4_UX_RESET_COUNTERS, STR_NB4_UX_HELP_STATS, [] {
#endif
                              g_eeGeneral.globalTimer = 0;
                              storageDirty(EE_GENERAL);
                              sessionTimer = 0;
                              s_timeCumThr = 0;
                              s_timeCum16ThrP = 0;
                              s_traceWr = 0;
#if defined(RADIO_NB4_FAMILY)
                              });
#endif
                              return 0;
                            });

  lv_obj_set_grid_cell(btn->getLvObj(), LV_GRID_ALIGN_STRETCH, 0, 4,
                       LV_GRID_ALIGN_START, 0, 1);
}

DebugViewPage::DebugViewPage(PageDef& pageDef) :
    PageGroupItem(pageDef)
{
}

void DebugViewPage::build(Window* window)
{
  window->setFlexLayout(LV_FLEX_FLOW_COLUMN, PAD_ZERO);

#if LANDSCAPE
  FlexGridLayout grid(dbg_4col_dsc, PAD_ZERO);
  FlexGridLayout grid2(dbg_4col_dsc, PAD_ZERO);
#else
  FlexGridLayout grid(dbg_2col_dsc, PAD_ZERO);
  FlexGridLayout grid2(dbg_3col_dsc, PAD_ZERO);
#endif

  auto line = window->newLine(grid);
  line->padAll(PAD_TINY);

  // Mixer data
  static std::string pad_STR_MS = " " + std::string(STR_MS);
  new StaticText(line, rect_t{}, STR_TMIXMAXMS);
  new DynamicNumber(DN_UNSIGNED,
      line, rect_t{}, [] { return DURATION_MS_PREC2(maxMixerDuration); },
      COLOR_THEME_PRIMARY1_INDEX, PREC2, nullptr, pad_STR_MS.c_str());

  // Keep each diagnostic line to one declared grid row. Runtime rotation can
  // make an NB4 landscape page use the portrait-compiled two-column grid; a
  // third child would otherwise spill into an undeclared row and leave a large
  // blank area.
  line = window->newLine(grid);
  line->padAll(PAD_TINY);
  new StaticText(line, rect_t{}, STR_PERIOD);
#if defined(RADIO_NB4)
  // Ultra Fast uses a fractional millisecond period.
  new DynamicNumber(DN_UNSIGNED,
          line, rect_t{}, [] { return getMixerSchedulerPeriod() / 100; },
          COLOR_THEME_PRIMARY1_INDEX, PREC1, nullptr, pad_STR_MS.c_str());
#else
  new DynamicNumber(DN_UNSIGNED,
          line, rect_t{}, [] { return getMixerSchedulerPeriod() / 1000; },
          COLOR_THEME_PRIMARY1_INDEX, 0, nullptr, pad_STR_MS.c_str());
#endif

#if defined(RADIO_NB4_FAMILY)
  line = window->newLine(grid);
  line->padAll(PAD_TINY);

  // Sampling the controls to handing the frame carrying them to the module.
  // docs/nb4/LATENCY.md says what this covers and what it leaves out.
  new StaticText(line, rect_t{}, STR_NB4_CONTROL_LATENCY);
  line = window->newLine(grid2);
  line->padAll(PAD_ZERO);
  line->padLeft(PAD_LARGE);
  new DebugInfoNumber(DN_UNSIGNED, line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
                                [] { return nb4LatencyRead().minUs; },
                                STR_NB4_MIN);
  new DebugInfoNumber(DN_UNSIGNED, line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
                                [] { return nb4LatencyRead().averageUs; },
                                STR_NB4_AVERAGE_C834);
  new DebugInfoNumber(DN_UNSIGNED, line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
                                [] { return nb4LatencyRead().maxUs; },
                                STR_NB4_MAX);

  // Preserve the stable figures above while making long stalls visible rather
  // than silently filtering them out of the diagnostics page.
  line = window->newLine(grid);
  line->padAll(PAD_TINY);
  new StaticText(line, rect_t{}, ">5 ms");
  new DebugInfoNumber(DN_UNSIGNED, line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
                                [] { return nb4LatencyRead().ignored; });
  line = window->newLine(grid);
  line->padAll(PAD_TINY);
  new StaticText(line, rect_t{}, STR_NB4_MAX);
  new DebugInfoNumber(DN_UNSIGNED, line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
                                [] { return nb4LatencyRead().rawMaxUs; });

  line = window->newLine(grid);
  line->padAll(PAD_TINY);
  new StaticText(line, rect_t{}, STR_TOUCH_PANEL);
  line = window->newLine(grid2);
  line->padAll(PAD_ZERO);
  line->padLeft(PAD_LARGE);
  new DebugInfoNumber(DN_UNSIGNED, line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
                                [] { return nb4TouchLatencyRead().lastUs; });
  new DebugInfoNumber(DN_UNSIGNED, line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
                                [] { return nb4TouchLatencyRead().averageUs; },
                                STR_NB4_AVERAGE_C834);
  new DebugInfoNumber(DN_UNSIGNED, line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
                                [] { return nb4TouchLatencyRead().maxUs; },
                                STR_NB4_MAX);

  // Interface timing, last one-second window, in microseconds. The labels are
  // diagnostic identifiers that go into a bug report as written.
  auto uiRow = [&](const char* title, std::function<uint32_t()> a,
                   std::function<uint32_t()> b, const char* bLabel) {
    auto row = window->newLine(grid);
    row->padAll(PAD_TINY);
    new StaticText(row, rect_t{}, title);
    row = window->newLine(grid2);
    row->padAll(PAD_ZERO);
    row->padLeft(PAD_LARGE);
    new DebugInfoNumber(DN_UNSIGNED, row, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
                                  a, STR_NB4_AVERAGE_C834);
    if (b)
      new DebugInfoNumber(DN_UNSIGNED, row, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
                                    b, bLabel);
  };
  line = window->newLine(grid);
  line->padAll(PAD_TINY);
  new StaticText(line, rect_t{}, "UI fps");
  new DebugInfoNumber(DN_UNSIGNED, line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
                                [] { return nb4UiPerfRead().fps; });
  uiRow("UI loop us", [] { return nb4UiPerfRead().loopAvgUs; },
        [] { return nb4UiPerfRead().loopMaxUs; }, STR_NB4_MAX);
  uiRow("UI render us", [] { return nb4UiPerfRead().lvglAvgUs; },
        [] { return nb4UiPerfRead().lvglMaxUs; }, STR_NB4_MAX);
  uiRow("UI windows us", [] { return nb4UiPerfRead().windowAvgUs; }, nullptr,
        nullptr);
  uiRow("UI copy/wait us", [] { return nb4UiPerfRead().copyAvgUs; },
        [] { return nb4UiPerfRead().waitAvgUs; }, "wait");
  line = window->newLine(grid);
  line->padAll(PAD_TINY);
  new StaticText(line, rect_t{}, "View open us");
  line = window->newLine(grid2);
  line->padAll(PAD_ZERO);
  line->padLeft(PAD_LARGE);
  new DebugInfoNumber(DN_UNSIGNED, line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
                                [] { return nb4UiPerfRead().viewLastUs; });
  new DebugInfoNumber(DN_UNSIGNED, line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
                                [] { return nb4UiPerfRead().viewMaxUs; },
                                STR_NB4_MAX);
  new DebugInfoNumber(DN_UNSIGNED, line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
                                [] { return nb4UiPerfRead().views; }, "n");

  // The retained fault record, which nothing else reads. It survives a warm
  // reset, so this is what answers "why did the radio come up in recovery".
  // A fault name is a diagnostic identifier, not prose, so it is not
  // translated: it goes into a bug report as written.
  Nb4HealthRecord previous;
  if (nb4HealthPrevious(&previous)) {
    static const char* const names[] = {"NONE",     "UI_ASSERT", "CPP_ALLOC",
                                        "STACK",    "CPU",       "UI_STALL",
                                        "TIMER_STALL"};
    static char detail[40];
    const char* name = previous.fault < DIM(names) ? names[previous.fault] : "?";
    snprintf(detail, sizeof(detail), "%s %u", name, (unsigned)previous.detail);

    line = window->newLine(grid);
    line->padAll(PAD_TINY);
    new StaticText(line, rect_t{}, STR_NB4_LAST_FAULT);
    new StaticText(line, rect_t{}, detail);
  }
#endif

  line = window->newLine(grid);
  line->padAll(PAD_TINY);

  // Free mem
  static std::string pad_STR_BYTES = " " + std::string(STR_BYTES);
  new StaticText(line, rect_t{}, STR_FREE_MEM_LABEL);
  new DynamicNumber(DN_UNSIGNED,
      line, rect_t{}, [] { return availableMemory(); }, COLOR_THEME_PRIMARY1_INDEX, 0,
      nullptr, pad_STR_BYTES.c_str());

#if defined(LUA)
  line = window->newLine(grid);
  line->padAll(PAD_TINY);

  // LUA timing data
  new StaticText(line, rect_t{}, STR_LUA_SCRIPTS_LABEL);
#if PORTRAIT
  line = window->newLine(grid);
  line->padAll(PAD_ZERO);
  line->padLeft(PAD_LARGE);
#endif
  new DebugInfoNumber(DN_UNSIGNED,
      line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
      [] { return 10 * maxLuaDuration; }, STR_DURATION_MS);
  new DebugInfoNumber(DN_UNSIGNED,
      line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
      [] { return 10 * maxLuaInterval; }, STR_INTERVAL_MS);

  line = window->newLine(grid);
  line->padAll(PAD_ZERO);
#if PORTRAIT
  line->padLeft(PAD_LARGE);
#else
  grid.nextCell();
#endif

  // lUA memory data
  new DebugInfoNumber(DN_UNSIGNED,
      line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
      [] { return luaGetMemUsed(lsScripts); }, STR_MEM_USED_SCRIPT);
  new DebugInfoNumber(DN_UNSIGNED,
      line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
      [] { return luaGetMemUsed(lsWidgets); }, STR_MEM_USED_WIDGET);

#if PORTRAIT
  line = window->newLine(grid);
  line->padAll(PAD_ZERO);
  line->padLeft(PAD_LARGE);
#endif

  new DebugInfoNumber(DN_UNSIGNED,
      line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
      [] { return luaExtraMemoryUsage; }, STR_MEM_USED_EXTRA);
#endif

  line = window->newLine(grid);
  line->padAll(PAD_TINY);

  // Stacks data
  new StaticText(line, rect_t{}, STR_FREE_STACK);
#if PORTRAIT
  line = window->newLine(grid2);
  line->padAll(PAD_ZERO);
  line->padLeft(PAD_LARGE);
#endif
  new DebugInfoNumber(DN_UNSIGNED,
      line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
      [] { return task_get_stack_usage(&menusTaskId); }, STR_STACK_MENU);
  new DebugInfoNumber(DN_UNSIGNED,
      line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
      [] { return task_get_stack_usage(&mixerTaskId); }, STR_STACK_MIX);
#if defined(AUDIO)
  new DebugInfoNumber(DN_UNSIGNED,
      line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
      [] { return task_get_stack_usage(&audioTaskId); }, STR_STACK_AUDIO);
#endif

#if defined(DEBUG_LATENCY)
  line = window->newLine(grid2);
  line->padAll(PAD_TINY);

  new StaticText(line, rect_t{}, STR_HEARTBEAT_LABEL);
  if (heartbeatCapture.valid)
    new DebugInfoNumber(DN_UNSIGNED,
        line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
        [] { return heartbeatCapture.count; }, COLOR_THEME_PRIMARY1);
  else
    new StaticText(window, grid.getFieldSlot(), "---");
#endif

#if defined(INTERNAL_GPS)
  if (serialGetModePort(UART_MODE_GPS) >= 0) {
    line = window->newLine(grid);
    line->padAll(PAD_TINY);

    new StaticText(line, rect_t{}, STR_INT_GPS_LABEL);
#if PORTRAIT
    line = window->newLine(grid2);
    line->padAll(PAD_ZERO);
    line->padLeft(PAD_LARGE);
#endif
    new DynamicText(
        line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
        [] {
          return std::string(gpsData.fix ? STR_GPS_FIX_YES : STR_GPS_FIX_NO);
        });
    new DebugInfoNumber(DN_UNSIGNED,
        line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
        [] { return gpsData.numSat; }, STR_GPS_SATS);
    new DebugInfoNumber(DN_UNSIGNED,
        line, rect_t{0, 0, DBG_B_WIDTH, DBG_B_HEIGHT},
        [] { return gpsData.hdop; }, STR_GPS_HDOP);
  }
#endif

  line = window->newLine(grid2);
  line->padAll(PAD_SMALL);

  // Reset
  auto btn = new TextButton(line, rect_t{0, 0, 0, RST_BTN_H}, STR_MENUTORESET,
                            [=]() -> uint8_t {
                              maxMixerDuration = 0;
#if defined(LUA)
                              maxLuaInterval = 0;
                              maxLuaDuration = 0;
#endif
                              return 0;
                            });

  lv_obj_set_grid_cell(btn->getLvObj(), LV_GRID_ALIGN_STRETCH, 0, DBG_COL_CNT,
                       LV_GRID_ALIGN_CENTER, 0, 1);
}
