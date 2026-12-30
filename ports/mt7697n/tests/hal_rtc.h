#pragma once
#include <stdint.h>
typedef struct { uint8_t rtc_sec,rtc_min,rtc_hour,rtc_day,rtc_mon,rtc_week,rtc_year; } hal_rtc_time_t;
enum { HAL_RTC_STATUS_OK=0 };
static hal_rtc_time_t calendar;
static bool rtc_fault;
static bool rtc_corepdn=true;
static unsigned rtc_init_calls;
static bool hal_rtc_corepdn_ready() {return rtc_corepdn;}
static int hal_rtc_init() {++rtc_init_calls; return rtc_fault;}
static int hal_rtc_get_time(hal_rtc_time_t* t) {*t=calendar;return rtc_fault;}
static int hal_rtc_set_time(const hal_rtc_time_t* t) {calendar=*t;return rtc_fault;}
