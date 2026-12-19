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

#include "lcd.h"

#include <lvgl/lvgl.h>

#include "bitmapbuffer.h"
#include "board.h"
#include "etx_lv_theme.h"
#if defined(RADIO_NB4_FAMILY) && !defined(BOOT)
#include "nb4_latency.h"
#include "nb4_ui_perf.h"
#include <atomic>
#include <algorithm>
#if !defined(SIMU)
#include "os/sleep.h"
#include "os/task.h"
#include "os/time.h"
#endif
#endif
#if (!LV_USE_GPU_STM32_DMA2D && !defined(SIMU)) || defined(RADIO_NB4_FAMILY)
#include "dma2d.h"
#endif

#if LV_MEM_CUSTOM == 0
char LVGL_MEM_BUFFER[LV_MEM_SIZE] __SDRAM __ALIGNED(16);

char* get_lvgl_mem(int nbytes)
{
  UNUSED(nbytes);
  return LVGL_MEM_BUFFER;
}
#endif

#if defined(LCD_DUAL_ORIENTATION) && !defined(BOOT)
// Runtime dimensions shared by native layouts; persisted data stays invariant.
coord_t lcdWidth = LCD_W;
coord_t lcdHeight = LCD_H;
#endif

pixel_t LCD_FIRST_FRAME_BUFFER[DISPLAY_BUFFER_SIZE] __SDRAM __ALIGNED(64);
pixel_t LCD_SECOND_FRAME_BUFFER[DISPLAY_BUFFER_SIZE] __SDRAM __ALIGNED(64);

static lv_disp_draw_buf_t disp_buf;
static lv_disp_drv_t disp_drv;

#if defined(RADIO_NB4_FAMILY) && !defined(BOOT)
// One LVGL drawing buffer plus two physical scanout buffers. The panel always
// scans 320x480; LVGL rotates dirty rectangles and input coordinates together.
static pixel_t nb4ScanBuffer[DISPLAY_BUFFER_SIZE] __SDRAM __ALIGNED(64);
static pixel_t* nb4Front = LCD_SECOND_FRAME_BUFFER;
static pixel_t* nb4Back = nb4ScanBuffer;

// Keep the horizontal extent changed on every physical row. A single vertical
// bounding box made two small updates near opposite edges copy almost the
// complete 307 KiB frame into the next back buffer.
struct Nb4DirtyRows {
  uint32_t present[(LCD_PHYS_H + 31) / 32] = {};
  uint16_t left[LCD_PHYS_H];
  uint16_t right[LCD_PHYS_H];
};
static Nb4DirtyRows nb4DirtyStorage[2];
static Nb4DirtyRows* nb4Dirty = &nb4DirtyStorage[0];
static Nb4DirtyRows* nb4Sync = &nb4DirtyStorage[1];
static bool nb4SyncPending = false;
static std::atomic<uint32_t> presentedSize{(LCD_PHYS_W << 16) | LCD_PHYS_H};

static void nb4MarkDirty(const lv_area_t& area)
{
  for (int y = area.y1; y <= area.y2; ++y) {
    const uint32_t bit = uint32_t(1) << (unsigned(y) % 32);
    auto& word = nb4Dirty->present[unsigned(y) / 32];
    if (!(word & bit)) {
      word |= bit;
      nb4Dirty->left[y] = area.x1;
      nb4Dirty->right[y] = area.x2;
    } else {
      nb4Dirty->left[y] = std::min<uint16_t>(nb4Dirty->left[y], area.x1);
      nb4Dirty->right[y] = std::max<uint16_t>(nb4Dirty->right[y], area.x2);
    }
  }
}

// Outside the rows changed by the last frame the two scanout buffers are
// identical, so a run of changed rows can be copied as its bounding rectangle:
// the extra pixels are already equal. One DMA2D transfer per run replaces a
// CPU memcpy per row; the F429 has no data cache, and DMA2D moves SDRAM to
// SDRAM in bursts several times faster than the core.
static void nb4CopyRect(pixel_t* dest, const pixel_t* src, unsigned x,
                        unsigned y, unsigned w, unsigned h, unsigned srcStride,
                        unsigned srcX, unsigned srcY)
{
  DMACopyBitmap((uint16_t*)dest, LCD_PHYS_W, LCD_PHYS_H, x, y,
                (const uint16_t*)src, srcStride, 0, srcX, srcY, w, h);
}

