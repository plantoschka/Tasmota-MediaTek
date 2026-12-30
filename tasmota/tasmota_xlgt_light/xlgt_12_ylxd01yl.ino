// SPDX-License-Identifier: GPL-3.0-or-later
#if defined(USE_LIGHT) && defined(USE_YLXD01YL_LIGHT)
#define XLGT_12 12
#include "ylxd01yl_fade.h"
#include "ylxd01yl_clock.h"
#include "ylxd01yl_energy.h"
#include <platform/boot_times.h>
#include <platform/boot_guard.h>
#include <platform/scan_hint.h>
#include <platform/join_timing.h>
#include <platform/boot_latency.h>
#include <platform/wifi_boot_key.h>
#ifdef MT7697_LAMP_CEILING4
#include "ylxd01yl_ambient.h"
#endif

ylxd01yl::Pwm YlxdPwm;
bool YlxdReady = false;
static uint32_t YlxdFirstWhiteMs;
static bool YlxdWhiteSeen;
ylxd01yl::Fade YlxdFade;
// Last applied requests: redundant FUNC_SET_CHANNELS calls (e.g. LightAnimate catching up
// after a group dimmer change or Ceiling 4's independent ambient light) do not restart a fade.
struct {
  ylxd01yl::Duties white{};
#ifdef MT7697_LAMP_CEILING4
  ylxd01yl::Rgb ambient{};
  uint32_t ambient_brightness=0xffffffff;
#endif
  uint32_t white_brightness=0xffffffff;
  uint8_t night=0xff;
} YlxdRequest;
#ifdef MT7697_LAMP_CEILING4
// Ceiling 4: Tasmota split light (SetOption37 128). Power1/Dimmer1/Color is the ambient
// RGB light, Power2/Dimmer2/CT the white group (daylight or, with LampNight, night LED).
ylxd01yl::AmbientFade YlxdAmbientFade;
constexpr uint32_t kYlxdWhitePower = 2, kYlxdAmbientPower = 1;
constexpr uint32_t kYlxdWhiteDimmer = 2, kYlxdWhiteDevice = 2;
#else
constexpr uint32_t kYlxdWhitePower = 0xff, kYlxdAmbientPower = 0;
constexpr uint32_t kYlxdWhiteDimmer = 0, kYlxdWhiteDevice = 1;
#endif
uint8_t YlxdWhiteDimmer(void) { return light_state.getDimmer(kYlxdWhiteDimmer); }
bool YlxdWhitePower(void) { return Light.power & kYlxdWhitePower; }

static ylxd01yl::Energy YlxdEnergy;
static bool YlxdEnergySent;
static uint32_t YlxdEnergyAt, YlxdSentMw;
void YlxdEnergyFrame(uint32_t now) {
  const auto white=YlxdFade.current();
  uint32_t ring=0;
#ifdef MT7697_LAMP_CEILING4
  const auto rgb=YlxdAmbientFade.current();
  ring=(ylxd01yl::ambientPower(rgb.r,rgb.g,rgb.b)+10)/20;
#endif
  const bool night=Settings->lamp_night;
  YlxdEnergy.set(now,Settings->lamp_cw,night ? 0 : white.warm,night ? 0 : white.cold,
                 night ? white.night : 0,ring);
}
bool YlxdApply(uint32_t now) {
  if (!YlxdReady) return false;
  const auto duty = YlxdFade.current();
#ifdef MT7697_LAMP_CEILING4
  const auto ambient = YlxdAmbientFade.current();
  const bool night = Settings->lamp_night;
  const bool ok = YlxdPwm.frame(night ? 0 : duty.warm, night ? 0 : duty.cold,
                                night ? duty.night : 0, ambient.r, ambient.g, ambient.b);
#else
  bool ok = Settings->lamp_night ? YlxdPwm.night(duty.night) :
                                 YlxdPwm.daylight(duty.warm,duty.cold);
#endif
  if (ok) YlxdEnergyFrame(now);
  else YlxdEnergy.set(now,Settings->lamp_cw,0,0,0,0);
  if (ok && !YlxdWhiteSeen && (Settings->lamp_night ? duty.night : (duty.warm | duty.cold))) {
    YlxdFirstWhiteMs=millis();
    YlxdWhiteSeen=true;
  }
  if (ok && (Settings->lamp_night ? duty.night : (duty.warm | duty.cold))) {
    auto& timing=mt7697::bootTimes();
    auto& first=Settings->lamp_night ? timing.firstNight : timing.firstDay;
    if (!first) first=(timing.firstNight || timing.firstDay) ? millis() : YlxdFirstWhiteMs;
    if (timing.decision && !timing.settled && !YlxdFade.active()) timing.settled=millis();
  }
  if (!ok) {
    YlxdReady = false;
    AddLog(LOG_LEVEL_ERROR, PSTR("LGT: YLXD01YL PWM failed; outputs disabled"));
  }
  return ok;
}

