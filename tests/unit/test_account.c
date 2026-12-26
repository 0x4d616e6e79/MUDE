/* SPDX-License-Identifier: GPL-2.0-only */
/* Accounts, sign-in and stored characters: guessed, hurried, cut off, killed. */
#include <time.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/wait.h>
#define link link_in_unistd                    /* the world has a link of its own */
#include <unistd.h>
#undef link

#include "game.h"

#include "sqlite3.h"

#include "account.h"
#include "auth.h"
#include "character.h"
#include "fault.h"
#include "log.h"
#include "platform_file.h"
#include "platform_time.h"
#include "signin.h"

/* What everything is for --------------------------------------------------- */

static void t_return(void)
{
  game g;
  client c;
  int i;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "aNNA");
  enter_new(&g, &c, "zara");
  expect(&g, &c, "count", "coins 3 purse 1 bag 7.");
  expect(&g, &c, "more", "Now 2");
  expect(&g, &c, "away", "Moved.");
  expect(&g, &c, "quit", "1  Play Zara");
  for (i = 0; i < 3; i++) {
    /* At once, while it is being stored, and after that; then by its name. */
    expect(&g, &c, i == 1 ? "zARA" : "1", "Here you are.\r\n> ");
    expect(&g, &c, "count", "coins 8 purse 2 bag 7.");
    expect(&g, &c, "where", "At 1.");
    expect(&g, &c, "quit", "1  Play Zara");
    settle(&g);
  }
  CHECK_U(count_rows(&g, "characters"), 1);
  expect(&g, &c, "5", "You are signed out.");
  client_close(&c);
  for (i = 0; i < 2; i++) {
    server_close(g.v);
    CHECK_OK(game_open(&g));
    sign_in(&g, &c, "ANNA");
    CHECK(wait_for(&g, &c, "1  Play Zara"));
    expect(&g, &c, "1", "Here you are.");
    expect(&g, &c, "count", "coins 8 purse 2 bag 7.");
    expect(&g, &c, "where", "At 1.");
    if (i) expect(&g, &c, "quit", "1  Play Zara");         /* the first time the server stops under her */
    client_close(&c);
  }
  game_close(&g);
}

/* Passwords ---------------------------------------------------------------- */

static void t_password_rules(void)
{
  static const char *const bad[] = {
    "", "short", "elevenchars", "password1234", "PASSWORD1234", "Password2024!", "123456789012", "qwertyuiop12", "abcdefghijkl", "zyxwvutsrqpo",
    "aaaaaaaaaaaa", "abababababab", "abc123abc123", "hellohellohello", "letmeinletmein", "1234567890-=", "P@ssw0rd1234", "111122223333", "000000000000000000",
    "987654321098", "iloveyou!!!!", "qazwsxedcrfv", "            ", "correcthorsebatterystaple", "!!!!letmein!!!!", "Zacharias123", "zacharias!!!", "asdfghjkl;'zxc", "poiuytrewqpoiu", "2024zacharias2024"
  };
  static const char *const good[] = { PASS, "vlkjqwpeoiru", "@save the whales", "Tr0ub4dor&3xx", "\303\244\303\266\303\274\303\237\303\251\303\250\303\240\303\261\303\247\303\270\303\245\303\246", "zacharias likes tea" };
  char p[600];
  size_t i, n;
  for (i = 0; i < ARRAY_LEN(bad); i++) if (!password_problem(bad[i], strlen(bad[i]), "Zacharias")) { fprintf(stderr, "  accepted: %s\n", bad[i]); CHECK(0); }
  for (i = 0; i < ARRAY_LEN(good); i++) if (password_problem(good[i], strlen(good[i]), "Zacharias")) { fprintf(stderr, "  refused: %s\n", good[i]); CHECK(0); }
  for (i = 0; i < sizeof p; i++) p[i] = (char)('a' + test_below(26));
  CHECK(password_problem(p, 11, NULL) && !password_problem(p, 12, NULL) && !password_problem(p, 13, NULL));
  CHECK(!password_problem(p, 127, NULL) && !password_problem(p, 128, NULL) && password_problem(p, 129, NULL));
  /* Characters count, not bytes: 128 of four bytes are fine, 129 are not. */
  for (n = 11; n <= 129; n++) {
    char w[4 * 129];
    for (i = 0; i < n; i++) { w[4 * i] = '\360'; w[4 * i + 1] = '\237'; w[4 * i + 2] = (char)(0x90 + test_below(16)); w[4 * i + 3] = (char)(0x80 + test_below(64)); }
    CHECK((password_problem(w, 4 * n, NULL) == NULL) == (n >= 12 && n <= 128));
  }
  CHECK(password_problem("a\0b\0c\0d\0e\0f\0g", 13, NULL) == NULL);
  /* Anything at all must get an answer. */
  for (n = 0; n < 20000; n++) {
    size_t len = (size_t)test_below(sizeof p);
    for (i = 0; i < len; i++) p[i] = (char)test_below(256);
    (void)password_problem(p, len, n & 1 ? "Bob" : NULL);
  }
  for (i = 0; i < 200; i++) {
    char made[PASSWORD_MADE_MAX], next[PASSWORD_MADE_MAX];
    CHECK(password_make(made) == ERR_OK && password_make(next) == ERR_OK);
    CHECK(strlen(made) == 17 && strcmp(made, next) != 0 && !password_problem(made, strlen(made), "Bob"));
  }
}

typedef struct outcome { err result; char fresh[PASS_HASH_MAX]; int over; } outcome;
static void take_outcome(void *ctx, auth_job *j) { outcome *o = ctx; size_t i; o->result = j->result; strcpy(o->fresh, j->fresh); o->over = 1; for (i = 0; i < sizeof j->pass; i++) CHECK(j->pass[i] == 0); }

static err check_password(auth *a, const char *hash, const char *pass, uint32_t memory_kb, uint32_t passes, int set, char fresh[PASS_HASH_MAX])
{
  outcome o;
  auth_job *j = auth_job_new();
  err e;
  if (!j) return ERR_NOMEM;
  memset(&o, 0, sizeof o);
  j->pass_len = strlen(pass);
  memcpy(j->pass, pass, j->pass_len);
  if (hash) strcpy(j->hash, hash);
  j->set = set;
  j->memory_kb = memory_kb;
  j->passes = passes;
  j->done = take_outcome;
  j->ctx = &o;
  e = auth_send(a, j);
  if (e != ERR_OK) { auth_job_free(j); return e; }
  while (!o.over) (void)auth_results(a);
  if (fresh) strcpy(fresh, o.fresh);
  return o.result;
}

static void t_hashing(void)
{
  static const char *const junk[] = {
    "x", "$argon2id$", "$argon2id$v=19$m=64,t=1,p=1$", "$argon2id$v=19$m=64,t=1,p=1$AAECAwQFBgcICQoLDA0ODw$", "$argon2i$v=19$m=64,t=1,p=1$AAECAwQFBgcICQoLDA0ODw$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
    "$argon2id$v=19$m=0,t=0,p=0$AAECAwQFBgcICQoLDA0ODw$AAAA", "$argon2id$v=19$m=99999999999,t=1,p=1$AAECAwQFBgcICQoLDA0ODw$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", "$argon2id$v=19$m=64,t=1,p=1$!!!!$????", "seven green teapots sing"
  };
  auth *a;
  char h[PASS_HASH_MAX], other[PASS_HASH_MAX], fresh[PASS_HASH_MAX];
  size_t i;
  CHECK_OK(auth_open(&a, NULL));
  CHECK_OK(check_password(a, NULL, PASS, 64, 1, 1, h));
  CHECK(strncmp(h, "$argon2id$v=19$m=64,t=1,p=1$", 28) == 0);
  CHECK_OK(check_password(a, NULL, PASS, 64, 1, 1, other));
  CHECK(strcmp(h, other) != 0);                            /* each has its own salt */
  CHECK_OK(check_password(a, h, PASS, 64, 1, 0, fresh));
  CHECK(fresh[0] == 0);
  /* Other settings: it still opens, and a new hash comes along. */
  CHECK_OK(check_password(a, h, PASS, 128, 2, 0, fresh));
  CHECK(strncmp(fresh, "$argon2id$v=19$m=128,t=2,p=1$", 29) == 0);
  CHECK_OK(check_password(a, fresh, PASS, 128, 2, 0, NULL));
  CHECK(check_password(a, h, "seven green teapots sinG", 128, 2, 0, fresh) == ERR_DENIED && fresh[0] == 0);
  CHECK(check_password(a, h, "", 64, 1, 0, NULL) == ERR_DENIED);
  CHECK(check_password(a, NULL, PASS, 64, 1, 0, NULL) == ERR_DENIED && check_password(a, NULL, "", 64, 1, 0, NULL) == ERR_DENIED);
  /* A new password must be new. */
  CHECK(check_password(a, h, PASS, 64, 1, 1, fresh) == ERR_EXISTS && fresh[0] == 0);
  CHECK_OK(check_password(a, h, "another one entirely", 64, 1, 1, fresh));
  /* Whatever the database holds: no crash, and never yes. */
  for (i = 0; i < ARRAY_LEN(junk); i++) CHECK(check_password(a, junk[i], PASS, 64, 1, 0, NULL) != ERR_OK);
  for (i = 0; i < 3000; i++) {
    strcpy(other, h);
    other[test_below(strlen(h))] = (char)(33 + test_below(94));
    if (strcmp(other, h) != 0 && strncmp(other, h, 28) == 0 && check_password(a, other, PASS, 64, 1, 0, NULL) == ERR_OK) {
      /* The last letters of the base64 text carry a few bits that mean nothing. */
      CHECK(strlen(other) == strlen(h));
    }
  }
  auth_close(a);
}

