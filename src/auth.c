/* SPDX-License-Identifier: GPL-2.0-only */
#include "auth.h"

#include <stdio.h>
#include <string.h>

#include "argon2.h"
#include "encoding.h"

#include "fault.h"
#include "memory.h"
#include "platform_file.h"
#include "queue.h"
#include "utf8.h"

#define JOBS_MAX 512u                          /* room for everybody at once, as after a restart */
#define SALT_BYTES 16u
#define KEY_BYTES 32u

/* What a good password is -------------------------------------------------- */

static const char *const common[] = {
#include "common_passwords.h"
  NULL
};

static int is_common(const char *p, size_t n)
{
  size_t i;
  for (i = 0; common[i]; i++) if (strlen(common[i]) == n && memcmp(common[i], p, n) == 0) return 1;
  return 0;
}

static int is_letter(char c) { return (c >= 'a' && c <= 'z') || (c & 0x80); }

/* One short piece again and again: 123123123123, passwordpassword. */
static int repeats(const char *p, size_t n)
{
  size_t unit, i;
  for (unit = 1; unit <= n / 2; unit++) {
    for (i = unit; i < n && p[i] == p[i - unit]; i++) { }
    if (i == n) return 1;
  }
  return 0;
}

static int next_key(char a, char b)
{
  static const char keys[] = "1234567890-= qwertyuiop[] asdfghjkl;' zxcvbnm,./";
  const char *x = a ? strchr(keys, a) : NULL, *y = b ? strchr(keys, b) : NULL;
  return x && y && (x - y == 1 || y - x == 1);
}

/* Each character next to the one before it: abcdefghijkl, 987654321098, asdfghjkl;'. */
static int is_run(const char *p, size_t n)
{
  size_t i, steps = 0;
  for (i = 1; i < n; i++) {
    int d = p[i] - p[i - 1];
    if (d == 1 || d == -1 || d == 0 || d == 9 || d == -9 || next_key(p[i - 1], p[i])) steps++;
  }
  return n > 1 && steps + 2 >= n;
}

static unsigned different(const char *p, size_t n)
{
  unsigned char seen[256];
  unsigned k = 0;
  size_t i;
  memset(seen, 0, sizeof seen);
  for (i = 0; i < n; i++) if (!seen[(unsigned char)p[i]]) { seen[(unsigned char)p[i]] = 1; k++; }
  return k;
}

const char *password_problem(const char *p, size_t n, const char *name)
{
  static const char easy[] = "That password is too easy to guess. Please choose another, perhaps a few words that do not belong together.";
  char low[PASSWORD_BYTES];
  size_t i, count = 0, from = 0, to = n;
  uint32_t cp;
  const char *why = NULL;
  for (i = 0; i < n; count++) i += utf8_next(p + i, n - i, &cp, NULL);
  if (count < PASSWORD_MIN) return "That password is too short. It needs at least 12 characters.";
  if (count > PASSWORD_MAX || n > sizeof low) return "That password is too long. It may have at most 128 characters.";
  for (i = 0; i < n; i++) low[i] = (char)(p[i] >= 'A' && p[i] <= 'Z' ? p[i] + 32 : p[i]);
  /* Password2024! is password with something around it. */
  while (from < to && !is_letter(low[from])) from++;
  while (to > from && !is_letter(low[to - 1])) to--;
  if (is_common(low, n) || is_common(low + from, to - from) || repeats(low, n) || is_run(low, n) || different(low, n) < 5) why = easy;
  if (name && to - from == strlen(name)) {
    for (i = 0; i < to - from && low[from + i] == (char)(name[i] >= 'A' && name[i] <= 'Z' ? name[i] + 32 : name[i]); i++) { }
    if (i == to - from) why = easy;
  }
  sys_wipe(low, sizeof low);
  return why;
}

err password_make(char out[PASSWORD_MADE_MAX])
{
  /* 15 letters and digits that are not mistaken for each other: 74 bits. */
  static const char set[] = "abcdefghjkmnpqrstuvwxyz23456789";
  unsigned made = 0;
  size_t at = 0;
  while (made < 15) {
    unsigned char b;
    err e = sys_random(&b, 1);
    if (e != ERR_OK) return e;
    if ((b & 31u) >= sizeof set - 1) continue;
    if (made && made % 5 == 0) out[at++] = '-';
    out[at++] = set[b & 31u];
    made++;
  }
  out[at] = 0;
  return ERR_OK;
}

/* Hashing ------------------------------------------------------------------ */

static err err_of(int rc)
{
  if (rc == ARGON2_OK) return ERR_OK;
  if (rc == ARGON2_VERIFY_MISMATCH) return ERR_DENIED;
  if (rc == ARGON2_MEMORY_ALLOCATION_ERROR) return ERR_NOMEM;
  return ERR_CORRUPT;                          /* what was stored is not a hash */
}

int password_hash_valid(const char *hash)
{
  unsigned char salt[PASS_HASH_MAX], out[PASS_HASH_MAX];
  argon2_context c;
  memset(&c, 0, sizeof c);
  c.salt = salt;
  c.out = out;
  c.saltlen = c.outlen = sizeof out;           /* nothing in it is longer than the whole */
  return strlen(hash) < PASS_HASH_MAX && decode_string(&c, hash, Argon2_id) == ARGON2_OK;
}