// Select daylight or the night LED for the white group. Keeps power unchanged and restores
// that group's dimmer.
// The sketch builder generates prototypes, so no default arguments here.
void YlxdSwitchGroup(uint32_t night, bool publish) {
  if (Settings->lamp_night == night) return;
  if (Settings->lamp_night) Settings->lamp_night_dimmer=YlxdWhiteDimmer();
  else Settings->lamp_day_dimmer=YlxdWhiteDimmer();
  Settings->lamp_night = night;
  light_controller.changeDimmer(Settings->lamp_night ?
      Settings->lamp_night_dimmer : Settings->lamp_day_dimmer, kYlxdWhiteDimmer);
  Light.update=true;
  if (Settings->save_data) TasmotaGlobal.save_data_counter = 2;
  if (publish && Settings->flag3.hass_tele_on_power) MqttPublishTeleState();
}
static bool YlxdPending, YlxdExplicit, YlxdWasOn, YlxdFirstFrame;
static bool YlxdWaiting, YlxdInstant;
static unsigned YlxdHeldDimmer, YlxdHeldCT;
void YlxdCancelWait(void) {
  if (!YlxdWaiting) return;
  YlxdWaiting=YlxdPending=false;
  YlxdInstant=Light.update=true;
}
void YlxdManualPowerOn(unsigned device) {
  if (!device || device==kYlxdWhiteDevice) YlxdCancelWait();
}
void YlxdSelectNight(uint32_t night) {
  YlxdCancelWait();
  YlxdExplicit=!YlxdWhitePower();
  YlxdPending=false;
  YlxdSwitchGroup(night, true);
}

bool YlxdScheduledNight(void) {
  unsigned minute;
  uint32_t schedule_utc=Rtc.utc_time;
  YlxdPending=!RtcTime.valid;
  if (RtcTime.valid) {
    minute=RtcTime.hour*60+RtcTime.minute;
  } else {
    return true;  // Unknown time: no bright daylight flash.
  }
  if (Settings->lamp_power_on_mode==4) {
    // Match the hallway schedule using Tasmota's configured DST rules.
    const bool summer=Settings->timezone==99 &&
        RtcTimeZoneOffset(schedule_utc)==uint32_t(Settings->toffset[1]*60);
    return ylxd01yl::isNight(minute, (summer ? 22 : 20)*60, 7*60);
  }
  return ylxd01yl::isNight(minute,Settings->lamp_night_start,Settings->lamp_night_end);
}
void CmndLampClock(void) {
  Response_P(PSTR("{\"LampClock\":{\"TimeValid\":%u,\"Local\":\"%02u:%02u\",\"Pending\":%u}}"),
             RtcTime.valid,RtcTime.hour,RtcTime.minute,YlxdPending);
}
void YlxdNightBoundary(bool start) {
  const int value=ylxd01yl::parseMinute(XdrvMailbox.data,XdrvMailbox.data_len);
  if (value>=0 && value!=(start ? Settings->lamp_night_end : Settings->lamp_night_start)) {
    if (start) Settings->lamp_night_start=value;
    else Settings->lamp_night_end=value;
    if (Settings->save_data) TasmotaGlobal.save_data_counter=2;
  }
  const unsigned v=start ? Settings->lamp_night_start : Settings->lamp_night_end;
  Response_P(PSTR("{\"LampNight%s\":\"%02u:%02u\"}"),start?"Start":"End",v/60,v%60);
}
void CmndLampNightStart(void) { YlxdNightBoundary(true); }
void CmndLampNightEnd(void) { YlxdNightBoundary(false); }

// Kelvin for a CT in mired; the end points map to the stock table's 2700 K and 6500 K.
unsigned YlxdKelvin(unsigned mired) {
  if (mired >= ylxd01yl::kWarmMired) return 2700;
  if (mired <= ylxd01yl::kColdMired) return 6500;
  return 1000000u / mired;
}
unsigned YlxdMired(unsigned kelvin) {
  if (kelvin <= 2700) return ylxd01yl::kWarmMired;
  if (kelvin >= 6500) return ylxd01yl::kColdMired;
  const unsigned mired = (1000000u + kelvin / 2) / kelvin;
  return mired > ylxd01yl::kWarmMired ? ylxd01yl::kWarmMired :
         mired < ylxd01yl::kColdMired ? ylxd01yl::kColdMired : mired;
}

// Value of `key` in a JSON-ish command payload, or -1.
int YlxdJsonInt(const char* data, const char* key) {
  const char* p = strstr(data, key);
  if (!p) return -1;
  p = strchr(p, ':');
  return p ? atoi(p + 1) : -1;
}

// Night LED as its own light (Home Assistant JSON schema): on = night selected and the
// white group powered. State goes retained to stat/<topic>/NIGHTLIGHT on every change.
struct { int16_t state=-1, brightness=-1; } YlxdNightPublished;
void YlxdNightLightRefresh(void) { YlxdNightPublished.state = -1; }
bool YlxdNightLightOn(void) { return !YlxdWaiting && Settings->lamp_night && YlxdWhitePower(); }
uint8_t YlxdNightLightBrightness(void) {
  return Settings->lamp_night ? YlxdWhiteDimmer() : Settings->lamp_night_dimmer;
}
void YlxdNightLightResponse(void) {
  Response_P(PSTR("{\"state\":\"%s\",\"brightness\":%u}"),
             YlxdNightLightOn() ? "ON" : "OFF", YlxdNightLightBrightness());
}
void YlxdNightLightPublish(void) {
  const int16_t state = YlxdNightLightOn(), brightness = YlxdNightLightBrightness();
  if (state == YlxdNightPublished.state && brightness == YlxdNightPublished.brightness) return;
  static bool retry;
  static uint32_t failed_at;
  if (!MqttIsConnected() || (retry && uint32_t(millis()-failed_at)<1000)) return;
  char topic[TOPSZ];
  GetTopic_P(topic, STAT, TasmotaGlobal.mqtt_topic, PSTR("NIGHTLIGHT"));
  YlxdNightLightResponse();
  if (!MqttPublishPayload(topic, ResponseData(), 0, true, LOG_LEVEL_INFO)) {
    retry=true;
    failed_at=millis();
    return;
  }
  retry=false;
  YlxdNightPublished.state = state;
  YlxdNightPublished.brightness = brightness;
}