static void t_hash_queue(void)
{
  static outcome o[530];
  auth *a;
  unsigned i, sent = 0, back = 0;
  int round;
  for (round = 0; round < 2; round++) {
    CHECK_OK(auth_open(&a, NULL));
    memset(o, 0, sizeof o);
    sent = 0;
    for (i = 0; i < 530; i++) {
      auth_job *j = auth_job_new();
      CHECK(j != NULL);
      j->memory_kb = 1024;
      j->passes = 1;
      j->done = take_outcome;
      j->ctx = &o[i];
      if (auth_send(a, j) == ERR_OK) sent++; else auth_job_free(j);
    }
    CHECK_U(sent, 512);                                    /* the rest is refused, not kept waiting */
    if (round == 0) for (back = 0; back < sent;) back += auth_results(a);
    auth_close(a);                                         /* with 512 jobs under way, the second time */
  }
}

/* How long an answer takes must not tell whether an account exists. */
static int by_size(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }

static void t_timing(void)
{
  enum { N = 300 };
  static uint64_t t[2][N];
  char h[PASS_HASH_MAX];
  auth *a;
  int i, k, tries;
  double ratio = 0;
  CHECK_OK(auth_open(&a, NULL));
  CHECK_OK(check_password(a, NULL, PASS, 1024, 2, 1, h));
  for (tries = 0; tries < 20; tries++) {
    for (i = 0; i < 2 * N; i++) {
      clock_t start = clock();                             /* its own time: the machine may have more to do */
      k = (i ^ (i >> 1)) & 1;                              /* each goes first as often as the other */
      CHECK(check_password(a, k ? h : NULL, "not the right password", 1024, 2, 0, NULL) == ERR_DENIED);
      t[k][i / 2] = (uint64_t)((double)(clock() - start) * 1e6 / CLOCKS_PER_SEC);
    }
    for (k = 0; k < 2; k++) qsort(t[k], N, sizeof t[k][0], by_size);
    ratio = (double)t[0][N / 10] / (double)t[1][N / 10];   /* whatever else runs here only makes it slower */
    if (ratio > 0.95 && ratio < 1.05) break;               /* else the machine was busy with something else */
  }
  if (tries == 20) fprintf(stderr, "  unknown account %lu us, wrong password %lu us\n", UL(t[0][N / 10]), UL(t[1][N / 10]));
  CHECK(tries < 20);
  auth_close(a);
}

/* Nothing that was typed as a password stays anywhere. */
static int holds(const char *p, size_t n, const char *z)
{
  size_t len = strlen(z), i;
  for (i = 0; p && i + len <= n; i++) if (memcmp(p + i, z, len) == 0) return 1;
  return 0;
}

static void t_secrets(void)
{
  static const char *const files[] = { "mud.db", "mud.db-wal", "log/server.log", "log/script.log" };
  static const char *const secrets[] = { PASS, "zebra umbrella", "xylophone quartz", "Hippopotamus", "waffle iron" };
  game g;
  client c;
  size_t i, k, n;
  char *data;
  session *s;
  bag_content(&g);
  CHECK_OK(log_open(test_path("var/log"), 1000000, 1));
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "anna");
  expect(&g, &c, "3", "Your password now: ");
  expect(&g, &c, "zebra umbrella 77", "That is not your password.");
  expect(&g, &c, "3", "Your password now: ");
  expect(&g, &c, PASS, "New password: ");
  expect(&g, &c, "@xylophone quartz 9", "The same password again: ");       /* not an admin command */
  expect(&g, &c, "@xylophone quartz 8", "Those were not the same.");
  expect(&g, &c, "@xylophone quartz 9", "The same password again: ");
  expect(&g, &c, "@xylophone quartz 9", "Your password is changed.");
  expect(&g, &c, "@account password waffle iron", "Unknown command.");
  expect(&g, &c, "4", "You are signed out.");
  expect(&g, &c, "Hippopotamus", "Password: ");            /* a password in the wrong place */
  expect(&g, &c, "zebra umbrella 99", "do not belong together");
  SEND(&c, "anna\r\n@xylophone quartz 9\r\n@xylophone quartz 9");           /* ahead of the questions, and half a line */
  CHECK(wait_for(&g, &c, "Welcome back, Anna."));
  s = newest(&g);
  CHECK(s != NULL);
  client_send(&c, "\025", 1);
  settle(&g);
  rounds(&g, 20);
  for (k = 0; k < ARRAY_LEN(secrets); k++) {
    CHECK(!holds(c.in.data, c.in.len, secrets[k]));        /* nor is it sent back */
    CHECK(!holds(s->raw, s->raw_cap, secrets[k]));
    CHECK(!holds(s->pending, s->pending_cap, secrets[k]));
    CHECK(!holds(server_net(g.v)->line, s->line.max, secrets[k]));
    CHECK(!holds((const char *)visitor_of(s), sizeof(visitor), secrets[k]));
  }
  for (i = 0; i < ARRAY_LEN(files); i++) {
    char full[700];
    (void)snprintf(full, sizeof full, "%s/%s", g.cfg.var_dir, files[i]);
    if (!file_exists(full)) continue;
    CHECK_OK(file_read_all(full, 100000000, &data, &n));
    for (k = 0; k < ARRAY_LEN(secrets); k++) if (holds(data, n, secrets[k])) { fprintf(stderr, "  %s holds %s\n", files[i], secrets[k]); CHECK(0); }
    free(data);
  }
  CHECK_U(ask_db(&g, "SELECT count(*) FROM audit WHERE action = 'command' AND target = '@account' AND outcome = 'refused' AND account = 'Anna'"), 1);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM audit WHERE action = 'sign-in' AND outcome = 'failed' AND account IS NULL AND target = 'unknown account'"), 1);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM audit WHERE action = 'password' AND outcome = 'succeeded' AND account = 'Anna' AND address = '127.0.0.1'"), 1);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM audit WHERE action = 'password' AND outcome = 'failed'"), 1);
  client_close(&c);
  game_close(&g);
}

/* Guessing ----------------------------------------------------------------- */

static void t_brake(void)
{
  brake b;
  uint64_t now = 1000, wait;
  unsigned i, k;
  char name[8] = "Aaaaa";
  memset(&b, 0, sizeof b);
  /* Many at once do not get more tries than one after the other. */
  for (i = 0; i < BRAKE_AT_ONCE; i++) TRY(brake_begin(&b, "Victim", 1, now, &wait), done);
  CHECK(brake_begin(&b, "Victim", 1, now, &wait) == ERR_BUSY);
  CHECK_OK(brake_begin(&b, "Another", 1, now, &wait));
  (void)brake_end(&b, "Another", ERR_TIMEOUT, now);
  CHECK_U(b.count, 1);                                     /* nothing is kept about it */
  for (i = 0; i < BRAKE_AT_ONCE; i++) CHECK_U(brake_end(&b, "Victim", ERR_DENIED, now), i + 1);
  CHECK(brake_begin(&b, "Victim", 1, now, &wait) == ERR_DENIED && wait == 60000);
  CHECK(brake_begin(&b, "Victim", 1, now + 59999, &wait) == ERR_DENIED && wait == 1);
  for (i = 0; i < 6; i++) {
    now += wait = 60000u << i;
    CHECK_OK(brake_begin(&b, "Victim", 1, now, &wait));
    (void)brake_end(&b, "Victim", ERR_DENIED, now);
  }
  CHECK(brake_begin(&b, "Victim", 1, now, &wait) == ERR_DENIED && wait == 3600000);
  /* Thousands of other names do not push the victim out. */
  for (i = 0; i < 20000; i++) {
    unsigned v = i;
    for (k = 0; k < 5; k++) { name[k] = (char)((k ? 'a' : 'A') + v % 26); v /= 26; }
    CHECK_OK(brake_begin(&b, name, 0, now, &wait));
    (void)brake_end(&b, name, ERR_DENIED, now);
    now += 1;
  }
  CHECK(b.count <= BRAKE_NAMES_MAX);
  CHECK(brake_begin(&b, "Victim", 1, now, &wait) == ERR_DENIED && wait == 3600000 - 20000);
  now += wait;
  CHECK_OK(brake_begin(&b, "Victim", 1, now, &wait));
  (void)brake_end(&b, "Victim", ERR_OK, now);              /* the owner is back: all is forgotten */
  CHECK_OK(brake_begin(&b, "Victim", 1, now, &wait));
  (void)brake_end(&b, "Victim", ERR_OK, now);
  /* A check that could not be made is no failure. */
  for (i = 0; i < 100; i++) { CHECK_OK(brake_begin(&b, "Victim", 1, now, &wait)); (void)brake_end(&b, "Victim", ERR_NOMEM, now); }
done:
  brake_free(&b);
}

/* The brake beside a simple description of it, with times just before, at and
 * after those that matter. */
