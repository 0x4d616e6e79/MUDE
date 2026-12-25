/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Questions a player has to answer, and long texts shown a screen at a time.
 * Each session has a queue, so two scripts asking at once take turns. Scripts,
 * sign-in and administration all ask through here.
 */
#ifndef MUD_CONSOLE_H
#define MUD_CONSOLE_H

#include "session.h"
#include "value.h"

typedef enum ask_outcome { ASK_ANSWERED, ASK_TIMED_OUT, ASK_CLOSED } ask_outcome;

/* Called once for each question. The text is as typed, not escaped. It may
 * ask the next question, but must not end the session at once. */
typedef void (*ask_done)(void *ctx, uint64_t tag, session *s, ask_outcome how, const char *p, size_t n);

typedef struct question {
  struct question *next;
  str *before;                  /* shown once, above the prompt; may be NULL */
  str *prompt;
  int secret;
  size_t max, max_chars;        /* longest answer in bytes and in characters, 0 for any */
  uint64_t deadline_ms;         /* 0 for none */
  ask_done done;
  void *ctx;
  uint64_t tag;
  buffer pages;                 /* a pager: what is still to be shown */
  int pager, shown;
} question;

question *question_new(const char *prompt, size_t n);        /* NULL when out of memory */
void question_free(question *q);

void console_ask(session *s, question *q);                   /* takes q over */
void console_page(session *s, const char *p, size_t n);
/* The same, but before the questions that are already open: those go on after it. */
void console_ask_first(session *s, question *q);
void console_page_first(session *s, const char *p, size_t n);
/* Closes the pages that are open, if any. */
void console_close_pages(session *s);
/* Gives a line to the open question. 0 when there is none. */
int console_line(session *s, const char *p, size_t n);
int console_waiting(const session *s);
/* Writes the open question's prompt. 0 when there is none. */
int console_prompt(session *s);
void console_tick(session *s, uint64_t now_ms);
/* Forgets the questions with this ctx and tag, without calling done. */
void console_forget(session *s, const void *ctx, uint64_t tag);
void console_end(session *s);                                /* everything is answered with ASK_CLOSED */

#endif
