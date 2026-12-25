/* SPDX-License-Identifier: GPL-2.0-only */
/* Clocks. The monotonic clock is used everywhere except for recorded dates. */
#ifndef MUD_PLATFORM_TIME_H
#define MUD_PLATFORM_TIME_H

#include <stddef.h>
#include <stdint.h>

typedef struct wall_date {
  int year, month, day, hour, minute, second, weekday; /* weekday 0 = Sunday */
} wall_date;

uint64_t time_mono_us(void);
uint64_t time_mono_ms(void);
/* now - then, and 0 when "then" is the later one. That happens within one round of the
 * server: what it noted a moment ago can be newer than the time the round began with. */
uint64_t time_since(uint64_t now, uint64_t then);
int64_t time_wall_sec(void);
void time_utc(int64_t sec, wall_date *out);
void time_local(int64_t sec, wall_date *out);
/* "2026-01-31 23:59:59", UTC. */
#define TIME_TEXT_MAX 64
void time_format(int64_t sec, char out[TIME_TEXT_MAX]);
void time_sleep_ms(unsigned ms);

#ifdef BUILD_DEBUG
/* Tests may move the monotonic clock forward. */
void time_test_advance_ms(uint64_t ms);
#endif

#endif
