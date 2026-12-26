/* SPDX-License-Identifier: GPL-2.0-only */
#include "log.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "platform_file.h"
#include "platform_time.h"
#include "utf8.h"

#define RING LOG_LINES_KEPT
#define LINE_MAX_BYTES 2048u

typedef struct log_file {
  char path[PATH_TEXT_MAX];
  int fd;
  int open;
  uint64_t size;
  unsigned long missing;   /* lines since the last one that was written */
  int torn;                /* it may end with a part of a line */
  int64_t tried;           /* when it could not be opened again, once a second */
  char *ring[RING];        /* zero-terminated lines; NULL when unused */
  size_t next;
} log_file;

static log_file files[LOG_KINDS];
static uint64_t max_bytes = 10485760;
static unsigned max_keep = 10;
static uint64_t lost;
static int echo;
static unsigned long unshown;                  /* lines that stderr did not take */
static unsigned long ctx_session;
static char ctx_account[32];
static log_kind at_kind;
static log_level at_level;
static const char *at_file = "?";
static int at_line;

static const char *const level_names[] = { "DEBUG", "INFO ", "WARN ", "ERROR" };

void log_escape(buffer *out, const char *p, size_t n)
{
  while (n > 0) {
    uint32_t cp;
    int ok;
    size_t used = utf8_next(p, n, &cp, &ok);
    if (!ok || cp < 0x20 || (cp >= 0x7f && cp < 0xa0) || cp == 0x2028 || cp == 0x2029) {
      size_t i;
      for (i = 0; i < used; i++) buf_addf(out, "\\x%02x", (unsigned)(unsigned char)p[i]);
    } else {
      buf_add(out, p, used);
    }
    p += used;
    n -= used;
  }
}

err log_open(const char *dir, uint64_t bytes_max, unsigned keep)
{
  static const char *const names[LOG_KINDS] = { "server.log", "script.log" };
  unsigned i;
  err e = dir_make(dir);
  if (e != ERR_OK) return e;
  log_set_limits(bytes_max, keep);
  for (i = 0; i < LOG_KINDS; i++) {
    log_file *f = &files[i];
    int64_t size;
    if ((size_t)snprintf(f->path, sizeof f->path, "%s/%s", dir, names[i]) >= sizeof f->path) e = ERR_ARG;
    else e = file_open_append(f->path, &f->fd);
    if (e != ERR_OK) {
      f->path[0] = 0;
      while (i-- > 0) { file_close(files[i].fd); files[i].open = 0; files[i].path[0] = 0; }
      return e;
    }
    size = file_size(f->path);
    f->size = size > 0 ? (uint64_t)size : 0;
    f->open = 1;
  }
  return ERR_OK;
}

void log_close(void)
{
  unsigned i, k;
  for (i = 0; i < LOG_KINDS; i++) {
    if (files[i].open) file_close(files[i].fd);
    files[i].open = 0;
    files[i].path[0] = 0;
    files[i].missing = 0;
    files[i].torn = 0;
    for (k = 0; k < RING; k++) { mem_free(files[i].ring[k]); files[i].ring[k] = NULL; }
    files[i].next = 0;
  }
}

void log_set_limits(uint64_t bytes_max, unsigned keep) { max_bytes = bytes_max; max_keep = keep; }
void log_echo(int on) { echo = on; }
uint64_t log_lost(void) { return lost; }

void log_context(unsigned long session, const char *account)
{
  ctx_session = session;
  (void)snprintf(ctx_account, sizeof ctx_account, "%s", account ? account : "");
}

static void reopen(log_file *f)
{
  int64_t size;
  if (file_open_append(f->path, &f->fd) != ERR_OK) return;
  size = file_size(f->path);
  f->size = size > 0 ? (uint64_t)size : 0;
  f->open = 1;
}

static void rotate(log_file *f)
{
  char from[PATH_TEXT_MAX + 16], to[PATH_TEXT_MAX + 16];
  unsigned i;
  file_close(f->fd);
  f->open = 0;
  for (i = max_keep; i > 0; i--) {
    if (i == 1) (void)snprintf(from, sizeof from, "%s", f->path);
    else (void)snprintf(from, sizeof from, "%s.%u", f->path, i - 1);
    (void)snprintf(to, sizeof to, "%s.%u", f->path, i);
    if (file_exists(from)) (void)file_rename(from, to);
  }
  if (max_keep == 0) (void)file_remove(f->path);
  reopen(f);
}

