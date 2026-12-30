// SPDX-License-Identifier: GPL-3.0-or-later
// Compile the actual Tasmota lamp driver with its production PWM backend.
#include <cassert>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <string>
#include <map>
#include "ylxd01yl_pwm.h"
namespace mt7697 {static bool recovery=false;bool recovery_mode(){return recovery;} unsigned early_resets(){return recovery ? 3 : 0;}}
std::string NetworkUniqueId(){return "001122334455";}
#define USE_LIGHT
#define USE_YLXD01YL_LIGHT
#define PROGMEM
#define PSTR(x) x
enum {FUNC_LOOP,FUNC_MODULE_INIT,FUNC_PRE_INIT,FUNC_SET_CHANNELS,FUNC_COMMAND,
      FUNC_WEB_ADD_MAIN_BUTTON,FUNC_WEB_GET_ARG,FUNC_ABOUT_TO_RESTART};
enum {LOG_LEVEL_INFO,LOG_LEVEL_ERROR,LOG_LEVEL_DEBUG,LT_CW=10,LT_RGBWC=13,P_RGB_REMAP=0,LS_POWER=0};
struct {bool valid=false; unsigned hour=0,minute=0;} RtcTime;
struct {uint32_t utc_time=0;} Rtc;
void RtcGetDaylightSavingTimes(uint32_t) {}
uint32_t testOffset=3600;
uint32_t RtcTimeZoneOffset(uint32_t) {return testOffset;}
struct Config {
  int timezone=99, toffset[2]={60,120};
  uint16_t lamp_cw[4]={};
  uint16_t lamp_startup_wait=65535;
  uint16_t lamp_night_start=9,lamp_night_end=10;
  uint8_t lamp_rtc_trust=1;
  uint8_t lamp_config_version=0,lamp_night=0,light_dimmer=100,poweronstate=3;
  uint8_t light_correction=1,light_fade=0,lamp_day_dimmer=0,lamp_night_dimmer=0,light_scheme=0;
  uint8_t lamp_power_on_mode=7;  // stale reserved byte: migration must reset it
  unsigned save_data=300;
  unsigned power=1;
  uint8_t light_color[5]={255,255,255,255,255};
  uint8_t param[1]={};
  struct { bool pwm_multi_channels=false, hass_tele_on_power=false; } flag3;
  struct { bool pwm_ct_mode=false; } flag4;
} config;
Config* Settings=&config;
struct {unsigned light_type=0,light_driver=0,save_data_counter=300; bool skip_light_fade=false;
 char mqtt_topic[16]="lamp";} TasmotaGlobal;
struct {int data_len=0,payload=-1;char* command=nullptr;char* data=nullptr;} XdrvMailbox;
template<class... T> void AddLog(T...) {}
std::string response;
template<class... T> void Response_P(const char* f,T... a) {
  char b[512];snprintf(b,sizeof(b),f,a...);response=b;
}
template<class... T> void ResponseAppend_P(const char* f,T... a) {
  char b[512];snprintf(b,sizeof(b),f,a...);response+=b;
}
#define TOPSZ 64
enum {STAT=1,POWER_OFF=0,POWER_ON=1,SRC_LIGHT=7};
bool mqtt_connected=false;
bool MqttIsConnected() {return mqtt_connected;}
void GetTopic_P(char* t,unsigned,const char* topic,const char* subtopic) {
  snprintf(t,TOPSZ,"stat/%s/%s",topic,subtopic);
}
std::string published_topic,published;
unsigned publishes=0;
std::map<std::string,std::string> last;   // last retained payload per topic
static unsigned attempts, failures;
const char* ResponseData() {return response.c_str();}
bool MqttPublishPayload(const char* t,const char*,uint32_t,bool retained,uint32_t level) {
  if (strstr(t,"/LAMPENERGY")) { assert(!retained && level==LOG_LEVEL_DEBUG);last[t]=response;return true; }
  ++attempts;
  if (failures) {--failures;return false;}
  assert(retained);published_topic=t;published=response;last[t]=response;++publishes;return true;
}
void ExecuteCommandPower(unsigned device,unsigned state,unsigned source);
unsigned state_publishes=0;
void MqttPublishTeleState() { ++state_publishes; }
template<class... T> void WSContentSend_P(T...) {}
bool DecodeCommand(const char*,void(*const* commands)()) {commands[0]();return true;}
unsigned ct_min,ct_max;
void setCTRange(unsigned a,unsigned b) {ct_min=a;ct_max=b;}
static uint32_t now;
static unsigned clock_reads;
uint32_t millis() {++clock_reads;return now;}
constexpr uint32_t REASON_DEFAULT_RST=1, REASON_SOFTWARE=2;
uint32_t reset_reason=REASON_SOFTWARE;
uint32_t ResetReason() {return reset_reason;}
#ifdef MT7697_LAMP_CEILING4
constexpr unsigned kAllOn=3, kWhite=2, kAmbient=1;   // split light: Power1 RGB, Power2 white
#else
constexpr unsigned kAllOn=1, kWhite=1, kAmbient=0;
#endif
struct {bool update=false; unsigned power=kAllOn; bool fade_initialized=false,fade_running=false;
 bool fade_once_enabled=false,speed_once_enabled=false;} Light;