static void nb4SynchroniseBackBuffer()
{
  int runStart = -1;
  unsigned runLeft = 0, runRight = 0;
  auto flush = [&](int endRow) {
    if (runStart < 0) return;
    nb4CopyRect(nb4Back, nb4Front, runLeft, runStart, runRight - runLeft + 1,
                endRow - runStart, LCD_PHYS_W, runLeft, runStart);
    runStart = -1;
  };
  for (unsigned y = 0; y < LCD_PHYS_H; ++y) {
    const uint32_t bit = uint32_t(1) << (y % 32);
    if (!(nb4Sync->present[y / 32] & bit)) {
      flush(y);
      continue;
    }
    const unsigned left = nb4Sync->left[y], right = nb4Sync->right[y];
    if (runStart < 0) {
      runStart = y; runLeft = left; runRight = right;
    } else {
      runLeft = std::min(runLeft, left);
      runRight = std::max(runRight, right);
    }
  }
  flush(LCD_PHYS_H);
  memset(nb4Sync->present, 0, sizeof(nb4Sync->present));
  DMAWait();
}

#if !defined(SIMU)
// When the present was handed to the panel, and how long the interface will
// wait for the acknowledgement before giving up on it. The panel scans at
// about 60 Hz, so this is several frames: long enough that a late interrupt
// cannot still be in flight, short enough not to be felt.
static volatile uint32_t presentArmedAt = 0;
constexpr uint32_t PresentTimeoutMs = 100;
#endif

void lcdPresentedSize(unsigned* width, unsigned* height)
{
  auto size = presentedSize.load(std::memory_order_acquire);
  *width = size >> 16; *height = size & 0xffff;
}

bool lcdSetOrientation(bool landscape)
{
  auto display = lv_disp_get_default();
  if (!display) return false;
  const auto rotation = landscape ? LV_DISP_ROT_90 : LV_DISP_ROT_NONE;
  if (lv_disp_get_rotation(display) == rotation) {
    lcdWidth = landscape ? LCD_PHYS_H : LCD_PHYS_W;
    lcdHeight = landscape ? LCD_PHYS_W : LCD_PHYS_H;
    return true;
  }
  if (lv_disp_get_draw_buf(display)->flushing) return false;
  for (auto input = lv_indev_get_next(nullptr); input; input = lv_indev_get_next(input)) {
    lv_indev_reset(input, nullptr);
    lv_indev_wait_release(input);
  }
  lcdWidth = landscape ? LCD_PHYS_H : LCD_PHYS_W;
  lcdHeight = landscape ? LCD_PHYS_W : LCD_PHYS_H;
  lv_disp_set_rotation(display, rotation);
  return true;
}

#endif

// Call backs
static void (*lcd_flush_cb)(lv_disp_drv_t*, uint16_t* buffer,
                            const rect_t& area) = nullptr;

void lcdSetFlushCb(void (*cb)(lv_disp_drv_t*, uint16_t*, const rect_t&))
{
  lcd_flush_cb = cb;
}

#if defined(RADIO_NB4_FAMILY) && !defined(BOOT)
uint16_t* lcdSpareCanvas(unsigned* width, unsigned* height, bool* landscape)
{
  if (width) *width = LCD_PHYS_W;
  if (height) *height = LCD_PHYS_H;
  if (landscape) *landscape = lcdWidth > lcdHeight;
  return (uint16_t*)nb4Back;
}

void lcdPresentSpare()
{
  // The double buffer bookkeeping is reset rather than maintained: this is
  // reached when the interface has stopped and nothing else will draw again.
  auto canvas = nb4Back;
  nb4Back = nb4Front;
  nb4Front = canvas;
  memset(nb4DirtyStorage[0].present, 0, sizeof(nb4DirtyStorage[0].present));
  memset(nb4DirtyStorage[1].present, 0, sizeof(nb4DirtyStorage[1].present));
  if (lcd_flush_cb) lcd_flush_cb(&disp_drv, nb4Front, {0, 0, LCD_PHYS_W, LCD_PHYS_H});
}
#endif

#if defined(SIMU)
// Only used in simulator to prevent lock up when closing simulator
// TODO: find a better way to handle this
static void (*lcd_wait_cb)(lv_disp_drv_t*) = nullptr;
void lcdSetWaitCb(void (*cb)(lv_disp_drv_t*)) { lcd_wait_cb = cb; }
#endif

extern "C" void lcdFlushed()
{
#if defined(RADIO_NB4_FAMILY) && !defined(BOOT) && !defined(SIMU)
  presentArmedAt = 0;
#endif
#if defined(RADIO_NB4_FAMILY) && !defined(BOOT)
  nb4TouchLatencyPresented();
  nb4UiPerfPresented();
#endif
  lv_disp_flush_ready(&disp_drv);
}

void lcdRefresh() {}

