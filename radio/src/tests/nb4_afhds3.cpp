/* Copyright (C) Gaston Gelhorn
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "gtests.h"

#if defined(AFHDS3)

#include "pulses/afhds3_transport.h"

using namespace afhds3;

#if defined(RADIO_NB4_FAMILY)
TEST(Nb4Afhds3, UsbClassicUsesEightAxesAndNoNonexistentButtonChannels)
{
  SYSTEM_RESET(); MODEL_RESET();
  g_model.usbJoystickExtMode = 0;
  for (unsigned i = 0; i < MAX_OUTPUT_CHANNELS; ++i) channelOutputs[i] = i * 256 - 1024;
  setupUSBJoystick();
  auto report = usbReport();
  ASSERT_NE(report.ptr, nullptr);
  ASSERT_EQ(report.size, 19);
  EXPECT_EQ(report.ptr[0] | report.ptr[1] | report.ptr[2], 0);
  for (unsigned i = 0; i < 8; ++i)
    EXPECT_EQ(report.ptr[3 + i * 2] | (report.ptr[4 + i * 2] << 8), i * 256);
  static_assert(USBJ_MAX_JOYSTICK_CHANNELS == MAX_OUTPUT_CHANNELS, "USB cannot read removed channels");
}
#endif

#if defined(RADIO_NB4)
TEST(Nb4Afhds3, CarDefaultsAndChannelSelectionNeverExceedEight)
{
  g_model.moduleData[0].type = MODULE_TYPE_FLYSKY_AFHDS3;
  g_model.moduleData[0].channelsStart = 0;
  g_model.moduleData[0].channelsCount = defaultModuleChannels_M8(0);
  EXPECT_EQ(g_model.moduleData[0].channelsCount, -6);
  EXPECT_EQ(sentModuleChannels(0), 2);
  EXPECT_EQ(minModuleChannels(0), 2);
  EXPECT_EQ(maxModuleChannels(0), 8);
  for (int channels = 2; channels <= 8; ++channels) {
    g_model.moduleData[0].channelsCount = channels - 8;
    EXPECT_EQ(sentModuleChannels(0), channels);
  }
  g_model.moduleData[0].channelsCount = 0;
  g_model.moduleData[0].channelsStart = 5;
  EXPECT_EQ(sentModuleChannels(0), 8);
  g_model.moduleData[0].channelsStart = 0;

  g_model.moduleData[0].channelsCount = -8;
  EXPECT_EQ(sentModuleChannels(0), 2);
  g_model.moduleData[0].channelsCount = 4;
  EXPECT_EQ(sentModuleChannels(0), 8);
}
#endif

namespace {

constexpr uint8_t ADDR = 0x14;

uint8_t expectedCrc(const uint8_t* frame, uint8_t len)
{
  uint8_t crc = 0;
  for (uint8_t i = 1; i < len; i++) crc += frame[i];
  return crc ^ 0xff;
}

}  // namespace

TEST(Nb4Afhds3, FrameWithAddressIsTheEdgeTxOne)
{
  uint8_t buffer[64];
  FrameTransport trsp;
  trsp.init(buffer, ADDR);

  uint8_t payload[] = {0x11, 0x22};
  trsp.putFrame(COMMAND::MODULE_READY, FRAME_TYPE::REQUEST_GET_DATA, payload, 2, 7);

  uint32_t size = trsp.getFrameSize();
  ASSERT_GE(size, 8u);
  EXPECT_EQ(buffer[0], 0xC0);              // START
  EXPECT_EQ(buffer[1], ADDR);
  EXPECT_EQ(buffer[2], 7);                 // Index
  EXPECT_EQ(buffer[3], (uint8_t)FRAME_TYPE::REQUEST_GET_DATA);
  EXPECT_EQ(buffer[4], (uint8_t)COMMAND::MODULE_READY);
  EXPECT_EQ(buffer[5], 0x11);
  EXPECT_EQ(buffer[6], 0x22);
  EXPECT_EQ(buffer[size - 1], 0xC0);       // END
  EXPECT_EQ(buffer[size - 2], expectedCrc(buffer, size - 2));
}

TEST(Nb4Afhds3, FrameWithoutAddressIsOneByteShorterAndNothingElseMoves)
{
  uint8_t withAddr[64];
  uint8_t without[64];

  uint8_t payload[] = {0x11, 0x22};

  FrameTransport a;
  a.init(withAddr, ADDR);
  a.putFrame(COMMAND::MODULE_READY, FRAME_TYPE::REQUEST_GET_DATA, payload, 2, 7);
  uint32_t sizeA = a.getFrameSize();

  FrameTransport b;
  b.init(without, ADDR, true);
  b.putFrame(COMMAND::MODULE_READY, FRAME_TYPE::REQUEST_GET_DATA, payload, 2, 7);
  uint32_t sizeB = b.getFrameSize();

  EXPECT_EQ(sizeB, sizeA - 1);
  EXPECT_EQ(without[0], 0xC0);
  EXPECT_EQ(without[1], 7);                // The index occupies the address position
  EXPECT_EQ(without[2], (uint8_t)FRAME_TYPE::REQUEST_GET_DATA);
  EXPECT_EQ(without[3], (uint8_t)COMMAND::MODULE_READY);
  EXPECT_EQ(without[sizeB - 1], 0xC0);

  EXPECT_EQ(without[sizeB - 2], expectedCrc(without, sizeB - 2));
  EXPECT_NE(without[sizeB - 2], withAddr[sizeA - 2]);
}

TEST(Nb4Afhds3, EscapingHidesTheTwoReservedBytes)
{
  uint8_t buffer[64];
  FrameTransport trsp;
  trsp.init(buffer, ADDR);

  uint8_t payload[] = {0xC0, 0xDB};
  trsp.putFrame(COMMAND::MODULE_READY, FRAME_TYPE::REQUEST_GET_DATA, payload, 2, 1);

  uint32_t size = trsp.getFrameSize();
  bool foundEscEnd = false, foundEscEsc = false;
  for (uint32_t i = 1; i + 1 < size; i++) {
    if (buffer[i] == 0xDB && buffer[i + 1] == 0xDC) foundEscEnd = true;
    if (buffer[i] == 0xDB && buffer[i + 1] == 0xDD) foundEscEsc = true;
  }
  EXPECT_TRUE(foundEscEnd);
  EXPECT_TRUE(foundEscEsc);

  // No unescaped C0 byte may appear in the payload.
  for (uint32_t i = 1; i + 1 < size; i++) EXPECT_NE(buffer[i], 0xC0);
}

TEST(Nb4Afhds3, ReceiverAcceptsAGoodFrameAndRejectsABadChecksum)
{
  uint8_t tx[64];
  FrameTransport sender;
  sender.init(tx, ADDR);
  uint8_t payload[] = {0x33};
  sender.putFrame(COMMAND::MODULE_READY, FRAME_TYPE::RESPONSE_DATA, payload, 1, 3);
  uint32_t size = sender.getFrameSize();

  uint8_t rx[64];
  uint8_t count = 0;
  FrameTransport parser;
  parser.init(tx, ADDR);

  bool complete = false;
  for (uint32_t i = 0; i < size; i++) {
    complete = parser.processTelemetryData(tx[i], rx, count, sizeof(rx));
  }
  EXPECT_TRUE(complete);

  AfhdsFrame* f = (AfhdsFrame*)rx;
  EXPECT_EQ(f->address, ADDR);
  EXPECT_EQ(f->frameNumber, 3);
  EXPECT_EQ(f->command, (uint8_t)COMMAND::MODULE_READY);

  tx[4] ^= 0x01;
  count = 0;
  complete = false;
  for (uint32_t i = 0; i < size; i++) {
    complete = parser.processTelemetryData(tx[i], rx, count, sizeof(rx));
  }
  EXPECT_FALSE(complete);
}

TEST(Nb4Afhds3, WithoutAddressTheReceiverFillsTheGapAfterChecking)
{
  uint8_t tx[64];
  FrameTransport sender;
  sender.init(tx, ADDR, true);
  uint8_t payload[] = {0x44};
  sender.putFrame(COMMAND::MODULE_READY, FRAME_TYPE::RESPONSE_DATA, payload, 1, 5);
  uint32_t size = sender.getFrameSize();

  uint8_t rx[64];
  uint8_t count = 0;
  FrameTransport parser;
  parser.init(tx, ADDR, true);

  bool complete = false;
  for (uint32_t i = 0; i < size; i++) {
    complete = parser.processTelemetryData(tx[i], rx, count, sizeof(rx));
  }
  ASSERT_TRUE(complete);

  AfhdsFrame* f = (AfhdsFrame*)rx;
  EXPECT_EQ(f->address, ADDR);
  EXPECT_EQ(f->frameNumber, 5);
  EXPECT_EQ(f->command, (uint8_t)COMMAND::MODULE_READY);
  EXPECT_EQ(count, size + 1);
}

#endif  // AFHDS3

#if defined(RADIO_NB4) && defined(AFHDS3) && (defined(NB4_RF_PROFILE_RECOVERED_LAB))
#include "pulses/afhds3.h"
#include "pulses/afhds3_nb4.h"
#include "targets/pl18/nb4_rf_controller.h"
#include "storage/yaml/yaml_datastructs.h"
#include "storage/yaml/yaml_parser.h"
#include "storage/yaml/yaml_tree_walker.h"
#include "nb4_car_state.h"
#include "nb4_rf_update.h"
#include "nb4_ui_languages.h"
#include "model_init.h"
#include "nb4_racing.h"
#include "mixes.h"
#include "input_mapping.h"
#include "hal/adc_driver.h"
extern uint32_t s_anaFilt[MAX_ANALOG_INPUTS];
#include <vector>

namespace {
class Nb4Afhds3Bind : public ::testing::Test {
 protected:
  void* context = nullptr;
  tmr10ms_t previousTime = 0;
  uint8_t rxBuffer[TELEMETRY_RX_PACKET_SIZE]{};
  uint8_t rxCount = 0;
  std::vector<uint8_t> last;

  void SetUp() override {
    previousTime = g_tmr10ms;
    SYSTEM_RESET(); MODEL_RESET();
    telemetryReset();
    nb4::Nb4RfController::shutdown();
    modulePortInit();
    g_model.moduleData[0].type = MODULE_TYPE_FLYSKY_AFHDS3;
    g_model.moduleData[0].channelsCount = -6;
    g_model.moduleData[0].afhds3.phyMode = CLASSIC_FLCR1_18CH;
    g_model.moduleData[0].afhds3.emi = LNK_ES_CE;
    g_model.moduleData[0].afhds3.telemetry = true;
    context = ProtoDriver.init(0);
    ASSERT_NE(context, nullptr);
    setModuleMode(0, MODULE_MODE_NORMAL);
  }
  void TearDown() override {
    nb4FinishBind(false);
    if (context) ProtoDriver.deinit(context);
    nb4::Nb4RfController::shutdown();
    setModuleMode(0, MODULE_MODE_NORMAL);
    g_tmr10ms = previousTime;
    getConfig(0)->others.lastUpdated = previousTime;
  }
  AfhdsFrame next() {
    ProtoDriver.sendPulses(context, nullptr, nullptr, 0);
    FrameTransport parser;
    uint8_t unused[MODULE_BUFFER_SIZE]{}, decoded[240]{}, count = 0;
    parser.init(unused, ADDR, true, sizeof(unused));
    const auto wire = pulsesGetModuleBuffer(0);
    for (unsigned i = 0; i < MODULE_BUFFER_SIZE; ++i) {
      if (parser.processTelemetryData(wire[i], decoded, count, sizeof(decoded))) {
        last.assign(decoded, decoded + count);
        return *reinterpret_cast<AfhdsFrame*>(decoded);
      }
    }
    ADD_FAILURE();
    return {};
  }
  void receive(COMMAND command, const std::vector<uint8_t>& payload,
               uint8_t index, FRAME_TYPE type = RESPONSE_DATA) {
    uint8_t wire[MODULE_BUFFER_SIZE]{};
    FrameTransport sender;
    sender.init(wire, ADDR, true, sizeof(wire));
    sender.putFrame(command, type, const_cast<uint8_t*>(payload.data()), payload.size(), index);
    ASSERT_GT(sender.getFrameSize(), 0u);
    for (unsigned i = 0; i < sender.getFrameSize(); ++i)
      ProtoDriver.processData(context, wire[i], rxBuffer, &rxCount);
  }
  void ack(const AfhdsFrame& frame, uint8_t value) {
    receive((COMMAND)frame.command, {value}, frame.frameNumber);
  }
  void start(bool bind = true) {
    setModuleMode(0, bind ? MODULE_MODE_BIND : MODULE_MODE_NORMAL);
    EXPECT_EQ(getBindPhase(0), BindPhase::Preparing);
    auto f = next(); ASSERT_EQ(f.command, MODULE_READY); ack(f, 2);
    f = next(); ASSERT_EQ(f.command, MODULE_MODE); ASSERT_EQ(f.value, 1); ack(f, 2);
  }
  void pages(bool bind = true) {
    for (unsigned i = 0; i < 4; ++i) {
      auto f = next(); ASSERT_EQ(f.command, MODULE_SET_CONFIG);
      ASSERT_EQ(f.frameType, REQUEST_SET_EXPECT_DATA);
      ASSERT_EQ(f.value, bind ? 1 : 2); ASSERT_EQ(last[6], i);
      const unsigned sizes[] = {2, Nb4RfConfig::enhanced() ? 78u : 76u, 152, 170};
      ASSERT_EQ(last.size(), sizes[i] + 7);
      // 0xf8 on reset is captured hardware traffic. Intermediate masks need
      // not increase; stock requires the complete low nibble after the batch.
      ack(f, i == 3 ? 0xff : 0xf8);
    }
  }
  void bindCommit() {
    start(); pages();
    auto f = next(); ASSERT_EQ(f.command, MODULE_APPLY_CONFIG);
    ASSERT_EQ(last.size(), 7u); ack(f, 15);
  }
  void learned(uint8_t identity = 0xc0, FRAME_TYPE type = REQUEST_SET_EXPECT_ACK) {
    std::vector<uint8_t> payload(168);
    std::copy(nb4DefaultReceiver, nb4DefaultReceiver + 167, payload.begin() + 1);
    payload[0] = 15; payload[0x41] = identity; payload[0x42] = 0xdb;
    receive(MODULE_APPLY_CONFIG, payload, 81, type);
  }
  void restart() {
    ProtoDriver.deinit(context);
    context = ProtoDriver.init(0); rxCount = 0;
  }
  // Keeps the receiver stream alive for `ticks` 10 ms steps, with a quality
  // record every half second and the telemetry task run on every step.
  void streamFor(unsigned ticks, uint8_t index) {
    for (unsigned i = 0; i < ticks; ++i) {
      ++g_tmr10ms;
      if (i % 50 == 0)
        receive(TELEMETRY_DATA, {0x22, 4, 0xfe, 0x81, 95}, index, REQUEST_SET_NO_RESP);
      telemetryInterrupt10ms();
      telemetryWakeup();
    }
  }
  void connectNormal() {
    bindCommit(); learned(0x44, REQUEST_SET_NO_RESP);
    setModuleMode(0, MODULE_MODE_NORMAL);
    restart(); start(false); pages(false);
    auto run = next(); ASSERT_EQ(run.command, MODULE_MODE); ack(run, 2);
    receive(MODULE_STATE, {4}, 90, REQUEST_SET_NO_RESP);
    ASSERT_TRUE(afhds3::isConnected(0));
    ASSERT_EQ(next().command, CHANNELS_FAILSAFE_DATA);
  }
  AfhdsFrame versionTick(bool demand = true) {
    if (demand) requestVersionInfo(0);
    ++g_tmr10ms;
    auto frame = next();
    if (frame.command == MODULE_STATE) ack(frame, 4);
    return frame;
  }
  AfhdsFrame versionQuery(COMMAND command) {
    for (unsigned i = 0; i < 700; ++i) {
      const auto frame = versionTick();
      if (frame.command == command) return frame;
    }
    ADD_FAILURE() << "Missing version query " << unsigned(command);
    return {};
  }
  std::vector<uint8_t> moduleVersion() {
    std::vector<uint8_t> data(26);
    data[18] = 4; data[19] = 3; data[20] = 2; data[21] = 1;
    data[22] = 8; data[23] = 7; data[24] = 6; data[25] = 5;
    return data;
  }
  std::vector<uint8_t> receiverVersion() {
    std::vector<uint8_t> data(18);
    data[0] = 0x1f; data[1] = 0x70; data[2] = RXSUCCESS; data[3] = 14;
    data[4] = 0x77; data[6] = 1;
    data[8] = 0x34; data[9] = 0x12;
    data[14] = 0x78; data[15] = 0x56;
    return data;
  }
};
}

TEST_F(Nb4Afhds3Bind, Fgr8bRuleMatchesTheReportedProductOnBothRadios) {
  connectNormal();
  auto version = receiverVersion();
  version[4] = 0x07; version[5] = 0x01; version[6] = 0x01; version[7] = 0;  // product 0x10107
  const uint16_t words[5] = {0x205, 0x206, 0x109, 0x114, 0x302};  // identity words are diagnostics only
  for (unsigned i = 0; i < 5; ++i) { version[8 + i * 2] = words[i]; version[9 + i * 2] = words[i] >> 8; }
  const auto module = versionQuery(MODULE_VERSION);
  receive(MODULE_VERSION, moduleVersion(), module.frameNumber);
  const auto receiver = versionQuery(SEND_COMMAND);
  ack(receiver, 2);
  receive(COMMAND_RESULT, version, 95, REQUEST_SET_NO_RESP);
  ASSERT_TRUE(getReceiverVersionInfo(0).valid);
  EXPECT_EQ(getReceiverVersionInfo(0).productNumber, 0x10107u);
  // FGr8B 0x117 from the NB4+ package: both radios share the RF hardware.
  EXPECT_EQ(nb4RfUpdateCandidate(true), 8);
  EXPECT_FALSE(nb4RfUpdateWriteSupported(false)) << "the module reports no catalog product";
}

TEST_F(Nb4Afhds3Bind, VersionConnectionChecksRunWithoutUIAndGettersStayPassiveAtTickWrap) {
  connectNormal();
  for (unsigned i = 0; i < 499; ++i) {
    getModuleVersionInfo(0); getReceiverVersionInfo(0);
    const auto frame = versionTick(false);
    EXPECT_NE(frame.command, MODULE_VERSION); EXPECT_NE(frame.command, SEND_COMMAND);
  }
  unsigned modules = 0, receivers = 0, channels = 0;
  for (unsigned i = 0; i < 1200; ++i) {
    getModuleVersionInfo(0); getReceiverVersionInfo(0);
    const auto frame = versionTick(false);
    if (frame.command == MODULE_VERSION) ++modules;
    if (frame.command == SEND_COMMAND) ++receivers;
    if (frame.command == CHANNELS_FAILSAFE_DATA) ++channels;
  }
  EXPECT_EQ(modules, 3u);
  EXPECT_EQ(receivers, 3u);
  EXPECT_GT(channels, 1100u);
  g_tmr10ms = tmr10ms_t(-6);
  for (unsigned i = 0; i < 200; ++i) {
    const auto frame = versionTick(false);
    EXPECT_NE(frame.command, MODULE_VERSION); EXPECT_NE(frame.command, SEND_COMMAND);
  }
  EXPECT_FALSE(getModuleVersionInfo(MAX_MODULES).valid);
  EXPECT_FALSE(getReceiverVersionInfo(EXTERNAL_MODULE).valid);
}

TEST_F(Nb4Afhds3Bind, VersionTimeoutsAreBoundedAndKeepLiveChannelsAndLink) {
  connectNormal();
  const auto saved = g_model;
  unsigned modules = 0, receivers = 0, channels = 0;
  for (unsigned i = 0; i < 1500; ++i) {
    const auto frame = versionTick();
    if (frame.command == MODULE_VERSION) ++modules;
    else if (frame.command == SEND_COMMAND) {
      ++receivers;
      ASSERT_EQ(last.size(), 10u);
      EXPECT_EQ(last[5], 0x1f); EXPECT_EQ(last[6], 0x70); EXPECT_EQ(last[7], 0);
    } else if (frame.command == CHANNELS_FAILSAFE_DATA) ++channels;
    else EXPECT_EQ(frame.command, MODULE_STATE);
    EXPECT_TRUE(afhds3::isConnected(0));
  }
  EXPECT_EQ(modules, 3u); EXPECT_EQ(receivers, 3u); EXPECT_GT(channels, 1400u);
  EXPECT_TRUE(getModuleVersionInfo(0).unavailable);
  EXPECT_TRUE(getReceiverVersionInfo(0).unavailable);
  EXPECT_EQ(memcmp(saved.nb4RfSettings, g_model.nb4RfSettings, sizeof(saved.nb4RfSettings)), 0);
}

TEST_F(Nb4Afhds3Bind, VersionModuleChecksSequenceLengthAndCachesTheReportedWord) {
  connectNormal();
  receive(MODULE_VERSION, {1}, 90, REQUEST_SET_NO_RESP);
  EXPECT_FALSE(getModuleVersionInfo(0).valid);
  auto query = versionQuery(MODULE_VERSION);
  receive(MODULE_VERSION, moduleVersion(), query.frameNumber + 1);
  EXPECT_FALSE(getModuleVersionInfo(0).valid);
  receive(MODULE_VERSION, std::vector<uint8_t>(6), query.frameNumber);
  EXPECT_FALSE(getModuleVersionInfo(0).valid);
  query = versionQuery(MODULE_VERSION);
  receive(MODULE_VERSION, moduleVersion(), query.frameNumber);
  const auto info = getModuleVersionInfo(0);
  ASSERT_TRUE(info.valid); EXPECT_EQ(info.replyLen, 26);
  EXPECT_TRUE(info.firmwareKnown);
  EXPECT_EQ(info.firmwareVersion, 0x01020304u);
  EXPECT_EQ(info.rfVersion, 0x05060708u);
  for (unsigned i = 0; i < 200; ++i)
    EXPECT_NE(versionTick().command, MODULE_VERSION);
}

TEST_F(Nb4Afhds3Bind, VersionReceiverNeedsSolicitedCompleteResultNotJustUartReply) {
  connectNormal();
  receive(COMMAND_RESULT, receiverVersion(), 92, REQUEST_SET_NO_RESP);
  EXPECT_FALSE(getReceiverVersionInfo(0).valid);
  const auto module = versionQuery(MODULE_VERSION);
  receive(MODULE_VERSION, moduleVersion(), module.frameNumber);
  const auto receiver = versionQuery(SEND_COMMAND);
  ack(receiver, 2);
  EXPECT_FALSE(getReceiverVersionInfo(0).valid);
  for (unsigned i = 0; i < 5; ++i)
    EXPECT_NE(versionTick().command, SEND_COMMAND); // Wait for the RF result.
  auto invalid = receiverVersion(); invalid.pop_back();
  receive(COMMAND_RESULT, invalid, 93, REQUEST_SET_NO_RESP);
  EXPECT_FALSE(getReceiverVersionInfo(0).valid);
  invalid = receiverVersion(); invalid[2] = 0xff;
  receive(COMMAND_RESULT, invalid, 94, REQUEST_SET_NO_RESP);
  EXPECT_FALSE(getReceiverVersionInfo(0).valid);
  receive(COMMAND_RESULT, receiverVersion(), 95, REQUEST_SET_NO_RESP);
  const auto info = getReceiverVersionInfo(0);
  ASSERT_TRUE(info.valid); EXPECT_EQ(info.firmwareVersion, 0x5678);
  EXPECT_EQ(info.identityWords[0], 0x1234);
  EXPECT_EQ(info.identityWords[3], 0x5678);
  EXPECT_EQ(info.productNumber, 0x00010077u);
  receive(MODULE_STATE, {3}, 96, REQUEST_SET_NO_RESP);
  EXPECT_FALSE(getReceiverVersionInfo(0).valid);
  receive(COMMAND_RESULT, receiverVersion(), 97, REQUEST_SET_NO_RESP);
  EXPECT_FALSE(getReceiverVersionInfo(0).valid);
  receive(MODULE_STATE, {4}, 98, REQUEST_SET_NO_RESP);
  EXPECT_FALSE(getReceiverVersionInfo(0).valid);
  restart();
  EXPECT_FALSE(getModuleVersionInfo(0).valid);
  EXPECT_FALSE(getReceiverVersionInfo(0).valid);
}

TEST_F(Nb4Afhds3Bind, VersionReplyCannotReleasePendingLiveStatePoll) {
  connectNormal();
  const auto query = versionQuery(MODULE_VERSION);
  g_tmr10ms += 21;
  const auto poll = next(); ASSERT_EQ(poll.command, MODULE_STATE);
  receive(MODULE_VERSION, moduleVersion(), query.frameNumber);
  ASSERT_TRUE(getModuleVersionInfo(0).valid);
  const auto repeated = next();
  EXPECT_EQ(repeated.command, MODULE_STATE);
  EXPECT_EQ(repeated.frameNumber, poll.frameNumber);
  ack(poll, 4);
  EXPECT_TRUE(afhds3::isConnected(0));
}

TEST_F(Nb4Afhds3Bind, VersionDemandCannotRearmExhaustedConnectionCheckAtTickWrap) {
  connectNormal();
  for (unsigned i = 0; i < 1500; ++i) versionTick(false);
  requestVersionInfo(0);
  for (unsigned i = 0; i < 700; ++i)
    EXPECT_NE(versionTick(false).command, MODULE_VERSION);
  g_tmr10ms = tmr10ms_t(-6);
  for (unsigned i = 0; i < 200; ++i)
    EXPECT_NE(versionTick(false).command, MODULE_VERSION);
}

TEST_F(Nb4Afhds3Bind, VersionOneWayLinkNeverQueriesReceiverAndSharedNamesStayHonest) {
  g_model.moduleData[0].afhds3.telemetry = false;
  connectNormal();
  for (unsigned i = 0; i < 1200; ++i)
    EXPECT_NE(versionTick().command, SEND_COMMAND);
  EXPECT_FALSE(getReceiverVersionInfo(0).valid);
  EXPECT_STREQ(receiverModelName(0x12340006), "FTr4/FGr4S/FGr4P");
  EXPECT_EQ(receiverModelName(0xffffffff), nullptr);
}

TEST_F(Nb4Afhds3Bind, VersionLateResultsAndBindingCannotReuseCachedInformation) {
  connectNormal();
  auto query = versionQuery(MODULE_VERSION);
  g_tmr10ms += 31;
  receive(MODULE_VERSION, moduleVersion(), query.frameNumber);
  EXPECT_FALSE(getModuleVersionInfo(0).valid);
  query = versionQuery(MODULE_VERSION);
  receive(MODULE_VERSION, moduleVersion(), query.frameNumber);
  ASSERT_TRUE(getModuleVersionInfo(0).valid);
  const auto receiver = versionQuery(SEND_COMMAND);
  ack(receiver, 2);
  g_tmr10ms += 31;
  receive(COMMAND_RESULT, receiverVersion(), 91, REQUEST_SET_NO_RESP);
  EXPECT_FALSE(getReceiverVersionInfo(0).valid);
  setModuleMode(0, MODULE_MODE_BIND);
  EXPECT_EQ(next().command, MODULE_READY);
  EXPECT_FALSE(getModuleVersionInfo(0).valid);
  EXPECT_FALSE(getReceiverVersionInfo(0).valid);
}

TEST_F(Nb4Afhds3Bind, MaintenanceOwnershipInvalidatesBothVersionCachesBeforeFirmwareCanRestart) {
  connectNormal();
  const auto module = versionQuery(MODULE_VERSION);
  receive(MODULE_VERSION, moduleVersion(), module.frameNumber);
  const auto receiver = versionQuery(SEND_COMMAND);
  ack(receiver, 2); receive(COMMAND_RESULT, receiverVersion(), 91, REQUEST_SET_NO_RESP);
  ASSERT_TRUE(getModuleVersionInfo(0).valid); ASSERT_TRUE(getReceiverVersionInfo(0).valid);
  nb4RfUpdateTestReset();
  struct Reset { ~Reset() { nb4RfUpdateTestReset(); } } reset;
  nb4RfUpdateTestStartModule();
  EXPECT_EQ(next().command, 0x23);
  EXPECT_FALSE(getModuleVersionInfo(0).valid); EXPECT_FALSE(getReceiverVersionInfo(0).valid);
}
TEST_F(Nb4Afhds3Bind, MaintenanceHandoverPreservesTheFinalReceiverAckBeforeTheNormalHandshake) {
  connectNormal();
  nb4RfUpdateTestReset();
  struct Reset { ~Reset() { nb4RfUpdateTestReset(); } } reset;
  nb4RfUpdateTestStartModule();
  ASSERT_EQ(next().command,0x23);
  receive((COMMAND)0x32,{2},90,REQUEST_SET_EXPECT_ACK);
  nb4RfUpdateTestReset();
  const auto pending=next(); ASSERT_EQ(pending.command,MODULE_MODE);
  ASSERT_EQ(pending.value,1);
  Nb4TransportDiagnostics sent; getDiagnostics(0,sent);
  ASSERT_EQ(sent.lastTxSize,6u);
  EXPECT_EQ(sent.lastTx[1],90); EXPECT_EQ(sent.lastTx[2],RESPONSE_ACK);
  EXPECT_EQ(sent.lastTx[3],0x32);
  const auto standby=next();
  EXPECT_EQ(standby.frameNumber,pending.frameNumber); ack(standby,2);
  pages(false);
  const auto run=next(); ASSERT_EQ(run.command,MODULE_MODE); ack(run,2);
  receive(MODULE_STATE,{4},91,REQUEST_SET_NO_RESP);
  EXPECT_TRUE(afhds3::isConnected(0));
}
TEST_F(Nb4Afhds3Bind, DrivingLockKeepsTheLinkStreamingWithEveryChannelNeutral) {
  connectNormal();
  channelOutputs[0] = 1024; channelOutputs[1] = -1024;
  nb4RfUpdateTestReset();
  struct Reset { ~Reset() { nb4RfUpdateTestReset(); } } reset;
  nb4RfUpdateTestRequireRecovery(true);
  for (unsigned i = 0; i < 3; ++i) {
    const auto locked = next(); ASSERT_EQ(locked.command, CHANNELS_FAILSAFE_DATA);
    EXPECT_EQ(locked.value, 1); ASSERT_EQ(last[6], 2);
    for (unsigned c = 0; c < 2; ++c)
      EXPECT_EQ(int16_t(last[7 + c * 2] | uint16_t(last[8 + c * 2]) << 8), 0) << "channel " << c;
  }
  nb4RfUpdateTestReset();
  const auto live = next(); ASSERT_EQ(live.command, CHANNELS_FAILSAFE_DATA);
  EXPECT_EQ(live.value, 1);
  EXPECT_EQ(int16_t(last[7] | uint16_t(last[8]) << 8), 10240);
  EXPECT_EQ(int16_t(last[9] | uint16_t(last[10]) << 8), -10240);
}

TEST(Nb4Afhds3, DiagnosticReplyCannotCompleteAnotherCommandWithTheSameOpcode) {
  uint8_t buffer[MODULE_BUFFER_SIZE]{};
  Transport transport; transport.init(buffer, nullptr, ADDR);
  uint8_t version[] = {0x1f, 0x70, 0};
  transport.putReadOnlyFrame(SEND_COMMAND, REQUEST_SET_EXPECT_DATA, version, 3);
  const uint8_t diagnosticIndex = buffer[1];
  uint8_t parameter[] = {0x70, 0x70, 0};
  transport.putFrame(SEND_COMMAND, REQUEST_SET_EXPECT_DATA, parameter, 3);
  const uint8_t parameterIndex = buffer[1];
  ASSERT_NE(diagnosticIndex, parameterIndex);
  auto inject = [&](uint8_t index) {
    uint8_t wire[64]{}, decoded[64]{}, count = 0;
    FrameTransport sender; sender.init(wire, ADDR, true);
    uint8_t value = 2;
    sender.putFrame(SEND_COMMAND, RESPONSE_DATA, &value, 1, index);
    bool complete = false;
    for (unsigned i = 0; i < sender.getFrameSize(); ++i)
      complete |= transport.processTelemetryData(wire[i], decoded, count, sizeof(decoded));
    return complete;
  };
  ASSERT_TRUE(inject(diagnosticIndex));
  EXPECT_TRUE(transport.isReadOnlyReply());
  EXPECT_TRUE(transport.waiting());
  bool error = false;
  EXPECT_TRUE(transport.handleRetransmissions(error)); EXPECT_FALSE(error);
  ASSERT_TRUE(inject(parameterIndex));
  EXPECT_FALSE(transport.isReadOnlyReply()); EXPECT_FALSE(transport.waiting());
}

TEST_F(Nb4Afhds3Bind, ReceiverHomeUsesBuiltInSensorInstancesWithoutDiscovery) {
  bindCommit(); learned();
  allowNewSensors = false;
  // The telemetry record this firmware parses: supply in centivolts, quality
  // as a percentage, and RSSI and noise as separate quarter-dB values whose
  // sign is inverted on the wire.
  receive(TELEMETRY_DATA, {0x22, 5, 0, 0x80, 0x5c, 3, 4, 0xfe, 0x81, 100, 0},
          90, REQUEST_SET_NO_RESP);
  auto home = nb4ReadCarState();
  EXPECT_TRUE(TELEMETRY_STREAMING());
  EXPECT_EQ(home.receiver.value, 8600);
  EXPECT_EQ(home.receiver.validity, Nb4Validity::Valid);
  EXPECT_EQ(home.link.value, 100);
  EXPECT_EQ(home.link.unit, Nb4Unit::Percent);
  EXPECT_EQ(getRxStatLabels()->max, 100);
  for (const auto& sensor : g_model.telemetrySensors) EXPECT_EQ(sensor.id, 0);

  // A traction battery and an unrelated built-in voltage must not replace RX.
  receive(TELEMETRY_DATA, {0x22, 5, 3, 0x80, 0x48, 3}, 92, REQUEST_SET_NO_RESP);
  receive(TELEMETRY_DATA, {0x22, 5, 0, 0x85, 0x90, 1}, 93, REQUEST_SET_NO_RESP);
  EXPECT_EQ(nb4ReadCarState().receiver.value, 8600);
  g_tmr10ms += TELEMETRY_TIMEOUT10ms;
  receive(TELEMETRY_DATA, {0x22, 4, 0xfe, 0x81, 87}, 94, REQUEST_SET_NO_RESP);
  EXPECT_EQ(nb4ReadCarState().receiver.validity, Nb4Validity::Stale);
  EXPECT_EQ(nb4ReadCarState().link.validity, Nb4Validity::Valid);
  restart();
  EXPECT_EQ(nb4ReadCarState().receiver.validity, Nb4Validity::Absent);
}

TEST_F(Nb4Afhds3Bind, ReceiverLossIsNotKeptAliveByModuleAndDoesNotWaitForLowSignalRepeat) {
  bindCommit(); learned();
  setModuleMode(0, MODULE_MODE_NORMAL);
  g_model.disableTelemetryWarning = false;
  g_model.rfAlarms.critical = 40;
  g_tmr10ms += 2000;
  receive(TELEMETRY_DATA,
          {0x22, 5, 0, 0x80, 0x5c, 3, 4, 0xfe, 0x81, 0},
          95, REQUEST_SET_NO_RESP);
  EXPECT_TRUE(TELEMETRY_STREAMING());
  EXPECT_EQ(nb4ReadCarState().receiver.value, 8600);
  telemetryWakeup();
  EXPECT_EQ(telemetryState, TELEMETRY_INIT); // first packet is not announced
  streamFor(NB4_TELEMETRY_SETTLE10ms, 95);
  EXPECT_EQ(telemetryState, TELEMETRY_OK);
  for (unsigned i = 0; i < TELEMETRY_TIMEOUT10ms; ++i) {
    ++g_tmr10ms;
    // The module can keep sending a supply-like record after the receiver is
    // gone. It must neither preserve the link nor appear as an RX voltage.
    receive(TELEMETRY_DATA,
            {0x22, 5, 0, 0x80, 0xe6, 0, 5, 0xfc, 0x82, 0xd2, 0},
            96, REQUEST_SET_NO_RESP);
    telemetryInterrupt10ms();
  }
  telemetryWakeup();
  EXPECT_EQ(telemetryState, TELEMETRY_KO);
  EXPECT_EQ(nb4ReadCarState().link.validity, Nb4Validity::Absent);
  EXPECT_EQ(nb4ReadCarState().receiver.validity, Nb4Validity::Absent);
  // "Recovered" also waits for a continuous stream, not for the first packet.
  receive(TELEMETRY_DATA, {0x22, 4, 0xfe, 0x81, 90}, 97, REQUEST_SET_NO_RESP);
  telemetryWakeup();
  EXPECT_EQ(telemetryState, TELEMETRY_KO);
  streamFor(NB4_TELEMETRY_SETTLE10ms, 97);
  EXPECT_EQ(telemetryState, TELEMETRY_OK);
}

TEST_F(Nb4Afhds3Bind, ConnectIsAnnouncedOnceAfterTheStreamSettles) {
  bindCommit(); learned();
  setModuleMode(0, MODULE_MODE_NORMAL);
  g_model.disableTelemetryWarning = false;
  g_tmr10ms += 2000;
  // Link-up: one quality record, then a pause longer than the stream timeout
  // while the module synchronises, then the regular stream. The radio must
  // not announce the first packet and then report a loss.
  receive(TELEMETRY_DATA, {0x22, 4, 0xfe, 0x81, 95}, 95, REQUEST_SET_NO_RESP);
  telemetryWakeup();
  EXPECT_EQ(telemetryState, TELEMETRY_INIT);
  for (unsigned i = 0; i < TELEMETRY_TIMEOUT10ms + 50; ++i) {
    ++g_tmr10ms;
    telemetryInterrupt10ms();
    telemetryWakeup();
    EXPECT_EQ(telemetryState, TELEMETRY_INIT);
  }
  EXPECT_FALSE(TELEMETRY_STREAMING());
  receive(TELEMETRY_DATA, {0x22, 4, 0xfe, 0x81, 95}, 96, REQUEST_SET_NO_RESP);
  telemetryWakeup();
  EXPECT_EQ(telemetryState, TELEMETRY_INIT);
  for (unsigned i = 0; i < NB4_TELEMETRY_SETTLE10ms - 1; ++i) {
    ++g_tmr10ms;
    if (i % 50 == 0)
      receive(TELEMETRY_DATA, {0x22, 4, 0xfe, 0x81, 95}, 96, REQUEST_SET_NO_RESP);
    telemetryInterrupt10ms();
    telemetryWakeup();
    EXPECT_EQ(telemetryState, TELEMETRY_INIT);
  }
  ++g_tmr10ms;
  telemetryInterrupt10ms();
  telemetryWakeup();
  EXPECT_EQ(telemetryState, TELEMETRY_OK);
  // A short pause inside the settle window restarts it instead of counting.
  receive(TELEMETRY_DATA, {0x22, 4, 0xfe, 0x81, 95}, 97, REQUEST_SET_NO_RESP);
  for (unsigned i = 0; i < TELEMETRY_TIMEOUT10ms + 1; ++i) {
    ++g_tmr10ms; telemetryInterrupt10ms(); telemetryWakeup();
  }
  EXPECT_EQ(telemetryState, TELEMETRY_KO);
  receive(TELEMETRY_DATA, {0x22, 4, 0xfe, 0x81, 95}, 98, REQUEST_SET_NO_RESP);
  for (unsigned i = 0; i < NB4_TELEMETRY_SETTLE10ms / 2; ++i) {
    ++g_tmr10ms; telemetryInterrupt10ms(); telemetryWakeup();
    if (i % 50 == 49)
      receive(TELEMETRY_DATA, {0x22, 4, 0xfe, 0x81, 95}, 98, REQUEST_SET_NO_RESP);
  }
  for (unsigned i = 0; i < TELEMETRY_TIMEOUT10ms + 1; ++i) {
    ++g_tmr10ms; telemetryInterrupt10ms(); telemetryWakeup();
  }
  EXPECT_EQ(telemetryState, TELEMETRY_KO);
  streamFor(NB4_TELEMETRY_SETTLE10ms, 99);
  EXPECT_EQ(telemetryState, TELEMETRY_KO);
  streamFor(1, 99);
  EXPECT_EQ(telemetryState, TELEMETRY_OK);
}

TEST_F(Nb4Afhds3Bind, MalformedOrForeignTelemetryCannotCreateReceiverReadings) {
  bindCommit(); learned();
  for (const std::vector<uint8_t>& payload : std::vector<std::vector<uint8_t>>{
      {0x22}, {0x22, 0}, {0x22, 3, 0xfe, 0x81},
      {0x22, 5, 0, 0x80, 8}, {0x22, 4, 0xff, 0x81, 90},
      {0x22, 4, 0xfe, 0x81, 255}, {0x22, 5, 0, 0x80, 255, 255},
      {0x22, 4, 0xfe, 1, 90}, {0x22, 4, 0xfe, 0x80, 90},
      {0x22, 5, 0, 0x81, 8, 2}, {0x24, 4, 0xfe, 0x81, 90}}) {
    receive(TELEMETRY_DATA, payload, 98, REQUEST_SET_NO_RESP);
    EXPECT_FALSE(TELEMETRY_STREAMING());
    EXPECT_FALSE(getReceiverTelemetry(0).qualityAvailable);
    EXPECT_FALSE(getReceiverTelemetry(0).voltageAvailable);
  }
}

TEST_F(Nb4Afhds3Bind, ReceiverRssiAndQualityKeepDifferentUnitsInSensorDiscovery) {
  bindCommit(); learned(); allowNewSensors = true;
  receive(TELEMETRY_DATA, {0x22, 5, 0xfc, 0x82, 0x2c, 1, 4, 0xfe, 0x81, 83},
          99, REQUEST_SET_NO_RESP);
  bool rssi = false, quality = false;
  for (unsigned i = 0; i < MAX_TELEMETRY_SENSORS; ++i) {
    const auto& s = g_model.telemetrySensors[i];
    if (s.id == 0xfc) {
      rssi = true; EXPECT_EQ(s.unit, UNIT_DBM); EXPECT_EQ(telemetryItems[i].value, -75);
    }
    if (s.id == 0xfe) {
      quality = true; EXPECT_EQ(s.unit, UNIT_PERCENT); EXPECT_EQ(telemetryItems[i].value, 83);
    }
  }
  EXPECT_TRUE(rssi); EXPECT_TRUE(quality);
  allowNewSensors = false;
}

#if defined(AUDIO)
TEST(Nb4Afhds3, ReceiverLossHasAnAudibleFallbackWithoutVoiceFilesAndRespectsMute) {
  extern uint32_t simuTestNonSilentAudioSamples;
  SYSTEM_RESET();
  audioQueue.stopAll();
  const auto oldVolume = currentSpeakerVolume;
  currentSpeakerVolume = VOLUME_LEVEL_MAX;
  simuTestNonSilentAudioSamples = 0;
  g_eeGeneral.beepMode = e_mode_all;
  audioEvent(AU_TELEMETRY_LOST);
  audioQueue.wakeup();
  EXPECT_GT(simuTestNonSilentAudioSamples, 0u);
  audioQueue.stopAll();
  simuTestNonSilentAudioSamples = 0;
  g_eeGeneral.beepMode = e_mode_quiet;
  audioEvent(AU_TELEMETRY_LOST);
  audioQueue.wakeup();
  EXPECT_EQ(simuTestNonSilentAudioSamples, 0u);
  g_eeGeneral.beepMode = e_mode_all;
  currentSpeakerVolume = oldVolume;
}
#endif

TEST_F(Nb4Afhds3Bind, ReplacementDoesNotOverwriteTheWorkingReceiverOnCancelOrTimeout) {
  connectNormal();
  const auto original = g_model;
  for (bool timeout : {false, true}) {
    bindCommit();
    learned(0x73, REQUEST_SET_NO_RESP);
    ASSERT_EQ(getBindPhase(0), BindPhase::Confirming);
    EXPECT_EQ(memcmp(original.nb4RfSettings, g_model.nb4RfSettings, sizeof(g_model.nb4RfSettings)), 0);
    if (timeout) {
      g_tmr10ms += 3001;
      next();
      ASSERT_EQ(getBindPhase(0), BindPhase::Failed);
    }
    EXPECT_FALSE(nb4FinishBind(timeout));  // Even Finish cannot commit after timeout.
    learned(0x88, REQUEST_SET_NO_RESP);  // late notification
    start(false);
    pages(false);
    EXPECT_EQ(last[7 + 0x40], 0x44);
    auto run = next(); ASSERT_EQ(run.command, MODULE_MODE); ack(run, 2);
    EXPECT_EQ(memcmp(original.nb4RfSettings, g_model.nb4RfSettings, sizeof(g_model.nb4RfSettings)), 0);
  }
}

TEST_F(Nb4Afhds3Bind, ReplacementRequiresLinkOrExplicitOneWayFinish) {
  connectNormal();
  for (bool twoWay : {true, false}) {
    g_model.moduleData[0].afhds3.telemetry = twoWay;
    const auto original = g_model;
    const uint8_t id = twoWay ? 0x75 : 0x76;
    bindCommit();
    learned(id, REQUEST_SET_NO_RESP);
    ASSERT_EQ(getBindPhase(0), twoWay ? BindPhase::Confirming : BindPhase::ManualFinish);
    EXPECT_EQ(memcmp(original.nb4RfSettings, g_model.nb4RfSettings, sizeof(g_model.nb4RfSettings)), 0);
    if (twoWay) receive(MODULE_STATE, {4}, 91, REQUEST_SET_NO_RESP);
    ASSERT_TRUE(nb4FinishBind(true));
    EXPECT_TRUE(g_model.nb4HighResolution);
    restart(); start(false); pages(false);
    EXPECT_EQ(last[7 + 0x40], id);
    auto run = next(); ASSERT_EQ(run.command, MODULE_MODE); ack(run, 2);
  }
}

TEST_F(Nb4Afhds3Bind, InactiveFamilyOutputEditsCannotEraseTheSavedReceiver) {
  connectNormal();
  const auto original = g_model;
  g_model.moduleData[0].afhds3.phyMode = ROUTINE_FLCR1_18CH;
  Config_u cfg{};
  Nb4RfConfig temporary;
  temporary.load(cfg);
  ASSERT_FALSE(temporary.bound);
  temporary.save(cfg);
  EXPECT_EQ(memcmp(original.nb4RfSettings, g_model.nb4RfSettings, sizeof(g_model.nb4RfSettings)), 0);
  g_model.moduleData[0].afhds3.phyMode = CLASSIC_FLCR1_18CH;
  temporary.load(cfg);
  EXPECT_TRUE(temporary.bound);
  EXPECT_EQ(temporary.receiver[0x40], 0x44);
}

TEST_F(Nb4Afhds3Bind, ExistingLinkKeepsItsWireDescriptorUntilConfirmedRebind) {
  connectNormal();
  // Simulate the saved record of a car bound before this firmware.
  g_model.nb4HighResolution = 0;
  auto descriptor = [] {
    Nb4RfConfig config;
    auto& cfg = *getConfig(0);
    config.load(cfg);
    uint8_t page[170]{};
    config.page(2, false, cfg, page);
    return page[88];
  };
  ASSERT_EQ(descriptor(), 0x1c);
  const auto original = g_model;
  for (bool confirm : {false, true}) {
    start();
    for (unsigned i = 0; i < 4; ++i) {
      auto f = next();
      ASSERT_EQ(f.command, MODULE_SET_CONFIG);
      if (i == 2) {
        ASSERT_EQ(last[5 + 23], 2);
        EXPECT_EQ(last[5 + 88], 0x1d);
        EXPECT_EQ(last[5 + 89], 0x1d);
        EXPECT_EQ(last[5 + 90], 0x1c);
      }
      ack(f, i == 3 ? 0xff : 0xf8);
    }
    auto commit = next(); ASSERT_EQ(commit.command, MODULE_APPLY_CONFIG);
    ack(commit, 15);
    learned(0x73, REQUEST_SET_NO_RESP);
    ASSERT_EQ(getBindPhase(0), BindPhase::Confirming);
    EXPECT_FALSE(g_model.nb4HighResolution);
    EXPECT_EQ(memcmp(original.nb4RfSettings, g_model.nb4RfSettings, sizeof(g_model.nb4RfSettings)), 0);
    if (confirm) receive(MODULE_STATE, {4}, 90, REQUEST_SET_NO_RESP);
    EXPECT_EQ(nb4FinishBind(confirm), confirm);
    EXPECT_EQ(descriptor(), confirm ? 0x1d : 0x1c);
    EXPECT_EQ(g_model.nb4RfSettings[2 + 0x40], confirm ? 0x73 : 0x44);
    restart(); start(false); pages(false);
    auto run = next(); ASSERT_EQ(run.command, MODULE_MODE); ack(run, 2);
  }
  bindCommit(); learned(0x39, REQUEST_SET_NO_RESP);
  EXPECT_FALSE(nb4FinishBind(true)) << "no link confirmation";
  EXPECT_TRUE(g_model.nb4HighResolution);
  EXPECT_EQ(g_model.nb4RfSettings[2 + 0x40], 0x73);
  restart();
  bindCommit(); learned(0x39, REQUEST_SET_NO_RESP);
  receive(MODULE_STATE, {4}, 91, REQUEST_SET_NO_RESP);
  EXPECT_TRUE(nb4FinishBind(true));
  EXPECT_TRUE(g_model.nb4HighResolution);
  EXPECT_EQ(descriptor(), 0x1d);
}

TEST_F(Nb4Afhds3Bind, RebindingTheSameReceiverSavesItsNewFormatEvenWithIdenticalBytes) {
  connectNormal();
  g_model.nb4HighResolution = 0;
  const auto original = g_model;
  bindCommit();
  learned(0x44, REQUEST_SET_NO_RESP);
  receive(MODULE_STATE, {4}, 91, REQUEST_SET_NO_RESP);
  storageDirtyMsk = 0;
  ASSERT_TRUE(nb4FinishBind(true));
  EXPECT_EQ(memcmp(original.nb4RfSettings, g_model.nb4RfSettings, sizeof(g_model.nb4RfSettings)), 0);
  EXPECT_TRUE(g_model.nb4HighResolution);
  EXPECT_NE(storageDirtyMsk & EE_MODEL, 0);
  restart(); start(false); pages(false);
  EXPECT_EQ(last[7 + 0x40], 0x44);
}

TEST_F(Nb4Afhds3Bind, ResolutionOneWayNeedsManualFinishAndKeepsFailsafeCodes) {
  connectNormal();
  g_model.nb4HighResolution = 0;
  g_model.moduleData[0].afhds3.telemetry = false;
  bindCommit(); learned(0x55, REQUEST_SET_NO_RESP);
  EXPECT_EQ(getBindPhase(0), BindPhase::ManualFinish);
  EXPECT_FALSE(g_model.nb4HighResolution);
  EXPECT_TRUE(nb4FinishBind(true));
  EXPECT_TRUE(g_model.nb4HighResolution);
  g_model.moduleData[0].failsafeMode = FAILSAFE_CUSTOM;
  g_model.failsafeChannels[0] = FAILSAFE_CHANNEL_HOLD;
  g_model.failsafeChannels[1] = FAILSAFE_CHANNEL_NOPULSE;
  for (int count : {2, 4, 8}) {
    g_model.moduleData[0].channelsCount = count - 8;
    Nb4RfConfig config;
    auto& cfg = *getConfig(0);
    config.load(cfg);
    uint8_t page[170]{};
    config.page(2, false, cfg, page);
    EXPECT_EQ(page[23], count);
    EXPECT_EQ(Nb4RfConfig::get16(page + 24), 0x8000);
    EXPECT_EQ(Nb4RfConfig::get16(page + 26), 0x8001);
    EXPECT_EQ(page[88], 0x1d);
    EXPECT_EQ(page[89], 0x1d);
    for (int n = 2; n < 32; ++n) EXPECT_EQ(page[88+n], 0x1c);
  }
}

TEST_F(Nb4Afhds3Bind, UltraFastOnlyChangesTwoChannelDrivingCadence) {
  nb4RacingDefaults(g_model.nb4Racing);
  g_model.moduleData[0].channelsCount = -4;
  EXPECT_FALSE(nb4SetUltraFast(true));
  EXPECT_EQ(sentModuleChannels(0), 4);
  g_model.moduleData[0].channelsCount = -6;
  g_model.nb4Racing.throttleChannel = 3;
  EXPECT_FALSE(nb4SetUltraFast(true));
  g_model.nb4Racing.throttleChannel = 1;
  connectNormal();
  auto before = g_model;
  auto period = []() { Nb4TransportDiagnostics d; getDiagnostics(0, d); return d.periodUs; };
  EXPECT_EQ(period(), 5000);
  ASSERT_TRUE(nb4SetUltraFast(true));
  EXPECT_EQ(next().command, CHANNELS_FAILSAFE_DATA);
  EXPECT_EQ(period(), 2500);
  EXPECT_EQ(memcmp(before.nb4RfSettings, g_model.nb4RfSettings, sizeof(g_model.nb4RfSettings)), 0);
  EXPECT_TRUE(g_model.nb4HighResolution);
  g_tmr10ms += 21;
  const auto poll = next(); EXPECT_EQ(poll.command, MODULE_STATE);
  Nb4TransportDiagnostics initial; getDiagnostics(0, initial);
  for (int i = 1; i < 12; ++i) {
    ProtoDriver.sendPulses(context, nullptr, nullptr, 0);
    Nb4TransportDiagnostics info; getDiagnostics(0, info);
    EXPECT_EQ(info.txFrames - initial.txFrames, unsigned(i / 2));
    ASSERT_EQ(info.lastTxSize, initial.lastTxSize);
    EXPECT_EQ(memcmp(info.lastTx, initial.lastTx, initial.lastTxSize), 0);
  }
  EXPECT_EQ(next().command, CHANNELS_FAILSAFE_DATA);
  ASSERT_TRUE(nb4SetUltraFast(false));
  next(); EXPECT_EQ(period(), 5000);
  ASSERT_TRUE(nb4SetUltraFast(true));
  next(); EXPECT_EQ(period(), 2500);
  start(); EXPECT_EQ(period(), 5000);
}

TEST_F(Nb4Afhds3Bind, BothDriveProfilesPreserveFailsafeRefreshTime) {
  connectNormal();
  for (const bool fast : {false, true, false}) {
    ASSERT_TRUE(nb4SetUltraFast(fast));
    // Synchronize at a refresh. This test holds the poll clock fixed.
    auto untilRefresh = [this]() {
      for (int tick = 1; tick <= 1000; ++tick) {
        const auto frame = next();
        EXPECT_EQ(frame.command, CHANNELS_FAILSAFE_DATA);
        if (frame.value == 2) return tick;  // AFHDS3 failsafe subcommand
      }
      return 0;
    };
    ASSERT_GT(untilRefresh(), 0);
    EXPECT_EQ(untilRefresh(), fast ? 1000 : 500);
  }
}

TEST_F(Nb4Afhds3Bind, HighResolutionUsesAll4096DriveStepsThroughTheWireFrame) {
  MIXER_RESET();
  setDefaultInputs();
  for (int i = 0; i < 2; ++i) {
    auto line = mixAddress(i);
    line->destCh = i;
    line->srcRaw = MIXSRC_FIRST_INPUT + i;
    line->weight = 100;
  }
  nb4RacingDefaults(g_model.nb4Racing);
  g_eeGeneral.stickDeadZone = 0;
  struct Profile { int channels; bool fast; };
  for (const auto& profile : {Profile{2, false}, Profile{2, true},
                              Profile{4, false}, Profile{8, false}}) {
    g_model.moduleData[0].channelsCount = profile.channels - 8;
    memset(g_model.nb4RfSettings, 0, sizeof(g_model.nb4RfSettings));
    g_model.nb4HighResolution = 0;
    ASSERT_TRUE(nb4SetUltraFast(profile.fast));
    restart();
    connectNormal();
    ASSERT_TRUE(g_model.nb4HighResolution);
    Nb4TransportDiagnostics info;
    getDiagnostics(0, info);
    ASSERT_EQ(info.periodUs, profile.fast ? 2500 : 5000);
    if (profile.channels > 2) ASSERT_FALSE(nb4SetUltraFast(true));
    for (int n = 0; n < 4096; ++n) {
      for (int axis = 0; axis < 2; ++axis) {
        const auto stick = expoAddress(axis)->srcRaw - MIXSRC_FIRST_STICK;
        s_anaFilt[inputMappingConvertMode(stick)] = (axis ? 4095 - n : n) * JITTER_ALPHA;
      }
      evalMixes(1);
      // Exercise auxiliary outputs independently of the two driving axes.
      for (int i = 2; i < profile.channels; ++i)
        channelOutputs[i] = (n + 137 * i) % 2048 - 1024;
      auto f = next();
      if (f.command == CHANNELS_FAILSAFE_DATA && f.value == 2) f = next();
      ASSERT_EQ(f.command, CHANNELS_FAILSAFE_DATA);
      ASSERT_EQ(f.value, 1);
      ASSERT_EQ(last[6], profile.channels);
      ASSERT_GE(last.size(), size_t(7 + 2 * profile.channels));
      auto expected = [](int raw) { return (raw - 2048) * 5; };
      ASSERT_EQ(int16_t(Nb4RfConfig::get16(last.data() + 7)), expected(n)) << n;
      ASSERT_EQ(int16_t(Nb4RfConfig::get16(last.data() + 9)), expected(4095 - n)) << n;
      for (int i = 2; i < profile.channels; ++i)
        ASSERT_EQ(int16_t(Nb4RfConfig::get16(last.data() + 7 + 2 * i)), channelOutputs[i] * 10);
    }
  }
}

TEST_F(Nb4Afhds3Bind, FineDirectMixHonoursLimitsReversalRacingAndDeadZone) {
  MIXER_RESET();
  nb4RacingDefaults(g_model.nb4Racing);
  // Even a car with an older binding uses full precision in the mixer.
  g_model.nb4HighResolution = 0;
  g_eeGeneral.stickDeadZone = 0;
  for (unsigned i = 0; i < 2; ++i) {
    auto line = mixAddress(i);
    line->destCh = i;
    line->srcRaw = MIXSRC_FIRST_STICK + i;
    line->weight = 100;
    s_anaFilt[inputMappingConvertMode(i)] = (2048 + 101) * JITTER_ALPHA;
  }
  evalMixes(1);
  EXPECT_EQ(nb4ChannelHalfSteps(0), 101);
  EXPECT_EQ(nb4ChannelHalfSteps(1), 101);
  limitAddress(0)->revert = 1;
  g_model.nb4Racing.brakeMax = 50;
  s_anaFilt[inputMappingConvertMode(1)] = (2048 - 102) * JITTER_ALPHA;
  evalMixes(1);
  EXPECT_EQ(nb4ChannelHalfSteps(0), -101);
  EXPECT_EQ(nb4ChannelHalfSteps(1), -51);
  limitAddress(0)->max = -500;
  s_anaFilt[inputMappingConvertMode(0)] = 4095 * JITTER_ALPHA;
  evalMixes(1);
  EXPECT_EQ(nb4ChannelHalfSteps(0), -1024);
  g_eeGeneral.stickDeadZone = 1;
  for (unsigned i = 0; i < 2; ++i)
    s_anaFilt[inputMappingConvertMode(i)] = 2049 * JITTER_ALPHA;
  evalMixes(1);
  EXPECT_EQ(nb4ChannelHalfSteps(0), 0);
  EXPECT_EQ(nb4ChannelHalfSteps(1), 0);
  Nb4RacingState state{};
  EXPECT_EQ(nb4RacingThrottle(g_model.nb4Racing, 101, true, false, state, 1, true), -2048);
  Nb4RacingState standard{};
  g_model.nb4Racing.steerSpeedTurn = 5;
  for (int n = 0; n <= 20; ++n) {
    const auto input = n ? RESX : 0;
    EXPECT_EQ(nb4RacingSteering(g_model.nb4Racing, 2 * input, state, 1, true),
              2 * nb4RacingSteering(g_model.nb4Racing, input, standard, 1));
  }
}

TEST_F(Nb4Afhds3Bind, OfficialPagesCommitAndLearnedIdentityAreRequired) {
  bindCommit();
  EXPECT_EQ(getBindPhase(0), BindPhase::Searching);
  receive(MODULE_STATE, {4}, 70, REQUEST_SET_EXPECT_ACK);
  EXPECT_FALSE(afhds3::isConnected(0));
  EXPECT_EQ(getBindPhase(0), BindPhase::Searching);
  EXPECT_EQ(g_model.nb4RfSettings[1], 0);
  learned();
  EXPECT_TRUE(afhds3::isConnected(0));
  EXPECT_EQ(getBindPhase(0), BindPhase::Connected);
  EXPECT_EQ(g_model.nb4RfSettings[1], 1);
  EXPECT_EQ(g_model.nb4RfSettings[2 + 0x40], 0xc0);
  EXPECT_EQ(g_model.nb4RfSettings[2 + 0x41], 0xdb);
  EXPECT_EQ(getModuleMode(0), MODULE_MODE_BIND); // Dialog, not STATE, owns close.
}

TEST_F(Nb4Afhds3Bind, LearnedNotificationMayPrecedeConnection) {
  bindCommit(); learned(0x44);
  EXPECT_FALSE(afhds3::isConnected(0));
  EXPECT_EQ(getBindPhase(0), BindPhase::Confirming);
  receive(MODULE_STATE, {4}, 90, REQUEST_SET_NO_RESP);
  EXPECT_TRUE(afhds3::isConnected(0));
  EXPECT_EQ(getBindPhase(0), BindPhase::Connected);
  setModuleMode(0, MODULE_MODE_NORMAL);
  ProtoDriver.sendPulses(context, nullptr, nullptr, 0);
  setModuleMode(0, MODULE_MODE_BIND);
  EXPECT_EQ(getBindPhase(0), BindPhase::Preparing);
}

TEST_F(Nb4Afhds3Bind, CompletedBindExitsToOfficialNormalModeNotHardwareTest) {
  bindCommit(); learned(0x44);
  receive(MODULE_STATE, {4}, 90, REQUEST_SET_NO_RESP);
  ASSERT_TRUE(afhds3::isConnected(0));
  setModuleMode(0, MODULE_MODE_NORMAL); start(false); pages(false);
  const auto mode = next();
  ASSERT_EQ(mode.command, MODULE_MODE);
  // Operation 7 sends mode 2. Mode 3 belongs to operation 10, whose
  // completion is internal state 12 (wire 0xff), exactly the state observed
  // after closing the bind dialog.
  EXPECT_EQ(mode.value, 2);
  ack(mode, 2);
  receive(MODULE_STATE, {uint8_t(mode.value == 2 ? 4 : 0xff)}, 91, REQUEST_SET_NO_RESP);
  EXPECT_TRUE(afhds3::isConnected(0));
  const auto channels = next(); EXPECT_EQ(channels.command, CHANNELS_FAILSAFE_DATA);
  EXPECT_EQ(g_model.nb4RfSettings[2 + 0x40], 0x44);
}

TEST_F(Nb4Afhds3Bind, HardwareTestStateClearsAnEarlierConnection) {
  bindCommit(); learned();
  receive(MODULE_STATE, {4}, 90, REQUEST_SET_NO_RESP);
  ASSERT_TRUE(afhds3::isConnected(0));
  receive(MODULE_STATE, {0xff}, 91, REQUEST_SET_NO_RESP);
  EXPECT_FALSE(afhds3::isConnected(0));
  char status[64]; getStatusString(0, status);
  EXPECT_STREQ(status, STR_NB4_RF_UNEXPECTED_TEST_MODE);
}

TEST_F(Nb4Afhds3Bind, Observed169ByteReceiverIsSavedWithoutCopyingReservedTail) {
  bindCommit();
  std::vector<uint8_t> payload(169);
  std::copy(nb4DefaultReceiver, nb4DefaultReceiver + 168, payload.begin() + 1);
  payload[0] = 15; payload[0x41] = 0x44; payload[0x42] = 0xdb;
  payload.back() = 0xa5;
  const uint8_t reserved = nb4DefaultReceiver[167];
  // Reject the truncated record immediately below stock's minimum length.
  receive(MODULE_APPLY_CONFIG, std::vector<uint8_t>(payload.begin(), payload.begin() + 167),
          7, REQUEST_SET_EXPECT_ACK);
  EXPECT_EQ(g_model.nb4RfSettings[1], 0);
  ProtoDriver.sendPulses(context, nullptr, nullptr, 0);
  // Observed hardware metadata: type 03, payload 169, sequence 08.
  // Receiver identity here is synthetic; the final reserved byte is ignored
  // by the module, which accepts length >= 168.
  receive(MODULE_APPLY_CONFIG, payload, 8, REQUEST_SET_EXPECT_ACK);
  EXPECT_EQ(g_model.nb4RfSettings[1], 1);
  EXPECT_EQ(g_model.nb4RfSettings[2 + 0x40], 0x44);
  EXPECT_EQ(g_model.nb4RfSettings[2 + 0x41], 0xdb);
  EXPECT_EQ(g_model.nb4RfSettings[2 + 167], reserved);
  ProtoDriver.sendPulses(context, nullptr, nullptr, 0);
  Nb4TransportDiagnostics d; getDiagnostics(0, d);
  EXPECT_EQ(d.bindRequestType, REQUEST_SET_EXPECT_ACK);
  EXPECT_EQ(d.bindRequestSize, 169);
  const uint8_t expected[] = {0xc0, 0x08, 0x20, 0x05, 0xd2, 0xc0};
  ASSERT_EQ(d.lastTxSize, sizeof(expected));
  EXPECT_EQ(memcmp(d.lastTx, expected, sizeof(expected)), 0);
  EXPECT_FALSE(afhds3::isConnected(0));
  g_tmr10ms += 3001;
  next(); char status[64]; getStatusString(0, status);
  EXPECT_STREQ(status, STR_NB4_RF_RECEIVER_NOT_CONFIRMED);
  EXPECT_EQ(getBindPhase(0), BindPhase::Failed);
  EXPECT_FALSE(afhds3::isConnected(0));
  // A timeout must not destroy the learned identity or report it connected.
  EXPECT_EQ(g_model.nb4RfSettings[1], 1);
  setModuleMode(0, MODULE_MODE_NORMAL);
  restart(); start(false); pages(false);
  auto run = next(); ASSERT_EQ(run.command, MODULE_MODE); ASSERT_EQ(run.value, 2);
  ack(run, 2);
  receive(MODULE_STATE, {4}, 90, REQUEST_SET_NO_RESP);
  EXPECT_TRUE(afhds3::isConnected(0));
  EXPECT_EQ(g_model.nb4RfSettings[2 + 0x40], 0x44);
}

TEST_F(Nb4Afhds3Bind, LearnedSetRequestIsConfirmedAndSurvivesRestart) {
  bindCommit();
  learned(0x44, REQUEST_SET_EXPECT_DATA);
  EXPECT_EQ(g_model.nb4RfSettings[1], 1);
  EXPECT_EQ(g_model.nb4RfSettings[2 + 0x40], 0x44);
  EXPECT_FALSE(afhds3::isConnected(0));
  ProtoDriver.sendPulses(context, nullptr, nullptr, 0);
  Nb4TransportDiagnostics d; getDiagnostics(0, d);
  // Command 5 has no response builder, so SET-with-data receives an empty
  // DATA response.
  const uint8_t expected[] = {0xc0, 0x51, 0x10, 0x05, 0x99, 0xc0};
  ASSERT_EQ(d.lastTxSize, sizeof(expected));
  EXPECT_EQ(memcmp(d.lastTx, expected, sizeof(expected)), 0);
  learned(0x44, REQUEST_SET_EXPECT_DATA); // Peer may retry if our reply is lost.
  ProtoDriver.sendPulses(context, nullptr, nullptr, 0);
  getDiagnostics(0, d);
  ASSERT_EQ(d.lastTxSize, sizeof(expected));
  EXPECT_EQ(memcmp(d.lastTx, expected, sizeof(expected)), 0);
  setModuleMode(0, MODULE_MODE_NORMAL);
  restart(); start(false); pages(false);
  auto run = next(); ASSERT_EQ(run.command, MODULE_MODE); ASSERT_EQ(run.value, 2);
  ack(run, 2);
  receive(MODULE_STATE, {4}, 90, REQUEST_SET_NO_RESP);
  EXPECT_TRUE(afhds3::isConnected(0));
  EXPECT_EQ(g_model.nb4RfSettings[2 + 0x40], 0x44);
}

TEST_F(Nb4Afhds3Bind, EmptyPeerResponsePreservesOurPendingRequestAndRejectsShortIdentity) {
  bindCommit(); g_tmr10ms += 21;
  auto query = next(); ASSERT_EQ(query.command, MODULE_STATE);
  receive(MODULE_APPLY_CONFIG, {15}, 0x51, REQUEST_SET_EXPECT_DATA);
  ProtoDriver.sendPulses(context, nullptr, nullptr, 0);
  Nb4TransportDiagnostics d; getDiagnostics(0, d);
  const uint8_t expected[] = {0xc0, 0x51, 0x10, 0x05, 0x99, 0xc0};
  ASSERT_EQ(d.lastTxSize, sizeof(expected));
  EXPECT_EQ(memcmp(d.lastTx, expected, sizeof(expected)), 0);
  auto retry = next(); EXPECT_EQ(retry.frameNumber, query.frameNumber);
  EXPECT_EQ(retry.command, MODULE_STATE);
  ack(query, 4);
  EXPECT_EQ(g_model.nb4RfSettings[1], 0);
  EXPECT_FALSE(afhds3::isConnected(0));
}

TEST_F(Nb4Afhds3Bind, WrongSequenceWrongCommandAndAckCannotAdvanceAPage) {
  start(); auto f = next(); const auto original = last;
  receive(MODULE_SET_CONFIG, {1}, f.frameNumber + 1); next(); EXPECT_EQ(last, original);
  receive(MODULE_MODE, {2}, f.frameNumber); next(); EXPECT_EQ(last, original);
  receive(MODULE_SET_CONFIG, {}, f.frameNumber, RESPONSE_ACK); next(); EXPECT_EQ(last, original);
  receive(MODULE_STATE, {2}, 98, REQUEST_SET_EXPECT_ACK); next(); EXPECT_EQ(last, original);
  ack(f, 1); f = next(); EXPECT_EQ(f.command, MODULE_SET_CONFIG); EXPECT_EQ(last[6], 1);
}

TEST_F(Nb4Afhds3Bind, RejectedPageStopsInsteadOfStartingBind) {
  start();
  for (unsigned i = 0; i < 3; ++i) {
    auto page = next(); ASSERT_EQ(page.command, MODULE_SET_CONFIG); ack(page, 0xf8);
  }
  auto f = next(); ASSERT_EQ(f.command, MODULE_SET_CONFIG); ack(f, 0xf8);
  f = next(); EXPECT_EQ(f.command, MODULE_MODE); EXPECT_EQ(f.value, 1);
  EXPECT_FALSE(afhds3::isConnected(0));
  char status[64]; afhds3::getStatusString(0, status);
  EXPECT_STREQ(status, STR_NB4_RF_CONFIG_REJECTED);
  EXPECT_EQ(getBindPhase(0), BindPhase::Failed);

  // The stored failure follows a later language change.
  char language[sizeof(g_eeGeneral.uiLanguage)];
  memcpy(language, g_eeGeneral.uiLanguage, sizeof(language));
  for (const char* code : NB4_UI_LANGUAGES) {
    memcpy(g_eeGeneral.uiLanguage, code, 2);
    nb4TestApplyUiLanguage();
    afhds3::getStatusString(0, status);
    EXPECT_STREQ(status, STR_NB4_RF_CONFIG_REJECTED) << code;
  }
  memcpy(g_eeGeneral.uiLanguage, language, sizeof(language));
  nb4TestApplyUiLanguage();
}

TEST_F(Nb4Afhds3Bind, TruncatedReplyIsNotSuccess) {
  start(); auto f = next(); receive(MODULE_SET_CONFIG, {}, f.frameNumber);
  f = next(); EXPECT_EQ(f.command, MODULE_MODE); EXPECT_EQ(f.value, 1);
  EXPECT_FALSE(afhds3::isConnected(0));
}

TEST_F(Nb4Afhds3Bind, CancelIgnoresLateReceiverAndRestoresStandby) {
  bindCommit(); setModuleMode(0, MODULE_MODE_NORMAL); learned();
  EXPECT_EQ(g_model.nb4RfSettings[1], 0);
  start(false);
  EXPECT_FALSE(afhds3::isConnected(0));
}

TEST_F(Nb4Afhds3Bind, CancelDuringConfigurationDoesNotAcceptOldPageReply) {
  start(); auto old = next(); setModuleMode(0, MODULE_MODE_NORMAL);
  auto f = next(); EXPECT_EQ(f.command, MODULE_READY);
  ack(old, 1); next(); EXPECT_EQ(last[4], MODULE_READY);
  ack(f, 2); f = next(); EXPECT_EQ(f.command, MODULE_MODE); EXPECT_EQ(f.value, 1);
}

TEST_F(Nb4Afhds3Bind, OneWaySavesReceiverWithoutInventingConnection) {
  g_model.moduleData[0].afhds3.telemetry = false;
  bindCommit(); learned();
  EXPECT_FALSE(afhds3::isConnected(0));
  EXPECT_EQ(g_model.nb4RfSettings[1], 1);
  EXPECT_EQ(getBindPhase(0), BindPhase::ManualFinish);
  g_tmr10ms += 3001;
  ProtoDriver.sendPulses(context, nullptr, nullptr, 0);
  EXPECT_EQ(getBindPhase(0), BindPhase::ManualFinish);
  setModuleMode(0, MODULE_MODE_NORMAL); start(false); pages(false);
  auto f = next(); EXPECT_EQ(f.command, MODULE_MODE); EXPECT_EQ(f.value, 2);
}

TEST_F(Nb4Afhds3Bind, SavedReceiverUsesUpdatePagesAndRunAfterRestart) {
  bindCommit(); learned(0x72);
  setModuleMode(0, MODULE_MODE_NORMAL); restart(); start(false);
  pages(false);
  EXPECT_EQ(last[7 + 0x40], 0x72);
  auto f = next(); ASSERT_EQ(f.command, MODULE_MODE); ASSERT_EQ(f.value, 2); ack(f, 2);
  f = next(); EXPECT_EQ(f.command, CHANNELS_FAILSAFE_DATA); EXPECT_EQ(f.value, 1);
  EXPECT_EQ(last[6], 2); EXPECT_EQ(last.size(), 13u);
}

TEST_F(Nb4Afhds3Bind, LearnedDataAndOutputsSurviveYamlAndStayWithTheirCar) {
  bindCommit(); learned(0x66);
  auto cfg = getConfig(0); cfg->v0.PWMFrequency.Frequency = 73;
  Nb4RfConfig persisted; persisted.load(*cfg); cfg->v0.PWMFrequency.Frequency = 73; cfg->v0.SignalStrengthRCChannelNb = 1; persisted.save(*cfg);
  const auto before = g_model;
  YamlTreeWalker writer; std::string yaml;
  writer.reset(get_modeldata_nodes(), reinterpret_cast<uint8_t*>(&g_model));
  ASSERT_TRUE(writer.generate([](void* out, const char* str, size_t len) {
    static_cast<std::string*>(out)->append(str, len); return true;
  }, &yaml));
  memset(&g_model, 0, sizeof(g_model));
  YamlTreeWalker reader; reader.reset(get_modeldata_nodes(), reinterpret_cast<uint8_t*>(&g_model));
  YamlParser parser; parser.init(YamlTreeWalker::get_parser_calls(), &reader);
  ASSERT_EQ(parser.parse(yaml.c_str(), yaml.size()), YamlParser::CONTINUE_PARSING);
  EXPECT_EQ(memcmp(before.nb4RfSettings, g_model.nb4RfSettings, sizeof(g_model.nb4RfSettings)), 0);
  persisted.load(*cfg); EXPECT_TRUE(persisted.bound); EXPECT_EQ(cfg->v0.PWMFrequency.Frequency, 73); EXPECT_EQ(cfg->v0.SignalStrengthRCChannelNb, 1);
  MODEL_RESET(); persisted.load(*cfg); EXPECT_FALSE(persisted.bound); EXPECT_NE(persisted.receiver[0x40], 0x66);
}

TEST_F(Nb4Afhds3Bind, EnhancedFamilyBuildsItsOwnPortsAndReceiverTemplate) {
  g_model.moduleData[0].afhds3.phyMode = ROUTINE_FLCR1_18CH;
  start(); auto cfg = getConfig(0); cfg->v1.PWMFrequenciesV1.PWMFrequencies[0] = 333;
  cfg->v1.NewPortTypes[0] = SES_NPT_SBUS;
  auto f = next(); ack(f, 1); f = next();
  EXPECT_EQ(last.size(), 85u); EXPECT_EQ(last[7], 1);
  EXPECT_EQ(last[8] | (last[9] << 8), 333); EXPECT_EQ(last[5 + 71], SES_NPT_SBUS);
  ack(f, 3); f = next(); ack(f, 7); f = next();
  EXPECT_EQ(last[7 + 0x3a], 0x19); EXPECT_EQ(last[7 + 0x8b], 0x30);
}

TEST(Nb4Afhds3, OfficialLinkDirectionMatchesWirePagesAndPersistedReceiver) {
  SYSTEM_RESET(); MODEL_RESET();
  g_model.moduleData[0].type = MODULE_TYPE_FLYSKY_AFHDS3;
  g_model.moduleData[0].channelsCount = -6;
  // Two-way link is 1 on the RF standard field, and 3 on both the Classic
  // and Enhanced telemetry fields. The one-way serializer uses 0.
  for (uint8_t phy : {uint8_t(CLASSIC_FLCR1_18CH), uint8_t(ROUTINE_FLCR1_18CH)}) {
    for (bool twoWay : {false, true}) {
      memset(g_model.nb4RfSettings, 0, sizeof(g_model.nb4RfSettings));
      g_model.moduleData[0].afhds3.phyMode = phy;
      g_model.moduleData[0].afhds3.telemetry = twoWay;
      Config_u cfg{}; Nb4RfConfig config; config.load(cfg);
      uint8_t page[170]; ASSERT_EQ(config.page(3, true, cfg, page), 170);
      const uint8_t expected = twoWay ? 3 : 0;
      EXPECT_EQ(page[2 + 0x44], expected);
      std::vector<uint8_t> learned(169);
      std::copy(page + 2, page + 170, learned.begin() + 1);
      learned[0] = 15;
      ASSERT_TRUE(config.acceptReceiver(learned.data(), learned.size(), cfg));
      EXPECT_EQ(g_model.nb4RfSettings[2 + 0x44], expected);
      Nb4RfConfig restored; restored.load(cfg); ASSERT_TRUE(restored.bound);
      ASSERT_EQ(restored.page(3, false, cfg, page), 170);
      EXPECT_EQ(page[2 + 0x44], expected);
    }
  }
}

TEST_F(Nb4Afhds3Bind, ConfigPagesUseRealFailsafeAndChannelCount) {
  g_model.moduleData[0].channelsCount = -4;
  g_model.moduleData[0].failsafeMode = FAILSAFE_CUSTOM;
  g_model.failsafeChannels[0] = -321;
  g_model.failsafeChannels[1] = FAILSAFE_CHANNEL_HOLD;
  g_model.failsafeChannels[2] = FAILSAFE_CHANNEL_NOPULSE;
  start(); auto f = next(); ack(f, 1); f = next(); ack(f, 3); f = next();
  EXPECT_EQ(last[5 + 23], 4);
  EXPECT_EQ(int16_t(last[29] | last[30] << 8), -3210);
  EXPECT_EQ(last[31] | last[32] << 8, 0x8000);
  EXPECT_EQ(last[33] | last[34] << 8, 0x8001);
}

TEST(Nb4Afhds3, LongEscapedOfficialPageFitsAndUndersizedBufferIsProtected) {
  uint8_t payload[170]; memset(payload, 0xc0, sizeof(payload));
  uint8_t wire[MODULE_BUFFER_SIZE + 1]{}; wire[MODULE_BUFFER_SIZE] = 0xaa;
  FrameTransport transport; transport.init(wire, ADDR, true, MODULE_BUFFER_SIZE);
  transport.putFrame(MODULE_SET_CONFIG, REQUEST_SET_EXPECT_DATA, payload, sizeof(payload), 0xdb);
  EXPECT_GT(transport.getFrameSize(), 340u); EXPECT_EQ(wire[MODULE_BUFFER_SIZE], 0xaa);
  uint8_t decoded[240]{}, count = 0; bool complete = false;
  for (unsigned i = 0; i < transport.getFrameSize(); ++i)
    complete = transport.processTelemetryData(wire[i], decoded, count, sizeof(decoded)) || complete;
  ASSERT_TRUE(complete); EXPECT_EQ(count, 177); EXPECT_EQ(memcmp(decoded + 5, payload, 170), 0);
  memset(wire, 0xaa, sizeof(wire)); transport.init(wire, ADDR, true, 16);
  transport.putFrame(MODULE_SET_CONFIG, REQUEST_SET_EXPECT_DATA, payload, sizeof(payload), 1);
  EXPECT_EQ(transport.getFrameSize(), 0u); EXPECT_EQ(wire[16], 0xaa);
}

TEST(Nb4Afhds3, QueuedRequestsWaitForTheirOwnResponse) {
  uint8_t buffer[MODULE_BUFFER_SIZE]{}; Transport transport;
  transport.init(buffer, nullptr, ADDR);
  transport.putFrame(CHANNELS_FAILSAFE_DATA, REQUEST_SET_NO_RESP);
  transport.enqueue(MODULE_MODE, REQUEST_SET_EXPECT_DATA, true, 2);
  ASSERT_TRUE(transport.processQueue()); bool error = false;
  EXPECT_TRUE(transport.handleRetransmissions(error)); EXPECT_FALSE(error);
}

TEST_F(Nb4Afhds3Bind, ReceiverOffDoesNotStopLiveChannelUpdates) {
  bindCommit(); learned(); setModuleMode(0, MODULE_MODE_NORMAL);
  restart(); start(false); pages(false); auto f = next(); ack(f, 2);
  g_tmr10ms += 21; f = next(); ASSERT_EQ(f.command, MODULE_STATE);
  for (unsigned i = 0; i < 6; ++i) f = next();
  EXPECT_EQ(f.command, CHANNELS_FAILSAFE_DATA);
  EXPECT_FALSE(afhds3::isConnected(0));
}

TEST_F(Nb4Afhds3Bind, ModuleBootMayTakeLongerThanOneRequestTimeout) {
  auto f = next(); ASSERT_EQ(f.command, MODULE_READY);
  for (unsigned i = 0; i < 20; ++i) {
    f = next(); ASSERT_EQ(f.command, MODULE_READY);
  }
  ack(f, 2); f = next(); EXPECT_EQ(f.command, MODULE_MODE); EXPECT_EQ(f.value, 1);
}

TEST_F(Nb4Afhds3Bind, BindTimeoutStopsAndDoesNotSaveAnUnknownReceiver) {
  bindCommit(); g_tmr10ms += 3001; auto f = next();
  EXPECT_EQ(f.command, MODULE_MODE); EXPECT_EQ(f.value, 1);
  EXPECT_EQ(g_model.nb4RfSettings[1], 0);
  EXPECT_EQ(getBindPhase(0), BindPhase::Failed);
  learned(); EXPECT_EQ(g_model.nb4RfSettings[1], 0);
}

TEST_F(Nb4Afhds3Bind, ChangingFamilyCannotReuseTheOtherFamiliesIdentity) {
  bindCommit(); learned(0x77); setModuleMode(0, MODULE_MODE_NORMAL);
  g_model.moduleData[0].afhds3.phyMode = ROUTINE_FLCR1_18CH;
  applyModelConfig(0);
  start(false); receive(MODULE_STATE, {4}, 75, REQUEST_SET_NO_RESP);
  EXPECT_FALSE(afhds3::isConnected(0));
  Nb4RfConfig model; Config_u cfg{}; model.load(cfg);
  EXPECT_FALSE(model.bound); EXPECT_EQ(model.receiver[0x40], 1);
}

TEST_F(Nb4Afhds3Bind, OldUnboundModelCannotReportConnectedFromStaleState) {
  start(false); receive(MODULE_STATE, {4}, 33, REQUEST_SET_EXPECT_ACK);
  EXPECT_FALSE(afhds3::isConnected(0));
}

TEST_F(Nb4Afhds3Bind, LiveFailsafeChangesReconfigureBeforeResumingChannels) {
  bindCommit(); learned(); setModuleMode(0, MODULE_MODE_NORMAL);
  restart(); start(false); pages(false); auto f = next(); ack(f, 2);
  g_model.moduleData[0].failsafeMode = FAILSAFE_CUSTOM;
  g_model.failsafeChannels[0] = 200;
  f = next(); EXPECT_EQ(f.command, MODULE_MODE); EXPECT_EQ(f.value, 1);
  ack(f, 2); pages(false);
  f = next(); EXPECT_EQ(f.command, MODULE_MODE); EXPECT_EQ(f.value, 2);
}

TEST_F(Nb4Afhds3Bind, AnswersThePeersReadyQueryWithoutLosingItsOwnRequest) {
  auto query = next();
  receive(MODULE_READY, {}, 0x69, REQUEST_GET_DATA);
  ProtoDriver.sendPulses(context, nullptr, nullptr, 0);
  Nb4TransportDiagnostics d; getDiagnostics(0, d);
  const uint8_t expected[] = {0xc0, 0x69, 0x10, 0x01, 0x02, 0x83, 0xc0};
  ASSERT_EQ(d.lastTxSize, sizeof(expected));
  EXPECT_EQ(memcmp(d.lastTx, expected, sizeof(expected)), 0);
  EXPECT_FALSE(afhds3::isConnected(0));
  auto repeated = next(); EXPECT_EQ(repeated.frameNumber, query.frameNumber);
  ack(query, 2); auto mode = next(); EXPECT_EQ(mode.command, MODULE_MODE);
  EXPECT_EQ(mode.value, 1);
}

TEST_F(Nb4Afhds3Bind, AnswersCapturedConfigQueryWithoutReplacingPendingHandshake) {
  auto query = next();
  // Real module capture: c0 7d 01 04 01 7c c0, repeated until answered.
  receive(MODULE_SET_CONFIG, {1}, 0x7d, REQUEST_GET_DATA);
  receive(MODULE_SET_CONFIG, {3}, 0x7e, REQUEST_GET_DATA);
  ProtoDriver.sendPulses(context, nullptr, nullptr, 0);
  Nb4TransportDiagnostics d; getDiagnostics(0, d);
  const uint8_t prefix[] = {0xc0, 0x7d, 0x10, 0x04, 1, 0, 50, 0, 50, 0};
  ASSERT_GE(d.lastTxSize, sizeof(prefix));
  EXPECT_EQ(memcmp(d.lastTx, prefix, sizeof(prefix)), 0);
  EXPECT_FALSE(afhds3::isConnected(0));
  auto repeated = next(); EXPECT_EQ(repeated.frameNumber, query.frameNumber);
  ack(query, 2); EXPECT_EQ(next().command, MODULE_MODE);
}

TEST_F(Nb4Afhds3Bind, ConfigQueryRejectsInvalidPageAndRepliesToPageZeroWithOwnSequence) {
  auto query = next();
  receive(MODULE_SET_CONFIG, {4}, 0x60, REQUEST_GET_DATA);
  receive(MODULE_SET_CONFIG, {}, 0x61, REQUEST_GET_DATA);
  receive(MODULE_SET_CONFIG, {1, 2}, 0x62, REQUEST_GET_DATA);
  next();
  Nb4TransportDiagnostics d; getDiagnostics(0, d);
  EXPECT_EQ(d.lastTx[2], REQUEST_GET_DATA);
  receive(MODULE_SET_CONFIG, {0}, 0x63, REQUEST_GET_DATA);
  ProtoDriver.sendPulses(context, nullptr, nullptr, 0);
  getDiagnostics(0, d);
  const uint8_t expected[] = {0xc0, 0x63, 0x10, 0x04, 0x00, 0x88, 0xc0};
  ASSERT_EQ(d.lastTxSize, sizeof(expected));
  EXPECT_EQ(memcmp(d.lastTx, expected, sizeof(expected)), 0);
  ack(query, 2); EXPECT_EQ(next().command, MODULE_MODE);
}

TEST_F(Nb4Afhds3Bind, DiagnosticsDistinguishNoBytesCorruptBytesAndUnmatchedReplies) {
  auto query = next(); Nb4TransportDiagnostics d; getDiagnostics(0, d);
  EXPECT_EQ(d.rxBytes, 0u); EXPECT_EQ(d.rxFrames, 0u); EXPECT_GT(d.txFrames, 0u);
  for (uint8_t byte : {0xc0, 0x69, 0x10, 0x01, 0x02, 0x84, 0xc0})
    ProtoDriver.processData(context, byte, rxBuffer, &rxCount);
  getDiagnostics(0, d); EXPECT_EQ(d.rxBytes, 7u); EXPECT_EQ(d.rxFrames, 0u);
  receive(MODULE_READY, {2}, query.frameNumber + 1);
  getDiagnostics(0, d); EXPECT_EQ(d.rxFrames, 1u); EXPECT_EQ(d.unmatched, 1u);
  EXPECT_EQ(d.command, MODULE_READY); EXPECT_EQ(d.type, RESPONSE_DATA);
  ack(query, 2); getDiagnostics(0, d);
  EXPECT_EQ(d.rxFrames, 2u); EXPECT_EQ(d.unmatched, 1u);
}

TEST_F(Nb4Afhds3Bind, UartFaultIsVisibleAndReleasedContextDoesNotCrashOnNextTick) {
  next(); nb4::Nb4RfController::notifyUartErrorFromIsr();
  ProtoDriver.sendPulses(context, nullptr, nullptr, 0);
  char status[64]; getStatusString(0, status);
  EXPECT_STREQ(status, STR_NB4_RF_UART_ERROR);
  ProtoDriver.sendPulses(context, nullptr, nullptr, 0);
  EXPECT_FALSE(ProtoDriver.txCompleted(context));
  ProtoDriver.processData(context, 0xc0, rxBuffer, &rxCount);
  restart(); start(); pages();
}

// ---- Mini-Z FHSS through the FS-RM005 grip module ----

#include "nb4_controls.h"
namespace afhds3 { Transport* getTestTransport(uint8_t module); }

namespace {
class Nb4MiniZ : public Nb4Afhds3Bind {
 protected:
  std::vector<uint8_t> savedReceiver;
  void SetUp() override {
    Nb4Afhds3Bind::SetUp();
    nb4RfUpdateTestReset();
    // A bound AFHDS3 receiver that must survive everything below.
    bindCommit(); learned(0x44);
    setModuleMode(0, MODULE_MODE_NORMAL);
    savedReceiver.assign(g_model.nb4RfSettings,
                         g_model.nb4RfSettings + sizeof(g_model.nb4RfSettings));
    g_model.moduleData[0].afhds3.phyMode = NB4_PHY_MINIZ_FHSS;
  }
  void TearDown() override {
    EXPECT_EQ(memcmp(savedReceiver.data(), g_model.nb4RfSettings, savedReceiver.size()), 0)
      << "the AFHDS3 receiver was touched";
    nb4RfUpdateTestReset();
    Nb4Afhds3Bind::TearDown();
  }
  bool silent() {
    Nb4TransportDiagnostics before, after;
    getDiagnostics(0, before);
    ProtoDriver.sendPulses(context, nullptr, nullptr, 0);
    getDiagnostics(0, after);
    return before.txFrames == after.txFrames;
  }
  void run() {
    restart();
    ASSERT_EQ(nb4::Nb4RfController::getRoute(), nb4::Nb4RfRoute::MiniZ);
    modulePortSetPower(0, true);
    auto f = next(); ASSERT_EQ(f.command, MODULE_READY);
    ASSERT_EQ(f.frameType, REQUEST_GET_DATA); ack(f, 2);
    standbyAndRun();
  }
  void standbyAndRun() {
    auto f = next(); ASSERT_EQ(f.command, MODULE_MODE); ASSERT_EQ(f.value, 1); ack(f, 2);
    f = next(); ASSERT_EQ(f.command, MODULE_MODE); ASSERT_EQ(f.value, 2);
    ASSERT_EQ(f.frameType, REQUEST_SET_EXPECT_DATA); ack(f, 2);
  }
};
}

TEST_F(Nb4MiniZ, StreamsFourChannelsAndTheTwoTaggedLevels) {
  channelOutputs[0] = 1024; channelOutputs[1] = -1024;
  channelOutputs[2] = 0; channelOutputs[3] = 512;
  nb4SetMiniZLevel(NB4_MINIZ_STEERING_FORCE, 100);
  nb4SetMiniZLevel(NB4_MINIZ_GYRO_GAIN, 0);
  run();
  const auto f = next();
  ASSERT_EQ(f.command, CHANNELS_FAILSAFE_DATA);
  // The module only takes type 5 and a length that matches the word count.
  EXPECT_EQ(f.frameType, REQUEST_SET_NO_RESP);
  ASSERT_EQ(last.size(), 14u + 7u);
  EXPECT_EQ(last[5], 1); EXPECT_EQ(last[6], 6);
  const auto word = [&](unsigned i) { return uint16_t(last[7 + i * 2] | last[8 + i * 2] << 8); };
  EXPECT_EQ(int16_t(word(0)), 10240); EXPECT_EQ(int16_t(word(1)), -10240);
  EXPECT_EQ(word(2), 0); EXPECT_EQ(int16_t(word(3)), 5120);
  EXPECT_EQ(word(4), 0xa000 | 1800);
  EXPECT_EQ(word(5), 0xb000 | 1000);
  EXPECT_FALSE(afhds3::isConnected(0));
}

TEST_F(Nb4MiniZ, LevelsDefaultToTheStockValueAndAreLimited) {
  memset(g_model.nb4MiniZ, 0, sizeof(g_model.nb4MiniZ));
  EXPECT_EQ(nb4MiniZLevel(NB4_MINIZ_STEERING_FORCE), 62);
  EXPECT_EQ(nb4MiniZLevel(NB4_MINIZ_GYRO_GAIN), 62);
  nb4SetMiniZLevel(NB4_MINIZ_GYRO_GAIN, 0);
  EXPECT_EQ(nb4MiniZLevel(NB4_MINIZ_GYRO_GAIN), 0);
  nb4SetMiniZLevel(NB4_MINIZ_GYRO_GAIN, 255);
  EXPECT_EQ(nb4MiniZLevel(NB4_MINIZ_GYRO_GAIN), 100);
  g_model.nb4MiniZ[1] = 255; // damaged file
  EXPECT_EQ(nb4MiniZLevel(NB4_MINIZ_GYRO_GAIN), 62);
  nb4SetMiniZLevel(NB4_MINIZ_STEERING_FORCE, 40);
  EXPECT_EQ(nb4MiniZLevel(NB4_MINIZ_STEERING_FORCE), 40);
  EXPECT_EQ(nb4MiniZLevel(NB4_MINIZ_GYRO_GAIN), 62);
}

TEST_F(Nb4MiniZ, BindSendsNoPagesAndEndsWithRunInsteadOfReady) {
  run();
  ASSERT_EQ(next().command, CHANNELS_FAILSAFE_DATA);
  setModuleMode(0, MODULE_MODE_BIND);
  auto f = next(); ASSERT_EQ(f.command, MODULE_MODE); ASSERT_EQ(f.value, 1); ack(f, 2);
  f = next(); ASSERT_EQ(f.command, MODULE_APPLY_CONFIG);
  ASSERT_EQ(f.frameType, REQUEST_SET_EXPECT_DATA);
  ASSERT_EQ(last.size(), 7u); ack(f, 15);
  EXPECT_EQ(getBindPhase(0), BindPhase::ManualFinish);
  // Long after the AFHDS3 bind timeout it still waits for the user, in silence.
  g_tmr10ms += 4000;
  f = next(); EXPECT_EQ(f.command, MODULE_STATE); ack(f, 2);
  EXPECT_TRUE(silent());
  EXPECT_EQ(getBindPhase(0), BindPhase::ManualFinish);
  // READY would leave the module binding, so RUN has to come without it.
  setModuleMode(0, MODULE_MODE_NORMAL);
  standbyAndRun();
  EXPECT_EQ(next().command, CHANNELS_FAILSAFE_DATA);
}

TEST_F(Nb4MiniZ, BindFromPowerUpStillStartsWithReady) {
  setModuleMode(0, MODULE_MODE_BIND);
  restart();
  auto f = next(); ASSERT_EQ(f.command, MODULE_READY); ack(f, 2);
  f = next(); ASSERT_EQ(f.command, MODULE_MODE); ack(f, 2);
  EXPECT_EQ(next().command, MODULE_APPLY_CONFIG);
}

TEST_F(Nb4MiniZ, NothingIsSentWhileTheWrongModuleIsPowered) {
  // SetUp leaves the internal route running with Mini-Z already selected.
  ASSERT_EQ(nb4::Nb4RfController::getRoute(), nb4::Nb4RfRoute::Internal);
  silent(); // the acknowledgement of the learned receiver
  EXPECT_TRUE(silent());
  run();
  g_model.moduleData[0].afhds3.phyMode = CLASSIC_FLCR1_18CH;
  EXPECT_TRUE(silent());
  restart();
  EXPECT_EQ(nb4::Nb4RfController::getRoute(), nb4::Nb4RfRoute::Internal);
  EXPECT_EQ(next().command, MODULE_READY);
}

TEST_F(Nb4MiniZ, RfRecoveryAlwaysUsesTheInternalModule) {
  run();
  nb4RfUpdateTestRequireRecovery(true);
  ASSERT_TRUE(nb4RfUpdateDrivingLocked());
  EXPECT_TRUE(silent());
  restart();
  EXPECT_EQ(nb4::Nb4RfController::getRoute(), nb4::Nb4RfRoute::Internal);
  EXPECT_FALSE(nb4MiniZActive());
}

TEST_F(Nb4MiniZ, UpdateFunctionsNeverSeeTheGripModuleAsTheRfModule) {
  run();
  std::vector<uint8_t> version(26);
  // Worst case: the grip module reports the product of the internal module.
  version[10] = 0x03; version[12] = 0x01;
  version[18] = 0x02; version[20] = 0x01;
  AfhdsFrame query{};
  for (unsigned i = 0; i < 700 && query.command != MODULE_VERSION; ++i) {
    requestVersionInfo(0); ++g_tmr10ms;
    query = next();
    if (query.command == MODULE_STATE) ack(query, 3);
  }
  ASSERT_EQ(query.command, MODULE_VERSION);
  receive(MODULE_VERSION, version, query.frameNumber);
  ASSERT_TRUE(getModuleVersionInfo(0).valid);
  EXPECT_EQ(getModuleVersionInfo(0).productNumber, 0x10003u);
  EXPECT_EQ(nb4RfUpdateCandidate(false), -1);
  EXPECT_FALSE(nb4RfUpdateWriteSupported(false));
  EXPECT_FALSE(nb4RfUpdateWriteSupported(true));
  EXPECT_EQ(nb4ModuleVersionText(), "RM005 0x10002");
}

TEST_F(Nb4MiniZ, ForeignFramesCannotReplaceTheSavedReceiver) {
  run();
  std::vector<uint8_t> payload(168, 0x55);
  receive(MODULE_APPLY_CONFIG, payload, 81, REQUEST_SET_NO_RESP);
  receive(MODULE_SET_CONFIG, {1}, 82, REQUEST_GET_DATA);
  receive(MODULE_STATE, {4}, 83, REQUEST_SET_NO_RESP);
  EXPECT_FALSE(afhds3::isConnected(0));
  EXPECT_EQ(next().command, CHANNELS_FAILSAFE_DATA);
}

TEST_F(Nb4MiniZ, UnansweredPollsCutPowerEvenWhenStatusNotificationsArrive) {
  run();
  ASSERT_TRUE(modulePortPowered(0));
  channelOutputs[1] = 1024;
  ASSERT_EQ(next().command, CHANNELS_FAILSAFE_DATA);
  for (unsigned i = 0; i < 200 && modulePortPowered(0); ++i) {
    ++g_tmr10ms;
    receive(MODULE_STATE, {3}, 81, REQUEST_SET_NO_RESP);
    ProtoDriver.sendPulses(context, nullptr, nullptr, 0);
  }
  EXPECT_FALSE(modulePortPowered(0));
  EXPECT_TRUE(nb4MiniZLost());
  for (unsigned i = 0; i < 10; ++i) EXPECT_TRUE(silent());
  char status[64]; getStatusString(0, status);
  EXPECT_STREQ(status, STR_NB4_RF_MODULE_NOT_RESPONDING);
}

TEST_F(Nb4MiniZ, StandbyReplyRequiresPowerCycleAndFullHandshake) {
  run();
  g_tmr10ms += 20;
  auto poll = next(); ASSERT_EQ(poll.command, MODULE_STATE);
  ack(poll, 5); // The module rebooted and is back in standby.
  EXPECT_TRUE(silent());
  ASSERT_FALSE(modulePortPowered(0));
  ASSERT_TRUE(nb4MiniZLost());

  // Simulate the asynchronous restart after the power has been off.
  restart();
  modulePortSetPower(0, true);
  auto ready = next(); ASSERT_EQ(ready.command, MODULE_READY);
  ack(ready, 2);
  EXPECT_TRUE(nb4MiniZLost());
  auto standby = next(); ASSERT_EQ(standby.command, MODULE_MODE);
  ASSERT_EQ(standby.value, 1); ack(standby, 2);
  EXPECT_TRUE(nb4MiniZLost());
  auto start = next(); ASSERT_EQ(start.command, MODULE_MODE);
  ASSERT_EQ(start.value, 2); ack(start, 2);
  EXPECT_FALSE(nb4MiniZLost());
  EXPECT_EQ(next().command, CHANNELS_FAILSAFE_DATA);
}

TEST_F(Nb4MiniZ, ReceiverThatConnectsAfterOpeningMenuPreventsModeChange) {
  g_model.moduleData[0].afhds3.phyMode = CLASSIC_FLCR1_18CH;
  restart();
  start(false);
  pages(false);
  auto run = next(); ASSERT_EQ(run.command, MODULE_MODE); ack(run, 2);
  ASSERT_TRUE(nb4CanSelectRfMode(NB4_RF_MINIZ));
  receive(MODULE_STATE, {4}, 81, REQUEST_SET_NO_RESP);
  ASSERT_TRUE(afhds3::isConnected(0));
  EXPECT_FALSE(nb4SelectRfMode(NB4_RF_MINIZ));
  EXPECT_EQ(nb4RfMode(), NB4_RF_AFHDS3);
}

TEST_F(Nb4MiniZ, UartNoiseOfAPluggableModuleDoesNotStopRf) {
  run();
  nb4::Nb4RfController::notifyUartErrorFromIsr();
  EXPECT_EQ(next().command, CHANNELS_FAILSAFE_DATA);
  EXPECT_EQ(nb4::Nb4RfController::getFault(), nb4::Nb4RfFault::None);
}

TEST_F(Nb4MiniZ, ModeSwitchKeepsCarSettingsAndTheReceiverFamily) {
  auto& module = g_model.moduleData[0];
  EXPECT_EQ(nb4RfMode(), NB4_RF_MINIZ);
  const auto channels = module.channelsCount;
  nb4SelectRfMode(NB4_RF_AFHDS3);
  EXPECT_EQ(nb4RfMode(), NB4_RF_AFHDS3);
  EXPECT_EQ(module.afhds3.phyMode, CLASSIC_FLCR1_18CH) << "the saved receiver is Classic";
  EXPECT_EQ(module.channelsCount, channels);
  EXPECT_TRUE(module.afhds3.telemetry);
  // Choosing the current mode must not reset anything.
  module.afhds3.phyMode = ROUTINE_FLCR1_18CH;
  nb4SelectRfMode(NB4_RF_AFHDS3);
  EXPECT_EQ(module.afhds3.phyMode, ROUTINE_FLCR1_18CH);
  nb4SelectRfMode(NB4_RF_MINIZ);
  EXPECT_EQ(module.channelsCount, channels);
  EXPECT_TRUE(nb4MiniZSelected());
  nb4SelectRfMode(NB4_RF_OFF);
  EXPECT_EQ(nb4RfMode(), NB4_RF_OFF);
  EXPECT_FALSE(nb4MiniZSelected());
  nb4SelectRfMode(NB4_RF_MINIZ);
  EXPECT_TRUE(nb4MiniZSelected());
}

TEST_F(Nb4MiniZ, NoCommandThatCouldChangeTheModuleCanBeSent) {
  run();
  Transport* transport = getTestTransport(0);
  ASSERT_NE(transport, nullptr);
  // 0x23 starts the firmware update of the module and 0x24..0x27 belong to it;
  // the others configure modules this one is not.
  uint8_t data[4] = {1, 2, 3, 4};
  for (unsigned command = 0; command < 256; ++command) {
    const bool known = command == 1 || command == 2 || command == 3 ||
                       command == 5 || command == 7 || command == 0x20;
    Nb4TransportDiagnostics before, after;
    getDiagnostics(0, before);
    transport->clear();
    transport->putFrame(COMMAND(command), REQUEST_SET_NO_RESP, data, sizeof(data));
    transport->sendBuffer();
    getDiagnostics(0, after);
    if (known) EXPECT_GT(after.txFrames, before.txFrames) << command;
    else EXPECT_EQ(after.txFrames, before.txFrames) << command;
    if (!known) {
      EXPECT_FALSE(transport->queueResponse(COMMAND(command), 1, data, sizeof(data))) << command;
    }
  }
  // The internal module keeps its full command set.
  nb4SelectRfMode(NB4_RF_AFHDS3);
  restart();
  transport = getTestTransport(0);
  transport->putFrame(COMMAND(0x23), REQUEST_SET_NO_RESP, data, sizeof(data));
  Nb4TransportDiagnostics before, after;
  getDiagnostics(0, before);
  transport->sendBuffer();
  getDiagnostics(0, after);
  EXPECT_GT(after.txFrames, before.txFrames);
}

TEST_F(Nb4MiniZ, EvenAcknowledgementsNeverCarryTheUpdateCommand) {
  run();
  silent();
  // Requests that a normal link would acknowledge automatically.
  for (unsigned command = 0; command < 256; ++command) {
    receive(COMMAND(command), {1, 2}, uint8_t(0x40 + command), REQUEST_SET_EXPECT_ACK);
    receive(COMMAND(command), {1, 2}, uint8_t(0x41 + command), REQUEST_SET_EXPECT_DATA);
    for (unsigned i = 0; i < 4; ++i) {
      ProtoDriver.sendPulses(context, nullptr, nullptr, 0);
      Nb4TransportDiagnostics d; getDiagnostics(0, d);
      ASSERT_GE(d.lastTxSize, 4);
      const unsigned sent = d.lastTx[3];
      EXPECT_TRUE(sent == 1 || sent == 2 || sent == 3 || sent == 5 || sent == 7 || sent == 0x20)
        << "received " << command << " sent " << sent;
    }
  }
}

TEST_F(Nb4MiniZ, PowerUpBurstOfTheModuleDoesNotStarveTheHandshake) {
  // The RM005 asks READY every 4 ms after power-up, faster than one frame per
  // mixer tick can answer, with one sequence for five tries.
  restart();
  uint8_t sequence = 1;
  bool sawMode = false, sawRun = false;
  unsigned channels = 0;
  Nb4TransportDiagnostics d;
  for (unsigned tick = 0; tick < 200; ++tick) {
    if (tick % 2 == 0) ++g_tmr10ms;
    const bool asking = !sawMode;
    if (asking) {
      receive(MODULE_READY, {}, sequence, REQUEST_GET_DATA);
      if (tick % 4 == 3) receive(MODULE_READY, {}, sequence, REQUEST_GET_DATA);
      if (tick % 5 == 4) ++sequence;
    }
    ProtoDriver.sendPulses(context, nullptr, nullptr, 0);
    getDiagnostics(0, d);
    ASSERT_GE(d.lastTxSize, 5);
    // c0 sequence type command ...
    const uint8_t index = d.lastTx[1], type = d.lastTx[2], command = d.lastTx[3];
    // The module only starts answering after it has booted.
    if (tick < 12) continue;
    if (type == REQUEST_GET_DATA && command == MODULE_READY) receive(MODULE_READY, {2}, index);
    if (type == REQUEST_GET_DATA && command == MODULE_STATE) receive(MODULE_STATE, {3}, index);
    if (type == REQUEST_SET_EXPECT_DATA && command == MODULE_MODE) {
      receive(MODULE_MODE, {2}, index);
      sawMode = true;
      if (d.lastTx[4] == 2) sawRun = true;
    }
    if (command == CHANNELS_FAILSAFE_DATA) ++channels;
  }
  EXPECT_TRUE(sawMode);
  EXPECT_TRUE(sawRun);
  EXPECT_GT(channels, 100u);
  char status[64]; getStatusString(0, status);
  EXPECT_STREQ(status, STR_NB4_MINIZ_ACTIVE);
}

TEST_F(Nb4MiniZ, MissingModuleIsReportedInsteadOfPretendingToWork) {
  restart();
  char status[64];
  for (unsigned i = 0; i < 800; ++i) { ++g_tmr10ms; ProtoDriver.sendPulses(context, nullptr, nullptr, 0); }
  getStatusString(0, status);
  EXPECT_TRUE(!strcmp(status, STR_NB4_RF_MODULE_NOT_RESPONDING) ||
              !strcmp(status, STR_NB4_RF_STATE_NOT_READY)) << status;
}

TEST_F(Nb4MiniZ, GyroGainFollowsAssignedControls) {
  struct Cleanup { ~Cleanup() {
    for (unsigned i = 0; i < NB4_CONTROL_COUNT; ++i) g_model.nb4Bindings[i] = 0;
    nb4ControlsReload(); } } cleanup;
  nb4ControlSetBinding(4, NB4_CONTROL_GYRO_DOWN);
  nb4ControlSetBinding(5, NB4_CONTROL_GYRO_UP);
  nb4ControlsReload();
  const auto ticks = [](uint32_t held, unsigned count) {
    for (unsigned i = 0; i < count; ++i) {
      uint32_t keys = 0, trims = held;
      nb4ControlsFilter(keys, trims, 0);
      EXPECT_EQ(trims & 3, 0u) << "an assigned trim must not trim as well";
      nb4ControlsProcessCommands();
    }
  };
  const auto gain = [] { return unsigned(nb4MiniZLevel(NB4_MINIZ_GYRO_GAIN)); };
  ticks(0, 20);
  nb4SetMiniZLevel(NB4_MINIZ_GYRO_GAIN, 62);
  ticks(2, 10); EXPECT_EQ(gain(), 63u); ticks(0, 20);
  ticks(1, 10); EXPECT_EQ(gain(), 62u); ticks(0, 20);
  // Held for 1.5 s: one step at once, then about ten per second.
  ticks(2, 150); EXPECT_GE(gain(), 70u); EXPECT_LE(gain(), 74u); ticks(0, 20);
  nb4SetMiniZLevel(NB4_MINIZ_GYRO_GAIN, 100);
  ticks(2, 10); EXPECT_EQ(gain(), 100u); ticks(0, 20);
  nb4SetMiniZLevel(NB4_MINIZ_GYRO_GAIN, 0);
  ticks(1, 10); EXPECT_EQ(gain(), 0u); ticks(0, 20);
  // Without the Mini-Z module the same control does nothing.
  nb4SelectRfMode(NB4_RF_AFHDS3);
  ticks(2, 10); EXPECT_EQ(gain(), 0u); ticks(0, 20);
}

TEST_F(Nb4MiniZ, SteeringForceButtonsKeepTheirOwnLevelAndUpdateTheChannelFrame) {
  struct Cleanup { ~Cleanup() {
    for (unsigned i = 0; i < NB4_CONTROL_COUNT; ++i) g_model.nb4Bindings[i] = 0;
    nb4ControlsReload(); } } cleanup;
  nb4ControlSetBinding(4, NB4_CONTROL_MINIZ_FORCE_DOWN);
  nb4ControlSetBinding(5, NB4_CONTROL_MINIZ_FORCE_UP);
  nb4ControlSetBinding(6, NB4_CONTROL_GYRO_UP);
  nb4ControlsReload();
  const auto ticks = [](uint32_t held, unsigned count) {
    for (unsigned i = 0; i < count; ++i) {
      uint32_t keys = 0, trims = held;
      nb4ControlsFilter(keys, trims, 0);
      EXPECT_EQ(trims & 7, 0u);
      nb4ControlsProcessCommands();
    }
  };
  const auto force = [] { return unsigned(nb4MiniZLevel(NB4_MINIZ_STEERING_FORCE)); };
  const auto gyro = [] { return unsigned(nb4MiniZLevel(NB4_MINIZ_GYRO_GAIN)); };
  ticks(0, 20);
  ticks(2 | 4, 10); // Both levels can be adjusted on the same scan.
  EXPECT_EQ(force(), 63u);
  EXPECT_EQ(gyro(), 63u);
  ticks(0, 20);
  ticks(1, 150);
  EXPECT_LT(force(), 62u);
  EXPECT_EQ(gyro(), 63u);
  ticks(0, 20);
  nb4SetMiniZLevel(NB4_MINIZ_STEERING_FORCE, 0);
  ticks(1, 10);
  EXPECT_EQ(force(), 0u);
  ticks(0, 20);
  nb4SetMiniZLevel(NB4_MINIZ_STEERING_FORCE, 99);
  ticks(2, 150);
  EXPECT_EQ(force(), 100u);
  ticks(0, 20);

  run();
  ASSERT_EQ(next().command, CHANNELS_FAILSAFE_DATA);
  ASSERT_EQ(last.size(), 21u);
  EXPECT_EQ(uint16_t(last[15] | last[16] << 8), 0xa000 | 1800);
  EXPECT_EQ(uint16_t(last[17] | last[18] << 8), 0xb000 | (1000 + 7 * 63));

  ASSERT_TRUE(nb4SelectRfMode(NB4_RF_AFHDS3));
  ticks(1, 10);
  EXPECT_EQ(force(), 100u);
}

TEST_F(Nb4MiniZ, FailsafeIsOnlyOfferedWhereItExists) {
  EXPECT_FALSE(isModuleFailsafeAvailable(0));
  g_model.moduleData[0].afhds3.phyMode = CLASSIC_FLCR1_18CH;
  EXPECT_TRUE(isModuleFailsafeAvailable(0));
}

TEST_F(Nb4MiniZ, SelectingMiniZKeepsTheSavedReceiverUsable) {
  run();
  g_model.moduleData[0].afhds3.phyMode = CLASSIC_FLCR1_18CH;
  restart(); start(false);
  EXPECT_EQ(next().command, MODULE_SET_CONFIG) << "still bound";
}

TEST_F(Nb4MiniZ, ElectricalSequencesNeverPowerBothModules) {
  const auto level = [](const nb4::Nb4RfElectricalSequence& s, nb4::Nb4RfSharedLine line) {
    auto result = nb4::Nb4RfLevel::Keep;
    for (unsigned i = 0; i < s.count; ++i)
      if (s.steps[i].line == line) result = s.steps[i].level;
    return result;
  };
  using nb4::Nb4RfLevel; using nb4::Nb4RfSharedLine;
  const auto& q = nb4::kNb4QualifiedHardwareProfile;
  // PD11 high powers the internal module, PI8 low powers the grip module.
  EXPECT_EQ(level(nb4::kNb4RfMiniZEnable, Nb4RfSharedLine::Pd11), Nb4RfLevel::Low);
  EXPECT_EQ(level(nb4::kNb4RfMiniZEnable, Nb4RfSharedLine::Pi8), Nb4RfLevel::Low);
  EXPECT_EQ(nb4::kNb4RfMiniZEnable.steps[0].line, Nb4RfSharedLine::Pd11) << "off first";
  EXPECT_EQ(level(q.enable, Nb4RfSharedLine::Pi8), Nb4RfLevel::High);
  for (const auto* off : {&q.boot, &q.disable, &q.shutdown}) {
    EXPECT_EQ(level(*off, Nb4RfSharedLine::Pd11), Nb4RfLevel::Low);
    EXPECT_EQ(level(*off, Nb4RfSharedLine::Pi8), Nb4RfLevel::High);
  }
}
#endif