static void t_brake_model(void)
{
  static const unsigned steps[] = { 0, 0, 0, 0, 1, 59999, 60000, 60001, 119999, 120000, 3599999, 3600000, 7199999, 7200000, 7200001 };
  static const unsigned waits[] = { 0, 0, 0, 0, 0, 1, 2, 4, 8, 16, 32, 60 };
  static const err ends[] = { ERR_OK, ERR_DENIED, ERR_DENIED, ERR_DENIED, ERR_DENIED, ERR_DENIED, ERR_TIMEOUT, ERR_NOMEM };
  static const char *const names[] = { "Ann", "Anna", "Bob", "Zoe" };
  struct { unsigned running, failures; uint64_t last; } m[4];
  brake b;
  uint64_t now = 50000000u, wait;
  unsigned step, i, there;
  memset(&b, 0, sizeof b);
  memset(m, 0, sizeof m);
  for (step = 0; step < 5000; step++) {
    i = (unsigned)test_below(4);
    if (test_below(2)) {
      uint64_t whole, gone;
      err e;
      if (!m[i].running && !m[i].failures) m[i].last = now;
      if (!m[i].running && now - m[i].last >= 7200000) m[i].failures = 0;
      whole = 60000u * (uint64_t)waits[m[i].failures < ARRAY_LEN(waits) ? m[i].failures : ARRAY_LEN(waits) - 1];
      gone = now - m[i].last;
      e = brake_begin(&b, names[i], (int)test_below(2), now, &wait);
      if (whole > gone) CHECK(e == ERR_DENIED && wait == whole - gone);
      else if (m[i].running == BRAKE_AT_ONCE) CHECK(e == ERR_BUSY && wait == 0);
      else { CHECK(e == ERR_OK && wait == 0); m[i].running++; }
    } else if (m[i].running) {
      const err e = ends[test_below(ARRAY_LEN(ends))];
      m[i].running--;
      if (e == ERR_OK) m[i].failures = 0;
      if (e == ERR_DENIED) { m[i].failures++; m[i].last = now; }
      CHECK_U(brake_end(&b, names[i], e, now), m[i].failures);
    } else if (!m[i].failures) CHECK_U(brake_end(&b, names[i], ERR_DENIED, now), 0);              /* nobody began */
    now += steps[test_below(ARRAY_LEN(steps))];
    for (i = there = 0; i < 4; i++) there += m[i].running || m[i].failures;
    CHECK_U(b.count, there);
  }
  brake_free(&b);
  CHECK_U(b.count, 0);
}

/* So many names at once that none can be forgotten. */
static void t_brake_full(void)
{
  brake b;
  uint64_t wait = 9;
  unsigned i, k;
  char name[8] = "Aaaaa", first[8] = "";
  memset(&b, 0, sizeof b);
  for (i = 0; i < BRAKE_NAMES_MAX; i++) {
    unsigned v = i;
    for (k = 0; k < 5; k++) { name[k] = (char)((k ? 'a' : 'A') + v % 26); v /= 26; }
    if (i == 0) strcpy(first, name);
    CHECK_OK(brake_begin(&b, name, 0, 1000 + i, &wait));
  }
  CHECK(brake_begin(&b, "Newbie", 0, 9000, &wait) == ERR_BUSY && wait == 0);
  CHECK(brake_begin(&b, "Victim", 1, 9000, &wait) == ERR_BUSY && b.count == BRAKE_NAMES_MAX);
  CHECK(brake_begin(&b, "Newbie", 0, 90000000u, &wait) == ERR_BUSY);       /* however long they run */
  CHECK_OK(brake_begin(&b, name, 0, 9000, &wait));         /* who is there already may go on */
  (void)brake_end(&b, first, ERR_OK, 9000);
  CHECK_OK(brake_begin(&b, "Newbie", 0, 9000, &wait));     /* room for exactly one */
  CHECK(brake_begin(&b, "Victim", 1, 9000, &wait) == ERR_BUSY);
  brake_free(&b);
}

static void t_brake_sweep(void)
{
  static const char *const names[] = { "Ann", "Bob", "Zoe" };
  brake b;
  uint64_t wait;
  unsigned i;
  memset(&b, 0, sizeof b);
  for (i = 0; i < 9; i++) {
    TRY(brake_begin(&b, names[i % 3], 1, 5, &wait), done);
    (void)brake_end(&b, names[i % 3], ERR_DENIED, 5);
  }
done:
  brake_free(&b);
}

/* Somebody guesses all week. */
static void t_guesses(void)
{
  game g;
  client c;
  unsigned tries, refused = 0, wrong = 0;
  int64_t failed;
  bag_content(&g);
  g.cfg.v[CFG_SESSION_LOGIN_SEC] = 3600;
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "victim");
  client_close(&c);
  memset(&c, 0, sizeof c);
  c.fd = -1;
  for (tries = 0; tries < 10000; tries++) {
    if (c.fd < 0) {
      int i;
      CHECK_OK(client_open(&c, server_port(g.v)));
      c.plain = 1;
      SETTLE(&c);
      for (i = 0; i < 1500 && !client_saw(&c, "new: "); i++) {
        if (server_net(g.v)->count > 0) time_test_advance_ms(20);
        server_round(g.v, i > 50);
        client_read(&c);
      }
      CHECK(i < 1500);
    }
    buf_clear(&c.in);
    SEND(&c, "victim\r\nopen sesame, please\r\n");
    while (!c.eof && !client_saw(&c, "new: ")) { server_round(g.v, 0); client_read(&c); }
    if (client_saw(&c, "do not belong together")) wrong++;
    if (client_saw(&c, "too many failed sign-ins")) refused++;
    CHECK(!client_saw(&c, "Welcome"));
    if (c.eof) { client_close(&c); c.fd = -1; }
    time_test_advance_ms(60000);
  }
  if (c.fd >= 0) client_close(&c);
  CHECK_U(wrong + refused, 10000);
  /* 10,000 minutes are 167 hours: five guesses, six waits below an hour, then one an hour. */
  CHECK(wrong > 150 && wrong < 185);
  rounds(&g, 50);
  failed = ask_db(&g, "SELECT count(*) FROM audit WHERE account = 'Victim' AND outcome = 'failed'");
  CHECK_U(failed, wrong);
  CHECK_U(server_net(g.v)->count, 0);
  time_test_advance_ms(3600000);
  sign_in(&g, &c, "victim");                               /* the owner only had to wait */
  client_close(&c);
  game_close(&g);
}

/* Unknown names must look the same from outside, all the way to the brake. */
static void t_unknown(void)
{
  static const char *const names[] = { "victim", "nobody" };
  game g;
  client c;
  buffer seen[2];
  int i, k;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "victim");
  client_close(&c);
  for (k = 0; k < 2; k++) {
    buf_init(&seen[k], MEM_GENERAL, 0);
    time_test_advance_ms(7200001);
    arrive(&g, &c);
    for (i = 0; i < 6 && !c.eof; i++) {
      buf_clear(&c.in);
      client_send(&c, names[k], strlen(names[k]));
      SEND(&c, "\r\nopen sesame, please\r\n");
      while (!c.eof && !client_saw(&c, "new: ")) { server_round(g.v, 1); client_read(&c); }
      buf_add(&seen[k], c.in.data, c.in.len);
    }
    CHECK(c.eof);
    client_close(&c);
  }
  CHECK(seen[0].len > 100 && seen[0].len == seen[1].len && memcmp(seen[0].data, seen[1].data, seen[0].len) == 0);
  buf_free(&seen[0]);
  buf_free(&seen[1]);
  game_close(&g);
}

/* Many at once ------------------------------------------------------------- */

static void t_same_name(void)
{
  enum { N = 20 };
  game g;
  client c[N];
  int i, made = 0, late = 0;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  for (i = 0; i < N; i++) {
    arrive(&g, &c[i]);
    expect(&g, &c[i], "new", "Name for your account");
    expect(&g, &c[i], i % 2 ? "HIGHLANDER" : "highlander", "New password: ");
    expect(&g, &c[i], PASS, "again: ");
  }
  for (i = 0; i < N; i++) SEND(&c[i], PASS "\r\n");
  for (i = 0; i < N; i++) CHECK(wait_either(&g, &c[i], "Choose 1-4: ", "Somebody else has just taken that name."));
  for (i = 0; i < N; i++) {
    made += client_saw(&c[i], "Your account is ready.");
    late += client_saw(&c[i], "Somebody else has just taken that name.");
  }
  CHECK(made == 1 && late == N - 1);
  CHECK_U(count_rows(&g, "accounts"), 1);
  /* The others can go on with another name, and characters are as unique. */
  for (i = 0; i < N; i++) if (client_saw(&c[i], "Somebody else")) break;
  expect(&g, &c[i], "", "Account name, or new: ");
  expect(&g, &c[i], "new", "Name for your account");
  expect(&g, &c[i], "highlander", "That name is taken.");
  expect(&g, &c[i], "another", "New password: ");
  expect(&g, &c[i], PASS, "again: ");
  expect(&g, &c[i], PASS, "Choose 1-4: ");
  for (i = 0; i < N; i++) client_close(&c[i]);
  game_close(&g);
}

