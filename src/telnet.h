/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The telnet protocol, one byte at a time, so a command may be split across
 * reads at any point. Also the line editor behind it and the PROXY header.
 */
#ifndef MUD_TELNET_H
#define MUD_TELNET_H

#include "buffer.h"
#include "output.h"
#include "platform_net.h"

typedef struct telnet {
  uint8_t state, command;
  uint8_t sub_open;                  /* the option byte of a subnegotiation was read */
  uint8_t sub_option, sub_bad;
  uint8_t naws_seen, ttype_seen;     /* the client answered, either way */
  uint8_t ttype_asked;               /* how many names were asked for */
  uint8_t echo;                      /* the server has promised to echo */
  uint8_t answers;                   /* it speaks telnet at all */
  uint8_t echo_agreed, echo_refused; /* what the client said to that last */
  uint8_t echo_wills, echo_wonts;    /* sent, and the answer is still to come */
  char *sub;                         /* sub_max bytes, owned by the caller */
  size_t sub_len, sub_max;
  char last_type[32];
  uint8_t refused_will[32], refused_do[32];
  term_caps caps;
  int caps_changed;
} telnet;

enum { TELNET_NOTHING = -1, TELNET_ERASE = -2, TELNET_ERASE_LINE = -3 };

void telnet_init(telnet *t, char *sub, size_t sub_max);
void telnet_start(telnet *t, buffer *reply);
/* Returns a data byte or one of the codes above. */
int telnet_feed(telnet *t, unsigned char c, buffer *reply);
/* While the server claims to echo and does not, the client shows no typing. */
void telnet_hide_typing(telnet *t, int hide, buffer *reply);
int telnet_typing_shown(const telnet *t);   /* the client shows it nevertheless */
int telnet_settled(const telnet *t);   /* every question was answered */

typedef struct line_editor {
  char *buf;                         /* max bytes, owned by the caller */
  size_t len, max;
  uint8_t last_cr, too_long, odd;    /* odd: a letter was left out */
} line_editor;

typedef enum line_event { LINE_MORE, LINE_READY, LINE_TOO_LONG, LINE_DROPPED } line_event;

void line_init(line_editor *l, char *buf, size_t max);
/* c is what telnet_feed returned. After LINE_READY the line is buf[0..len);
 * call line_reset before feeding more. */
line_event line_feed(line_editor *l, int c);
void line_reset(line_editor *l);

/* Reads "PROXY TCP4 1.2.3.4 5.6.7.8 11 22\r\n". Returns the bytes it used, 0
 * when there is no whole line yet, -1 when it can never be right. */
#define PROXY_LINE_MAX 107
int proxy_parse(const char *p, size_t n, net_addr *from);

#endif