// LampNightLight {"state":"ON","brightness":40} | {"state":"OFF"} | ON | OFF | 1..100
// ON selects the night LED (with brightness 1..100 if given) and powers the white group;
// OFF switches it off and selects daylight again, so the main light starts as daylight.
void CmndLampNightLight(void) {
  if (XdrvMailbox.data_len) {
    const char* data = XdrvMailbox.data;
    int brightness = -1;
    bool on = true;
    if (const char* b = strstr(data, "brightness")) {
      b = strchr(b, ':');
      if (b) brightness = atoi(b + 1);
    } else if (data[0] >= '0' && data[0] <= '9') {
      brightness = atoi(data);
      on = brightness > 0;
      if (!on) brightness = -1;
    }
    if (strstr(data, "OFF") || strstr(data, "off")) on = false;
    if (on) {
      YlxdSelectNight(1);
      if (brightness >= 1 && brightness <= 100) {
        light_controller.changeDimmer(brightness, kYlxdWhiteDimmer);
        Settings->lamp_night_dimmer = brightness;
        Light.update = true;
      }
      if (!YlxdWhitePower()) ExecuteCommandPower(kYlxdWhiteDevice, POWER_ON, SRC_LIGHT);
    } else if (Settings->lamp_night) {
      if (YlxdWhitePower()) ExecuteCommandPower(kYlxdWhiteDevice, POWER_OFF, SRC_LIGHT);
      YlxdSelectNight(0);
    }
  }
  YlxdNightLightResponse();
}
// Main (daylight) LEDs as their own light, the counterpart of LampNightLight: on = daylight
// selected and the white group powered, so the two lights are never on together.
// State goes retained to stat/<topic>/DAYLIGHT on every change.
struct { int16_t state=-1, brightness=-1; int32_t kelvin=-1; } YlxdDayPublished;
void YlxdDayLightRefresh(void) { YlxdDayPublished.state = -1; }
bool YlxdDayLightOn(void) { return !YlxdWaiting && !Settings->lamp_night && YlxdWhitePower(); }
uint8_t YlxdDayLightBrightness(void) {
  return Settings->lamp_night ? Settings->lamp_day_dimmer : YlxdWhiteDimmer();
}
void YlxdDayLightResponse(void) {
  Response_P(PSTR("{\"state\":\"%s\",\"brightness\":%u,\"color_mode\":\"color_temp\",\"color_temp\":%u}"),
             YlxdDayLightOn() ? "ON" : "OFF", YlxdDayLightBrightness(),
             YlxdKelvin(light_state.getCT()));
}
void YlxdDayLightPublish(void) {
  const int16_t state = YlxdDayLightOn(), brightness = YlxdDayLightBrightness();
  const int32_t kelvin = YlxdKelvin(light_state.getCT());
  if (state == YlxdDayPublished.state && brightness == YlxdDayPublished.brightness &&
       kelvin == YlxdDayPublished.kelvin) return;
  static bool retry;
  static uint32_t failed_at;
  if (!MqttIsConnected() || (retry && uint32_t(millis()-failed_at)<1000)) return;
  char topic[TOPSZ];
  GetTopic_P(topic, STAT, TasmotaGlobal.mqtt_topic, PSTR("DAYLIGHT"));
  YlxdDayLightResponse();
  if (!MqttPublishPayload(topic, ResponseData(), 0, true, LOG_LEVEL_INFO)) {
    retry=true;
    failed_at=millis();
    return;
  }
  retry=false;
  YlxdDayPublished.state = state;
  YlxdDayPublished.brightness = brightness;
  YlxdDayPublished.kelvin = kelvin;
}

// LampDayLight {"state":"ON","brightness":40,"color_temp":4000} | {"state":"OFF"} | ON | OFF | 0..100
// ON selects daylight (leaving the night LED), applies brightness 1..100 and colour
// temperature in Kelvin if given, and powers the white group. OFF switches the white group
// off only while daylight is selected; with the night LED on it changes nothing.
void CmndLampDayLight(void) {
  if (XdrvMailbox.data_len) {
    const char* data = XdrvMailbox.data;
    int brightness = YlxdJsonInt(data, "brightness");
    const int kelvin = YlxdJsonInt(data, "color_temp");
    bool on = true;
    if (brightness < 0 && data[0] >= '0' && data[0] <= '9') {
      brightness = atoi(data);
      on = brightness > 0;
      if (!on) brightness = -1;
    }
    if (strstr(data, "OFF") || strstr(data, "off")) on = false;
    if (on) {
      YlxdSelectNight(0);
      if (brightness >= 1 && brightness <= 100) {
        light_controller.changeDimmer(brightness, kYlxdWhiteDimmer);
        Settings->lamp_day_dimmer = brightness;
      }
      if (kelvin > 0) LightSetColorTemp(YlxdMired(kelvin));
      Light.update = true;
      if (!YlxdWhitePower()) ExecuteCommandPower(kYlxdWhiteDevice, POWER_ON, SRC_LIGHT);
    } else if (!Settings->lamp_night && YlxdWhitePower()) {
      ExecuteCommandPower(kYlxdWhiteDevice, POWER_OFF, SRC_LIGHT);
    }
  }
  YlxdDayLightResponse();
}