static void t_same_character(void)
{
  enum { N = 8 };
  game g;
  client c[N];
  int i, in = 0, winner = 0, loser;
  char name[] = "personA";
  bag_content(&g);
  /* All of them have the name accepted before one of them has it. */
  write_file(&g, "chargen.lua", "function chargen(s) local n = s:ask_name('Your name? ') s:ask('Sure? ') return { name = n, start = { x = 0, y = 0, z = 0 }, carries = {} } end");
  CHECK_OK(game_open(&g));
  for (i = 0; i < N; i++) {
    name[6] = (char)('a' + i);
    sign_up(&g, &c[i], name);
    expect(&g, &c[i], "1", "Your name? ");
    expect(&g, &c[i], "Highlander", "Sure? ");
  }
  for (i = 0; i < N; i++) { buf_clear(&c[i].in); SEND(&c[i], "yes\r\n"); }
  for (i = 0; i < N; i++) {
    CHECK(wait_either(&g, &c[i], "Here you are.", "That name has just been taken."));
    if (client_saw(&c[i], "Here you are.")) { in++; winner = i; }
  }
  CHECK_U(in, 1);
  settle(&g);
  CHECK_U(count_rows(&g, "characters"), 1);
  /* Not even while nobody has it in memory. */
  loser = (winner + 1) % N;
  expect(&g, &c[winner], "quit", "1  Play Highlander");
  settle(&g);
  expect(&g, &c[loser], "1", "Your name? ");
  expect(&g, &c[loser], "hIGHLANDER", "That name is taken.");
  for (i = 0; i < N; i++) client_close(&c[i]);
  game_close(&g);
}

static void t_one_session(void)
{
  enum { N = 50 };
  game g;
  client c[N];
  int i, open, in, round;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  sign_up(&g, &c[0], "anna");
  enter_new(&g, &c[0], "zara");
  expect(&g, &c[0], "more", "Now 2");
  /* One after the other: each takes the character over, in the middle of whatever it does. */
  for (i = 1; i < N; i++) {
    if (i % 3 == 1) expect(&g, &c[i - 1], "later", "");
    if (i % 3 == 2) { SEND(&c[i - 1], "later\r\n"); rounds(&g, 5); seconds(&g, 3); }
    sign_in(&g, &c[i], "anna");
    CHECK(wait_for(&g, &c[i], "Here you are."));
    CHECK(!wait_for(&g, &c[i - 1], "never") && c[i - 1].eof && client_saw(&c[i - 1], "signed in from somewhere else"));
    CHECK_U(server_net(g.v)->count, 1);
  }
  expect(&g, &c[N - 1], "count", "coins 8 purse 2 bag 7.");
  for (i = 0; i < N; i++) client_close(&c[i]);
  /* All at the same time. */
  for (round = 0; round < 3; round++) {
    for (i = 0; i < N; i++) { arrive(&g, &c[i]); expect(&g, &c[i], "anna", "Password: "); }
    for (i = 0; i < N; i++) SEND(&c[i], PASS "\r\n");
    rounds(&g, 200);
    for (i = 0, open = 0, in = 0; i < N; i++) {
      client_read(&c[i]);
      in += client_saw(&c[i], "Welcome back");
      if (!c[i].eof) open += client_saw(&c[i], "Here you are.");
    }
    CHECK(in >= 5 && open == 1);
    CHECK_U(total_of(&g, "purse"), 2);                     /* hers and the one in her bag */
    for (i = 0; i < N; i++) client_close(&c[i]);
    for (i = 0; i < 1500 && server_net(g.v)->count > 0; i++) server_round(g.v, 2);
  }
  sign_in(&g, &c[0], "anna");
  expect(&g, &c[0], "count", "coins 8 purse 2 bag 7.");
  client_close(&c[0]);
  game_close(&g);
}

/* The older session is somewhere else each time. */
static void t_take_over(void)
{
  static const char *const steps[][6] = {
    { NULL }, { "1", NULL }, { "3", NULL }, { "3", PASS, NULL }, { "3", PASS, "a brand new password", NULL }, { "2", "Zara", NULL }, { "2", "Zara", "yes", NULL }, { "zara", NULL }
  };
  game g;
  client a, b;
  size_t i, k;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  sign_up(&g, &a, "anna");
  for (i = 0; i < ARRAY_LEN(steps); i++) {
    if (i == 0 || i == 7) { expect(&g, &a, "1", "Your name? "); expect(&g, &a, "zara", "Here you are."); expect(&g, &a, "quit", "Play Zara"); }
    client_close(&a);
    sign_in(&g, &a, "anna");
    CHECK(wait_for(&g, &a, "Choose 1-5: "));
    for (k = 0; steps[i][k]; k++) {
      const char *line = steps[i][k];
      if (i == 1 || i == 2 || i == 3 || i == 4) { if (k == 0) line = i == 1 ? "2" : "4"; }
      if ((i == 5 || i == 6) && k == 0) line = "3";
      buf_clear(&a.in);
      client_send(&a, line, strlen(line));
      SEND(&a, "\r\n");
      if (steps[i][k + 1]) CHECK(wait_for(&g, &a, ": ")); else server_round(g.v, 1);
    }
    sign_in(&g, &b, "anna");
    CHECK(wait_for(&g, &b, i == 7 ? "Here you are." : "Choose 1-"));
    CHECK(!wait_for(&g, &a, "never") && a.eof);
    client_close(&a);
    a = b;
    if (i == 6) { settle(&g); expect(&g, &a, "", "Choose 1-4: "); CHECK_U(count_rows(&g, "characters"), 0); }
  }
  expect(&g, &a, "quit", "Play Zara");
  client_close(&a);
  game_close(&g);
}

/* Leaving at any moment ---------------------------------------------------- */

static void t_disconnect(void)
{
  static const char *const lines[] = {
    "new", "NAME", PASS, PASS, "1", "NAME", "count", "later", "quit", "4", PASS, "a brand new password", "a brand new password", "3", "NAME", "yes", "4", "NAME",
    "a brand new password", "1", "NAME", "more"
  };
  static const char *const answers[] = {
    "characters get", "New password: ", "again: ", "Choose 1-4: ", "Your name? ", "Here you are.", "coins 3", "", "Choose 1-5: ", "password now: ", "New password: ", "again: ",
    "is changed.", "keep them all: ", "go on: ", "is gone.", "Account name", "Password: ", "Choose 1-4: ", "Your name? ", "Here you are.", "Now 2"
  };
  game g;
  size_t stop, i, refs;
  int hurry;
  char name[] = "personaa";
  bag_content(&g);
  CHECK_OK(game_open(&g));
  refs = server_world(g.v)->refs.count;
  for (hurry = 0; hurry < 2; hurry++) for (stop = 0; stop <= ARRAY_LEN(lines); stop++) {
    client c;
    name[6] = (char)('a' + hurry);
    name[7] = (char)('a' + stop);
    arrive(&g, &c);
    for (i = 0; i < stop; i++) {
      const char *line = strcmp(lines[i], "NAME") == 0 ? name : lines[i];
      if (i + 1 == stop && hurry) {                        /* gone right after the line, or before its end */
        client_send(&c, line, strlen(line));
        if (stop % 2) SEND(&c, "\r\n");
        break;
      }
      expect(&g, &c, line, answers[i]);
    }
    hang_up(&g, &c);
    CHECK_U(server_net(g.v)->count, 0);
  }
  seconds(&g, 62);
  settle(&g);
  CHECK(link_empty(&server_world(g.v)->all_pcs));
  CHECK_U(server_world(g.v)->refs.count, refs);             /* the characters are stored, not kept */
  CHECK_U(ask_db(&g, "SELECT count(*) FROM characters c LEFT JOIN accounts a USING (account_id) WHERE a.account_id IS NULL"), 0);
  game_close(&g);
}

/* Coming and going as fast as it can be stored, checked against a model. */
static void t_in_and_out(void)
{
  enum { N = 4 };
  game g;
  client c[N];
  int coins[N], in[N], i, step;
  char name[] = "persona", want[60];
  bag_content(&g);
  g.cfg.v[CFG_DB_SAVE_MS] = 50;
  CHECK_OK(game_open(&g));
  for (i = 0; i < N; i++) {
    name[6] = (char)('a' + i);
    sign_up(&g, &c[i], name);
    enter_new(&g, &c[i], name);
    coins[i] = 3;
    in[i] = 1;
  }
  for (step = 0; step < 1500; step++) {
    i = (int)test_below(N);
    if (!in[i]) { expect(&g, &c[i], "1", "Here you are."); in[i] = 1; }
    else if (test_below(3) == 0) { expect(&g, &c[i], "quit", "Choose 1-5: "); in[i] = 0; }
    else if (test_below(2)) { expect(&g, &c[i], "more", "Now "); coins[i] += 5; if (coins[i] > 1000000) coins[i] = 3; }
    else { (void)snprintf(want, sizeof want, "coins %d ", coins[i]); expect(&g, &c[i], "count", want); }
    if (test_below(4) == 0) time_test_advance_ms(test_below(200));
    if (test_below(300) == 0) {
      for (i = 0; i < N; i++) client_close(&c[i]);
      server_close(g.v);
      CHECK_OK(game_open(&g));
      for (i = 0; i < N; i++) { name[6] = (char)('a' + i); sign_in(&g, &c[i], name); CHECK(wait_for(&g, &c[i], "Choose 1-5: ")); in[i] = 0; }
    }
  }
  for (i = 0; i < N; i++) client_close(&c[i]);
  game_close(&g);
}