bool LightGetFadeSetting(){return Settings->light_fade;}
unsigned LightGetSpeedSetting(){return 1;}
struct {unsigned ct=250,dimmer=100,rgb_dimmer=100; uint8_t r=255,g=128,b=0;
 unsigned getCT(){return ct;} unsigned getBriCT(){return 25;}
 // Linked (mode 0) and white (mode 2) share one dimmer here; mode 1 is the split RGB dimmer.
 unsigned getDimmer(unsigned mode=0){return mode==1?rgb_dimmer:dimmer;}
 void getRGB(uint8_t* rr,uint8_t* gg,uint8_t* bb){*rr=r;*gg=g;*bb=b;}} light_state;
void LightSetColorTemp(unsigned ct) {light_state.ct=ct;}
struct {void changeCTB(unsigned,unsigned){}
 void changeDimmer(unsigned d,unsigned mode=0){if(mode==1) light_state.rgb_dimmer=d; else light_state.dimmer=d;}} light_controller;
void ExecuteCommandPower(unsigned device,unsigned state,unsigned source) {
  assert(source==SRC_LIGHT && device>=1 && device<=2);
  const unsigned bit=1u<<(device-1);
  Light.power=state==POWER_ON ? (Light.power|bit) : (Light.power&~bit);
  Light.update=true;
}
std::string webarg,webcommand;
void WebGetArg(const char*,char* value,unsigned size) {snprintf(value,size,"%s",webarg.c_str());}
void ExecuteWebCommand(char* command) {webcommand=command;}
extern "C" {
#include "hal_gpio.h"
#include "hal_pinmux.h"
#include "hal_pwm.h"
}
static unsigned checks;
uint32_t duties[39]={},hertz[39]={};
bool fail_write=false;
extern "C" {
hal_pwm_status_t hal_pwm_init(hal_pwm_source_clock_t) {return HAL_PWM_STATUS_OK;}
hal_pwm_status_t hal_pwm_set_frequency(hal_pwm_channel_t c,uint32_t hz,uint32_t* n) {
  assert(hz==(c==31 ? ylxd01yl::kNightFrequencyHz : c==32 || c==33 ? 10000u : 20000u));
  hertz[c]=hz;*n=40000000u/hz;return HAL_PWM_STATUS_OK;
}
hal_pwm_status_t hal_pwm_set_duty_cycle(hal_pwm_channel_t c,uint32_t value) {
  if(fail_write){fail_write=false;return HAL_PWM_STATUS_ERROR;}
  duties[c]=value;
  assert(value<=40000000u/hertz[c]);
  assert(duties[32]+duties[33]<=ylxd01yl::kMaxCombinedCounts);
  assert(76*duties[30]+58*duties[38]+55*duties[37]<=140093);
  assert(!duties[31] || (!duties[32] && !duties[33]));
  return HAL_PWM_STATUS_OK;
}
hal_pinmux_status_t hal_pinmux_set_function(hal_gpio_pin_t,uint8_t) {return HAL_PINMUX_STATUS_OK;}
hal_pwm_status_t hal_pwm_start(hal_pwm_channel_t) {return HAL_PWM_STATUS_OK;}
hal_pwm_status_t hal_pwm_stop(hal_pwm_channel_t) {return HAL_PWM_STATUS_OK;}
hal_pwm_status_t hal_pwm_get_running_status(hal_pwm_channel_t, hal_pwm_running_status_t* s) {
  ++checks; *s=HAL_PWM_BUSY;return HAL_PWM_STATUS_OK;
}
hal_pwm_status_t hal_pwm_get_frequency(hal_pwm_channel_t c,uint32_t* hz) {
  *hz=hertz[c];return HAL_PWM_STATUS_OK;
}
hal_pwm_status_t hal_pwm_get_duty_cycle(hal_pwm_channel_t c,uint32_t* duty) {
  *duty=duties[c];return HAL_PWM_STATUS_OK;
}
}
#include "../../../tasmota/tasmota_xlgt_light/xlgt_12_ylxd01yl.ino"
int main() {
  {
    ylxd01yl::Energy meter;
    uint16_t cal[4];
    assert(ylxd01yl::parsePower("50,2750,2750,150",16,cal));
    meter.set(UINT32_MAX-99,cal,4000,0,0,0);
    meter.advance(3599900);
    assert(meter.mw==28000 && meter.mwms==28000ULL*3600000 && meter.dayMs==3600000 && !meter.nightMs);
    meter.set(3599900,cal,0,0,ylxd01yl::kNightPeriodCounts/2,0);
    assert(meter.mw==1250);
    meter.set(3600900,cal,0,0,0,7000);
    assert(meter.nightMs==1000 && meter.mw==7500 && meter.ring==7000);
    meter.set(3601900,cal,0,0,0,0);assert(meter.mw==500);
    puts("Energy: full duty, night, ambient, idle, hours and timer rollover passed");
  }
  assert(Xlgt12(FUNC_MODULE_INIT));
#ifdef MT7697_LAMP_CEILING4
  assert(TasmotaGlobal.light_type==LT_RGBWC && Settings->param[P_RGB_REMAP]==128 && YlxdReady);
  assert(!Settings->power && Settings->poweronstate==1 && Settings->light_dimmer==100);
  assert(Settings->lamp_day_dimmer==100);
  assert(Settings->light_color[0]==255 && Settings->light_color[1]==128 &&
         !Settings->light_color[2] && Settings->light_color[3]==255 && !Settings->light_color[4]);
#else
  assert(TasmotaGlobal.light_type==LT_CW && YlxdReady);
#ifdef MT7697_LAMP_ON_AT_POWER
  assert(Settings->power==1 && Settings->poweronstate==1 && Settings->light_dimmer==100);
  assert(Settings->lamp_day_dimmer==100);
#else
  assert(!Settings->power && !Settings->poweronstate && Settings->light_dimmer==10);
  assert(Settings->lamp_day_dimmer==10);
#endif
#endif
  assert(Settings->lamp_config_version==7 && !Settings->light_correction);
  assert(!Settings->lamp_power_on_mode);
  assert(Settings->lamp_night_dimmer==5);
  assert(Xlgt12(FUNC_PRE_INIT) && ct_min==153 && ct_max==370);
  now=42;
  light_state.ct=153;
  checks=0;
  assert(Xlgt12(FUNC_SET_CHANNELS) && duties[33]==4000 && !duties[32]);
  assert(checks == ylxd01yl::kChannels);
  assert(YlxdWhiteSeen && YlxdFirstWhiteMs==42);
  now=0;
  light_state.ct=370;
  Xlgt12(FUNC_SET_CHANNELS);
  assert(Light.fade_running && duties[33] && duties[32]);
  clock_reads=0;
  now=500;Xlgt12(FUNC_LOOP);
  assert(clock_reads==1);
  clock_reads=0;
  Xlgt12(FUNC_LOOP);
  assert(clock_reads==1);
  assert(!Light.fade_running && duties[32]==4000 && !duties[33]);
  XdrvMailbox.data_len=1;XdrvMailbox.payload=1;
  Settings->flag3.hass_tele_on_power=true;
  Xlgt12(FUNC_COMMAND);
  assert(state_publishes==1);
  CmndLampNight(); // Idempotent group selection does not publish a change.
  assert(state_publishes==1);
  assert(Settings->lamp_night==1 && light_state.dimmer==5);
  Xlgt12(FUNC_SET_CHANNELS);
  assert(!duties[32] && !duties[33]);
  now+=500;Xlgt12(FUNC_LOOP);
  assert(duties[31]==ylxd01yl::kNightPeriodCounts*5/100);
  assert(TasmotaGlobal.save_data_counter==2);
  light_state.dimmer=17;Xlgt12(FUNC_SET_CHANNELS);
  now+=500;Xlgt12(FUNC_LOOP);assert(duties[31]==ylxd01yl::kNightPeriodCounts*17/100);
  XdrvMailbox.payload=0;CmndLampNight();
  assert(light_state.dimmer==100 && Settings->lamp_night_dimmer==17);
  Xlgt12(FUNC_SET_CHANNELS);now+=500;Xlgt12(FUNC_LOOP);
  assert(duties[32]==4000 && !duties[31]);
  CmndLampStatus();
  Light.power=false;Xlgt12(FUNC_SET_CHANNELS);
  now+=500;Xlgt12(FUNC_LOOP);assert(!duties[32]);
  assert(Settings->lamp_day_dimmer==100);
  webarg="0";Xlgt12(FUNC_WEB_GET_ARG);assert(webcommand=="LampNight 0");
  webarg="1";Xlgt12(FUNC_WEB_GET_ARG);assert(webcommand=="LampNight 1");
  Light.power=kAllOn;Xlgt12(FUNC_SET_CHANNELS);
#ifdef MT7697_LAMP_CEILING4
  {
    // Power1/Dimmer1/Color drive the ambient light; it fades independently of the white group.
    now+=500;Xlgt12(FUNC_LOOP);
    const auto orange=ylxd01yl::ambient(255,128,0,100);
    assert(duties[30]==orange.r && duties[38]==orange.g && duties[37]==orange.b);
    assert(duties[32]==4000 && !Light.fade_running);
    light_state.ct=153;Xlgt12(FUNC_SET_CHANNELS);        // white fade starts
    now+=200;Xlgt12(FUNC_LOOP);
    const uint32_t warm_mid=duties[32];
    assert(warm_mid && warm_mid<4000 && Light.fade_running);
    light_state.r=0;light_state.g=0;light_state.b=255;  // colour change mid white fade
    Xlgt12(FUNC_SET_CHANNELS);
    now+=310;Xlgt12(FUNC_LOOP);                          // white fade ends on its own schedule
    assert(!duties[32] && duties[33]==4000);
    now+=500;Xlgt12(FUNC_LOOP);
    const auto blue=ylxd01yl::ambient(0,0,255,100);
    assert(!duties[30] && !duties[38] && duties[37]==blue.b && !Light.fade_running);
    light_state.rgb_dimmer=40;Xlgt12(FUNC_SET_CHANNELS);
    now+=500;Xlgt12(FUNC_LOOP);
    assert(duties[37]==ylxd01yl::ambient(0,0,255,40).b);
    Light.power=kWhite;Xlgt12(FUNC_SET_CHANNELS);         // Power1 off: ambient only
    now+=500;Xlgt12(FUNC_LOOP);
    assert(!duties[30] && !duties[38] && !duties[37] && duties[33]==4000);
    Light.power=kAmbient;Xlgt12(FUNC_SET_CHANNELS);       // Power2 off, Power1 on
    now+=500;Xlgt12(FUNC_LOOP);
    assert(!duties[32] && !duties[33] && duties[37]==ylxd01yl::ambient(0,0,255,40).b);
    XdrvMailbox.payload=1;CmndLampNight();                // night LED belongs to Power2
    Light.power=kAllOn;Xlgt12(FUNC_SET_CHANNELS);
    now+=500;Xlgt12(FUNC_LOOP);
    assert(duties[31] && !duties[32] && !duties[33] && duties[37]);
    XdrvMailbox.payload=0;CmndLampNight();Xlgt12(FUNC_SET_CHANNELS);
    now+=500;Xlgt12(FUNC_LOOP);
    assert(!duties[31] && duties[33]==4000);
    CmndLampStatus();
  }
#endif
  {
    // Night LED as its own light: LampNightLight with the Home Assistant JSON schema.
    auto cmnd=[](const char* text){
      static char buffer[64];snprintf(buffer,sizeof(buffer),"%s",text);
      XdrvMailbox.data=buffer;XdrvMailbox.data_len=strlen(buffer);XdrvMailbox.payload=atoi(buffer);
      CmndLampNightLight();Xlgt12(FUNC_SET_CHANNELS);now+=600;Xlgt12(FUNC_LOOP);
    };
    mqtt_connected=true;
    const auto start=now;
    now=UINT32_MAX-500;
    failures=2;
    Xlgt12(FUNC_LOOP);
    assert(attempts==2 && !publishes);
    now+=999;Xlgt12(FUNC_LOOP);assert(attempts==2);
    ++now;Xlgt12(FUNC_LOOP);assert(attempts==4 && publishes==2);
    now=start;
    assert(last["stat/lamp/NIGHTLIGHT"].find("\"OFF\"")!=std::string::npos);
    const unsigned before=publishes;
    Xlgt12(FUNC_LOOP);assert(publishes==before);                 // unchanged: no publish
    Light.power=0;Xlgt12(FUNC_SET_CHANNELS);now+=600;Xlgt12(FUNC_LOOP);
    cmnd("{\"state\":\"ON\",\"brightness\":40}");              // from off: night LED on at 40%
    assert(Settings->lamp_night==1 && (Light.power&kWhite) && YlxdWhiteDimmer()==40);
    assert(duties[31]==40*ylxd01yl::kNightPeriodCounts/100 && !duties[32] && !duties[33]);
    assert(last["stat/lamp/NIGHTLIGHT"]=="{\"state\":\"ON\",\"brightness\":40}");
    cmnd("{\"state\":\"ON\",\"brightness\":7}");
    assert(duties[31]==7*ylxd01yl::kNightPeriodCounts/100 && last["stat/lamp/NIGHTLIGHT"].find(":7}")!=std::string::npos);
    cmnd("{\"state\":\"OFF\"}");                                 // off: dark, daylight selected
    assert(!Settings->lamp_night && !(Light.power&kWhite) && !duties[31] && !duties[32] && !duties[33]);
    assert(Settings->lamp_night_dimmer==7 && last["stat/lamp/NIGHTLIGHT"]=="{\"state\":\"OFF\",\"brightness\":7}");
    cmnd("{\"state\":\"ON\"}");                                  // on keeps the last brightness
    assert(Settings->lamp_night==1 && YlxdWhiteDimmer()==7 && duties[31]);
    XdrvMailbox.payload=0;XdrvMailbox.data_len=1;CmndLampNight();  // web button "Daylight"
    Xlgt12(FUNC_SET_CHANNELS);now+=600;Xlgt12(FUNC_LOOP);
    assert(!duties[31] && (duties[32]||duties[33]) && last["stat/lamp/NIGHTLIGHT"].find("OFF")!=std::string::npos);
    cmnd("{\"state\":\"ON\",\"brightness\":100}");             // from daylight
    assert(duties[31]==ylxd01yl::kNightPeriodCounts && !duties[32] && !duties[33]);
    cmnd("OFF");assert(!duties[31] && !Settings->lamp_night && !(Light.power&kWhite));
    cmnd("{\"state\":\"OFF\"}");assert(!Settings->lamp_night);  // off again: nothing changes
    cmnd("25");assert(Settings->lamp_night==1 && YlxdWhiteDimmer()==25 && duties[31]);
    cmnd("0");assert(!Settings->lamp_night && !duties[31]);
    YlxdNightLightRefresh();const unsigned again=publishes;Xlgt12(FUNC_LOOP);
    assert(publishes==again+1);                                    // rediscovery republishes
    Light.power=kAllOn;Xlgt12(FUNC_SET_CHANNELS);now+=600;Xlgt12(FUNC_LOOP);
    mqtt_connected=false;
  }
  {
    // Main LEDs as their own light: LampDayLight, never on together with the night LED.
    std::string day,night;
    auto loop=[&](){
      Xlgt12(FUNC_SET_CHANNELS);now+=600;published.clear();Xlgt12(FUNC_LOOP);
    };
    auto send=[&](void (*command)(),const char* text){
      static char buffer[96];snprintf(buffer,sizeof(buffer),"%s",text);
      XdrvMailbox.data=buffer;XdrvMailbox.data_len=strlen(buffer);XdrvMailbox.payload=atoi(buffer);
      command();loop();
    };
    auto states=[&](){
      published_topic.clear();YlxdDayLightRefresh();YlxdNightLightRefresh();
      response.clear();CmndLampStatus();
      Xlgt12(FUNC_LOOP);        // publishes NIGHTLIGHT first, then DAYLIGHT
      assert(published_topic=="stat/lamp/DAYLIGHT");day=published;
      YlxdNightLightResponse();night=response;
    };
    mqtt_connected=true;
    Light.power=kAllOn;XdrvMailbox.payload=0;XdrvMailbox.data_len=1;CmndLampNight();loop();
    states();
    assert(day.find("\"state\":\"ON\"")!=std::string::npos && night.find("\"OFF\"")!=std::string::npos);
    assert(day.find("\"color_mode\":\"color_temp\"")!=std::string::npos);
    send(CmndLampNightLight,"{\"state\":\"ON\",\"brightness\":12}");  // night: main light off
    states();
    assert(day.find("\"state\":\"OFF\"")!=std::string::npos && night.find("\"ON\"")!=std::string::npos);
    assert(duties[31] && !duties[32] && !duties[33]);
    send(CmndLampDayLight,"{\"state\":\"OFF\"}");      // main light off while night: no change
    assert(Settings->lamp_night==1 && (Light.power&kWhite) && duties[31]);
    send(CmndLampDayLight,"{\"state\":\"ON\"}");       // leaves night, restores day dimmer
    assert(!Settings->lamp_night && (Light.power&kWhite) && !duties[31] && (duties[32]||duties[33]));
    assert(Settings->lamp_night_dimmer==12 && YlxdWhiteDimmer()==Settings->lamp_day_dimmer);
    states();
    assert(day.find("\"state\":\"ON\"")!=std::string::npos && night.find("\"OFF\"")!=std::string::npos);
    send(CmndLampDayLight,"{\"state\":\"ON\",\"brightness\":60,\"color_temp\":2700}");
    assert(YlxdWhiteDimmer()==60 && Settings->lamp_day_dimmer==60 && light_state.ct==370);
    assert(duties[32] && !duties[33]);                                  // warm only
    send(CmndLampDayLight,"{\"state\":\"ON\",\"color_temp\":6500}");
    assert(light_state.ct==153 && !duties[32] && duties[33] && YlxdWhiteDimmer()==60);
    send(CmndLampDayLight,"{\"color_temp\":4000,\"state\":\"ON\"}");
    assert(light_state.ct==250);
    states();
    assert(day=="{\"state\":\"ON\",\"brightness\":60,\"color_mode\":\"color_temp\",\"color_temp\":4000}");
    send(CmndLampDayLight,"{\"state\":\"OFF\"}");      // daylight: switches the group off
    assert(!(Light.power&kWhite) && !Settings->lamp_night && !duties[32] && !duties[33]);
    states();
    assert(day.find("\"OFF\",\"brightness\":60")!=std::string::npos);
    send(CmndLampDayLight,"ON");assert((Light.power&kWhite) && YlxdWhiteDimmer()==60);
    send(CmndLampDayLight,"35");assert(YlxdWhiteDimmer()==35 && (Light.power&kWhite));
    send(CmndLampDayLight,"0");assert(!(Light.power&kWhite));
    send(CmndLampDayLight,"OFF");assert(!(Light.power&kWhite));     // off again: nothing changes
    send(CmndLampNightLight,"ON");                                    // off -> night directly
    states();
    assert(day.find("\"OFF\",\"brightness\":35")!=std::string::npos);  // day dimmer kept
    assert(YlxdKelvin(370)==2700 && YlxdKelvin(153)==6500 && YlxdKelvin(250)==4000);
    assert(YlxdMired(2000)==370 && YlxdMired(9000)==153 && YlxdMired(4000)==250);
    send(CmndLampNightLight,"OFF");
    Light.power=kAllOn;loop();
    mqtt_connected=false;
  }
  {
    // LampPowerOnMode: daylight after a power cut unless the last group is wanted.
    XdrvMailbox.data_len=0;CmndLampPowerOnMode();assert(response=="{\"LampPowerOnMode\":0}");
    XdrvMailbox.data_len=1;XdrvMailbox.payload=5;CmndLampPowerOnMode();
    assert(!Settings->lamp_power_on_mode);                            // out of range: unchanged
    auto boot=[&](uint32_t reason){
      reset_reason=reason;Xlgt12(FUNC_MODULE_INIT);Xlgt12(FUNC_PRE_INIT);
    };
    XdrvMailbox.payload=1;CmndLampNight();                            // night at 5%
    const uint8_t day_dimmer=Settings->lamp_day_dimmer,night_dimmer=YlxdWhiteDimmer();
    boot(REASON_SOFTWARE);                                            // restart/OTA: keep night
    assert(Settings->lamp_night==1 && YlxdWhiteDimmer()==night_dimmer);
    boot(REASON_DEFAULT_RST);                                         // power cut: daylight
    assert(!Settings->lamp_night && YlxdWhiteDimmer()==day_dimmer);
    assert(Settings->lamp_night_dimmer==night_dimmer);
    XdrvMailbox.payload=1;CmndLampPowerOnMode();assert(Settings->lamp_power_on_mode==1);
    CmndLampNight();boot(REASON_DEFAULT_RST);                         // mode 1: keep night
    assert(Settings->lamp_night==1 && YlxdWhiteDimmer()==night_dimmer);
    XdrvMailbox.payload=2;CmndLampPowerOnMode();assert(Settings->lamp_power_on_mode==2);
    XdrvMailbox.payload=0;CmndLampNight();                            // daylight selected last
    boot(REASON_SOFTWARE);                                            // restart: keep daylight
    assert(!Settings->lamp_night && YlxdWhiteDimmer()==day_dimmer);
    boot(REASON_DEFAULT_RST);                                         // mode 2: night LED
    assert(Settings->lamp_night==1 && YlxdWhiteDimmer()==night_dimmer);
    assert(Settings->lamp_day_dimmer==day_dimmer);
    assert(Settings->lamp_night_start==1320 && Settings->lamp_night_end==360 && !Settings->lamp_rtc_trust);
    using namespace ylxd01yl;
    for (unsigned m=0;m<1440;m++) {
      assert(isNight(m,1320,360)==(m>=1320 || m<360));
      assert(isNight(m,120,360)==(m>=120 && m<360));
    }
    auto set=[](void (*fn)(), const char* text) {
      char data[20]; strcpy(data,text); XdrvMailbox.data=data;
      XdrvMailbox.data_len=strlen(data); XdrvMailbox.payload=atoi(data); fn();
      XdrvMailbox.data=nullptr;
    };
    char good[]="60,2500,2400,170";
    set(CmndLampWatts,good);
    assert(Settings->lamp_cw[0]==60 && Settings->lamp_cw[3]==170);
    for(auto invalid:{"50,1,1","0,0,0,0","50,1,2,-1","9,1,1,1x","9,1,1,1,","1,12001,1,1","1,1,1,2001",""}) {
      set(CmndLampWatts,invalid);assert(Settings->lamp_cw[0]==60 && Settings->lamp_cw[3]==170);
    }
    set(CmndLampNightStart,"21:45");assert(Settings->lamp_night_start==1305);
    set(CmndLampNightEnd,"07:15");assert(Settings->lamp_night_end==435);
    for (auto v:{"24:00","21:45","06:60","07:1","-1:00","11:22x"}) {
      set(CmndLampNightEnd,v);assert(Settings->lamp_night_end==435);
    }
    set(CmndLampNightStart,"22:00");set(CmndLampNightEnd,"06:00");
    mt7697::recovery=true;
    Settings->lamp_power_on_mode=4;RtcTime.valid=false;
    boot(REASON_DEFAULT_RST);assert(!YlxdWaiting && Settings->lamp_cw[0]==60);
    mt7697::recovery=false;
    set(CmndLampPowerOnMode,"4");assert(Settings->lamp_power_on_mode==4);
    for (unsigned offset:{7200u,3600u}) {
      testOffset=offset;
      for (unsigned m=0;m<1440;m++) {
        RtcTime={true,m/60,m%60};
        assert(YlxdScheduledNight()==(m<420 || m>=(offset==7200 ? 1320u : 1200u)));
      }
    }
    RtcTime.valid=false;
    assert(YlxdScheduledNight() && YlxdPending);
    set(CmndLampPowerOnMode,"3");assert(Settings->lamp_power_on_mode==3);
    assert(Settings->lamp_startup_wait==1200);
    for (auto v:{"-1","1x","1201","99999",""}) {
      set(CmndLampStartupWait,v);assert(Settings->lamp_startup_wait==1200);
    }
    auto cold=[](){now=25;RtcTime.valid=false;Light.power=kAllOn;reset_reason=REASON_DEFAULT_RST;
      mt7697::bootTimes()={};Xlgt12(FUNC_MODULE_INIT);Xlgt12(FUNC_PRE_INIT);Xlgt12(FUNC_SET_CHANNELS);
      assert(YlxdWaiting && !duties[31] && !duties[32] && !duties[33]);};
    Settings->lamp_config_version=5;Settings->lamp_startup_wait=0;
    cold();assert(Settings->lamp_startup_wait==1200 && Settings->lamp_power_on_mode==3);
    assert(!YlxdNightLightOn() && !YlxdDayLightOn());
    YlxdNightLightResponse();assert(response.find("OFF")!=std::string::npos);
    YlxdDayLightResponse();assert(response.find("OFF")!=std::string::npos);
    set(CmndLampPowerOnMode,"4");
    for (unsigned hour:{11u,23u}) {
      cold();now=668;Xlgt12(FUNC_SET_CHANNELS);Xlgt12(FUNC_LOOP);assert(!YlxdWhiteSeen);
      RtcTime={true,hour,0};Xlgt12(FUNC_LOOP);
      assert(YlxdWhiteSeen && !YlxdWaiting && !YlxdPending && !YlxdFade.active());
      assert(bool(duties[31])==(hour==23) && bool(duties[32]|duties[33])==(hour==11));
      assert(mt7697::bootTimes().settled==668 && YlxdFirstWhiteMs==668);
    }
    set(CmndLampPowerOnMode,"3");
    cold();now=1199;Xlgt12(FUNC_LOOP);assert(!YlxdWhiteSeen);
    now=1200;Xlgt12(FUNC_LOOP);assert(duties[31] && YlxdPending && !YlxdFade.active());
    RtcTime={true,11,0};Xlgt12(FUNC_LOOP);Xlgt12(FUNC_SET_CHANNELS);assert(!Settings->lamp_night && YlxdFade.active());
    cold();set(CmndLampDayLight,"ON");Xlgt12(FUNC_SET_CHANNELS);assert(!YlxdPending && (duties[32]|duties[33]));
    cold();set(CmndLampNight,"1");Xlgt12(FUNC_SET_CHANNELS);assert(duties[31] && !YlxdPending);
    cold();YlxdManualPowerOn(kYlxdWhiteDevice);Xlgt12(FUNC_SET_CHANNELS);assert(duties[31] && !YlxdPending);
    cold();light_controller.changeDimmer(18,kYlxdWhiteDimmer);Xlgt12(FUNC_SET_CHANNELS);assert(!YlxdWaiting && duties[31]);
    cold();Light.power=0;Xlgt12(FUNC_SET_CHANNELS);now=1300;Xlgt12(FUNC_LOOP);assert(!YlxdWhiteSeen && !YlxdPending);
    Light.power=kAllOn;boot(REASON_SOFTWARE);assert(!YlxdWaiting);
    set(CmndLampStartupWait,"500");cold();now=500;Xlgt12(FUNC_LOOP);assert(duties[31]);
    set(CmndLampStartupWait,"0");now=25;
    Rtc.utc_time=1704103200;RtcTime.valid=true;
    set(CmndLampWatts,good);
    YlxdEnergy={};YlxdEnergy.set(0,Settings->lamp_cw,4000,0,0,0);
    now=3600000;CmndLampEnergy();
    assert(response.find("\"Wh\":25.600000")!=std::string::npos && response.find("\"DayS\":3600")!=std::string::npos);
    mqtt_connected=true;YlxdEnergyPublish(now);assert(last["stat/lamp/LAMPENERGY"]==response);
    assert(YlxdEnergy.session==1704099600u);
    YlxdEnergyPublish(now+500);
    assert(YlxdEnergyAt==now);
    YlxdEnergyPublish(now+10000);
    assert(YlxdEnergyAt==now+10000);
    mqtt_connected=false;RtcTime.valid=false;now=25;
    puts("V22: migration, dark wait, MQTT states, day/night, timeout, late sync and overrides passed");
    auto frame=[](){Xlgt12(FUNC_SET_CHANNELS);now+=600;Xlgt12(FUNC_LOOP);};
    Light.power=kAllOn;boot(REASON_DEFAULT_RST);frame();
    assert(YlxdPending && Settings->lamp_night && duties[31] && !duties[32] && !duties[33]);
    mt7697::bootTimes()={};
    Rtc.utc_time=1704103200;RtcTime={true,11,0};Xlgt12(FUNC_LOOP);frame();
    assert(mt7697::bootTimes().decision && mt7697::bootTimes().firstDay);
    assert(mt7697::bootTimes().settled>=mt7697::bootTimes().decision);
    CmndLampWifi();assert(response.find("\"RadioLoadEndMs\":")!=std::string::npos && response.substr(response.size()-2)=="}}");
    CmndLampBoot();assert(response.find("\"DecisionMs\":")!=std::string::npos);
    assert(!YlxdPending && !Settings->lamp_night && !duties[31]);
    CmndLampClock();assert(response.find("\"TimeValid\":1")!=std::string::npos);
    RtcTime={true,22,0};Xlgt12(FUNC_LOOP);assert(!Settings->lamp_night);
    Light.power=0;frame();Light.power=kAllOn;frame();assert(Settings->lamp_night);
    RtcTime.valid=false;boot(REASON_DEFAULT_RST);frame();assert(YlxdPending);
    set(CmndLampNight,"1");RtcTime={true,11,0};Xlgt12(FUNC_LOOP);
    assert(Settings->lamp_night && !YlxdPending);
    RtcTime.valid=false;boot(REASON_DEFAULT_RST);frame();Light.power=0;frame();
    RtcTime={true,11,0};Xlgt12(FUNC_LOOP);assert(!YlxdPending && !Light.power);
    set(CmndLampNightLight,"ON");frame();assert(Settings->lamp_night);
    boot(REASON_SOFTWARE);frame();assert(Settings->lamp_night);
    RtcTime.valid=false;
    // Duplicate FUNC_SET_CHANNELS mid-fade after Mode 3 group switch must not restart fade.
    RtcTime={true,11,0};Light.power=0;frame();
    RtcTime={true,22,0};Light.power=kAllOn;
    Xlgt12(FUNC_SET_CHANNELS);
    assert(Settings->lamp_night && Light.fade_running);
    now+=250;Xlgt12(FUNC_LOOP);
    const uint32_t mid_night=duties[31];
    assert(mid_night>0 && Light.fade_running);
    Xlgt12(FUNC_SET_CHANNELS); // LightAnimate follow-up with identical state
    now+=260;Xlgt12(FUNC_LOOP);
    assert(!Light.fade_running && duties[31]>=mid_night);
    puts("Schedule: all minutes, settings, cold start, sync, manual override passed");
    Settings->lamp_power_on_mode=9;boot(REASON_SOFTWARE);             // stale value: reset to 0
    assert(!Settings->lamp_power_on_mode);
    XdrvMailbox.payload=0;CmndLampPowerOnMode();CmndLampNight();
    Light.power=kAllOn;Xlgt12(FUNC_SET_CHANNELS);now+=600;Xlgt12(FUNC_LOOP);
  }
  Xlgt12(FUNC_ABOUT_TO_RESTART);assert(!duties[32]);
  assert(!duties[30] && !duties[37] && !duties[38]);
  fail_write=true;Xlgt12(FUNC_SET_CHANNELS);
  assert(!YlxdReady && !duties[31] && !duties[32] && !duties[33]);
  assert(!duties[30] && !duties[37] && !duties[38]);
  puts("Production lamp driver: migration, fades, group brightness, power, restart and failure passed");
}
