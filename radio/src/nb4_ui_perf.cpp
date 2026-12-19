/* Copyright (C) Gaston Gelhorn
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "nb4_ui_perf.h"

#if defined(RADIO_NB4_FAMILY)

#include "timers_driver.h"

namespace {

// Everything below is written by the interface task, except the present hook,
// which runs in the LTDC interrupt and only touches the presented/view words.
// Each is a single aligned word; a torn read costs one diagnostic sample.
constexpr uint32_t kWindowUs = 1000000;

struct Window {
  uint32_t startedAt = 0;
  uint32_t loops = 0, pixels = 0, areas = 0;
  uint64_t loopSum = 0;
  uint32_t loopMax = 0, gapMax = 0, storageMax = 0;
  uint64_t lvglSum = 0;
  uint32_t lvglMax = 0;
  uint64_t windowSum = 0;
  uint64_t copySum = 0;
  uint64_t waitSum = 0;
};

Window current;
// Only the interrupt writes this counter. Sample by subtraction so a
// presentation between the read and the window rollover cannot get lost.
volatile uint32_t presented = 0;
uint32_t previousCount = 0;
uint32_t previousEnd = 0;
bool havePreviousEnd = false;
Nb4UiPerf published = {};
Nb4UiPerf samples[30] = {};
unsigned sampleNext=0, sampleCount=0;

volatile bool viewPending = false;
volatile bool viewFrameQueued = false;
volatile uint32_t viewStartedAt = 0;
volatile uint32_t viewLastUs = 0;
volatile uint32_t viewMaxUs = 0;
volatile uint32_t views = 0;
bool quietViews = false;

void publishIfDue(uint32_t now)
{
  const uint32_t elapsed = now - current.startedAt;
  if (elapsed < kWindowUs) return;
  const uint32_t count = presented;
  const uint32_t frames = count - previousCount;
  previousCount = count;
  Nb4UiPerf next = {};
  next.elapsedUs = elapsed;
  next.frames = frames;
  next.loops = current.loops;
  next.gapMaxUs = current.gapMax;
  next.storageMaxUs = current.storageMax;
  next.viewLastUs = viewLastUs;
  next.viewMaxUs = viewMaxUs;
  next.views = views;
  next.fps = (uint32_t)((uint64_t)frames * kWindowUs / elapsed);
  if (current.loops) {
    next.loopAvgUs = (uint32_t)(current.loopSum / current.loops);
    next.lvglAvgUs = (uint32_t)(current.lvglSum / current.loops);
    next.windowAvgUs = (uint32_t)(current.windowSum / current.loops);
  }
  next.pixels = current.pixels; next.areas = current.areas;
  next.loopMaxUs = current.loopMax;
  next.lvglMaxUs = current.lvglMax;
  next.copyAvgUs = frames ? (uint32_t)(current.copySum / frames) : 0;
  next.waitAvgUs = frames ? (uint32_t)(current.waitSum / frames) : 0;
  samples[sampleNext] = next;
  sampleNext = (sampleNext + 1) % 30;
  if (sampleCount < 30) ++sampleCount;
  if (frames) published = next;
  current = Window();
  current.startedAt = now;
}

}  // namespace

uint32_t nb4UiPerfNowUs() { return timersGetUsTick(); }

void nb4UiPerfStorage(uint32_t us)
{
  if (us > current.storageMax) current.storageMax = us;
}

void nb4UiPerfLoop(uint32_t start, uint32_t windowsDone, uint32_t end)
{
  const uint32_t windowUs = windowsDone - start;
  const uint32_t lvglUs = end - windowsDone;
  const uint32_t loop = end - start;
  const uint32_t gap = start - previousEnd;
  if (havePreviousEnd && gap > current.gapMax) current.gapMax = gap;
  if (!havePreviousEnd) current.startedAt = start;
  previousEnd = end;
  havePreviousEnd = true;
  ++current.loops;
  current.loopSum += loop;
  current.lvglSum += lvglUs;
  current.windowSum += windowUs;
  if (loop > current.loopMax) current.loopMax = loop;
  if (lvglUs > current.lvglMax) current.lvglMax = lvglUs;
  publishIfDue(end);
}

void nb4UiPerfArea(uint32_t pixels) { current.pixels += pixels; ++current.areas; }

void nb4UiPerfCopy(uint32_t us) { current.copySum += us; }

void nb4UiPerfWait(uint32_t us) { current.waitSum += us; }

void nb4UiPerfFrameQueued()
{
  if (viewPending) viewFrameQueued = true;
}

void nb4UiPerfPresented()
{
  ++presented;
  // Only a frame queued after the view change shows the new view.
  if (!viewPending || !viewFrameQueued) return;
  viewPending = false;
  viewFrameQueued = false;
  const uint32_t elapsed = nb4UiPerfNowUs() - viewStartedAt;
  viewLastUs = elapsed;
  if (elapsed > viewMaxUs) viewMaxUs = elapsed;
  ++views;
}

void nb4UiPerfViewChanged()
{
  // A tap can push several layers (a page and its first dialog); time the
  // whole change from the first one.
  if (viewPending || quietViews) return;
  viewStartedAt = nb4UiPerfNowUs();
  viewFrameQueued = false;
  viewPending = true;
}

void nb4UiPerfQuiet(bool quiet) { quietViews = quiet; }

Nb4UiPerf nb4UiPerfRead()
{
  Nb4UiPerf result = published;
  result.viewLastUs = viewLastUs;
  result.viewMaxUs = viewMaxUs;
  result.views = views;
  return result;
}

unsigned nb4UiPerfSamples(Nb4UiPerf* out, unsigned capacity)
{
  const unsigned count = sampleCount < capacity ? sampleCount : capacity;
  for(unsigned i=0;i<count;++i) out[i]=samples[(sampleNext+30-count+i)%30];
  return count;
}

void nb4UiPerfReset()
{
  sampleCount=sampleNext=0;
  current = Window();
  havePreviousEnd = false;
  previousCount = presented;
  published = {};
  viewPending = viewFrameQueued = false;
  viewLastUs = viewMaxUs = views = 0;
}

#endif  // RADIO_NB4_FAMILY