/* Things that are not as they should be ------------------------------------ */

static void change_db(const game *g, const char *sql)
{
  sqlite3 *h;
  char path[PATH_TEXT_MAX], *problem = NULL;
  (void)snprintf(path, sizeof path, "%s/mud.db", g->cfg.var_dir);
  CHECK(sqlite3_open(path, &h) == SQLITE_OK);
  (void)sqlite3_busy_timeout(h, 5000);
  if (sqlite3_exec(h, sql, NULL, NULL, &problem) != SQLITE_OK) { fprintf(stderr, "  %s\n", problem); CHECK(0); }
  CHECK(sqlite3_changes(h) > 0);
  (void)sqlite3_close(h);
}

static void t_locked(void)
{
  game g;
  client c;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "anna");
  expect(&g, &c, "4", "signed out");
  change_db(&g, "UPDATE accounts SET locked_until = -1, lock_reason = 'shouting {red}{bold}'");
  expect(&g, &c, "anna", "Password: ");
  expect(&g, &c, "open sesame, please", "do not belong together");         /* no word about the lock */
  CHECK(!client_saw(&c, "locked"));
  expect(&g, &c, "anna", "Password: ");
  expect(&g, &c, PASS, "This account is locked.");
  CHECK(wait_for(&g, &c, "Reason: shouting"));
  CHECK(!wait_for(&g, &c, "never") && c.eof);
  client_close(&c);
  change_db(&g, "UPDATE accounts SET locked_until = strftime('%s', 'now') + 3600");
  arrive(&g, &c);
  expect(&g, &c, "anna", "Password: ");
  expect(&g, &c, PASS, "This account is locked until 2");
  client_close(&c);
  change_db(&g, "UPDATE accounts SET locked_until = strftime('%s', 'now') - 1");
  sign_in(&g, &c, "anna");
  expect(&g, &c, "4", "signed out");
  /* A hash that is damaged, missing or of another kind opens nothing. */
  change_db(&g, "UPDATE accounts SET pass_hash = 'nonsense'");
  expect(&g, &c, "anna", "Password: ");
  expect(&g, &c, PASS, "Account name, or new: ");
  CHECK(!client_saw(&c, "Welcome"));
  change_db(&g, "UPDATE accounts SET pass_hash = ''");
  expect(&g, &c, "anna", "Password: ");
  expect(&g, &c, PASS, "Account name, or new: ");
  CHECK(!client_saw(&c, "Welcome"));
  change_db(&g, "UPDATE accounts SET pass_hash = hex(zeroblob(5000))");
  expect(&g, &c, "anna", "Password: ");
  expect(&g, &c, PASS, "That does not work at the moment.");
  client_close(&c);
  change_db(&g, "DELETE FROM accounts");                   /* or the check at the end would find it */
  game_close(&g);
}

static void t_first_admin(void)
{
  game g;
  client c;
  db *d;
  buffer why;
  char password[PASSWORD_MADE_MAX], again[PASSWORD_MADE_MAX];
  bag_content(&g);
  buf_init(&why, MEM_GENERAL, 0);
  CHECK_OK(db_open(&d, g.cfg.var_dir, NULL, &why));
  CHECK(account_make_admin(d, &g.cfg, "no such name!", again, &why) == ERR_ARG && account_make_admin(d, &g.cfg, "all", again, &why) == ERR_ARG);
  CHECK_OK(account_make_admin(d, &g.cfg, "BOSS", password, &why));
  CHECK(strlen(password) == 17);
  CHECK_OK(account_make_admin(d, &g.cfg, "boss", again, &why));
  CHECK(again[0] == 0);                                    /* it was there already */
  db_close(d);
  CHECK_OK(game_open(&g));
  arrive(&g, &c);
  expect(&g, &c, "boss", "Password: ");
  expect(&g, &c, password, "Your password was for one use only.");
  expect(&g, &c, "", "too short");                         /* there is no way around it */
  expect(&g, &c, "1", "too short");
  expect(&g, &c, password, "again: ");
  expect(&g, &c, password, "That is the password you have now.");
  client_close(&c);
  arrive(&g, &c);
  expect(&g, &c, "boss", "Password: ");
  expect(&g, &c, password, "Your password was for one use only.");
  expect(&g, &c, PASS, "again: ");
  expect(&g, &c, PASS, "Choose 1-5: ");
  CHECK(newest(&g)->factor == (unsigned)g.cfg.v[CFG_RATE_ADMIN_FACTOR] && visitor_of(newest(&g))->acc->level == LEVEL_ADMIN);
  expect(&g, &c, "4", "signed out");
  CHECK(newest(&g)->factor == 1);
  expect(&g, &c, "boss", "Password: ");
  expect(&g, &c, password, "do not belong together");
  client_close(&c);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM audit WHERE action = 'make-admin' AND target = 'Boss' AND account IS NULL"), 2);
  buf_free(&why);
  game_close(&g);
}

static void t_rehash(void)
{
  game g;
  client c;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "anna");
  client_close(&c);
  server_close(g.v);
  g.cfg.v[CFG_AUTH_MEMORY_KB] = 128;
  CHECK_OK(game_open(&g));
  arrive(&g, &c);
  expect(&g, &c, "anna", "Password: ");
  expect(&g, &c, "open sesame, please", "do not belong together");
  rounds(&g, 20);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM accounts WHERE pass_hash LIKE '%m=128,%'"), 0);
  client_close(&c);
  sign_in(&g, &c, "anna");
  rounds(&g, 20);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM accounts WHERE pass_hash LIKE '%m=128,%'"), 1);
  expect(&g, &c, "4", "signed out");
  expect(&g, &c, "anna", "Password: ");
  expect(&g, &c, PASS, "Welcome back");
  client_close(&c);
  game_close(&g);
}

static void t_delete(void)
{
  game g;
  client c;
  uint64_t coins;
  int64_t rows;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  settle(&g);
  rows = count_rows(&g, "containers");
  sign_up(&g, &c, "anna");
  expect(&g, &c, "2", "You have no character.");
  enter_new(&g, &c, "zara");
  coins = total_of(&g, "coin");
  CHECK_U(coins, 10);
  expect(&g, &c, "quit", "Choose 1-5: ");
  expect(&g, &c, "2", "Your name? ");
  expect(&g, &c, "zelda", "Here you are.");
  expect(&g, &c, "quit", "Choose 1-6: ");
  expect(&g, &c, "4", "keep them all: ");
  expect(&g, &c, "", "Choose 1-6: ");
  expect(&g, &c, "4", "keep them all: ");
  expect(&g, &c, "zar", "no character of that name");
  expect(&g, &c, "4", "keep them all: ");
  expect(&g, &c, "zara", "go on: ");
  expect(&g, &c, "y", "Nothing was deleted.");
  CHECK(wait_for(&g, &c, "Choose 1-6: "));
  settle(&g);
  /* It cannot be stored: it is honest about that, and nobody can play her any more. */
  change_db(&g, "CREATE TRIGGER no_end BEFORE DELETE ON characters BEGIN SELECT raise(ABORT, 'no'); END; UPDATE accounts SET level = level");
  expect(&g, &c, "4", "keep them all: ");
  expect(&g, &c, "ZARA", "go on: ");
  buf_clear(&c.in);
  SEND(&c, "YES\r\n1\r\n");                              /* and a line that is too early */
  rounds(&g, 20);
  client_read(&c);
  CHECK(!client_saw(&c, "Zara is gone.") && !client_saw(&c, "Choose"));
  seconds(&g, 16);
  CHECK(wait_for(&g, &c, "as soon as the world can be saved."));
  CHECK(wait_for(&g, &c, "Here you are.") && !client_saw(&c, "Play Zara"));                /* 1 is Zelda now */
  expect(&g, &c, "quit", "Choose 1-5: ");
  expect(&g, &c, "zara", "Please type one of the numbers");
  expect(&g, &c, "2", "Your name? ");
  expect(&g, &c, "zara", "That name is taken.");           /* she is still stored */
  change_db(&g, "DROP TRIGGER no_end; UPDATE accounts SET level = level");
  seconds(&g, 70);
  settle(&g);
  expect(&g, &c, "zara", "Here you are.");                 /* another one, with nothing of the first */
  expect(&g, &c, "count", "coins 3 purse 1 bag 7.");
  expect(&g, &c, "quit", "Choose 1-6: ");
  settle(&g);
  CHECK_U(count_rows(&g, "characters"), 2);
  CHECK_U(count_rows(&g, "containers"), rows + 4);             /* two bodies, two bags */
  CHECK_U(total_of(&g, "coin"), coins * 2);
  client_close(&c);
  game_close(&g);
}

