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

#pragma once

#include "bitfield.h"
#include "definitions.h"
#include "dataconstants.h"
#include "edgetx_types.h"
#include "myeeprom.h"
#include "edgetx_helpers.h"
#include "pulses_common.h"
#include <cstring>
#include "fifo.h"

#include "hal/module_driver.h"
#include "afhds3_module.h"

#define AFHDS3_MIN_FREQ 50
#define AFHDS3_MAX_FREQ 400
#define AFHDS3_FAILSAFE_MIN -15000
#define AFHDS3_FAILSAFE_MAX 15000

namespace afhds3
{

enum eLNK_EMIStandard {
  LNK_ES_FREE = 0,
  LNK_ES_CE,
  LNK_ES_FCC,
};

enum eDATA_PHYMODE {
  // V0
  CLASSIC_FLCR1_18CH=0,
  CLASSIC_FLCR6_10CH,
  // V1
  ROUTINE_FLCR1_18CH,
  ROUTINE_FLCR6_8CH,
  ROUTINE_LORA_12CH,
  // must be last
  PHYMODE_MAX = ROUTINE_LORA_12CH
};

#if defined(RADIO_NB4)
// NB4 only, stored in the same model field: Kyosho Mini-Z FHSS through the
// FS-RM005 grip module instead of AFHDS3 through the internal module.
constexpr uint8_t NB4_PHY_MINIZ_FHSS = 5;
constexpr uint8_t NB4_MINIZ_CHANNELS = 4;
constexpr uint8_t NB4_MINIZ_LEVEL_MAX = 100;
constexpr uint8_t NB4_MINIZ_LEVEL_DEFAULT = 62; // stock default for both values
// Both are values for the electronics of the car, see the stock manual 7.2/7.3.
enum Nb4MiniZLevel : uint8_t { NB4_MINIZ_STEERING_FORCE, NB4_MINIZ_GYRO_GAIN };

// Selected in the model, whether or not the module is already running.
bool nb4MiniZSelected();
// A resolution change needs a fresh receiver configuration. Until confirmed,
// the pairing and format in the car remain the last working ones.
bool nb4BeginResolutionBind();
bool nb4EndResolutionBind(bool confirm);
bool nb4CanUseUltraFast();
bool nb4SetUltraFast(bool enabled);
// The grip module is the one being addressed right now.
bool nb4MiniZActive();
// The grip module failed to respond or is still recovering from a fault.
bool nb4MiniZLost();
enum Nb4RfMode : uint8_t { NB4_RF_OFF, NB4_RF_AFHDS3, NB4_RF_MINIZ };
Nb4RfMode nb4RfMode();
// Switching between the two modules keeps the car settings and the bound
// AFHDS3 receiver; only turning RF off or on resets them, as before.
bool nb4CanSelectRfMode(Nb4RfMode mode);
bool nb4SelectRfMode(Nb4RfMode mode);
uint8_t nb4MiniZLevel(Nb4MiniZLevel which);
void nb4SetMiniZLevel(Nb4MiniZLevel which, uint8_t value);
#endif

#if defined(AFHDS3_EXT_UART)
typedef SerialData ExtmoduleData;
#else
typedef PulsesData ExtmoduleData;
#endif

#if defined(INTERNAL_MODULE_AFHDS3)
typedef SerialData IntmoduleData;
#endif
uint8_t get_current_rfpower_level( uint8_t module );
extern etx_proto_driver_t ProtoDriver;

void getStatusString(uint8_t module, char* buffer);

bool isConnected(uint8_t module);
#if defined(RADIO_NB4)
enum class BindPhase : uint8_t { Preparing, Searching, Confirming, ManualFinish, Connected, Failed };
BindPhase getBindPhase(uint8_t module);
// Built-in receiver readings remain available without sensor discovery. Times
// are independent: a quality packet must not make an old voltage look fresh.
struct Nb4ReceiverTelemetry {
  uint32_t voltageMv = 0;
  tmr10ms_t voltageTime = 0, qualityTime = 0;
  uint8_t quality = 0;
  bool voltageAvailable = false, qualityAvailable = false;
};
Nb4ReceiverTelemetry getReceiverTelemetry(uint8_t module);
void resetReceiverTelemetry();
#if defined(NB4_RF_UPDATE_BENCH)
uint32_t getMaintenanceDiagnostics(uint8_t module);
#endif
// Read-only version information reported by the internal RF module. `valid` is
// false until the module has answered the version request at least once.
struct Nb4ModuleVersion {
  bool valid = false;
  bool unavailable = false;
  uint8_t replyLen = 0;
  uint32_t productNumber = 0;
  uint32_t hardwareVersion = 0;
  uint32_t firmwareVersion = 0;
  uint32_t rfVersion = 0;
  bool firmwareKnown = false;
};
Nb4ModuleVersion getModuleVersionInfo(uint8_t module);
// Page demand remains optional; connection checks also run without a visible UI.
// Getters are passive. The epoch invalidates inventories after rebind/reconnect.
void requestVersionInfo(uint8_t module);
// Version of whichever module is powered; the grip module is named.
std::string nb4ModuleVersionText();
uint32_t getVersionEpoch(uint8_t module);
// Read-only version information reported by a connected AFHDS3 receiver.
// `valid` is false until a bound receiver has answered the version request.
struct Nb4ReceiverVersion {
  bool valid = false;
  bool unavailable = false;
  uint32_t productNumber = 0;
  // Preserve all five wire words without assigning unverified semantics.
  uint16_t identityWords[5] = {};
  uint16_t firmwareVersion = 0;
};
Nb4ReceiverVersion getReceiverVersionInfo(uint8_t module);
// Human-readable FlySky model name for a receiver product number, or nullptr
// when the number is not in the known table.
const char* receiverModelName(uint32_t productNumber);
#if defined(SIMU)
struct Nb4TransportDiagnostics;
void getDiagnostics(uint8_t module, Nb4TransportDiagnostics& result);
#endif
#endif
void processTelemetryData(uint8_t data, uint8_t module);

}  // namespace afhds3
