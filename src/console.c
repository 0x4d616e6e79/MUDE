/* SPDX-License-Identifier: GPL-2.0-only */
#include "console.h"

#include <string.h>

#include "utf8.h"
#include "textfmt.h"

question *question_new(const char *prompt, size_t n)
{
  question *q = mem_zalloc(MEM_SESSION, sizeof *q);
  if (!q) return NULL;
  buf_init(&q->pages, MEM_SESSION, 0);
  q->prompt = str_in(MEM_SESSION, prompt, n);
  if (!q->prompt) { mem_free(q); return NULL; }
  return q;
}

void question_free(question *q)
{
  if (!q) return;
  str_unref(q->before);
  str_unref(q->prompt);
  buf_free(&q->pages);
  mem_free(q);
}

static void next_page(session *s, question *q)
{
  size_t i = 0, lines = 0, room = s->caps.height > 4 ? (size_t)s->caps.height - 2u : 2u;
  while (i < q->pages.len && lines < room) if (q->pages.data[i++] == '\n') lines++;
  session_tell(s, q->pages.data, i > 0 && q->pages.data[i - 1] == '\n' ? i - 1 : i);
  buf_drop_front(&q->pages, i);
}

static void take_first(session *s, question *q)
{
  s->asking = q->next;
  q->next = NULL;
}

/* Shows whatever is now at the head of the queue. */
static void open_first(session *s)
{
  while (s->asking && !s->asking->shown) {
    question *q = s->asking;
    q->shown = 1;
    s->want_prompt = 1;
    if (q->pager) {
      next_page(s, q);
      if (q->pages.len > 0) return;
      take_first(s, q);
      question_free(q);
      continue;
    }
    if (q->before && q->before->len) session_tell(s, q->before->data, q->before->len);
    if (q->secret) session_hide_typing(s, 1);
  }
}

void console_ask(session *s, question *q)
{
  question **at = &s->asking;
  while (*at) at = &(*at)->next;
  q->next = NULL;
  *at = q;
  open_first(s);
}

void console_ask_first(session *s, question *q)
{
  q->next = s->asking;
  s->asking = q;
  open_first(s);
}

static void page(session *s, const char *p, size_t n, int first)
{
  static const char more[] = "{dim}-- Enter for more, q to stop --{/} ";
  question *q = question_new(more, sizeof more - 1);
  if (!q) { session_tell(s, p, n); return; }
  q->pager = 1;
  text_wrap(&q->pages, p, n, s->caps.width, 0);
  if (buf_err(&q->pages) != ERR_OK) { question_free(q); session_tell(s, p, n); return; }
  if (first) console_ask_first(s, q); else console_ask(s, q);
}

void console_page(session *s, const char *p, size_t n) { page(s, p, n, 0); }
void console_page_first(session *s, const char *p, size_t n) { page(s, p, n, 1); }

int console_waiting(const session *s) { return s->asking != NULL; }

int console_prompt(session *s)
{
  if (!s->asking) return 0;
  session_prompt(s, s->asking->prompt->data, s->asking->prompt->len);
  return 1;
}

static void finish(session *s, question *q, ask_outcome how, const char *p, size_t n)
{
  if (q->secret && q->shown) session_hide_typing(s, 0);
  if (q->done) q->done(q->ctx, q->tag, s, how, p, n);
  question_free(q);
}

void console_close_pages(session *s)
{
  while (s->asking && s->asking->pager) {
    question *q = s->asking;
    take_first(s, q);
    question_free(q);
  }
  open_first(s);
}

static size_t characters(const char *p, size_t n)
{
  size_t k = 0, used;
  uint32_t cp;
  for (; n > 0; p += used, n -= used, k++) used = utf8_next(p, n, &cp, NULL);
  return k;
}

int console_line(session *s, const char *p, size_t n)
{
  question *q = s->asking;
  if (!q) return 0;
  s->want_prompt = 1;
  if (q->pager) {
    if (n > 0 && (p[0] == 'q' || p[0] == 'Q')) buf_clear(&q->pages);
    else next_page(s, q);
    if (q->pages.len > 0) return 1;
    take_first(s, q);
    question_free(q);
    open_first(s);
    return 1;
  }
  if ((q->max && n > q->max) || (q->max_chars && characters(p, n) > q->max_chars)) {
    session_tell_z(s, "That is too long.");
    return 1;
  }
  take_first(s, q);
  finish(s, q, ASK_ANSWERED, p, n);
  open_first(s);
  return 1;
}

void console_tick(session *s, uint64_t now_ms)
{
  question **at = &s->asking;
  while (*at) {
    question *q = *at;
    int first = q == s->asking;
    if (!q->deadline_ms || now_ms < q->deadline_ms) { at = &q->next; continue; }
    *at = q->next;
    q->next = NULL;
    finish(s, q, ASK_TIMED_OUT, "", 0);
    if (first) open_first(s);
    at = &s->asking;                      /* done may have changed the queue */
  }
}

void console_forget(session *s, const void *ctx, uint64_t tag)
{
  question **at = &s->asking;
  while (*at) {
    question *q = *at;
    if (q->ctx != ctx || q->tag != tag) { at = &q->next; continue; }
    *at = q->next;
    if (q->secret && q->shown) session_hide_typing(s, 0);
    question_free(q);
  }
  open_first(s);
}

void console_end(session *s)
{
  while (s->asking) {
    question *q = s->asking;
    take_first(s, q);
    finish(s, q, ASK_CLOSED, "", 0);
  }
}