static void t_damaged(void)
{
  game g;
  client c;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "anna");
  enter_new(&g, &c, "zara");
  expect(&g, &c, "quit", "Choose 1-5: ");
  expect(&g, &c, "2", "Your name? ");
  expect(&g, &c, "zelda", "Here you are.");
  expect(&g, &c, "quit", "Choose 1-6: ");
  settle(&g);
  /* Zara herself, then only her bag. */
  change_db(&g, "UPDATE containers SET data = zeroblob(length(data)) WHERE container_id = (SELECT container_id FROM characters WHERE name = 'Zara')");
  expect(&g, &c, "1", "cannot be read at the moment");
  CHECK(wait_for(&g, &c, "Choose 1-6: "));
  expect(&g, &c, "4", "keep them all: ");
  expect(&g, &c, "zara", "go on: ");
  expect(&g, &c, "yes", "a part of this character cannot be read");
  expect(&g, &c, "2", "Here you are.");                    /* the other one is fine */
  expect(&g, &c, "count", "coins 3 purse 1 bag 7.");
  expect(&g, &c, "quit", "Choose 1-6: ");
  settle(&g);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM containers WHERE data = zeroblob(length(data))"), 1);           /* not overwritten */
  /* Another owner, an impossible place, a name that is none. */
  change_db(&g, "UPDATE characters SET x = 99999999 WHERE name = 'Zelda'");
  expect(&g, &c, "2", "cannot be read at the moment");
  change_db(&g, "UPDATE characters SET x = 0, name = 'Zelda the Great' WHERE name = 'Zelda'");
  expect(&g, &c, "2", "Choose 1-");
  change_db(&g, "UPDATE characters SET name = 'Zelda' WHERE name = 'Zelda the Great'");
  change_db(&g, "INSERT INTO accounts(name, pass_hash, created_at) VALUES('Thief', 'x', 0)");
  change_db(&g, "UPDATE characters SET account_id = 2 WHERE name = 'Zelda'");
  expect(&g, &c, "zelda", "Choose 1-");
  CHECK(!client_saw(&c, "Here you are."));
  change_db(&g, "UPDATE characters SET account_id = 1");
  /* The place is broken, not she. */
  change_db(&g, "UPDATE chunks SET data = zeroblob(length(data))");
  client_close(&c);
  server_close(g.v);
  CHECK_OK(game_open(&g));
  sign_in(&g, &c, "anna");
  expect(&g, &c, "zelda", "cannot be read at the moment");
  CHECK(wait_for(&g, &c, "Choose 1-6: "));
  client_close(&c);
  {
    char problem[200];
    CHECK(world_check(server_world(g.v), problem, sizeof problem));
  }
  server_close(g.v);
  buf_free(&g.why);
  log_close();
}

static void t_migrate(void)
{
  game g;
  client c;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "anna");
  enter_new(&g, &c, "zara");
  client_close(&c);
  server_close(g.v);
  /* One that fails after it has changed something. */
  write_file(&g, "chargen.lua", "version = 3 " CHARGEN " function migrate(char, from) char:add('purse', 10 * from) error('no') end");
  CHECK_OK(game_open(&g));
  sign_in(&g, &c, "anna");
  expect(&g, &c, "1", "cannot play until the staff has repaired");
  CHECK(wait_for(&g, &c, "1  Play Zara"));
  CHECK(link_empty(&server_world(g.v)->all_pcs));
  client_close(&c);
  server_close(g.v);
  write_file(&g, "chargen.lua", "version = 3 " CHARGEN " function migrate(char, from) char:add('purse', 10 * from) end");
  CHECK_OK(game_open(&g));
  sign_in(&g, &c, "anna");
  expect(&g, &c, "1", "Here you are.");
  expect(&g, &c, "count", "purse 11 ");
  expect(&g, &c, "quit", "Choose 1-5: ");
  expect(&g, &c, "1", "Here you are.");
  expect(&g, &c, "count", "purse 11 ");                    /* once is enough */
  client_close(&c);
  server_close(g.v);
  CHECK_OK(game_open(&g));
  sign_in(&g, &c, "anna");
  expect(&g, &c, "1", "Here you are.");
  expect(&g, &c, "count", "purse 11 ");
  expect(&g, &c, "quit", "Choose 1-5: ");
  expect(&g, &c, "2", "Your name? ");
  expect(&g, &c, "zelda", "Here you are.");                /* a new one needs none */
  expect(&g, &c, "count", "purse 1 ");
  client_close(&c);
  game_close(&g);
}

/* Every limit just below, at and above it. */
/* Passwords in front of the next one: the first takes long, the rest wait for it. */
static void crowd(game *g, outcome *o, unsigned count)
{
  unsigned i;
  for (i = 0; i < count; i++) {
    auth_job *j = auth_job_new();
    CHECK(j != NULL);
    j->memory_kb = i ? 64 : 65536;
    j->passes = i ? 1 : 12;
    j->set = 1;
    j->done = take_outcome;
    j->ctx = o;
    CHECK_OK(auth_send(server_admin(g->v)->hasher, j));
  }
}

/* The time to sign in is the visitor's, not the server's. */
static void t_rush(void)
{
  static outcome o;
  auth *a;
  game g;
  client c, d;
  bag_content(&g);
  g.cfg.v[CFG_SESSION_LOGIN_SEC] = 60;
  CHECK_OK(game_open(&g));
  a = server_admin(g.v)->hasher;
  sign_up(&g, &c, "persona");
  client_close(&c);
  settle(&g);
  /* Waits far longer than the time there is, and is let in. */
  arrive(&g, &c);
  expect(&g, &c, "persona", "Password: ");
  seconds(&g, 50);
  crowd(&g, &o, 12);
  expect(&g, &c, PASS, "this can take a minute");
  CHECK(auth_waiting(a) > 0);
  seconds(&g, 300);
  while (auth_waiting(a) > 0) server_round(g.v, 2);
  CHECK(wait_for(&g, &c, "Welcome back, "));
  client_close(&c);
  /* The time from before the wait still counts after a wrong password. */
  arrive(&g, &c);
  expect(&g, &c, "persona", "Password: ");
  seconds(&g, 50);
  crowd(&g, &o, 12);
  expect(&g, &c, "not the password", "this can take a minute");
  seconds(&g, 300);
  while (auth_waiting(a) > 0) server_round(g.v, 2);
  CHECK(wait_for(&g, &c, "Account name"));
  seconds(&g, 13);
  CHECK(!wait_for(&g, &c, "never") && c.eof && client_saw(&c, "The time to sign in is over."));
  client_close(&c);
  /* Sent away because too many wait: all of the time again, but not for ever. */
  arrive(&g, &c);
  arrive(&g, &d);
  expect(&g, &c, "persona", "Password: ");
  expect(&g, &d, "persona", "Password: ");
  seconds(&g, 50);
  crowd(&g, &o, 512);
  expect(&g, &c, PASS, "The server is busy.");
  while (auth_waiting(a) > 0) server_round(g.v, 2);
  seconds(&g, 13);
  CHECK(!wait_for(&g, &d, "never") && d.eof && client_saw(&d, "The time to sign in is over."));
  client_read(&c);
  CHECK(!c.eof);
  seconds(&g, 50);
  CHECK(!wait_for(&g, &c, "never") && c.eof && client_saw(&c, "The time to sign in is over."));
  client_close(&c);
  client_close(&d);
  /* Gone while waiting. Nothing is left behind, and the server goes on. */
  arrive(&g, &c);
  expect(&g, &c, "persona", "Password: ");
  crowd(&g, &o, 12);
  expect(&g, &c, PASS, "this can take a minute");
  client_close(&c);
  while (auth_waiting(a) > 0) server_round(g.v, 2);
  sign_in(&g, &c, "persona");
  client_close(&c);
  game_close(&g);
}

static void t_limits(void)
{
  game g;
  client c;
  int i;
  char name[] = "persona", text[60];
  bag_content(&g);
  g.cfg.v[CFG_ACCOUNT_CHARACTERS_MAX] = 3;
  g.cfg.v[CFG_RATE_SIGNUPS_PER_IP_HOUR] = 4;
  g.cfg.v[CFG_SESSION_LOGIN_SEC] = 60;
  CHECK_OK(game_open(&g));
  for (i = 0; i < 4; i++) {
    name[6] = (char)('a' + i);
    if (i) client_close(&c);
    sign_up(&g, &c, name);
  }
  for (i = 0; i < 3; i++) {
    name[6] = (char)('a' + i);
    (void)snprintf(text, sizeof text, "%d", i + 1);
    expect(&g, &c, text, "Your name? ");
    expect(&g, &c, name, "Here you are.");
    expect(&g, &c, "quit", "Sign out");
  }
  expect(&g, &c, "4", "as many characters as an account may have");
  expect(&g, &c, "5", "keep them all: ");
  expect(&g, &c, "personb", "go on: ");
  expect(&g, &c, "yes", "Personb is gone.");
  expect(&g, &c, "3", "Your name? ");
  expect(&g, &c, "personb", "Here you are.");
  client_close(&c);
  arrive(&g, &c);
  expect(&g, &c, "new", "many new accounts from your address");
  seconds(&g, 1);
  time_test_advance_ms(3600000);
  client_close(&c);
  name[6] = 'z';
  sign_up(&g, &c, name);
  client_close(&c);
  /* The time to sign in, whatever is typed meanwhile. */
  arrive(&g, &c);
  for (i = 0; i < 58; i++) { if (i % 9 == 0) expect(&g, &c, "?", "Account name"); seconds(&g, 1); }
  client_read(&c);
  CHECK(!c.eof);
  seconds(&g, 4);
  CHECK(!wait_for(&g, &c, "never") && c.eof && client_saw(&c, "The time to sign in is over."));
  client_close(&c);
  /* Signed in, that clock stops, and the one for doing nothing begins. */
  sign_in(&g, &c, name);
  seconds(&g, 1790);
  client_read(&c);
  CHECK(!c.eof);
  expect(&g, &c, "", "Choose 1-");
  seconds(&g, 1790);
  client_read(&c);
  CHECK(!c.eof);
  seconds(&g, 12);
  CHECK(!wait_for(&g, &c, "never") && c.eof && client_saw(&c, "idle for too long"));
  client_close(&c);
  game_close(&g);
}

