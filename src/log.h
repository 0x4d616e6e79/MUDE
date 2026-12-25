/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The server log and the script log. Main thread only: helpers report through
 * their results. Usage, without variadic macros:
 *
 *   log_warn("could not read %s: %s", path, err_text(e));
 */
#ifndef MUD_LOG_H
#define MUD_LOG_H

#include <stddef.h>
#include <stdint.h>

#include "buffer.h"
#include "error.h"

typedef enum log_kind { LOG_SERVER, LOG_SCRIPT, LOG_KINDS } log_kind;
typedef enum log_level { LOG_DEBUG, LOG_INFO, LOG_WARN, LOG_ERROR } log_level;

/* Until this is called, and after log_close, lines go only to memory. */
err log_open(const char *dir, uint64_t bytes_max, unsigned keep);
void log_close(void);
void log_set_limits(uint64_t bytes_max, unsigned keep);
void log_echo(int on);                         /* also write to stderr */
/* Who the current work is for; 0 and NULL clear it. */
void log_context(unsigned long session, const char *account);

void log_at(log_kind kind, log_level level, const char *file, int line);
void log_print(const char *fmt, ...);
#define log_debug (log_at(LOG_SERVER, LOG_DEBUG, __FILE__, __LINE__), log_print)
#define log_info  (log_at(LOG_SERVER, LOG_INFO, __FILE__, __LINE__), log_print)
#define log_warn  (log_at(LOG_SERVER, LOG_WARN, __FILE__, __LINE__), log_print)
#define log_error (log_at(LOG_SERVER, LOG_ERROR, __FILE__, __LINE__), log_print)
/* A script's own line; file and line are the script's. */
void log_script(log_level level, const char *file, int line, const char *text, size_t n);

/* Control characters become \xNN, so text from a player cannot forge a line. */
void log_escape(buffer *out, const char *p, size_t n);

#define LOG_LINES_KEPT 1000u                    /* in memory, of each kind */
/* The last lines containing filter, oldest first, each ending in \n. */
void log_recent(log_kind kind, size_t max, const char *filter, size_t filter_len, buffer *out);
uint64_t log_lost(void);                       /* lines that could not be written */

#endif
