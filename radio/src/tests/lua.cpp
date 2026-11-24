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

#include <math.h>
#include "gtests.h"

#if defined(LUA)

#include "edgetx.h"
#include "lua/lua_states.h"
#include "nb4_racing.h"

#include <filesystem>
#include <fstream>
#include "location.h"

#define MIXSRC_THR     (MIXSRC_FIRST_STICK + inputMappingGetThrottle())
#define MIXSRC_TRIMTHR (MIXSRC_FIRST_TRIM + inputMappingGetThrottle())

::testing::AssertionResult __luaExecStr(const char * str)
{
  extern lua_State * lsScripts;
  if (!lsScripts) { luaInitMainState(); luaInit(); }
  if (!lsScripts) return ::testing::AssertionFailure() << "No Lua state!";
  if (luaL_dostring(lsScripts, str)) {
    return ::testing::AssertionFailure() << "lua error: " << lua_tostring(lsScripts, -1);
  }
  return ::testing::AssertionSuccess();
}

#define luaExecStr(test)  EXPECT_TRUE(__luaExecStr(test))

#if defined(RADIO_NB4_FAMILY)
#include "nb4_lua_alloc.h"
TEST(Lua, CarBudgetExhaustionIsCaughtAndReleasesMemory)
{
  auto before = nb4LuaHeapUsed();
  auto state = lua_newstate(nb4LuaAlloc, nullptr);
  ASSERT_NE(state, nullptr);
  luaL_openlibs(state);
  ASSERT_EQ(luaL_loadstring(state, "local t={} for i=1,10000 do t[i]=string.rep('x',1024) end"), LUA_OK);
  EXPECT_EQ(lua_pcall(state, 0, 0, 0), LUA_ERRMEM);
  EXPECT_LE(nb4LuaHeapUsed(), NB4_LUA_HEAP_LIMIT);
  lua_close(state);
  EXPECT_EQ(nb4LuaHeapUsed(), before);
}

TEST(Lua, NativeCarApiUsesExplicitValidityAndCannotAlterTheModel)
{
  SYSTEM_RESET(); MODEL_RESET();
  g_model.nb4Racing.steeringChannel = 0;
  g_model.nb4Racing.throttleChannel = 1;
  g_model.mixData[0].srcRaw = MIXSRC_FIRST_STICK;
  g_model.mixData[0].destCh = 0;
  ex_chans[0] = RESX / 2;
  channelOutputs[0] = -RESX / 2;
  luaExecStr("local s=getCarState(); assert(s.version==1 and #s.channels==8); assert(s.channels[1].value==-50 and s.channels[1].command.value==50); assert(s.channels[1].unit=='percent'); assert(s.channels[2].validity=='absent' and s.channels[2].value==nil); assert(s.timer.value==nil); assert(s.steeringChannel==1 and s.throttleChannel==2); s.channels[1].value=99; s.model='changed'; assert(getCarState().channels[1].value==-50); assert(type(getRaceLaps())=='table'); assert(getFlightMode==nil and getTrainerStatus==nil)");
  EXPECT_EQ(channelOutputs[0], -RESX / 2);
  EXPECT_EQ(ex_chans[0], RESX / 2);
}

TEST(Lua, PerCarDataPreservesTypesAndSeparatesApplications)
{
  SYSTEM_RESET();
  luaExecStr(
      "assert(model.getUserData('Telemetry', 'warning') == nil) "
      "assert(model.setUserData('Telemetry', 'warning', 370)) "
      "assert(model.setUserData('Timing', 'warning', 1.25)) "
      "assert(model.setUserData('Timing', 'label', 'A' .. string.char(0) .. 'B')) "
      "assert(model.getUserData('Telemetry', 'warning') == 370) "
      "local timing = model.getAllUserData('Timing') "
      "assert(timing.warning == 1.25 and #timing.label == 3) "
      "assert(not model.setUserData('Timing', 'long', string.rep('x', 256))) "
      "assert(not model.setUserData('Timing' .. string.char(0), 'label', 'wrong')) "
      "model.deleteUserData('Timing', 'warning') "
      "assert(model.getUserData('Timing', 'warning') == nil) "
      "assert(model.getUserData('Telemetry', 'warning') == 370)");
  MODEL_RESET();
}

TEST(Lua, ExternalLapTimingApi)
{
  SYSTEM_RESET(); MODEL_RESET(); nb4RacingReset();
  luaExecStr("local s=getCarState(); assert(s.lapSource=='manual' and s.racePaused==false); assert(addRaceLap(1000)==false); assert(raceCommand('pause')==false and raceCommand('finish')==false); setRaceLapSource('external'); assert(getCarState().lapSource=='external'); setRaceLapSource('manual'); assert(getCarState().lapSource=='manual')");
  EXPECT_FALSE(__luaExecStr("raceCommand('jump')"));
  EXPECT_FALSE(__luaExecStr("setRaceLapSource('gate')"));
  EXPECT_FALSE(__luaExecStr("addRaceLap('fast')"));
  nb4RacingReset();
}