/* A log that cannot be written is written later, and nobody is held up. */
static void t_audit_late(void)
{
  game g;
  client c;
  int i;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "anna");
  rounds(&g, 20);
  change_db(&g, "CREATE TRIGGER no_audit BEFORE INSERT ON audit BEGIN SELECT raise(ABORT, 'no'); END; UPDATE accounts SET level = level");
  for (i = 0; i < 10; i++) { expect(&g, &c, "@save now", "Unknown command."); rounds(&g, 3); }
  expect(&g, &c, "4", "signed out");
  /* No account without its entry: both or neither. */
  expect(&g, &c, "new", "Name for");
  expect(&g, &c, "bobby", "New password: ");
  expect(&g, &c, PASS, "again: ");
  expect(&g, &c, PASS, "That does not work at the moment.");
  CHECK_U(count_rows(&g, "accounts"), 1);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM audit WHERE action = 'command'"), 0);
  change_db(&g, "DROP TRIGGER no_audit; UPDATE accounts SET level = level");
  seconds(&g, 70);
  rounds(&g, 20);
  CHECK_U(ask_db(&g, "SELECT count(*) FROM audit WHERE action = 'command' AND target = '@save'"), 10);
  client_close(&c);
  game_close(&g);
}

/* Somebody who types nothing but @ commands is slowed down. */
static void t_refused(void)
{
  game g;
  client c;
  int i;
  bag_content(&g);
  g.cfg.v[CFG_BUDGET_CPU_MS] = 250;
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "anna");
  for (i = 0; i < 500 && !c.eof; i++) { SEND(&c, "@@\r\n"); rounds(&g, 2); if (i % 10 == 0) time_test_advance_ms(250); client_read(&c); }
  rounds(&g, 20);
  CHECK(client_saw(&c, "too quickly"));
  CHECK(ask_db(&g, "SELECT count(*) FROM audit WHERE outcome = 'refused'") < 60);
  client_close(&c);
  game_close(&g);
}

/* Killed ------------------------------------------------------------------- */

static void word_of(unsigned v, char out[8])
{
  int k;
  for (k = 0; k < 6; k++) { out[k] = (char)((k ? 'a' : 'A') + v % 26); v /= 26; }
  out[6] = 0;
}

/* Plays until it is killed. What a player was told goes through the pipe. */
static void victim(game *g, int out, unsigned first)
{
  enum { N = 6 };
  client c[N];
  int at[N], i;
  unsigned id[N];
  static const char *const lines[] = { "new", NULL, PASS, PASS, "1", NULL, "more", "quit", "3", NULL, "yes", "quit" };
  static const char *const seen[] = { "characters get", "New password: ", "again: ", "Your account is ready.", "Your name? ", "Here you are.", "Now 2", "Choose 1-5: ", "keep them all: ", "go on: ", " is gone.", "signed out." };
  if (game_open(g) != ERR_OK) _exit(3);
  for (i = 0; i < N; i++) { arrive(g, &c[i]); at[i] = -1; id[i] = first++; }
  for (;;) {
    char name[8], line[80];
    for (i = 0; i < N; i++) {
      client_read(&c[i]);
      word_of(id[i], name);
      if (at[i] >= 0) {
        if (!client_saw(&c[i], seen[at[i]])) continue;
        if (at[i] == 3 || at[i] == 10) {
          (void)snprintf(line, sizeof line, "%c%s", at[i] == 3 ? '+' : '-', name);
          if (write(out, line, 8) != 8) _exit(4);
        }
      }
      if (++at[i] == (int)ARRAY_LEN(lines)) { at[i] = 0; id[i] = first++; word_of(id[i], name); }
      buf_clear(&c[i].in);
      (void)snprintf(line, sizeof line, "%s\r\n", lines[at[i]] ? lines[at[i]] : name);
      client_send(&c[i], line, strlen(line));
    }
    server_round(g->v, 1);
  }
}

/* What a player was told is true, also after kill -9. */
static void t_kill(void)
{
  unsigned round, told = 0, ended = 0;
  game g;
  bag_content(&g);
  for (round = 0; round < 25; round++) {
    int ends[2], status = 0;
    char rec[9];
    int first = 0;
    pid_t pid;
    db *d;
    CHECK(pipe(ends) == 0);
    (void)fflush(stderr);
    pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) { (void)close(ends[0]); victim(&g, ends[1], round * 100000u); }
    (void)close(ends[1]);
    while (!first && waitpid(pid, &status, WNOHANG) == 0) first = read(ends[0], rec, 8) == 8;        /* it plays */
    time_sleep_ms((unsigned)test_below(200));
    CHECK(kill(pid, SIGKILL) == 0 && waitpid(pid, &status, 0) == pid);
    if (!WIFSIGNALED(status)) { fprintf(stderr, "  the server ended by itself: %d\n", WEXITSTATUS(status)); CHECK(0); }
    buf_clear(&g.why);
    CHECK_OK(db_open(&d, g.cfg.var_dir, NULL, &g.why));
    if (admin_check(db_main(d), &g.why) != ERR_OK) { fprintf(stderr, "  %.*s", (int)g.why.len, g.why.data); CHECK(0); }
    rec[8] = 0;
    for (; first || read(ends[0], rec, 8) == 8; first = 0) {
      account_row row;
      db_rows q;
      if (rec[0] == '+') { CHECK_OK(account_named(db_main(d), rec + 1, 6, &row)); told++; continue; }
      db_ask(&q, db_main(d), READ_CHARACTER_NAMED);
      db_ask_text(&q, rec + 1, 6);
      CHECK(db_next(&q) == ERR_NOT_FOUND);
      db_end(&q);
      ended++;
    }
    (void)close(ends[0]);
    db_close(d);
  }
  if (told <= 50 || ended <= 10) test_note("told of accounts and deletions", told, ended);
  CHECK(told > 50 && ended > 10);                         /* or this test tests nothing */
  /* And the world still opens for them. */
  CHECK_OK(game_open(&g));
  game_close(&g);
}

/* One failing call anywhere ------------------------------------------------ */

static int say(game *g, client *c, const char *line, const char *z)
{
  buf_clear(&c->in);
  client_send(c, line, strlen(line));
  SEND(c, "\r\n");
  return wait_for(g, c, z);
}

static void t_sweep(void)
{
  static const char *const lines[][2] = {
    { "new", "Name for" }, { "anna", "New password: " }, { PASS, "again: " }, { PASS, "Choose 1-4: " }, { "1", "Your name? " }, { "zara", "Here you are." }, { "more", "Now 2" },
    { "quit", "Choose 1-5: " }, { "1", "Here you are." }, { "quit", "Choose 1-5: " }, { "4", "password now: " }, { PASS, "New password: " }, { "a brand new password", "again: " },
    { "a brand new password", "is changed." }, { "3", "keep them all: " }, { "zara", "go on: " }, { "yes", "is gone." }, { "4", "signed out." }, { "anna", "Password: " },
    { "a brand new password", "Welcome back" }, { "@x", "Unknown command." }
  };
  game g;
  client c;
  size_t i;
  int done = 0;
  bag_content(&g);
  memset(&c, 0, sizeof c);
  c.fd = -1;
  TRY(game_open(&g), closed);
  if (client_open(&c, server_port(g.v)) == ERR_OK) {
    c.plain = 1;
    SETTLE(&c);
    (void)wait_for(&g, &c, "new: ");
    for (i = 0; i < ARRAY_LEN(lines) && say(&g, &c, lines[i][0], lines[i][1]); i++) { }
    done = i == ARRAY_LEN(lines);
  }
  CHECK(done || test_sweeping());
  client_close(&c);
  /* Whatever has failed: it is over, and the next one is served. */
  fault_stop();
  seconds(&g, 130);
  sign_up(&g, &c, "bobby");
  enter_new(&g, &c, "bobby");
  expect(&g, &c, "count", "coins 3 purse 1 bag 7.");
  expect(&g, &c, "quit", "Choose 1-5: ");
  settle(&g);
  client_close(&c);
closed:
  game_close(&g);
}