static void flushLcd(lv_disp_drv_t* disp_drv, const lv_area_t* area,
                     lv_color_t* color_p)
{
#if defined(RADIO_NB4_FAMILY) && !defined(BOOT)
  // LVGL's software rotation gives physical coordinates here. Assemble all
  // chunks before presenting at vertical blank; never scan a partial buffer.
  if (area->x1 < 0 || area->y1 < 0 || area->x2 >= LCD_PHYS_W || area->y2 >= LCD_PHYS_H) {
    lv_disp_flush_ready(disp_drv);
    return;
  }
  const unsigned width = area->x2 - area->x1 + 1;
  const uint32_t copyStart = nb4UiPerfNowUs();
  // The preceding flush was acknowledged at vertical blank. Its old front
  // buffer is now free; synchronise only the pixels that actually changed.
  // Landscape rotation often splits one frame into many small chunks.
  // Only the first chunk after a swap needs to scan the 480 dirty rows.
  if (nb4SyncPending) {
    nb4SynchroniseBackBuffer();
    nb4SyncPending = false;
  }
  const unsigned height = area->y2 - area->y1 + 1;
  nb4CopyRect(nb4Back, (const pixel_t*)color_p, area->x1, area->y1, width,
              height, width, 0, 0);
  nb4MarkDirty(*area);
  nb4UiPerfArea(width * height);
  // LVGL may draw into color_p again as soon as this returns.
  DMAWait();
  nb4UiPerfCopy(nb4UiPerfNowUs() - copyStart);
  if (!lv_disp_flush_is_last(disp_drv)) {
    lv_disp_flush_ready(disp_drv);
    return;
  }
  auto oldFront = nb4Front; nb4Front = nb4Back; nb4Back = oldFront;
  std::swap(nb4Dirty, nb4Sync);
  nb4SyncPending = true;
  memset(nb4Dirty->present, 0, sizeof(nb4Dirty->present));
  presentedSize.store((uint32_t(lcdWidth) << 16) | lcdHeight, std::memory_order_release);
  nb4TouchLatencyFrameQueued();
  nb4UiPerfFrameQueued();
#if !defined(SIMU)
  presentArmedAt = time_get_ms() | 1;  // never zero, which means "not armed"
#endif
  if (lcd_flush_cb) lcd_flush_cb(disp_drv, nb4Front, {0, 0, LCD_PHYS_W, LCD_PHYS_H});
  else lv_disp_flush_ready(disp_drv);
  return;
#endif
  // we're only interested in the last flush in direct mode
  if (disp_drv->direct_mode && !lv_disp_flush_is_last(disp_drv)) {
    lv_disp_flush_ready(disp_drv);
    return;
  }

#if defined(DEBUG_WINDOWS)
  if (area->x1 != 0 || area->x2 != LCD_W - 1 || area->y1 != 0 ||
      area->y2 != LCD_H - 1) {
    TRACE("partial refresh @ 0x%p {%d,%d,%d,%d}", color_p, area->x1, area->y1,
          area->x2, area->y2);
  } else {
    TRACE("full refresh @ 0x%p", color_p);
  }
#endif

  if (lcd_flush_cb) {
    rect_t copy_area = {area->x1, area->y1, area->x2 - area->x1 + 1,
                        area->y2 - area->y1 + 1};

    lcd_flush_cb(disp_drv, (uint16_t*)color_p, copy_area);
  } else {
    lcdFlushed();
  }
}

#if defined(RADIO_NB4_FAMILY) && !defined(BOOT) && !defined(SIMU)
// LVGL waits here for the panel to acknowledge a present. With the display
// rotated it waits once per frame, inside its rotation loop, and the
// acknowledgement is up to a whole frame period away; without a callback it
// spins on the flag and burns the interface's time slice for nothing. Hand the
// time back instead.
//
// The wait also gets a deadline. Only the line interrupt clears the flag, so
// if it never arrives the buffer is never released and the interface spins on
// it for the rest of the session while the mixer carries on none the wiser: a
// dead screen on a radio that is still driving the car. Releasing the buffer
// early can at worst tear one frame, which the next one repairs. A wedged
// interface repairs nothing.
//
// Before the scheduler starts there is nothing to hand the time to and the
// millisecond tick does not advance, so the boot path keeps the plain spin.
static void waitForPresent(lv_disp_drv_t* drv)
{
  if (!scheduler_is_running()) return;
  const uint32_t waitStart = nb4UiPerfNowUs();
  sleep_ms(1);
  nb4UiPerfWait(nb4UiPerfNowUs() - waitStart);
  const uint32_t armed = presentArmedAt;
  if (armed && time_get_ms() - armed > PresentTimeoutMs) {
    presentArmedAt = 0;
    lv_disp_flush_ready(drv);
  }
}
#endif

// Same accounting as LVGL's LV_USE_PERF_MONITOR, without the overlay
#define PERF_WINDOW_MS 300