void CmndLampNight(void) {
  if (XdrvMailbox.data_len && XdrvMailbox.payload >= 0 && XdrvMailbox.payload <= 1) {
    YlxdSelectNight(XdrvMailbox.payload);
  }
  Response_P(PSTR("{\"LampNight\":%d,\"LampReady\":%s}"),
             Settings->lamp_night, YlxdReady ? "true" : "false");
}

// LampPowerOnMode 0: the white group starts as daylight after a power cut (default).
// LampPowerOnMode 1: it starts with the group used last (daylight or night LED).
// LampPowerOnMode 2: it starts as the night LED.
// Mode 4 uses 20:00 standard or 22:00 daylight saving time until 07:00.
// Mode 3 selects a group on cold start or a normal off-to-on transition.
// Software restarts and OTA keep the last group.
void CmndLampPowerOnMode(void) {
  if (XdrvMailbox.data_len && XdrvMailbox.payload >= 0 && XdrvMailbox.payload <= 4) {
    YlxdCancelWait();
    YlxdPending=YlxdExplicit=false;
    Settings->lamp_power_on_mode = XdrvMailbox.payload;
    if (Settings->save_data) TasmotaGlobal.save_data_counter = 2;
  }
  Response_P(PSTR("{\"LampPowerOnMode\":%u}"), Settings->lamp_power_on_mode);
}
void YlxdWhiteFrame(bool power, uint32_t duration, uint32_t now) {
  const unsigned dimmer=YlxdWhiteDimmer();
  const unsigned kelvin=YlxdKelvin(light_state.getCT());
  const auto target=ylxd01yl::target(kelvin,power ? dimmer : 0,Settings->lamp_night);
  if (!ylxd01yl::equal(YlxdRequest.white,target) ||
      YlxdRequest.white_brightness!=(power?dimmer:0) || YlxdRequest.night!=Settings->lamp_night) {
    YlxdRequest.white=target; YlxdRequest.white_brightness=power?dimmer:0;
    YlxdRequest.night=Settings->lamp_night;
    YlxdFade.set(target,Settings->lamp_night,power?dimmer:0,duration,now);
  }
}
void YlxdClockPoll(void) {
  if (YlxdWaiting && !YlxdFirstFrame) {
    if (!YlxdWhitePower()) {
      YlxdWaiting=YlxdPending=false;
    } else if (YlxdWhiteDimmer()!=YlxdHeldDimmer || light_state.getCT()!=YlxdHeldCT) {
      YlxdCancelWait();
    } else if (RtcTime.valid || millis()>=Settings->lamp_startup_wait) {
      YlxdWaiting=false;
      const bool night=!RtcTime.valid || YlxdScheduledNight();
      if (RtcTime.valid) {
        auto& timing=mt7697::bootTimes();
        timing.mark(timing.decision,millis());
      }
      YlxdSwitchGroup(night,true);
      const uint32_t now=millis();
      YlxdWhiteFrame(true,0,now);
      YlxdApply(now);
    }
  }
  if (Settings->lamp_power_on_mode<3 || YlxdWaiting) return;
  if (!RtcTime.valid) return;
  if (YlxdPending && YlxdWhitePower()) {
    const bool night=YlxdScheduledNight();
    auto& timing=mt7697::bootTimes();
    timing.mark(timing.decision,millis());
    if (night==bool(Settings->lamp_night) && !YlxdFade.active() && YlxdWhiteSeen)
      timing.mark(timing.settled,millis());
    YlxdSwitchGroup(night,true);
  }
}
void CmndLampStartupWait(void) {
  if (XdrvMailbox.data_len>0 && XdrvMailbox.data_len<=4) {
    unsigned ms=0;
    for (unsigned i=0;i<unsigned(XdrvMailbox.data_len);i++) {
      const unsigned digit=XdrvMailbox.data[i]-'0';
      if (digit>9) { ms=1201; break; }
      ms=ms*10+digit;
    }
    if (ms<=1200 && Settings->lamp_startup_wait!=ms) {
      Settings->lamp_startup_wait=ms;
      if (Settings->save_data) TasmotaGlobal.save_data_counter=2;
    }
  }
  Response_P(PSTR("{\"LampStartupWait\":%u}"),Settings->lamp_startup_wait);
}
void CmndLampWatts(void) {
  uint16_t c[4];
  if (ylxd01yl::parsePower(XdrvMailbox.data,XdrvMailbox.data_len,c) &&
      memcmp(c,Settings->lamp_cw,sizeof(c))) {
    memcpy(Settings->lamp_cw,c,sizeof(c));
    if (Settings->save_data) TasmotaGlobal.save_data_counter=2;
    if (YlxdReady) YlxdEnergyFrame(millis());
    YlxdEnergySent=false;
  }
  const auto* v=Settings->lamp_cw;
  Response_P(PSTR("{\"LampWatts\":{\"Unit\":\"cW\",\"Idle\":%u,\"Warm\":%u,\"Cold\":%u,\"Moon\":%u}}"),
             v[0],v[1],v[2],v[3]);
}
void YlxdEnergyReport(uint32_t now) {
  auto& e=YlxdEnergy;
  e.advance(now);
  if (!e.session && RtcTime.valid && Rtc.utc_time>1451606400u)
    e.session=Rtc.utc_time-now/1000;
  const uint64_t uwh=e.mwms/3600;
  Response_P(PSTR("{\"LampEnergy\":{\"Id\":\"%s\",\"Session\":%u,\"Estimated\":true,"
                  "\"W\":%u.%03u,\"AmbientW\":%u.%03u,\"Wh\":%u.%06u,"
                  "\"DayS\":%u,\"NightS\":%u,\"Recovery\":%u}}"),
      NetworkUniqueId().c_str(),e.session,e.mw/1000,e.mw%1000,e.ring/1000,e.ring%1000,
      unsigned(uwh/1000000),unsigned(uwh%1000000),unsigned(e.dayMs/1000),unsigned(e.nightMs/1000),
      mt7697::recovery_mode());
}
void CmndLampEnergy(void) { YlxdEnergyReport(millis()); }
void YlxdEnergyPublish(uint32_t now) {
  YlxdEnergy.advance(now);
  if (!MqttIsConnected() || !YlxdReady || mt7697::recovery_mode()) {
    YlxdEnergySent=false;
    return;
  }
  const uint32_t age=now-YlxdEnergyAt;
  if (YlxdEnergySent && (YlxdEnergy.session || !RtcTime.valid) && age<10000 && (age<1000 || YlxdSentMw==YlxdEnergy.mw)) return;
  if (!YlxdEnergySent && YlxdEnergyAt && age<1000) return;
  YlxdEnergyAt=now;
  char topic[TOPSZ];
  GetTopic_P(topic,STAT,TasmotaGlobal.mqtt_topic,PSTR("LAMPENERGY"));
  YlxdEnergyReport(now);
  YlxdEnergySent=MqttPublishPayload(topic,ResponseData(),0,false,LOG_LEVEL_DEBUG);
  if (YlxdEnergySent) YlxdSentMw=YlxdEnergy.mw;
}
void CmndLampAssoc(void) {
  const auto& t=mt7697::joinTiming();
  Response_P(PSTR("{\"LampAssoc\":{\"BeginMs\":%u,\"CommandMs\":%u,\"ReturnMs\":%u,"
                  "\"DoneMs\":%u,\"EventMs\":%u,\"Path\":%u,\"Channel\":%u}}"),
             t.get(t.begin),t.get(t.command),t.get(t.returned),t.get(t.done),
             t.get(t.event),t.get(t.path),t.get(t.channel));
}
void CmndLampJoin(void) {
  const auto& t=mt7697::joinTiming();
  Response_P(PSTR("{\"LampJoin\":{\"AssociatedMs\":%u,\"EapolMs\":%u,\"CompletedMs\":%u,"
                  "\"SleepStartMs\":%u,\"SleepEndMs\":%u,\"ArpTxMs\":%u,\"ArpRxMs\":%u}}"),
             t.get(t.associated),t.get(t.eapol),t.get(t.completed),t.get(t.sleepStart),
             t.get(t.sleepEnd),t.get(t.arpTx),t.get(t.arpRx));
}
void CmndLampTiming(void) {
  const auto& d=mt7697::latency();
  Response_P(PSTR("{\"LampTiming\":{\"SentMs\":%u,\"UdpMs\":%u,\"ParsedMs\":%u,\"ClosedMs\":%u,"
                  "\"Polls\":%u,\"GapStartMs\":%u,\"MaxGapMs\":%u,\"SchedulerStartMs\":%u,"
                  "\"SchedulerMaxMs\":%u,\"MqttStartMs\":%u,\"ConnectStartMs\":%u,"
                  "\"ConnectEndMs\":%u,\"MqttEndMs\":%u}}"),
             d.sent,d.arrival(),d.parsed,d.closed,d.polls,d.gapStart,d.maxGap,d.schedStart,
             d.schedMax,d.mqttStart,d.connectStart,d.connectEnd,d.mqttEnd);
}
void CmndLampScan(void) {
  const auto& hint=mt7697::scanHint();
  Response_P(PSTR("{\"LampScan\":{\"Saved\":%u,\"Tried\":%u,\"Connected\":%u,\"Requests\":%u,\"RequestMs\":%u,\"ResultsMs\":%u,\"TimerMs\":%u,\"AssociateMs\":%u,\"Channels\":%u,\"Found\":%d,\"RetryAtMs\":%u,\"RequestedMs\":%u,\"ForwardedMs\":%u,\"Request2Ms\":%u,\"Channels2\":%u,\"Results2Ms\":%u,\"Found2\":%d,\"Associate2Ms\":%u,\"Request3Ms\":%u,\"Channels3\":%u,\"Results3Ms\":%u}}"),
             hint.saved,hint.channel(),hint.connected,hint.count(),
             hint.read(hint.firstRequest),hint.read(hint.firstResults),
             hint.read(hint.timerMs),hint.read(hint.associateMs),
             hint.read(hint.firstChannels),hint.found(hint.firstFound),hint.read(hint.retryAt),
             hint.read(hint.requestedMs),hint.read(hint.forwardedMs),hint.read(hint.secondRequest),
             hint.read(hint.secondChannels),hint.read(hint.secondResults),hint.found(hint.secondFound),
             hint.read(hint.secondAssociate),hint.read(hint.thirdRequest),hint.read(hint.thirdChannels),hint.read(hint.thirdResults));
}
void CmndLampWifi(void) {
  const auto& b=mt7697::bootTimes();
  Response_P(PSTR("{\"LampWifi\":{\"StartMs\":%u,\"SdkStartMs\":%u,\"RadioLoadStartMs\":%u,"
                  "\"RadioLoadEndMs\":%u,\"SdkEndMs\":%u,\"TcpStartMs\":%u,\"TcpEndMs\":%u,"
                  "\"ReadyMs\":%u,\"ModeMs\":%u,\"InterfaceMs\":%u,\"SecurityMs\":%u,"
                  "\"CredentialsMs\":%u,\"JoinIssuedMs\":%u,\"LinkMs\":%u,\"IpReadyMs\":%u,"
                  "\"Preload\":%u,\"FallbackMs\":%u,\"RetryJoinMs\":%u,"
                  "\"DeriveStartMs\":%u,\"DeriveEndMs\":%u}}"),
      b.wifi,b.sdkStart,b.firmwareStart,b.firmwareEnd,b.sdkEnd,b.tcpStart,b.tcpEnd,
      b.ready,b.mode,b.iface,b.security,b.credentials,b.scan,b.link,b.ip,b.preload,b.fallback,b.retryJoin,
      mt7697::wifiBootKey().start_ms(),mt7697::wifiBootKey().end_ms());
}
void CmndLampBoot(void) {
  const auto& b=mt7697::bootTimes();
  Response_P(PSTR("{\"LampBoot\":{\"FirstWhiteMs\":%u,\"WifiStartMs\":%u,\"JoinIssuedMs\":%u,"
                  "\"LinkMs\":%u,\"IpReadyMs\":%u,\"NtpSentMs\":%u,\"NtpReplyMs\":%u,"
                  "\"SyncMs\":%u,\"NtpSends\":%u,\"FirstNightMs\":%u,\"FirstDayMs\":%u,"
                  "\"DecisionMs\":%u,\"SettledMs\":%u,\"Revision\":22,\"Patch\":0,\"Recovery\":%u,\"EarlyResets\":%u}}"),
      YlxdFirstWhiteMs,b.wifi,b.scan,b.link,b.ip,b.sent,b.reply,b.sync,b.sends,
      b.firstNight,b.firstDay,b.decision,b.settled,mt7697::recovery_mode(),mt7697::early_resets());
}
void CmndLampStatus(void) {
  ylxd01yl::PwmStatus state;
  const bool ok = YlxdPwm.status(state);
  const auto target = YlxdFade.target();
  Response_P(PSTR("{\"LampStatus\":{\"Night\":%d,\"Ready\":%s,\"Readback\":%s,"
                   "\"Fading\":%s,\"DayDimmer\":%u,\"NightDimmer\":%u,\"Target\":[%u,%u,%u],"
                   "\"Duty\":[%u,%u,%u],\"Hz\":[%u,%u,%u],\"Running\":[%u,%u,%u]"),
      Settings->lamp_night,YlxdReady?"true":"false",ok?"true":"false",
      YlxdFade.active()?"true":"false",Settings->lamp_day_dimmer,Settings->lamp_night_dimmer,
      target.warm,target.cold,target.night,
      state.duty[0],state.duty[1],state.duty[2],
      state.frequency[0],state.frequency[1],state.frequency[2],
      state.running[0],state.running[1],state.running[2]);
#ifdef MT7697_LAMP_CEILING4
  const auto ambient = YlxdAmbientFade.target();
  ResponseAppend_P(PSTR(",\"Ambient\":{\"Fading\":%s,\"Target\":[%u,%u,%u],"
                        "\"Duty\":[%u,%u,%u],\"Hz\":[%u,%u,%u],\"Running\":[%u,%u,%u]}"),
      YlxdAmbientFade.active()?"true":"false",ambient.r,ambient.g,ambient.b,
      state.duty[3],state.duty[4],state.duty[5],
      state.frequency[3],state.frequency[4],state.frequency[5],
      state.running[3],state.running[4],state.running[5]);
#endif
  if (YlxdWhiteSeen) ResponseAppend_P(PSTR(",\"FirstWhiteMs\":%u"),YlxdFirstWhiteMs);
  ResponseAppend_P(PSTR("}}"));
}
const char kYlxdCommands[] PROGMEM = "Lamp|Night|Status|NightLight|DayLight|PowerOnMode|NightStart|NightEnd|Clock|Boot|Wifi|Scan|Timing|Join|Assoc|StartupWait|Energy|Watts";
void (* const YlxdCommands[])(void) PROGMEM = { &CmndLampNight, &CmndLampStatus, &CmndLampNightLight,
                                                &CmndLampDayLight, &CmndLampPowerOnMode, &CmndLampNightStart,
                                                &CmndLampNightEnd, &CmndLampClock, &CmndLampBoot, &CmndLampWifi, &CmndLampScan, &CmndLampTiming, &CmndLampJoin, &CmndLampAssoc, &CmndLampStartupWait, &CmndLampEnergy, &CmndLampWatts };