TEST(Lua, RaceResetReportsTheBusyCommandSlotAndResetsTimer)
{
  SYSTEM_RESET(); MODEL_RESET(); nb4RacingReset();
  g_model.timers[0].start = 0;
  timerSet(0, 42);
  luaExecStr("assert(raceCommand('reset') == false)");
  nb4RaceProcessCommands();
  EXPECT_EQ(timersStates[0].val, 42);

  luaExecStr("assert(raceCommand('reset') == true)");
  nb4RaceProcessCommands();
  EXPECT_EQ(nb4RacePhase(), Nb4RacePhase::Ready);
  EXPECT_EQ(timersStates[0].val, 0);
  nb4RacingReset();
}

TEST(Lua, PackagedLapApplicationRunsOnTheNativeApi)
{
  EXPECT_TRUE(__luaExecStr("assert(getCarState().version==1)"));
  auto source = std::filesystem::path(TESTS_PATH).parent_path().parent_path().parent_path() /
    "sdcard/SCRIPTS/TOOLS/NB4Laps.lua";
  std::ifstream file(source);
  ASSERT_TRUE(file.good());
  std::string script{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
  ASSERT_EQ(luaL_loadbuffer(lsScripts, script.c_str(), script.size(), "NB4Laps"), LUA_OK);
  ASSERT_EQ(lua_pcall(lsScripts, 0, 1, 0), LUA_OK);
  lua_getfield(lsScripts, -1, "run"); lua_pushinteger(lsScripts, 0);
  ASSERT_EQ(lua_pcall(lsScripts, 1, 1, 0), LUA_OK);
  EXPECT_EQ(lua_tointeger(lsScripts, -1), 0);
  lua_pop(lsScripts, 2);
}
#endif

TEST(Lua, testSetModelInfo)
{
  luaExecStr("info = model.getInfo()");
  // luaExecStr("print('model name: '..info.name..' id: '..info.id)");
  luaExecStr("info.name = 'modelA'");
  luaExecStr("model.setInfo(info)");
  // luaExecStr("print('model name: '..info.name..' id: '..info.id)");
  EXPECT_STRNEQ("modelA", g_model.header.name);

  luaExecStr("info.name = 'Model 1'");
  luaExecStr("model.setInfo(info)");
  // luaExecStr("print('model name: '..info.name..' id: '..info.id)");
  EXPECT_STRNEQ("Model 1", g_model.header.name);
}

TEST(Lua, testPanicProtection)
{
  bool passed = false;
  PROTECT_LUA() {
    PROTECT_LUA() {
      // simulate panic
      longjmp(global_lj->b, 1);
    }
    else {
      // we should come here
      passed = true;
    }
    UNPROTECT_LUA();
  }
  else {
    // and not here
    // TRACE("testLuaProtection: test 1 FAILED");
    FAIL() << "Failed test 1";
  }
  UNPROTECT_LUA()

  EXPECT_EQ(passed, true);

  passed = false;

  PROTECT_LUA() {
    PROTECT_LUA() {
      int a = 5;
      UNUSED(a);
    }
    else {
      // we should not come here
      // TRACE("testLuaProtection: test 2 FAILED");
      FAIL() << "Failed test 2";
    }
    UNPROTECT_LUA()
    // simulate panic
    longjmp(global_lj->b, 1);
  }
  else {
    // we should come here
    passed = true;
  }
  UNPROTECT_LUA()

  EXPECT_EQ(passed, true);
}

TEST(Lua, testModelInputs)
{
  MODEL_RESET();
  luaExecStr("noInputs = model.getInputsCount(0)");
  luaExecStr("if noInputs > 0 then error('getInputsCount()') end");

  // add one line on Input4
#if defined(SURFACE_RADIO)
  luaExecStr("model.insertInput(3, 0, {name='test1', source=MIXSRC_TH, weight=56, offset=3, switch=2})");
#else
  luaExecStr("model.insertInput(3, 0, {name='test1', source=MIXSRC_Thr, weight=56, offset=3, switch=2})");
#endif
  EXPECT_EQ(3u, g_model.expoData[0].chn);
  EXPECT_STRNEQ("test1", g_model.expoData[0].name);
  EXPECT_EQ(MIXSRC_THR, g_model.expoData[0].srcRaw);
  EXPECT_EQ(56u, g_model.expoData[0].weight);
  EXPECT_EQ(3u, g_model.expoData[0].offset);
  EXPECT_EQ(2, g_model.expoData[0].swtch);

  // add another one before existing line on Input4
#if defined(SURFACE_RADIO)
  luaExecStr("model.insertInput(3, 0, {name='test2', source=MIXSRC_ST, weight=-56})");
#else
  luaExecStr("model.insertInput(3, 0, {name='test2', source=MIXSRC_Rud, weight=-56})");
#endif
  EXPECT_EQ(3u, g_model.expoData[0].chn);
  EXPECT_STRNEQ("test2", g_model.expoData[0].name);
  EXPECT_EQ((short int)MIXSRC_FIRST_STICK, g_model.expoData[0].srcRaw);
  SourceNumVal v;
  v.rawValue = g_model.expoData[0].weight;
  EXPECT_EQ(-56, v.value);
  EXPECT_EQ(0u, g_model.expoData[0].offset);
  EXPECT_EQ(0, g_model.expoData[0].swtch);

  EXPECT_EQ(3u, g_model.expoData[1].chn);
  EXPECT_STRNEQ("test1", g_model.expoData[1].name);
  EXPECT_EQ(MIXSRC_THR, g_model.expoData[1].srcRaw);
  EXPECT_EQ(56u, g_model.expoData[1].weight);
  EXPECT_EQ(3u, g_model.expoData[1].offset);
  EXPECT_EQ(2, g_model.expoData[1].swtch);


  // add another line after existing lines on Input4
#if defined(SURFACE_RADIO)
  luaExecStr("model.insertInput(3, model.getInputsCount(3), {name='test3', source=MIXSRC_TH, weight=100})");
#else
  luaExecStr("model.insertInput(3, model.getInputsCount(3), {name='test3', source=MIXSRC_Ail, weight=100})");
#endif
  EXPECT_EQ(3u, g_model.expoData[0].chn);
  EXPECT_STRNEQ("test2", g_model.expoData[0].name);
  EXPECT_EQ(MIXSRC_FIRST_STICK, g_model.expoData[0].srcRaw);
  v.rawValue = g_model.expoData[0].weight;
  EXPECT_EQ(-56, v.value);
  EXPECT_EQ(0u, g_model.expoData[0].offset);
  EXPECT_EQ(0, g_model.expoData[0].swtch);

  EXPECT_EQ(3u, g_model.expoData[1].chn);
  EXPECT_STRNEQ("test1", g_model.expoData[1].name);
  EXPECT_EQ(MIXSRC_THR, g_model.expoData[1].srcRaw);
  EXPECT_EQ(56u, g_model.expoData[1].weight);
  EXPECT_EQ(3u, g_model.expoData[1].offset);
  EXPECT_EQ(2, g_model.expoData[1].swtch);

  EXPECT_EQ(3u, g_model.expoData[2].chn);
  EXPECT_STRNEQ("test3", g_model.expoData[2].name);
#if defined(SURFACE_RADIO)
  EXPECT_EQ(MIXSRC_THR, g_model.expoData[2].srcRaw);
#else
  EXPECT_EQ(MIXSRC_LAST_STICK, g_model.expoData[2].srcRaw);
#endif
  EXPECT_EQ(100u, g_model.expoData[2].weight);
  EXPECT_EQ(0u, g_model.expoData[2].offset);
  EXPECT_EQ(0, g_model.expoData[2].swtch);

  // verify number of lines for Input4
  luaExecStr("noInputs = model.getInputsCount(3)");
  luaExecStr("if noInputs ~= 3 then error('getInputsCount()') end");
}

TEST(Lua, Switches)
{
  luaExecStr("if MIXSRC_SA == nil then error('failed') end");
  luaExecStr("if MIXSRC_SB == nil then error('failed') end");
#if defined(SURFACE_RADIO)
  luaExecStr("if getSwitchIndex('St-') == nil then error('failed') end");
#else
  luaExecStr("if getSwitchIndex('Rud-') == nil then error('failed') end");
#endif
}

TEST(Lua, getSwitchInfo)
{
  RADIO_RESET();
  MODEL_RESET();
  char name[32];
  char lua[256];

  // Unconfigured switches still return a table, with type SWITCH_NONE
  int unconfigured = -1;
  for (int i = 0; i < switchGetMaxAllSwitches(); i++) {
    if (!switchIsCustomSwitch(i)) {
      g_eeGeneral.switchSetType(i, SWITCH_NONE);
      unconfigured = i;
      break;
    }
  }

  for (int i = 0; i < switchGetMaxAllSwitches(); i++) {
    getSwitchName(name, i);
    snprintf(lua, sizeof(lua),
             "local info = getSwitchInfo(%d)\n"
             "if info == nil then error('nil') end\n"
             "if info.name ~= '%s' then error('name ' .. info.name) end\n"
             "if info.type ~= %d then error('type ' .. info.type) end\n"
             "if info.isCustomisableSwitch ~= %s then error('custom') end",
             MIXSRC_FIRST_SWITCH + i, name, g_model.getSwitchType(i),
             switchIsCustomSwitch(i) ? "true" : "false");
    EXPECT_TRUE(__luaExecStr(lua)) << "switch " << i << " (" << name << ")";
  }

  if (unconfigured >= 0) {
    EXPECT_EQ(SWITCH_NONE, g_model.getSwitchType(unconfigured));
  }

  RADIO_RESET();
}

TEST(Lua, getFieldInfoSwitches)
{
  RADIO_RESET();
  MODEL_RESET();
  char lower[8];
  char lua[512];

  for (int i = 0; i < switchGetMaxAllSwitches(); i++) {
    const char* name = switchGetDefaultName(i);
    size_t len = strlen(name);
    for (size_t n = 0; n <= len && n < sizeof(lower); n++)
      lower[n] = tolower(name[n]);

    // The lower case name can belong to another field first, e.g. the 'sl'
    // slider on T22, but must never find a different switch
    snprintf(lua, sizeof(lua),
             "local id = %d\n"
             "local first, last = %d, %d\n"
             "local info = getFieldInfo('%s')\n"
             "if info == nil or info.id ~= id then error('upper') end\n"
             "info = getFieldInfo('%s')\n"
             "if info == nil then error('lower') end\n"
             "if info.id ~= id and info.id >= first and info.id <= last then\n"
             "  error('lower finds switch ' .. info.id)\n"
             "end\n"
             "info = getFieldInfo(id)\n"
             "if info == nil or info.name ~= '%s' then error('by id') end",
             MIXSRC_FIRST_SWITCH + i, MIXSRC_FIRST_SWITCH,
             MIXSRC_FIRST_SWITCH + switchGetMaxAllSwitches() - 1, name, lower,
             name);
    EXPECT_TRUE(__luaExecStr(lua)) << "switch " << i << " (" << name << ")";
  }
}

TEST(Lua, getFieldInfoSensorBeforeSwitch)
{
  RADIO_RESET();
  MODEL_RESET();
  char lower[TELEM_LABEL_LEN + 1] = {};
  char lua[256];

  // A switch only found by its lower case default name, e.g. 'sw1'
  for (int i = 0; i < switchGetMaxAllSwitches(); i++) {
    const char* name = switchGetDefaultName(i);
    size_t len = strlen(name);
    if (len > 2 && len <= TELEM_LABEL_LEN) {
      for (size_t n = 0; n < len; n++) lower[n] = tolower(name[n]);
      break;
    }
  }
  if (!lower[0]) return;  // no such switch on this target

  // A sensor with the same name is still found first
  strncpy(g_model.telemetrySensors[0].label, lower, TELEM_LABEL_LEN);
  snprintf(lua, sizeof(lua),
           "local info = getFieldInfo('%s')\n"
           "if info == nil or info.id ~= %d then error('not sensor') end",
           lower, MIXSRC_FIRST_TELEM);
  EXPECT_TRUE(__luaExecStr(lua)) << lower;
  MODEL_RESET();
}

TEST(Lua, getSwitchInfoOutOfRange)
{
  RADIO_RESET();
  MODEL_RESET();
  char lua[128];

  for (int src : {MIXSRC_FIRST_SWITCH - 1, MIXSRC_FIRST_SWITCH - 1000,
                  MIXSRC_FIRST_SWITCH + MAX_SWITCHES,
                  MIXSRC_FIRST_SWITCH + SWSRC_COUNT - 1, -100000, 100000}) {
    snprintf(lua, sizeof(lua),
             "if getSwitchInfo(%d) ~= nil then error('not nil') end", src);
    EXPECT_TRUE(__luaExecStr(lua)) << "source " << src;
  }
}

TEST(Lua, testFloatIntegerEquality)
{
  // 0.5 is not an integer, so it must not equal 0 (regression #7587)
  // both directions asserted explicitly so the intent is obvious at a glance
  luaExecStr("if 0.5 == 0 then error('0.5 == 0') end");
  luaExecStr("if not (0.5 ~= 0) then error('0.5 ~= 0') end");
  luaExecStr("if 0.50 == 0 then error('0.50 == 0') end");
  luaExecStr("if not (0.50 ~= 0) then error('0.50 ~= 0') end");
  luaExecStr("if 0.50 == 0.0 then error('0.50 == 0.0') end");
  // ... even when the value comes from a variable, as in the reported issue
  luaExecStr("local v = 0.50; if v == 0 then error('v == 0') end");
  luaExecStr("local v = 0.50; if not (v ~= 0) then error('v ~= 0') end");
  // negative non-integral floats must not equal integers either
  luaExecStr("if -0.5 == 0 then error('-0.5 == 0') end");
  luaExecStr("if not (-0.5 ~= 0) then error('-0.5 ~= 0') end");
  luaExecStr("if not (-0.5 < 0) then error('-0.5 < 0') end");
  luaExecStr("if -0.5 > 0 then error('-0.5 > 0') end");
  // integral floats still compare equal to their integer counterpart
  luaExecStr("if 1.0 ~= 1 then error('1.0 ~= 1') end");
  luaExecStr("if 0.0 ~= 0 then error('0.0 ~= 0') end");
  luaExecStr("if -1.0 ~= -1 then error('-1.0 ~= -1') end");
  // order comparisons on the same values must remain consistent
  luaExecStr("if not (0.5 >= 0) then error('0.5 >= 0') end");
  luaExecStr("if 0.5 <= 0 then error('0.5 <= 0') end");
  luaExecStr("if not (0.5 > 0) then error('0.5 > 0') end");
  luaExecStr("if 0.5 < 0 then error('0.5 < 0') end");
  luaExecStr("if not (0.50 >= 0) then error('0.50 >= 0') end");
  luaExecStr("if 0.50 <= 0 then error('0.50 <= 0') end");
  luaExecStr("if not (1.0 >= 1) then error('1.0 >= 1') end");
  luaExecStr("if not (1.0 <= 1) then error('1.0 <= 1') end");
  luaExecStr("if not (0.0 >= 0) then error('0.0 >= 0') end");
  luaExecStr("if not (0.0 <= 0) then error('0.0 <= 0') end");
  // mixed arithmetic must still yield floats; the fix only affects equality
  luaExecStr("if math.type(0.5 + 0) ~= 'float' then error('0.5 + 0') end");
  luaExecStr("if math.type(1.0 + 1) ~= 'float' then error('1.0 + 1') end");
  luaExecStr("if math.type(1 / 2) ~= 'float' then error('1 / 2') end");
  luaExecStr("if math.type(7.5 % 2) ~= 'float' then error('7.5 % 2') end");
  luaExecStr("if math.type(0.5 * 2) ~= 'float' then error('0.5 * 2') end");
}

TEST(Lua, TouchEnabled)
{
#if defined(HARDWARE_TOUCH)
  const bool savedBacklight = boardBacklightOn;
  const CustomFunctionsContext savedGlobal = globalFunctionsContext;
  const CustomFunctionsContext savedModel = modelFunctionsContext;
  const MASK_FUNC_TYPE disableTouch = (MASK_FUNC_TYPE)1 << FUNCTION_DISABLE_TOUCH;

  globalFunctionsContext.reset();
  modelFunctionsContext.reset();
  boardBacklightOn = true;
  luaExecStr("assert(getTouchEnabled() == true)");

  modelFunctionsContext.activeFunctions = disableTouch;
  luaExecStr("assert(getTouchEnabled() == false)");
  modelFunctionsContext.reset();

  modelFunctionsContext.activeUIFunctions = disableTouch;
  luaExecStr("assert(getTouchEnabled() == false)");
  modelFunctionsContext.reset();

  globalFunctionsContext.activeFunctions = disableTouch;
  luaExecStr("assert(getTouchEnabled() == false)");
  globalFunctionsContext.reset();

  globalFunctionsContext.activeUIFunctions = disableTouch;
  luaExecStr("assert(getTouchEnabled() == false)");
  globalFunctionsContext.reset();

  boardBacklightOn = false;
  luaExecStr("assert(getTouchEnabled() == false)");

  boardBacklightOn = savedBacklight;
  globalFunctionsContext = savedGlobal;
  modelFunctionsContext = savedModel;
#else
  luaExecStr("assert(getTouchEnabled() == nil)");
#endif
}

TEST(Lua, testLegacyNames)
{
  MODEL_RESET();
#if defined(SURFACE_RADIO)
  for (uint8_t i = 0; i < 2; i ++)
    anaSetFiltered(i, -1024);
  luaExecStr("value = getValue('thr')");
  luaExecStr("if value ~= -1024 then error('th not defined in Legacy') end");
  luaExecStr("value = getValue('ste')");
  luaExecStr("if value ~= -1024 then error('st not defined in Legacy') end");
#else
  for (uint8_t i = 0; i < 4; i ++)
    anaSetFiltered(i, -1024);
  luaExecStr("value = getValue('thr')");
  luaExecStr("if value ~= -1024 then error('thr not defined in Legacy') end");
  luaExecStr("value = getValue('ail')");
  luaExecStr("if value ~= -1024 then error('ail not defined in Legacy') end");
  luaExecStr("value = getValue('rud')");
  luaExecStr("if value ~= -1024 then error('rud not defined in Legacy') end");
  luaExecStr("value = getValue('ele')");
  luaExecStr("if value ~= -1024 then error('ele not defined in Legacy') end");
#endif
}

TEST(Lua, ioSeek)
{
  const char io_seek_tst[] =
      "local file_name = \"seek-test.txt\"\n"
      "local file = io.open(file_name, \"w\")\n"
      "io.write(file, \"abcd\")\n"
      "io.close(file)\n"
      "file = io.open(file_name, \"r\")\n"
      // the file should have 4 characters
      "assert(#io.read(file, 32) == 4)\n"
      // io.seek() should return 0 if it is successful
      "assert(io.seek(file, 2) == 0)\n"
      "local r = io.read(file, 32)\n"
      // if reading from position 2,
      // we should read 2 characters,
      "assert(#r == 2)\n";

  luaExecStr(io_seek_tst);
  std::filesystem::remove(simuFatfsGetRealPath("seek-test.txt"));
}

#if defined(MODULE_BATTERY_SENSOR)
// Fixed names, so scripts work whatever language the source names are in
TEST(Lua, batterySensorFields)
{
  char lua[256];
  for (auto f : {std::make_pair("tx-current", (int)MIXSRC_TX_BAT_CURRENT),
                 std::make_pair("tx-power", (int)MIXSRC_TX_BAT_POWER)}) {
    snprintf(lua, sizeof(lua),
             "local info = getFieldInfo('%s')\n"
             "if info == nil or info.id ~= %d then error('id') end\n"
             "if math.type(getValue('%s')) ~= 'float' then error('float') end",
             f.first, f.second, f.first);
    EXPECT_TRUE(__luaExecStr(lua)) << f.first;
  }
}
#endif

TEST(Lua, testModelSensors)
{
  MODEL_RESET();
  allowNewSensors = false;

  // A new custom sensor in an empty slot, without discovery
  luaExecStr(
      "assert(model.getSensor(0).name == '')\n"
      "assert(model.setSensor(0, {name = 'Tmp1', id = 0x1311, subId = 2,"
      " instance = 5, unit = UNIT_CELSIUS, prec = 1}))\n"
      "local s = model.getSensor(0)\n"
      "assert(s.type == 0 and s.name == 'Tmp1' and s.id == 0x1311)\n"
      "assert(s.subId == 2 and s.instance == 5)\n"
      "assert(s.unit == UNIT_CELSIUS and s.prec == 1)\n");
  EXPECT_TRUE(g_model.telemetrySensors[0].logs);

  // Missing parameters remain unchanged; an empty name keeps the old one
  luaExecStr(
      "assert(model.setSensor(0, {instance = 6, name = ''}))\n"
      "local s = model.getSensor(0)\n"
      "assert(s.name == 'Tmp1' and s.id == 0x1311 and s.instance == 6)\n");

  // A new sensor without a name is named after its ID
  luaExecStr(
      "assert(model.setSensor(1, {id = 0x1310, instance = 3}))\n"
      "assert(model.getSensor(1).name == '1310')\n");

  // Out of range, a calculated sensor: not set
  g_model.telemetrySensors[2].type = TELEM_TYPE_CALCULATED;
  strncpy(g_model.telemetrySensors[2].label, "Calc", TELEM_LABEL_LEN);
  luaExecStr(
      "assert(not model.setSensor(60000, {id = 1}))\n"
      "assert(not model.setSensor(2, {id = 1}))\n");

  luaExecStr(
      "model.deleteSensor(0)\n"
      "assert(model.getSensor(0).name == '')\n"
      "assert(model.getSensor(1).name == '1310')\n");
}

// F(bits): the float with these IEEE-754 bits, built without the parser
#define LUA_F "local function F(b) return string.unpack('<f', string.pack('<I4', b)) end "

TEST(Lua, floatTonumber)
{
  // Compared with exact bit patterns, not with the parser's own output
  luaExecStr(LUA_F "assert(tonumber('3.14') == F(0x4048F5C3))");
  luaExecStr("assert(tonumber('0') == 0)");
  luaExecStr("assert(tonumber('-1.5') == -3 / 2)");

  // Scientific notation
  luaExecStr(LUA_F "assert(tonumber('1e10') == F(0x501502F9))");
  luaExecStr(LUA_F "assert(tonumber('1.5e-3') == F(0x3AC49BA6))");
  luaExecStr(LUA_F "assert(tonumber('-2.5e8') == F(0xCD6E6B28))");
  luaExecStr(LUA_F "assert(tonumber('0.0000001') == F(0x33D6BF95))");
  luaExecStr("assert(tonumber('9999999') == 9999999)");

  // Float boundaries
  luaExecStr(LUA_F "assert(tonumber('3.4028235e38') == F(0x7F7FFFFF))");  // FLT_MAX
  luaExecStr(LUA_F "assert(tonumber('1.17549435e-38') == F(0x00800000))");  // FLT_MIN

  // Invalid input
  luaExecStr("assert(tonumber('not_a_number') == nil)");
  luaExecStr("assert(tonumber('') == nil)");

  // Hex integer (parsed as integer, not float)
  luaExecStr("assert(tonumber('0xff') == 255)");

  // Hex float
  luaExecStr("assert(tonumber('0x1.8p0') == 3 / 2)");
  luaExecStr("assert(tonumber('0x1p10') == 2.0 ^ 10)");
  luaExecStr("assert(tonumber('0x1.0p-1') == 1 / 2)");
}

TEST(Lua, floatTostring)
{
  // Basic formatting (uses "%.7g")
  luaExecStr(LUA_F "assert(tostring(F(0x4048F5C3)) == '3.14')");
  luaExecStr("assert(tostring(-3 / 2) == '-1.5')");
  luaExecStr(LUA_F "assert(tostring(F(0x38D1B717)) == '0.0001')");
  luaExecStr("assert(tostring(100000.0) == '100000.0', 'got: ' .. tostring(100000.0))");

  // 7 significant digits
  luaExecStr("assert(tostring(1/3) == '0.3333333', 'got: ' .. tostring(1/3))");

  // Scientific notation threshold
  luaExecStr("assert(tostring(1e10) == '1e+10', 'got: ' .. tostring(1e10))");
  luaExecStr("assert(tostring(1000000.0) == '1000000.0', 'got: ' .. tostring(1000000.0))");

  // Special values
  luaExecStr("assert(tostring(1/0) == 'inf')");
  luaExecStr("assert(tostring(-1/0) == '-inf')");
  luaExecStr("assert(tostring(0/0) == '-nan' or tostring(0/0) == 'nan')");

  // Integer vs float distinction (Lua 5.3)
  luaExecStr("assert(tostring(0) == '0')");        // integer 0
  luaExecStr("assert(tostring(0.0) == '0.0')");    // float 0.0
  luaExecStr("assert(tostring(42) == '42')");       // integer
  luaExecStr("assert(tostring(42.0) == '42.0')");   // float
}

TEST(Lua, floatStringFormat)
{
  // Fixed decimal with precision
  luaExecStr(LUA_F "assert(string.format('%.3f', F(0x40490FD0)) == '3.142')");
  luaExecStr("assert(string.format('%.1f', 2.5) == '2.5')");
  luaExecStr("assert(string.format('%.0f', 3.75) == '4')");

  // Scientific notation
  luaExecStr("assert(string.format('%e', 12345.0) == '1.234500e+04')");

  // General format (%g switches at 1e6)
  luaExecStr("assert(string.format('%g', 100000.0) == '100000')");
  luaExecStr("assert(string.format('%g', 1000000.0) == '1e+06')");

  // More digits than float precision: the exact value of the float
  luaExecStr("assert(string.format('%.10g', 1/3) == '0.3333333433', 'got: ' .. string.format('%.10g', 1/3))");

  // Integer formatting
  luaExecStr("assert(string.format('%d', 42) == '42')");
  luaExecStr("assert(string.format('%d', -7) == '-7')");
}

TEST(Lua, floatHexFormat)
{
  // C layout, as standard Lua 5.3 prints on a PC
  luaExecStr("assert(string.format('%a', 1.5) == '0x1.8p+0', 'got: ' .. string.format('%a', 1.5))");
  luaExecStr(LUA_F "assert(string.format('%a', F(0x3DCCCCCD)) == '0x1.99999ap-4')");
  luaExecStr(LUA_F "assert(string.format('%a', F(1)) == '0x1p-149')");  // subnormal
  luaExecStr("assert(string.format('%a', 0.0) == '0x0p+0')");
  luaExecStr("assert(string.format('%a', -0.0) == '-0x0p+0')");
  luaExecStr("assert(string.format('%A', 1.5) == '0X1.8P+0')");

  // Precision rounds (ties to even); a carry can make the leading digit 2
  luaExecStr(LUA_F "assert(string.format('%.2a', F(0x3DCCCCCD)) == '0x1.9ap-4')");
  luaExecStr("assert(string.format('%.0a', 1.5) == '0x2p+0')");
  luaExecStr("assert(string.format('%.0a', 1.25) == '0x1p+0')");
  luaExecStr("assert(string.format('%.8a', 1.5) == '0x1.80000000p+0')");
  luaExecStr("assert(string.format('%#.0a', 1.0) == '0x1.p+0')");

  // Width and flags
  luaExecStr("assert(string.format('%12a', 1.5) == '    0x1.8p+0')");
  luaExecStr("assert(string.format('%-12a|', 1.5) == '0x1.8p+0    |')");
  luaExecStr("assert(string.format('%012a', -1.5) == '-0x0001.8p+0')");
  luaExecStr("assert(string.format('%+a', 1.5) == '+0x1.8p+0')");
  luaExecStr("assert(string.format('% a', 1.5) == ' 0x1.8p+0')");

  // inf and nan as C prints them
  luaExecStr("assert(string.format('%a', 1/0) == 'inf')");
  luaExecStr("assert(string.format('%+6A', -1/0) == '  -INF')");
  luaExecStr("assert(string.format('%06a', 1/0) == '   inf')");

  // %q of floats, and round trip
  luaExecStr("assert(string.format('%q', 1.5) == '0x1.8p+0')");
  luaExecStr(LUA_F "assert(tonumber(string.format('%a', F(0x3DCCCCCD))) == F(0x3DCCCCCD))");
}

TEST(Lua, floatArithmeticRoundTrip)
{
  // tostring keeps 7 digits, so these come back exactly
  luaExecStr(LUA_F "assert(tonumber(tostring(F(0x4048F5C3))) == F(0x4048F5C3))");
  luaExecStr(LUA_F "assert(tonumber(tostring(F(0x501502F9))) == F(0x501502F9))");
  luaExecStr(LUA_F "assert(tonumber(tostring(F(0x38D1B717))) == F(0x38D1B717))");
  luaExecStr(LUA_F "assert(tonumber(tostring(F(0xC479E000))) == F(0xC479E000))");

  // Arithmetic
  luaExecStr("assert(2.0 ^ 24 + 1 == 2.0 ^ 24)");  // float precision: 1 is lost
  luaExecStr("assert(math.floor(3.75) == 3)");
  luaExecStr("assert(math.ceil(3.25) == 4)");
  luaExecStr("assert(math.abs(-5.5) == 5.5)");
}

TEST(Lua, floatMathRandom)
{
  // math.random() returns float in [0, 1), using all 24 bits
  luaExecStr(
    "local low = false\n"
    "for i = 1, 1000 do\n"
    "  local r = math.random()\n"
    "  assert(r >= 0.0 and r < 1.0, 'random() out of range: ' .. tostring(r))\n"
    "  local s = r * 2^23\n"
    "  if s ~= math.floor(s) then low = true end\n"
    "end\n"
    "assert(low, 'random() never uses its 24th bit')"
  );

  // math.random(n) returns integer in [1, n]
  luaExecStr(
    "for i = 1, 100 do\n"
    "  local r = math.random(10)\n"
    "  assert(r >= 1 and r <= 10 and math.type(r) == 'integer', 'random(10) bad: ' .. tostring(r))\n"
    "end"
  );

  // math.random(low, up) returns integer in [low, up], all values reached
  luaExecStr(
    "local seen = {}\n"
    "for i = 1, 1000 do\n"
    "  local r = math.random(5, 15)\n"
    "  assert(r >= 5 and r <= 15, 'random(5,15) bad: ' .. tostring(r))\n"
    "  seen[r] = true\n"
    "end\n"
    "for v = 5, 15 do assert(seen[v], 'never got ' .. v) end"
  );

  // Large ranges return (they used to loop forever)
  luaExecStr(
    "for i = 1, 100 do\n"
    "  local r = math.random(0, 0x7fffffff)\n"
    "  assert(r >= 0)\n"
    "  r = math.random(-0x7fffffff, 0)\n"
    "  assert(r <= 0)\n"
    "end"
  );

  // Floats are floored (LUA_FLOORN2I)
  luaExecStr("assert(math.random(1.5) == 1)");

  // Degenerate case
  luaExecStr("assert(math.random(1, 1) == 1)");
  luaExecStr("assert(math.random(42, 42) == 42)");

  // Same seed, same sequence
  luaExecStr(
    "math.randomseed(42)\n"
    "local a, b = math.random(1, 1000000), math.random()\n"
    "math.randomseed(42)\n"
    "assert(math.random(1, 1000000) == a and math.random() == b)\n"
    "math.randomseed(43)\n"
    "assert(math.random(1, 1000000) ~= a or math.random() ~= b, 'seed ignored')"
  );
}

#if defined(INTERNAL_GPS)
TEST(Lua, txGpsDegrees)
{
  // Nearest float to micro-degrees / 1e6 (bits computed with exact
  // arithmetic). The first three were 1 ulp off with float multiplication.
  const struct {
    int32_t lat, lon;
    const char* check;
  } cases[] = {
    {125589001, 73534732, "g.lat == F(0x42FB2D92) and g.lon == F(0x429311C8)"},
    {169821315, -180000000, "g.lat == F(0x4329D242) and g.lon == F(0xC3340000)"},
    {45123457, -122419416, "g.lat == F(0x42347E6C) and g.lon == F(0xC2F4D6BE)"},
    {90000000, 1, "g.lat == F(0x42B40000) and g.lon == F(0x358637BD)"},
    {-127845, 0, "g.lat == F(0xBE02E9CD) and g.lon == 0"},
  };
  gpsdata_t saved = gpsData;
  for (const auto& c : cases) {
    gpsData.latitude = c.lat;
    gpsData.longitude = c.lon;
    std::string code = std::string(LUA_F "local g = getTxGPS() assert(") +
                       c.check + ", string.format('%a %a', g.lat, g.lon))";
    luaExecStr(code.c_str());
  }
  gpsData = saved;
}
#endif

TEST(Lua, floatStringPack)
{
  // Pack/unpack float ('f' = 4-byte IEEE 754 single)
  luaExecStr("assert(string.unpack('f', string.pack('f', 3.14)) == 3.14)");
  luaExecStr("assert(string.unpack('f', string.pack('f', -1.5)) == -1.5)");
  luaExecStr("assert(string.unpack('f', string.pack('f', 0.0)) == 0.0)");

  // Pack as 'n' (lua_Number = float in LUA_32BITS)
  luaExecStr("assert(string.unpack('n', string.pack('n', 3.14)) == 3.14)");

  // Pack as 'd' (8-byte double) - should still work, precision may differ
  luaExecStr(
    "local packed = string.pack('d', 3.14)\n"
    "assert(#packed == 8, 'double pack should be 8 bytes')\n"
    "local unpacked = string.unpack('d', packed)\n"
    "assert(unpacked == 3.14, 'double round-trip failed')\n"
  );
}

#endif   // #if defined(LUA)