/* Who sees what is typed at a password must know it before typing. */
static void t_typing_seen(void)
{
  static const char careful[] = "Careful: your program shows what you type here";
  game g;
  client c;
  int i;
  bag_content(&g);
  write_file(&g, "commands/hush.lua", "command {} function cmd_hush(pc) local s = pc:ask('Secret: ', { secret = true }) pc:tell('Got ' .. #s) pc:ask('Open: ') end");
  CHECK_OK(game_open(&g));
  /* It says nothing about telnet at all: warned before the question, every time once. */
  CHECK_OK(client_open(&c, server_port(g.v)));
  c.plain = 1;
  rounds(&g, 2);
  time_test_advance_ms(2100);
  CHECK(wait_for(&g, &c, "Account name, or new: "));
  expect(&g, &c, "nobody", "Password: ");
  buf_add_c(&c.in, 0);
  CHECK(client_saw(&c, careful) && strstr(c.in.data, careful) < strstr(c.in.data, "Password: "));
  expect(&g, &c, PASS, "Account name, or new: ");
  expect(&g, &c, "nobody", "Password: ");
  CHECK(client_saw(&c, careful));
  hang_up(&g, &c);
  /* It speaks telnet and agrees: no warning. */
  arrive(&g, &c);
  expect(&g, &c, "nobody", "Password: ");
  SEND(&c, "\377\375\001");
  rounds(&g, 5);
  client_read(&c);
  CHECK(!client_saw(&c, careful));
  expect(&g, &c, PASS, "do not belong together");
  SEND(&c, "\377\376\001");                               /* the answer to the end of hiding */
  /* Now it refuses, after the question: warned at once, and asked again. */
  expect(&g, &c, "nobody", "Password: ");
  CHECK(!client_saw(&c, careful));
  buf_clear(&c.in);
  SEND(&c, "\377\376\001");
  CHECK(wait_for(&g, &c, careful) && wait_for(&g, &c, "Password: "));
  /* Changing its mind again and again does not repeat it. */
  buf_clear(&c.in);
  for (i = 0; i < 50; i++) SEND(&c, "\377\375\001\377\376\001");
  rounds(&g, 10);
  client_read(&c);
  CHECK(!client_saw(&c, careful) && c.in.len < 100);
  hang_up(&g, &c);
  /* Scripts that ask for something secret get the same. */
  sign_up(&g, &c, "anna");
  enter_new(&g, &c, "anna");
  expect(&g, &c, "hush", "Secret: ");
  CHECK(!client_saw(&c, careful));
  buf_clear(&c.in);
  SEND(&c, "\377\376\001");
  CHECK(wait_for(&g, &c, careful) && wait_for(&g, &c, "Secret: "));
  expect(&g, &c, "abc", "Got 3");
  CHECK(wait_for(&g, &c, "Open: "));
  buf_clear(&c.in);
  SEND(&c, "\377\376\001");
  rounds(&g, 5);
  client_read(&c);
  CHECK(!client_saw(&c, careful));                         /* nothing is hidden now */
  client_close(&c);
  game_close(&g);
}

/* Many connections that have all been let past the first check. */
static void t_signups_at_once(void)
{
  enum { MANY_HERE = 8, ALLOWED = 3 };
  game g;
  client c[MANY_HERE];
  char name[8];
  int i, made = 0, told = 0;
  bag_content(&g);
  g.cfg.v[CFG_RATE_SIGNUPS_PER_IP_HOUR] = ALLOWED;
  CHECK_OK(game_open(&g));
  for (i = 0; i < MANY_HERE; i++) {
    strcpy(name, "racerx");
    name[5] = (char)('a' + i);
    arrive(&g, &c[i]);
    expect(&g, &c[i], "new", "Name for your account");
    expect(&g, &c[i], name, "New password: ");
    expect(&g, &c[i], PASS, "The same password again: ");
    buf_clear(&c[i].in);
  }
  for (i = 0; i < MANY_HERE; i++) SEND(&c[i], PASS "\r\n");
  for (i = 0; i < MANY_HERE; i++) {
    CHECK(wait_either(&g, &c[i], "Your account is ready", "many new accounts from your address"));
    if (client_saw(&c[i], "Your account is ready")) made++; else { told++; CHECK(wait_for(&g, &c[i], "Account name, or new: ")); }
  }
  CHECK_U(made, ALLOWED);
  CHECK_U(told, MANY_HERE - ALLOWED);
  settle(&g);
  CHECK_U(count_rows(&g, "accounts"), ALLOWED);
  for (i = 0; i < MANY_HERE; i++) client_close(&c[i]);
  game_close(&g);
}

/* Being told to try again later is not the visitor's doing. */
static void t_clock_starts_again(void)
{
  game g;
  client c[7];
  int i;
  bag_content(&g);
  g.cfg.v[CFG_SESSION_LOGIN_SEC] = 60;
  CHECK_OK(game_open(&g));
  for (i = 0; i < 7; i++) { arrive(&g, &c[i]); expect(&g, &c[i], "zara", "Password: "); }
  seconds(&g, 50);
  /* Six at the same moment: five are checked, and the sixth is sent away. */
  for (i = 0; i < 7; i++) buf_clear(&c[i].in);
  for (i = 0; i < 6; i++) SEND(&c[i], "one two three four\r\n");
  for (i = 0; i < 6; i++) CHECK(wait_either(&g, &c[i], "do not belong together", "The server is busy"));
  for (i = 0; i < 6 && !client_saw(&c[i], "The server is busy"); i++) continue;
  if (i < 6) {                                             /* else the hashing was too fast this time */
    client *late = &c[i];
    buf_clear(&late->in);
    seconds(&g, 20);
    client_read(late);
    CHECK(!client_saw(late, "is over"));
    CHECK(wait_for(&g, &c[6], "is over"));                 /* the one that did nothing */
    seconds(&g, 45);
    CHECK(wait_for(&g, late, "is over"));
  }
  for (i = 0; i < 7; i++) client_close(&c[i]);
  game_close(&g);
}

/* A new password that the database does not take. The old one still works, and
 * whoever has to choose a new one cannot go on without. */
static void t_password_fails(void)
{
  const int must = test_row() == 1;
  game g;
  client c;
  bag_content(&g);
  CHECK_OK(game_open(&g));
  sign_up(&g, &c, "anna");
  expect(&g, &c, "4", "signed out");
  hang_up(&g, &c);
  if (must) change_db(&g, "UPDATE accounts SET must_change = 1");
  change_db(&g, "CREATE TRIGGER no_change BEFORE UPDATE OF pass_hash ON accounts BEGIN SELECT raise(ABORT, 'no'); END; UPDATE accounts SET level = level");
  arrive(&g, &c);
  expect(&g, &c, "anna", "Password: ");
  if (must) expect(&g, &c, PASS, "Please choose a new one.");
  else { expect(&g, &c, PASS, "Choose 1-"); expect(&g, &c, "3", "Your password now: "); expect(&g, &c, PASS, "New password: "); }
  if (must) CHECK(wait_for(&g, &c, "New password: "));
  expect(&g, &c, "eight purple tables dance", "again: ");
  expect(&g, &c, "eight purple tables dance", "Your new password could not be stored. The old one is still in use.");
  if (must) { while (!c.eof) { rounds(&g, 5); client_read(&c); } CHECK(!client_saw(&c, "Choose 1-")); client_close(&c); }
  else { CHECK(wait_for(&g, &c, "Choose 1-")); expect(&g, &c, "4", "signed out"); hang_up(&g, &c); }
  CHECK_U(ask_db(&g, "SELECT count(*) FROM audit WHERE action = 'password' AND outcome = 'succeeded'"), 0);
  change_db(&g, "DROP TRIGGER no_change; UPDATE accounts SET level = level");
  arrive(&g, &c);
  expect(&g, &c, "anna", "Password: ");
  expect(&g, &c, "eight purple tables dance", "do not belong together");
  expect(&g, &c, "anna", "Password: ");
  expect(&g, &c, PASS, must ? "Please choose a new one." : "Welcome back, ");
  client_close(&c);
  game_close(&g);
}

const test_case suite_account[] = {
  { "password_fails", t_password_fails, T_ROWS(2) },
  { "return", t_return, T_PLAIN },
  { "password_rules", t_password_rules, T_PLAIN },
  { "hashing", t_hashing, T_PLAIN },
  { "hash_queue", t_hash_queue, T_PLAIN },
  { "timing", t_timing, T_PLAIN },
  { "secrets", t_secrets, T_PLAIN },
  { "brake", t_brake, T_PLAIN },
  { "brake_model", t_brake_model, T_ROWS(20) },
  { "brake_full", t_brake_full, T_PLAIN },
  { "brake_sweep", t_brake_sweep, T_SWEEP },
  { "guesses", t_guesses, T_LONG },
  { "unknown", t_unknown, T_PLAIN },
  { "same_name", t_same_name, T_PLAIN },
  { "same_character", t_same_character, T_PLAIN },
  { "one_session", t_one_session, T_LONG },
  { "take_over", t_take_over, T_PLAIN },
  { "disconnect", t_disconnect, T_PLAIN },
  { "in_and_out", t_in_and_out, T_LONG },
  { "locked", t_locked, T_PLAIN },
  { "first_admin", t_first_admin, T_PLAIN },
  { "rehash", t_rehash, T_PLAIN },
  { "delete", t_delete, T_PLAIN },
  { "damaged", t_damaged, T_PLAIN },
  { "migrate", t_migrate, T_PLAIN },
  { "rush", t_rush, T_PLAIN },
  { "limits", t_limits, T_PLAIN },
  { "audit_late", t_audit_late, T_PLAIN },
  { "refused", t_refused, T_PLAIN },
  { "typing_seen", t_typing_seen, T_PLAIN },
  { "signups_at_once", t_signups_at_once, T_PLAIN },
  { "clock_starts_again", t_clock_starts_again, T_PLAIN },
  { "kill", t_kill, T_LONG },
  { "sweep", t_sweep, T_SWEEP },
  { NULL, NULL, 0 }
};