int8_t YlxdPowerOnGroup = -1;  // group to select in FUNC_PRE_INIT, -1 none

bool Xlgt12(uint32_t function) {
  switch (function) {
    case FUNC_MODULE_INIT:
      if (Settings->lamp_config_version == 0) {
        Settings->lamp_night = 0;
        // First lighting-capable boot must not restore the network-only
        // build's synthetic relay power bit as full lamp brightness.
        Settings->power = 0;
        Settings->poweronstate = 0;
        Settings->light_dimmer = 10;
        memset(Settings->light_color,0,sizeof(Settings->light_color));
        Settings->light_color[3] = 255; // Cold white, normal CCT mode.
#ifdef MT7697_LAMP_CEILING4
        // Split light: RGB at full scale with Dimmer1 in light_dimmer, white stored at its
        // actual level. Stock defaults: ambient orange 0xFF8000 at 100%, cold white 10%.
        Settings->light_dimmer = 100;
        Settings->light_color[0] = 255;
        Settings->light_color[1] = 128;
        Settings->light_color[3] = 255;
        Settings->poweronstate = 1;   // behind a wall switch: main light on, even without Wi-Fi
#elif defined(MT7697_LAMP_ON_AT_POWER)
        // Same for the lamps without ambient light (define it in user_config_override.h). The
        // first start after the migration is a software reset: it restores the saved power state.
        Settings->light_dimmer = 100;
        Settings->power = 1;
        Settings->poweronstate = 1;
#endif
      }
      if (Settings->lamp_config_version < 2) {
        // Stock uses linear requested brightness for both groups. In particular,
        // gamma correction can quantize low night brightness to a zero frame.
        Settings->light_correction = 0;
        Settings->lamp_config_version = 2;
      }
      if (Settings->lamp_config_version < 3) {
#ifdef MT7697_LAMP_CEILING4
        Settings->lamp_day_dimmer=100;
        Settings->lamp_night_dimmer=5;
#else
        Settings->lamp_day_dimmer=Settings->lamp_night ? 10 : Settings->light_dimmer;
        Settings->lamp_night_dimmer=Settings->lamp_night ? Settings->light_dimmer : 5;
#endif
        Settings->light_fade=1;
        Settings->lamp_config_version=3;
      }
      if (Settings->lamp_config_version < 4) {
        Settings->lamp_power_on_mode=0;
        Settings->lamp_config_version=4;
      }
      Settings->light_correction=0;
      Settings->lamp_night = Settings->lamp_night == 1;
      if (Settings->lamp_config_version < 5 || Settings->lamp_night_start>=1440 ||
          Settings->lamp_night_end>=1440 || Settings->lamp_night_start==Settings->lamp_night_end) {
        Settings->lamp_night_start=22*60;
        Settings->lamp_night_end=6*60;
        Settings->lamp_rtc_trust=0;
        if (Settings->lamp_config_version<5 && Settings->lamp_power_on_mode>2) Settings->lamp_power_on_mode=0;
        Settings->lamp_config_version=5;
      }
      if (Settings->lamp_config_version<6 || Settings->lamp_startup_wait>1200) {
        Settings->lamp_startup_wait=1200;
        Settings->lamp_config_version=6;
      }
      if (Settings->lamp_config_version<7 || !ylxd01yl::validPower(Settings->lamp_cw)) {
        // Provisional estimates, not measured AC values. User-adjustable via LampWatts.
#ifdef MT7697_LAMP_CEILING4
        const uint16_t defaults[]={50,4250,4250,150};
#else
        const uint16_t defaults[]={50,2750,2750,150};
#endif
        memcpy(Settings->lamp_cw,defaults,sizeof(defaults));
        Settings->lamp_config_version=7;
      }
      YlxdEnergy={};
      YlxdEnergy.mw=Settings->lamp_cw[0]*10u;
      YlxdEnergySent=false;
      YlxdEnergyAt=0;
      YlxdWaiting=YlxdInstant=YlxdWhiteSeen=false;
      YlxdFirstWhiteMs=0;
      YlxdFade.off();
      Settings->lamp_rtc_trust=0;  // obsolete slot, keep downgrades safe
      if (Settings->lamp_power_on_mode > 4) Settings->lamp_power_on_mode = 0;
      YlxdPending=YlxdExplicit=YlxdWasOn=false;
      YlxdFirstFrame=true;
      YlxdRequest={};
      YlxdRequest.white_brightness=0xffffffff;
      YlxdRequest.night=0xff;
#ifdef MT7697_LAMP_CEILING4
      YlxdRequest.ambient_brightness=0xffffffff;
#endif
      // After a power cut (wall switch, relay) start as daylight (LampPowerOnMode 0) or the
      // night LED (2); 1 keeps the last group. The group is switched in FUNC_PRE_INIT, once
      // the light state holds the dimmers.
      YlxdPowerOnGroup = -1;
      if (ResetReason() == REASON_DEFAULT_RST && Settings->lamp_power_on_mode != 1) {
        YlxdWaiting=!mt7697::recovery_mode() && Settings->lamp_power_on_mode>=3 && Settings->lamp_startup_wait && !RtcTime.valid;
        YlxdPowerOnGroup = Settings->lamp_power_on_mode>=3 ? YlxdScheduledNight() :
                           (Settings->lamp_power_on_mode == 2 ? 1 : 0);
      }
      Settings->flag3.pwm_multi_channels = false;
      Settings->flag4.pwm_ct_mode = false;
#ifdef MT7697_LAMP_CEILING4
      Settings->param[P_RGB_REMAP] = 128;  // SetOption37 128: RGB and white are separate lights
      TasmotaGlobal.light_type = LT_RGBWC;
#else
      Settings->param[P_RGB_REMAP] = 0;
      TasmotaGlobal.light_type = LT_CW;
#endif
      TasmotaGlobal.light_driver = XLGT_12;
      YlxdReady = YlxdPwm.begin();
      AddLog(YlxdReady ? LOG_LEVEL_INFO : LOG_LEVEL_ERROR,
             PSTR("LGT: YLXD01YL PWM %s"), YlxdReady ? "ready, outputs off" : "initialization failed");
      return true;
    case FUNC_PRE_INIT:
      setCTRange(ylxd01yl::kColdMired,ylxd01yl::kWarmMired);
      light_controller.changeCTB(light_state.getCT(),light_state.getBriCT());
      if (YlxdPowerOnGroup >= 0) YlxdSwitchGroup(YlxdPowerOnGroup, false);
      YlxdPowerOnGroup = -1;
      return true;
    case FUNC_SET_CHANNELS: {
      const bool power=YlxdWhitePower();
      if (Settings->lamp_power_on_mode>=3) {
        if (!power) YlxdPending=false;
        else if (!YlxdWasOn && !YlxdFirstFrame && !YlxdExplicit)
          YlxdSwitchGroup(YlxdScheduledNight(),false);
      }
      if (YlxdWaiting) {
        if (!power) YlxdWaiting=false;
        else if (YlxdFirstFrame) {
          YlxdHeldDimmer=YlxdWhiteDimmer();
          YlxdHeldCT=light_state.getCT();
        } else if (YlxdWhiteDimmer()!=YlxdHeldDimmer || light_state.getCT()!=YlxdHeldCT) {
          YlxdCancelWait();
        }
      }
      YlxdFirstFrame=false;
      YlxdWasOn=power;
      if (power) YlxdExplicit=false;
      const unsigned dimmer=YlxdWhiteDimmer();
      if (Settings->light_scheme == LS_POWER) {
        if (Settings->lamp_night) Settings->lamp_night_dimmer=dimmer;
        else Settings->lamp_day_dimmer=dimmer;
      }
      const uint32_t duration=(LightGetFadeSetting() && !TasmotaGlobal.skip_light_fade &&
          Light.fade_initialized && Settings->light_scheme == LS_POWER) ?
          LightGetSpeedSetting()*500u : 0;
      const uint32_t now=millis();
      if (!YlxdWaiting) {
        YlxdWhiteFrame(power,YlxdInstant ? 0 : duration,now);
        YlxdInstant=false;
      }
#ifdef MT7697_LAMP_CEILING4
      uint8_t red,green,blue;
      light_state.getRGB(&red,&green,&blue);
      const unsigned ambient_dimmer=(Light.power & kYlxdAmbientPower) ? light_state.getDimmer(1) : 0;
      const auto ambient=ylxd01yl::ambient(red,green,blue,ambient_dimmer);
      if (!ylxd01yl::equal(YlxdRequest.ambient,ambient) ||
          YlxdRequest.ambient_brightness!=ambient_dimmer) {
        YlxdRequest.ambient=ambient; YlxdRequest.ambient_brightness=ambient_dimmer;
        YlxdAmbientFade.set(ambient,ambient_dimmer,duration,now);
      }
      YlxdAmbientFade.poll(now);
#endif
      YlxdFade.poll(now);
      Light.fade_initialized=true;
      Light.fade_running=YlxdFade.active();
#ifdef MT7697_LAMP_CEILING4
      Light.fade_running=Light.fade_running || YlxdAmbientFade.active();
#endif
      Light.fade_once_enabled=Light.speed_once_enabled=false;
      YlxdApply(now);
      return true;
    }
    case FUNC_LOOP: {
      YlxdClockPoll();
      // Use one timestamp so both groups see the same 10 ms boundary.
      const uint32_t now=millis();
      bool changed=YlxdFade.poll(now);
      Light.fade_running=YlxdFade.active();
#ifdef MT7697_LAMP_CEILING4
      changed=YlxdAmbientFade.poll(now) || changed;
      Light.fade_running=Light.fade_running || YlxdAmbientFade.active();
#endif
      if (changed) YlxdApply(now);
      YlxdNightLightPublish();
      YlxdDayLightPublish();
      YlxdEnergyPublish(now);
      return true;
    }
    case FUNC_COMMAND:
      return DecodeCommand(kYlxdCommands,YlxdCommands);
    case FUNC_WEB_ADD_MAIN_BUTTON:
      WSContentSend_P(PSTR("<p><button onclick=\"la('&ln=0');\">Daylight</button>"
                          "<button onclick=\"la('&ln=1');\">Night light</button></p>"));
      return true;
    case FUNC_WEB_GET_ARG: {
      char value[8];
      WebGetArg(PSTR("ln"),value,sizeof(value));
      if (!strcmp(value,"0") || !strcmp(value,"1")) {
        char command[] = "LampNight 0";
        command[10] = value[0];
        ExecuteWebCommand(command);
      }
      return true;
    }
    case FUNC_ABOUT_TO_RESTART:
      YlxdPending=YlxdWaiting=false;
      YlxdFade.off();
      YlxdRequest = {};
      YlxdRequest.white_brightness = 0xffffffff;
      YlxdRequest.night = 0xff;
#ifdef MT7697_LAMP_CEILING4
      YlxdAmbientFade.off();
      YlxdRequest.ambient_brightness = 0xffffffff;
#endif
      Light.fade_running=false;
      if (YlxdReady) YlxdPwm.off();
      return true;
  }
  return false;
}
#endif