err password_hash(const char *p, size_t n, uint32_t memory_kb, uint32_t passes, char out[PASS_HASH_MAX])
{
  unsigned char salt[SALT_BYTES];
  err e = fault_hit(FAULT_ALLOC) ? ERR_NOMEM : sys_random(salt, sizeof salt);
  out[0] = 0;
  if (e == ERR_OK) e = err_of(argon2id_hash_encoded(passes, memory_kb, 1, p, n, salt, sizeof salt, KEY_BYTES, out, PASS_HASH_MAX));
  if (e != ERR_OK) out[0] = 0;
  return e;
}

static void settings(const auth_job *j, char out[64])
{
  (void)snprintf(out, 64, "$argon2id$v=%d$m=%lu,t=%lu,p=1$", (int)ARGON2_VERSION_NUMBER, UL(j->memory_kb), UL(j->passes));
}

static err verify(const auth_job *j, const char *hash)
{
  if (fault_hit(FAULT_ALLOC)) return ERR_NOMEM;
  return err_of(argon2id_verify(hash, j->pass, j->pass_len));
}

static void work(auth_job *j)
{
  char now[64];
  settings(j, now);
  j->fresh[0] = 0;
  if (!j->set && !j->hash[0]) {
    /* A hash that nothing matches, with the same settings as everybody's. */
    char dummy[PASS_HASH_MAX];
    (void)snprintf(dummy, sizeof dummy, "%sAAECAwQFBgcICQoLDA0ODw$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", now);
    j->result = verify(j, dummy);
    if (j->result == ERR_OK) j->result = ERR_DENIED;
    return;
  }
  if (j->hash[0]) {
    j->result = verify(j, j->hash);
    if (!j->set) {
      if (j->result == ERR_OK && strncmp(j->hash, now, strlen(now)) != 0)
        (void)password_hash(j->pass, j->pass_len, j->memory_kb, j->passes, j->fresh);     /* or at the next sign-in */
      return;
    }
    if (j->result == ERR_OK) { j->result = ERR_EXISTS; return; }
    if (j->result != ERR_DENIED && j->result != ERR_CORRUPT) return;
  }
  j->result = password_hash(j->pass, j->pass_len, j->memory_kb, j->passes, j->fresh);
}

/* The thread --------------------------------------------------------------- */

struct auth {
  queue jobs, results;
  int has_queues;
  size_t on_its_way;                           /* main thread only */
  thread t;
  wake_pipe *wake;
};

auth_job *auth_job_new(void) { return mem_zalloc(MEM_SESSION, sizeof(auth_job)); }

void auth_job_free(auth_job *j)
{
  if (!j) return;
  sys_wipe(j, sizeof *j);
  mem_free(j);
}

static void loop(void *arg)
{
  auth *a = arg;
  auth_job *j;
  while ((j = queue_pop(&a->jobs, 0)) != NULL) {
    err e;
    if (queue_closed(&a->jobs)) j->result = ERR_CLOSED; else work(j);
    sys_wipe(j->pass, sizeof j->pass);
    e = queue_push(&a->results, j);
    ASSERT(e == ERR_OK);                       /* there is room for every job on its way */
    (void)e;
    if (a->wake) wake_signal(a->wake);
  }
}

err auth_open(auth **out, wake_pipe *wake)
{
  auth *a = mem_zalloc(MEM_GENERAL, sizeof *a);
  err e;
  *out = NULL;
  if (!a) return ERR_NOMEM;
  a->wake = wake;
  e = queue_init(&a->jobs, JOBS_MAX);
  if (e == ERR_OK) { e = queue_init(&a->results, JOBS_MAX); if (e != ERR_OK) queue_free(&a->jobs); }
  if (e == ERR_OK) { a->has_queues = 1; e = thread_start(&a->t, loop, a); }
  if (e != ERR_OK) { auth_close(a); return e; }
  *out = a;
  return ERR_OK;
}

void auth_close(auth *a)
{
  auth_job *j;
  if (!a) return;
  if (a->has_queues) {
    queue_close(&a->jobs);
    thread_join(&a->t);
    while ((j = queue_try_pop(&a->jobs)) != NULL) auth_job_free(j);
    while ((j = queue_try_pop(&a->results)) != NULL) auth_job_free(j);
    queue_free(&a->jobs);
    queue_free(&a->results);
  }
  mem_free(a);
}

err auth_send(auth *a, auth_job *j)
{
  err e;
  if (a->on_its_way >= JOBS_MAX) return ERR_BUSY;
  e = queue_push(&a->jobs, j);
  if (e == ERR_OK) a->on_its_way++;
  return e == ERR_FULL ? ERR_BUSY : e;
}

size_t auth_waiting(const auth *a) { return a->on_its_way; }

unsigned auth_results(auth *a)
{
  unsigned n = 0;
  auth_job *j;
  while ((j = queue_try_pop(&a->results)) != NULL) {
    a->on_its_way--;
    j->done(j->ctx, j);
    auth_job_free(j);
    n++;
  }
  return n;
}
