#include "platform_time.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static uint64_t test_offset_us;

uint64_t time_mono_us(void)
{
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return test_offset_us;
  return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u + test_offset_us;
}

uint64_t time_mono_ms(void) { return time_mono_us() / 1000u; }
uint64_t time_since(uint64_t now, uint64_t then) { return now > then ? now - then : 0; }

int64_t time_wall_sec(void) { return (int64_t)time(NULL); }

static void fill(wall_date *out, const struct tm *tm)
{
  out->year = tm->tm_year + 1900;
  out->month = tm->tm_mon + 1;
  out->day = tm->tm_mday;
  out->hour = tm->tm_hour;
  out->minute = tm->tm_min;
  out->second = tm->tm_sec;
  out->weekday = tm->tm_wday;
}

void time_utc(int64_t sec, wall_date *out)
{
  time_t t = (time_t)sec;
  struct tm tm;
  memset(out, 0, sizeof *out);
  if (gmtime_r(&t, &tm)) fill(out, &tm);
}

void time_local(int64_t sec, wall_date *out)
{
  time_t t = (time_t)sec;
  struct tm tm;
  memset(out, 0, sizeof *out);
  if (localtime_r(&t, &tm)) fill(out, &tm);
}

void time_format(int64_t sec, char out[TIME_TEXT_MAX])
{
  wall_date d;
  time_utc(sec, &d);
  (void)snprintf(out, TIME_TEXT_MAX, "%04d-%02d-%02d %02d:%02d:%02d",
                 d.year, d.month, d.day, d.hour, d.minute, d.second);
}

void time_sleep_ms(unsigned ms)
{
  struct timespec ts;
  ts.tv_sec = (time_t)(ms / 1000u);
  ts.tv_nsec = (long)(ms % 1000u) * 1000000l;
  (void)nanosleep(&ts, NULL);
}

#ifdef BUILD_DEBUG
void time_test_advance_ms(uint64_t ms) { test_offset_us += ms * 1000u; }
#endif