/* A line that says how many are missing comes first. */
static err put(log_file *f, const char *when, const buffer *line)
{
  err e = ERR_OK;
  if (f->missing) {
    char note[TIME_TEXT_MAX + 120];
    size_t n = (size_t)sprintf(note, "%s%s WARN  %s:%d %lu lines before this one could not be written\n", f->torn ? "\n" : "", when, __FILE__, __LINE__, f->missing);
    e = file_append(f->fd, note, n);
    f->torn = e != ERR_OK;
    if (e == ERR_OK) { f->size += n; f->missing = 0; }
  }
  if (e == ERR_OK) e = file_append(f->fd, line->data, line->len);
  if (e == ERR_OK) f->size += line->len; else f->torn = 1;
  return e;
}

/* What the terminal gets. Its reader is told what is missing; the file has it all. */
static void show(const buffer *line)
{
  if (unshown) {
    char note[100];
    size_t n = (size_t)sprintf(note, "\n(%lu lines before this one are only in the log file)\n", unshown);
    if (stderr_offer(note, n) != ERR_OK) { unshown++; return; }
    unshown = 0;
  }
  if (stderr_offer(line->data, line->len) != ERR_OK) unshown++;
}

static void emit(log_kind kind, log_level level, const char *file, int line, const char *text, size_t n)
{
  log_file *f = &files[kind];
  char when[TIME_TEXT_MAX], *copy;
  buffer b;
  int64_t now = time_wall_sec();
  time_format(now, when);
  buf_init(&b, MEM_GENERAL, LINE_MAX_BYTES * 5);
  buf_addf(&b, "%s %s ", when, level_names[level]);
  log_escape(&b, file, strlen(file));
  buf_addf(&b, ":%d", line);
  if (ctx_session) buf_addf(&b, " s=%lu", ctx_session);
  if (ctx_account[0]) buf_addf(&b, " a=%s", ctx_account);
  buf_add_c(&b, ' ');
  if (n > LINE_MAX_BYTES) n = LINE_MAX_BYTES;
  log_escape(&b, text, n);
  buf_add_c(&b, '\n');
  if (buf_err(&b) != ERR_OK) { lost++; buf_free(&b); return; }
  if (echo) show(&b);
  copy = mem_alloc(MEM_GENERAL, b.len + 1);
  if (copy) {
    memcpy(copy, b.data, b.len);
    copy[b.len] = 0;
    mem_free(f->ring[f->next]);
    f->ring[f->next] = copy;
    f->next = (f->next + 1) % RING;
  }
  if (f->path[0]) {
    if (!f->open && f->tried != now) { f->tried = now; reopen(f); }
    if (f->open && f->size > 0 && f->size + b.len > max_bytes) rotate(f);
    if (!f->open || put(f, when, &b) != ERR_OK) { lost++; f->missing++; }
  }
  buf_free(&b);
}

void log_at(log_kind kind, log_level level, const char *file, int line)
{
  at_kind = kind;
  at_level = level;
  at_file = file;
  at_line = line;
}

void log_print(const char *fmt, ...)
{
  char text[LINE_MAX_BYTES];
  va_list ap;
  int n;
  va_start(ap, fmt);
  n = vsnprintf(text, sizeof text, fmt, ap);
  va_end(ap);
  if (n < 0) return;
  emit(at_kind, at_level, at_file, at_line, text, (size_t)n < sizeof text ? (size_t)n : sizeof text - 1);
}

void log_script(log_level level, const char *file, int line, const char *text, size_t n)
{
  emit(LOG_SCRIPT, level, file, line, text, n);
}

static int contains(const char *line, const char *p, size_t n)
{
  size_t len = strlen(line), i;
  if (n == 0) return 1;
  for (i = 0; i + n <= len; i++) if (memcmp(line + i, p, n) == 0) return 1;
  return 0;
}

void log_recent(log_kind kind, size_t max, const char *filter, size_t filter_len, buffer *out)
{
  const log_file *f = &files[kind];
  size_t i, found = 0, start = RING;
  /* Walk back to find where the last max matches begin, then print forward. */
  for (i = 1; i <= RING && found < max; i++) {
    const char *line = f->ring[(f->next + RING - i) % RING];
    if (!line) break;
    if (contains(line, filter, filter_len)) { found++; start = i; }
  }
  if (found == 0) return;
  for (i = start; i >= 1; i--) {
    const char *line = f->ring[(f->next + RING - i) % RING];
    if (line && contains(line, filter, filter_len)) buf_add_z(out, line);
  }
}
