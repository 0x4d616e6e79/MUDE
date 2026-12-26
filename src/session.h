/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * One connection: its bytes, its lines, its limits and its output. What the
 * lines mean is decided above, by state.
 */
#ifndef MUD_SESSION_H
#define MUD_SESSION_H

#include "config.h"
#include "ratelimit.h"
#include "output.h"
#include "telnet.h"

typedef enum session_state {
  SESS_PROXY,            /* waiting for the PROXY line */
  SESS_NEGOTIATE,
  SESS_LOGIN,
  SESS_PASSWORD,
  SESS_SIGNUP,
  SESS_WAIT,
  SESS_NEW_PASSWORD,
  SESS_ACCOUNT_MENU,
  SESS_CHARGEN,
  SESS_PLAYING,
  SESS_CLOSING,
  SESS_STATES
} session_state;

struct account;
struct character;

typedef struct session {
  uint64_t id;
  char account[24];                /* who has signed in, for the log */
  int fd;
  session_state state;
  uint64_t state_ms;               /* when it was entered */
  net_addr addr;
  char addr_text[NET_ADDR_TEXT];
  int secure;                      /* through the TLS proxy, or from this machine */
  int counted;                     /* limits_connect was called for it */
  int dead;                        /* close it now, without waiting for output */

  char *raw;                       /* cfg input.raw_bytes */
  size_t raw_cap;
  telnet tn;
  line_editor line;
  char *pending;                   /* lines waiting: two length bytes, then the text */
  size_t pending_len, pending_cap;
  unsigned pending_lines;
  buffer out;

  term_caps caps;                  /* what the client reported, then the player's choices */
  int set_colors, set_utf8, set_reader, set_map, set_width, set_height;   /* -1 = as reported */

  int at_prompt;                   /* the cursor stands after a prompt */
  int midline;                     /* the last output did not end its line */
  size_t col;                      /* and it is that far */
  uint64_t growing;                /* the line that a script still adds to, or 0 */
  uint64_t growing_until_ms;       /* it is forgotten after that; the prompt waits for it */
  int want_prompt;
  int warned;                      /* that typing can be seen, since it was to be hidden */

  bucket cmd_rate, byte_rate;
  unsigned factor;                 /* admins have higher limits */
  uint64_t connected_ms, input_ms; /* input_ms: the last whole line */
  unsigned dropped, dropped_warned;
  uint64_t dropped_ms;
  uint64_t letters_ms;             /* when the player was last told that letters were left out */
  int lines_lost;                  /* and that lines were, until none is waiting */

  uint64_t window_ms;              /* start of the time budget window */
  uint64_t window_us, total_us;    /* time used in it, and ever */
  unsigned strikes;                /* recent holds */
  uint64_t hold_until_ms, last_hold_ms;

  struct question *asking;         /* console.h */
  int leaving;                     /* on the way out of the game: what is typed now is for the menu */
  uint64_t answering;              /* the script that has an answer and did not go on yet: it may ask again */
  struct session *watcher;         /* an admin who sees what this player sees */
  int busy;                        /* its lines wait until an admin command is over */
  void *user;                      /* belongs to the layer above */
} session;

/* The next line, or 0. The text is copied into buf, which needs line.max bytes. */
int session_next_line(session *s, char *buf, size_t *n);

/* Text with markup. tell ends the line; write does not. Both wrap. */
void session_tell(session *s, const char *p, size_t n);
void session_tell_z(session *s, const char *z);
void session_write(session *s, const char *p, size_t n);
void session_prompt(session *s, const char *p, size_t n);
/* A line that grows: only what is new is added, unless something else was
 * written since. Then all of it comes again, on a line of its own. which is the
 * number of the line; until_ms = 0 ends it. With m = 0 it only lives longer. */
void session_grow(session *s, uint64_t which, const char *all, size_t n, const char *more, size_t m, uint64_t now_ms, uint64_t until_ms);
/* As session_tell, but nobody who watches sees it. */
void session_tell_private(session *s, const char *p, size_t n);
/* Shows a line the player typed to whoever watches, unless typing is hidden. */
void session_watched_line(session *s, const char *p, size_t n);
void session_hide_typing(session *s, int hide);
/* The client may have refused by now: then the player must know. */
void session_check_hidden(session *s);
void session_log(const session *s);         /* the next lines of the log are about it, or nobody */
void session_clear(session *s);              /* the screen; nothing for a screen reader */
void session_bell(session *s);
void session_set_state(session *s, session_state st, uint64_t now_ms);
/* Says why, sends what is waiting, then closes. */
void session_close(session *s, const char *why, uint64_t now_ms);
void session_refresh_caps(session *s);
const char *session_state_name(session_state st);

int session_held(const session *s, uint64_t now_ms);
/* Holds the session and tells the player. */
void session_hold(session *s, uint64_t ms, uint64_t now_ms);
/* Charges server time. Starts a hold, or closes, when the budget is spent. */
void session_charge(session *s, const config *cfg, uint64_t us, uint64_t now_ms);

#endif