static uint32_t perf_elaps_sum = 0;
static uint32_t perf_frame_cnt = 0;
static uint32_t perf_last_time = 0;
static uint32_t perf_fps = 0;

static void perfUpdate()
{
  if (lv_tick_elaps(perf_last_time) >= PERF_WINDOW_MS) {
    perf_last_time = lv_tick_get();

    uint32_t period = LV_DISP_DEF_REFR_PERIOD;
    lv_disp_t* disp = lv_disp_get_default();
    if (disp && disp->refr_timer) period = disp->refr_timer->period;
    uint32_t fps_limit = 1000 / period;

    if (perf_frame_cnt == 0) {
      perf_fps = fps_limit;
    } else {
      if (perf_elaps_sum == 0) perf_elaps_sum = 1;
      perf_fps = (1000 * perf_frame_cnt) / perf_elaps_sum;
      if (perf_fps > fps_limit) perf_fps = fps_limit;
    }
    perf_elaps_sum = 0;
    perf_frame_cnt = 0;
  }
}

static void perfMonitorCb(lv_disp_drv_t* disp_drv, uint32_t time, uint32_t px)
{
  perfUpdate();
  if (px > 5000) {
    perf_elaps_sum += time;
    perf_frame_cnt++;
  }
}

void lcdGetPerfStats(uint32_t& fps, uint32_t& taskload)
{
  perfUpdate();
  fps = perf_fps;
  taskload = 100 - lv_timer_get_idle();
}

static void clear_frame_buffers()
{
#if defined(RADIO_NB4_FAMILY) && !defined(BOOT)
  memset(nb4ScanBuffer, 0, sizeof(nb4ScanBuffer));
#endif
  memset(LCD_FIRST_FRAME_BUFFER, 0, sizeof(LCD_FIRST_FRAME_BUFFER));
  memset(LCD_SECOND_FRAME_BUFFER, 0, sizeof(LCD_SECOND_FRAME_BUFFER));
}

static void init_lvgl_disp_drv()
{
  int direct_mode = 1;
#if defined(LCD_VERTICAL_INVERT)
#if defined(RADIO_F16)
  direct_mode = (hardwareOptions.pcbrev > 0) ? 1 : 0;
#else
  direct_mode = 0;
#endif
#endif

#if defined(RADIO_NB4_FAMILY) && !defined(BOOT)
  direct_mode = 0;
#endif
  lv_disp_draw_buf_init(&disp_buf,
                        LCD_FIRST_FRAME_BUFFER,
                        direct_mode ? LCD_SECOND_FRAME_BUFFER : nullptr,
                        LCD_W * LCD_H);
  lv_disp_drv_init(&disp_drv); /*Basic initialization*/

  disp_drv.draw_buf = &disp_buf; /*Set an initialized buffer*/
  disp_drv.flush_cb = flushLcd;  /*Set a flush callback to draw to the display*/
  disp_drv.monitor_cb = perfMonitorCb;
#if defined(SIMU)
  disp_drv.wait_cb = lcd_wait_cb; /*Set a wait callback*/
#elif defined(RADIO_NB4_FAMILY) && !defined(BOOT)
  disp_drv.wait_cb = waitForPresent;
#endif

  disp_drv.hor_res = LCD_W; /*Set the horizontal resolution in pixels*/
  disp_drv.ver_res = LCD_H; /*Set the vertical resolution in pixels*/
  disp_drv.direct_mode = direct_mode;
#if defined(RADIO_NB4_FAMILY) && !defined(BOOT)
  disp_drv.hor_res = LCD_PHYS_W;
  disp_drv.ver_res = LCD_PHYS_H;
  disp_drv.sw_rotate = 1;
#endif
}

void lcdInitDisplayDriver()
{
  static bool lcdDriverStarted = false;
  // we already have a display: exit
  if (lcdDriverStarted) return;
  lcdDriverStarted = true;

#if !LV_USE_GPU_STM32_DMA2D && !defined(SIMU)
  DMAInit();
#endif

  // Full LVGL init in firmware mode
  lv_init();
  // Initialise styles
  useMainStyle();

  // Clear buffers first
  clear_frame_buffers();
#if defined(RADIO_NB4_FAMILY) && !defined(BOOT)
  lcdSetInitalFrameBuffer(LCD_SECOND_FRAME_BUFFER);
#else
  lcdSetInitalFrameBuffer(LCD_FIRST_FRAME_BUFFER);
#endif

  // Init hardware LCD driver
  lcdInit();
  backlightInit();

  init_lvgl_disp_drv();

  // Register the driver and save the created display object
  lv_disp_drv_register(&disp_drv);

  // remove all styles on default screen (makes it transparent as well)
  lv_obj_remove_style_all(lv_scr_act());
}
