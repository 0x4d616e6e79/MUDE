/* SPDX-License-Identifier: GPL-2.0-only */
#include "test.h"

#include <stdlib.h>

#include "buffer.h"
#include "codec.h"
#include "fault.h"
#include "log.h"
#include "memory.h"
#include "platform_file.h"
#include "platform_time.h"
#include "queue.h"
#include "random.h"
#include "undo.h"
#include "utf8.h"
#include "value.h"

static void t_memory(void)
{
  char *p, *q;
  mem_set_limit(MEM_WORLD, 100);
  p = mem_alloc(MEM_WORLD, 60);
  if (!p) { CHECK(test_sweeping()); return; }
  CHECK(mem_alloc(MEM_WORLD, 41) == NULL);
  CHECK_U(mem_used(MEM_WORLD), 60);
  q = mem_resize(MEM_WORLD, p, 100);
  if (q) p = q; else CHECK(test_sweeping());
  CHECK(mem_resize(MEM_WORLD, p, 101) == NULL);
  CHECK(mem_alloc(MEM_WORLD, SIZE_MAX) == NULL);
  mem_free(p);
  mem_free(NULL);
  CHECK_U(mem_used(MEM_WORLD), 0);
  p = mem_raw_resize(MEM_LUA, NULL, 6, 50);   /* Lua passes a type as the old size */
  if (!p) { CHECK(test_sweeping()); return; }
  CHECK_U(mem_used(MEM_LUA), 50);
  p = mem_raw_resize(MEM_LUA, p, 50, 0);
  CHECK(p == NULL && mem_used(MEM_LUA) == 0);
}

static void t_buffer(void)
{
  buffer b;
  char big[2000];
  buf_init(&b, MEM_GENERAL, 10);
  buf_add_z(&b, "12345");
  buf_add_z(&b, "67890");
  if (test_sweeping() && buf_err(&b) != ERR_OK) { buf_free(&b); return; }
  CHECK(b.len == 10 && buf_err(&b) == ERR_OK);
  buf_add_c(&b, 'x');
  CHECK(buf_err(&b) == ERR_LIMIT && b.len == 10);
  buf_truncate(&b, 0);
  buf_add_c(&b, 'x');                 /* the error sticks */
  CHECK(b.len == 0);
  buf_clear(&b);
  buf_add_z(&b, "abcdef");
  buf_drop_front(&b, 2);
  CHECK_MEM(b.data, b.len, "cdef");
  buf_drop_front(&b, 99);
  CHECK(b.len == 0);
  buf_free(&b);
  buf_init(&b, MEM_GENERAL, 0);
  memset(big, 'z', sizeof big);
  big[1999] = 0;
  buf_addf(&b, "%s", big);            /* cut at 1023, not overrun */
  CHECK(b.len == 1023 || test_sweeping());
  buf_add(&b, NULL, 0);
  CHECK(buf_space(&b, SIZE_MAX) == NULL);
  buf_free(&b);
}

static void t_utf8(void)
{
  static const char *const bad[] = {
    "\xc0\x80", "\xc1\xbf", "\xe0\x80\x80", "\xed\xa0\x80", "\xf0\x80\x80\x80",
    "\xf4\x90\x80\x80", "\xf5\x80\x80\x80", "\x80", "\xe2\x82", "\xff", "\xf0\x9f\x98"
  };
  size_t i;
  uint32_t cp, c;
  char out[4];
  for (i = 0; i < ARRAY_LEN(bad); i++) {
    int ok;
    CHECK(!utf8_valid(bad[i], strlen(bad[i])));
    CHECK(utf8_next(bad[i], strlen(bad[i]), &cp, &ok) == 1 && !ok && cp == UTF8_BAD);
  }
  for (c = 0; c <= 0x10ffff; c += c < 0x3000 ? 1 : 97) {
    size_t n = utf8_put(c, out);
    if (c >= 0xd800 && c <= 0xdfff) continue;
    CHECK(utf8_next(out, n, &cp, NULL) == n && cp == c);
  }
  CHECK(utf8_width('a') == 1 && utf8_width(0x301) == 0 && utf8_width(0x4e2d) == 2);
  CHECK(utf8_width(0x1f600) == 2 && utf8_width(0x2588) == 1);
}

static value sv(const char *z)
{
  str *s = str_new(z, strlen(z));
  return s ? val_str(s) : val_nil();
}

static void t_values(void)
{
  vtable *t = NULL, *u = NULL, *v = NULL;
  str *k = str_new("key", 3);
  value one = val_int(1), nil = val_nil(), big = sv("some text");
  if (!k || big.kind == VAL_NIL) goto done;
  TRY(vtable_with(NULL, k, &one, &t), done);
  CHECK(t->count == 1 && vtable_get(t, "key", 3)->as.i == 1);
  CHECK(vtable_get(t, "ke", 2) == NULL && vtable_get(t, "keys", 4) == NULL && vtable_get(NULL, "a", 1) == NULL);
  TRY(vtable_with(t, k, &big, &u), done);
  CHECK(u->count == 1 && vtable_get(u, "key", 3)->kind == VAL_STR && vtable_get(t, "key", 3)->as.i == 1);
  CHECK(!vtable_same(t, u));
  CHECK_OK(vtable_with(u, k, &nil, &v));
  CHECK(v == NULL && vtable_same(NULL, v));
  CHECK_OK(vtable_with(NULL, k, &nil, &v));
  CHECK(v == NULL);
done:
  vtable_unref(t);
  vtable_unref(u);
  vtable_unref(v);
  str_unref(k);
  val_release(big);
}

static void t_value_equality(void)
{
  value a = val_int(1), b = val_num(1.0), c = val_num(1.5), z = val_num(0.0), nz = val_num(-0.0);
  value nan = val_num(0.0), big = val_int(((int64_t)1 << 53) + 1), bign = val_num(9007199254740992.0);
  value t = val_bool(1), r = val_ref(1), huge = val_num(1e300);
  nan.as.n = nan.as.n / nz.as.n;
  CHECK(val_equal(&a, &b) && val_equal(&b, &a) && !val_same(&a, &b));
  CHECK(!val_equal(&a, &c) && !val_equal(&c, &a));
  CHECK(val_equal(&z, &nz) && !val_same(&z, &nz));
  CHECK(val_same(&nan, &nan));
  CHECK(!val_equal(&nan, &z) && !val_equal(&nan, &a) && !val_equal(&a, &nan));
  CHECK(!val_equal(&big, &bign));
  CHECK(!val_equal(&a, &huge));
  CHECK(!val_equal(&a, &t) && !val_equal(&a, &r) && !val_equal(&t, &r));
}

/* Random tables checked against a plain array. */
static void t_table_model(void)
{
  struct { int used; int64_t v; } model[40];
  vtable *t = NULL;
  str *names[40];
  int i, round;
  memset(model, 0, sizeof model);
  for (i = 0; i < 40; i++) {
    char n[16];
    (void)snprintf(n, sizeof n, "%c%d", (char)('a' + i % 7), i * 37 % 100);
    names[i] = str_new(n, strlen(n));
  }
  for (round = 0; round < 5000; round++) {
    int k = (int)test_below(40);
    value v = test_below(3) ? val_int((int64_t)test_below(5)) : val_nil();
    vtable *n;
    CHECK_OK(vtable_with(t, names[k], &v, &n));
    vtable_unref(t);
    t = n;
    model[k].used = v.kind != VAL_NIL;
    model[k].v = v.as.i;
    for (i = 0; i < 40; i++) {
      const value *g = vtable_get(t, names[i]->data, names[i]->len);
      CHECK((g != NULL) == model[i].used);
      if (g) CHECK(g->as.i == model[i].v);
    }
  }
  vtable_unref(t);
  for (i = 0; i < 40; i++) str_unref(names[i]);
}

static value random_value(unsigned depth)
{
  switch (test_below(depth < 4 ? 7 : 6)) {
    case 0: return val_bool((int)test_below(2));
    case 1: return val_int((int64_t)test_random());
    case 2: return val_num((double)test_random() / 3.0);
    case 3: return val_ref(test_random());
    case 6: {
      size_t n = test_below(6), i;
      vtable *t = vtable_new(n);
      if (!t) return val_nil();
      for (i = 0; i < n; i++) {
        char k[8];
        (void)snprintf(k, sizeof k, "k%d", (int)test_below(50));
        t->e[i].key = test_below(2) ? val_int((int64_t)test_below(100)) : sv(k);
        t->e[i].val = random_value(depth + 1);
      }
      if (vtable_seal(t) != ERR_OK) { vtable_unref(t); return val_int(0); }
      return val_table(t);
    }
    default: {
      char s[20];
      size_t n = test_below(20), i;
      str *x;
      for (i = 0; i < n; i++) s[i] = (char)test_random();
      x = str_new(s, n);
      return x ? val_str(x) : val_nil();
    }
  }
}

/* What value.bytes_max counts (DESIGN.md, section 15), worked out a second time. */
static size_t stored_size(const value *v)
{
  size_t n = 5;
  uint32_t i;
  if (v->kind == VAL_NIL || v->kind == VAL_BOOL) return 1;
  if (v->kind == VAL_STR) return 5 + v->as.s->len;
  if (v->kind != VAL_TABLE) return 9;
  for (i = 0; i < v->as.t->count; i++) n += stored_size(&v->as.t->e[i].key) + stored_size(&v->as.t->e[i].val);
  return n;
}

static void t_codec_round_trip(void)
{
  int i;
  for (i = 0; i < 300; i++) {
    value v = random_value(0), w = val_nil();
    enc e;
    dec d;
    buffer out;
    size_t bytes;
    unsigned depth;
    err r;
    buf_init(&out, MEM_DB, 0);
    enc_init(&e);
    val_measure(&v, &bytes, &depth);
    CHECK_U(bytes, stored_size(&v));
    enc_value(&e, &v);
    r = enc_finish(&e, 7, &out);
    if (r == ERR_OK) {
      CHECK(depth <= 5);
      CHECK(dec_init(&d, out.data, out.len, 8, 8) == ERR_CORRUPT);
      r = dec_init(&d, out.data, out.len, 7, 8);
      if (r == ERR_OK) {
        r = dec_value(&d, &w);
        if (r == ERR_OK) CHECK(val_same(&v, &w) && dec_left(&d) == 0);
        else CHECK(test_sweeping() && r == ERR_NOMEM);
        dec_free(&d);
      } else CHECK(test_sweeping() && r == ERR_NOMEM);
    } else CHECK(test_sweeping());
    val_release(v);
    val_release(w);
    enc_free(&e);
    buf_free(&out);
    if (test_sweeping() && i > 3) break;
  }
}

/* Every truncation and thousands of altered bytes: an error, never a crash. */
static void t_codec_hostile(void)
{
  enc e;
  buffer out;
  dec d;
  size_t i;
  int round;
  value v, w;
  do v = random_value(0); while (v.kind != VAL_TABLE || v.as.t->count < 3 ? (val_release(v), 1) : 0);
  buf_init(&out, MEM_DB, 0);
  enc_init(&e);
  enc_value(&e, &v);
  CHECK_OK(enc_finish(&e, 1, &out));
  for (i = 0; i < out.len; i++) {
    CHECK(dec_init(&d, out.data, i, 1, 8) == ERR_CORRUPT);
    out.data[i] ^= 0x40;
    CHECK(dec_init(&d, out.data, out.len, 1, 8) == ERR_CORRUPT);
    out.data[i] ^= 0x40;
  }
  for (round = 0; round < 20000; round++) {   /* with a checksum that matches */
    char *copy = mem_alloc(MEM_DB, out.len);
    uint32_t crc;
    int k, n = 1 + (int)test_below(4);
    memcpy(copy, out.data, out.len);
    for (k = 0; k < n; k++) copy[12 + test_below(out.len - 12)] = (char)test_random();
    crc = crc32_of(copy + 12, out.len - 12);
    for (k = 0; k < 4; k++) copy[8 + k] = (char)(unsigned char)(crc >> (8 * k));
    w = val_nil();
    if (dec_init(&d, copy, out.len, 1, 8) == ERR_OK) {
      (void)dec_value(&d, &w);
      val_release(w);
      dec_free(&d);
    }
    mem_free(copy);
  }
  val_release(v);
  enc_free(&e);
  buf_free(&out);
  CHECK(crc32_of("123456789", 9) == 0xcbf43926u);
}

static void t_codec_depth(void)
{
  enc e;
  buffer out;
  dec d;
  value w = val_nil();
  int i;
  buf_init(&out, MEM_DB, 0);
  enc_init(&e);
  for (i = 0; i < 100000; i++) {   /* tables inside tables, written by hand */
    buf_add_u8(&e.body, VAL_TABLE);
    buf_add_u32(&e.body, 1);
    buf_add_u8(&e.body, VAL_INT);
    buf_add_u64(&e.body, 1);
  }
  CHECK_OK(enc_finish(&e, 1, &out));
  CHECK_OK(dec_init(&d, out.data, out.len, 1, 8));
  CHECK(dec_value(&d, &w) == ERR_CORRUPT && w.kind == VAL_NIL);
  dec_free(&d);
  enc_free(&e);
  buf_free(&out);
}

/* Undo --------------------------------------------------------------------- */

typedef struct cell { int *at; int old; } cell;
static int commits;
static void put_back(void *ctx, void *p) { cell *c = p; (void)ctx; *c->at = c->old; }
static void count_commit(void *ctx, void *p) { cell *c = p; CHECK(ctx == &commits); CHECK(c->old == commits); commits++; }
static const undo_ops set_ops = { put_back, NULL };
static const undo_ops commit_ops = { NULL, count_commit };

static err set(undo *u, int *at, int v)
{
  cell *c = undo_push(u, &set_ops, sizeof *c);
  if (!c) return ERR_NOMEM;
  c->at = at;
  c->old = *at;
  *at = v;
  return ERR_OK;
}

static void t_undo_nesting(void)
{
  undo u;
  undo_mark a, b;
  int x = 1, y = 1, i;
  if (undo_init(&u, &commits) != ERR_OK) return;
  a = undo_begin(&u);
  if (set(&u, &x, 2) != ERR_OK) CHECK(x == 1 && test_sweeping());
  b = undo_begin(&u);
  for (i = 0; i < 20000; i++) if (set(&u, i & 1 ? &x : &y, 100 + i) != ERR_OK) { CHECK(test_sweeping()); break; }
  undo_rollback(&u, b);
  CHECK((x == 2 || test_sweeping()) && y == 1);
  b = undo_begin(&u);
  (void)set(&u, &y, 5);
  undo_commit(&u, b);
  undo_rollback(&u, a);
  CHECK(x == 1 && y == 1);
  a = undo_begin(&u);
  for (i = 0; i < 5000; i++) {
    cell *c = undo_push(&u, &commit_ops, sizeof *c);
    if (!c) { CHECK(test_sweeping()); break; }
    c->old = i;
  }
  CHECK(commits == 0);
  undo_commit(&u, a);
  CHECK(commits == i && u.depth == 0);
  undo_free(&u);
}

static void t_undo_random(void)
{
  undo u;
  undo_mark marks[12];
  static int cells[64], saved[12][64];
  int depth = 0, i;
  CHECK_OK(undo_init(&u, NULL));
  for (i = 0; i < 200000; i++) {
    uint64_t r = test_below(100);
    if (depth == 0 || (r < 5 && depth < 12)) {
      memcpy(saved[depth], cells, sizeof cells);
      marks[depth++] = undo_begin(&u);
    } else if (r < 8) {
      undo_rollback(&u, marks[--depth]);
      CHECK(memcmp(saved[depth], cells, sizeof cells) == 0);
    } else if (r < 11) undo_commit(&u, marks[--depth]);
    else CHECK_OK(set(&u, &cells[test_below(64)], (int)test_below(1000)));
  }
  if (depth > 0) {                                         /* or the last thing was the commit of everything */
    while (depth > 0) undo_rollback(&u, marks[--depth]);
    CHECK(memcmp(saved[0], cells, sizeof cells) == 0);
  }
  undo_free(&u);
}

static void t_undo_limit(void)
{
  undo u;
  undo_mark m;
  int x = 7, n = 0;
  mem_set_limit(MEM_UNDO, 300000);
  CHECK_OK(undo_init(&u, NULL));
  m = undo_begin(&u);
  while (set(&u, &x, n) == ERR_OK) n++;
  CHECK(n > 1000 && x == n - 1);
  undo_rollback(&u, m);
  CHECK(x == 7);
  undo_free(&u);
}

/* Queue -------------------------------------------------------------------- */

static void drain(void *p)
{
  queue *q = p;
  long *sum = NULL, *item;
  while ((item = queue_pop(q, 0)) != NULL) {
    if (!sum) sum = item; else { *sum += *item; mem_free(item); }
  }
  if (sum) { CHECK(*sum == 5000 * 4999 / 2); mem_free(sum); }
}

static void t_queue_threads(void)
{
  queue q;
  thread t;
  long i;
  CHECK_OK(queue_init(&q, 16));
  CHECK_OK(thread_start(&t, drain, &q));
  for (i = 0; i < 5000; i++) {
    long *item = mem_alloc(MEM_GENERAL, sizeof *item);
    *item = i;
    while (queue_push(&q, item) == ERR_FULL) time_sleep_ms(1);
  }
  queue_close(&q);
  thread_join(&t);
  CHECK(queue_push(&q, &q) == ERR_CLOSED);
  queue_free(&q);
}

static void t_queue_limits(void)
{
  queue q;
  int a, b;
  if (queue_init(&q, 2) != ERR_OK) { CHECK(test_sweeping()); return; }
  CHECK(queue_try_pop(&q) == NULL);
  CHECK(queue_pop(&q, 5) == NULL);
  CHECK_OK(queue_push(&q, &a));
  CHECK_OK(queue_push(&q, &b));
  CHECK(queue_push(&q, &a) == ERR_FULL && queue_count(&q) == 2);
  queue_close(&q);
  CHECK(queue_pop(&q, 0) == &a && queue_pop(&q, 0) == &b && queue_pop(&q, 0) == NULL);
  queue_free(&q);
}

/* Random and log ----------------------------------------------------------- */

static void t_random_range(void)
{
  int seen[6], i;
  memset(seen, 0, sizeof seen);
  random_seed(test_random());
  for (i = 0; i < 6000; i++) {
    int64_t r = random_between(1, 6);
    double u = random_unit();
    CHECK(r >= 1 && r <= 6 && u >= 0 && u < 1);
    seen[r - 1]++;
  }
  for (i = 0; i < 6; i++) CHECK(seen[i] > 700 && seen[i] < 1300);
  CHECK(random_between(5, 5) == 5 && random_between(9, 1) == 9);
  for (i = 0; i < 100; i++) (void)random_between(I64_MIN, I64_MAX);
  for (i = 0; i < 100; i++) CHECK(random_between(-3, -1) < 0);
}

static void t_log(void)
{
  buffer b;
  char path[1100], *data = NULL;
  size_t n;
  int i;
  const char *dir = test_path("logs");
  buf_init(&b, MEM_GENERAL, 0);
  if (log_open(dir, 5000, 2) != ERR_OK) { CHECK(test_sweeping()); goto done; }
  log_context(12, "Ann");
  log_warn("bad line %s", "one\r\n2026-01-01 00:00:00 ERROR forged \x1b[2J\x9b \xc3\xa9");
  log_context(0, NULL);
  log_recent(LOG_SERVER, 10, "", 0, &b);
  if (b.len) {
    b.data[b.len - 1] = 0;
    CHECK(strchr(b.data, '\n') == NULL && strchr(b.data, 27) == NULL);
    CHECK(strstr(b.data, " s=12 a=Ann bad line one\\x0d\\x0a2026") != NULL);
    CHECK(strstr(b.data, "\\x9b \xc3\xa9") != NULL);
  } else CHECK(test_sweeping());
  for (i = 0; i < 300; i++) log_info("filler line %d", i);
  buf_clear(&b);
  log_recent(LOG_SERVER, 2, "line 29", 7, &b);
  if (!test_sweeping()) {
    b.data[b.len - 1] = 0;
    CHECK(strstr(b.data, "line 298\n") != NULL && strstr(b.data, "line 299") != NULL && strstr(b.data, "line 297") == NULL);
    (void)snprintf(path, sizeof path, "%s/server.log.1", dir);
    CHECK_OK(file_read_all(path, 100000, &data, &n));
    CHECK(n <= 5000 && n > 1000);
    (void)snprintf(path, sizeof path, "%s/server.log.3", dir);
    CHECK(!file_exists(path) && log_lost() == 0);
  }
  log_script(LOG_ERROR, "objects/x.lua", 3, "oops", 4);
  buf_clear(&b);
  log_recent(LOG_SCRIPT, 5, "x.lua:3 oops", 12, &b);
  CHECK(b.len > 0 || test_sweeping());
done:
  free(data);
  log_close();
  buf_free(&b);
}

/* The file cannot be opened again when it is time for a new one. Later it can. */
/* Whatever could forge a line or move the cursor is shown as numbers, and everything else as it is. */
static void t_log_escape(void)
{
  buffer in, out, want;
  uint32_t cp;
  unsigned i;
  buf_init(&in, MEM_GENERAL, 0);
  buf_init(&out, MEM_GENERAL, 0);
  buf_init(&want, MEM_GENERAL, 0);
  for (cp = 0; cp < 0x2100; cp++) {
    const int bad = cp < 32 || (cp > 126 && cp < 160) || cp == 0x2028 || cp == 0x2029;
    size_t from = in.len, k;
    buf_add_c(&in, 'a');
    if (cp < 0x80) buf_add_c(&in, (char)cp);
    else if (cp < 0x800) { buf_add_c(&in, (char)(unsigned char)(0xc0 | cp >> 6)); buf_add_c(&in, (char)(unsigned char)(0x80 | (cp & 63))); }
    else { buf_add_c(&in, (char)(unsigned char)(0xe0 | cp >> 12)); buf_add_c(&in, (char)(unsigned char)(0x80 | (cp >> 6 & 63))); buf_add_c(&in, (char)(unsigned char)(0x80 | (cp & 63))); }
    if (!bad) buf_add(&want, in.data + from, in.len - from);
    else { buf_add_c(&want, 'a'); for (k = from + 1; k < in.len; k++) buf_addf(&want, "\\x%02x", (unsigned)(unsigned char)in.data[k]); }
  }
  for (i = 128; i < 256; i++) { buf_add_c(&in, (char)(unsigned char)i); buf_add_c(&in, 'b'); buf_addf(&want, "\\x%02xb", i); }          /* no characters at all */
  log_escape(&out, in.data, in.len);
  for (i = 0; i < out.len && i < want.len && out.data[i] == want.data[i]; i++) continue;
  test_note("the same bytes, of", i, UL(want.len));
  CHECK(out.len == want.len && i == want.len);
  buf_free(&in);
  buf_free(&out);
  buf_free(&want);
}

/* What a file has lost belongs to that file, not to the one that is opened after it. */
static void t_log_again(void)
{
  char *data, path[1100];
  size_t n;
  CHECK_OK(log_open(test_path("first"), 5000, 2));
  fault_arm(FAULT_FILE, 1);
  fault_repeat(1);
  log_info("nobody will read this");
  fault_arm(0, 0);
  log_close();
  CHECK_OK(log_open(test_path("second"), 5000, 2));
  log_info("a fresh file");
  log_close();
  (void)snprintf(path, sizeof path, "%s/server.log", test_path("second"));
  CHECK_OK(file_read_all(path, 100000, &data, &n));
  CHECK(strstr(data, "a fresh file") != NULL && strstr(data, "lines before") == NULL);
  free(data);
}

/* What the file has from before a restart counts, too. */
static void t_log_size(void)
{
  char path[1100];
  int i, k;
  for (i = 0; i < 20; i++) {
    CHECK_OK(log_open(test_path("logs"), 5000, 100));
    for (k = 0; k < 10; k++) log_info("start %d, line %d", i, k);
    log_close();
  }
  for (i = 0; i < 3; i++) {
    (void)snprintf(path, sizeof path, i ? "%s/server.log.%d" : "%s/server.log", test_path("logs"), i);
    CHECK(file_size(path) > 100 && file_size(path) <= 5000);
  }
}

/* A line that just fits still goes into the old file. */
static void t_log_full(void)
{
  char path[2][1100];
  int64_t one;
  unsigned i;
  const unsigned lines = 1 + (unsigned)test_row() / 3;
  const int more = (int)(test_row() % 3) - 1;              /* the limit is a byte short, right, or a byte too much */
  (void)snprintf(path[0], sizeof path[0], "%s/server.log", test_path("logs"));
  (void)snprintf(path[1], sizeof path[1], "%s/server.log.1", test_path("logs"));
  CHECK_OK(log_open(test_path("logs"), 100000, 3));
  log_info("line %u", 0u);
  one = file_size(path[0]);
  CHECK(one > 20);
  log_set_limits((uint64_t)(one * (int64_t)lines + more), 3);
  for (i = 1; i < lines; i++) log_info("line %u", i);
  CHECK(file_exists(path[1]) == (more < 0 && lines > 1));
  if (more >= 0) {
    CHECK(file_size(path[0]) == one * (int64_t)lines);
    log_info("line %u", 9u);
    CHECK(file_exists(path[1]) && file_size(path[1]) == one * (int64_t)lines && file_size(path[0]) == one);
  }
  log_close();
}

static void t_log_breaks(void)
{
  static const int kinds[] = { FAULT_FILE, FAULT_ALLOC, FAULT_FILE | FAULT_ALLOC };
  const size_t row = test_row();
  char path[1100], *data;
  const char *dir = test_path("logs");
  size_t n;
  int i;
  unsigned long said = 0, counted = 0;
  uint64_t before;
  CHECK_OK(log_open(dir, 3000 + row * 97, 200));
  for (i = 0; i < 40; i++) log_info("good line %d", i);
  before = log_lost();
  fault_arm(kinds[row % 3], 1 + row);
  fault_repeat(1 + row % 4);
  for (i = 0; i < 100; i++) log_info("poor line %d", i);
  fault_arm(0, 0);
  counted = (unsigned long)(log_lost() - before);
  time_sleep_ms(1100);                                     /* it tries once a second */
  for (i = 0; i < 40; i++) log_info("last line %d.", i);
  CHECK(log_lost() - before == counted);
  for (i = 0, n = 0; i < 100; i++) {                       /* every line is there once, or is counted */
    size_t k;
    const char *p;
    (void)snprintf(path, sizeof path, i ? "%s/server.log.%d" : "%s/server.log", dir, i);
    if (file_read_all(path, 100000, &data, &k) != ERR_OK) continue;
    for (p = data; (p = strstr(p, "poor line ")) != NULL; p++) n++;
    for (p = data; (p = strstr(p, " lines before this one could not")) != NULL; p++) { const char *q = p; while (q > data && q[-1] >= '0' && q[-1] <= '9') q--; said += strtoul(q, NULL, 10); }
    for (p = data; (p = strstr(p, " line ")) != NULL; p++) { const char *q = p; while (q > data && q[-1] != '\n') q--; CHECK(strncmp(q, "20", 2) == 0); }
    if (strstr(data, "last line 39.")) said += 100000;
    free(data);
  }
  test_note("lost, counted in the file", counted, said);
  CHECK(said / 100000 == 1);
  CHECK(kinds[row % 3] != FAULT_FILE || (said % 100000 == counted && n + counted == 100));
  log_close();
}

const test_case suite_base[] = {
  { "log_breaks", t_log_breaks, T_ROWS(24) },
  { "log_escape", t_log_escape, T_PLAIN },
  { "log_again", t_log_again, T_PLAIN },
  { "log_size", t_log_size, T_PLAIN },
  { "log_full", t_log_full, T_ROWS(15) },
  { "memory", t_memory, T_SWEEP },
  { "buffer", t_buffer, T_SWEEP },
  { "utf8", t_utf8, T_PLAIN },
  { "values", t_values, T_SWEEP },
  { "value_equality", t_value_equality, T_PLAIN },
  { "table_model", t_table_model, T_PLAIN },
  { "codec_round_trip", t_codec_round_trip, T_SWEEP },
  { "codec_hostile", t_codec_hostile, T_PLAIN },
  { "codec_depth", t_codec_depth, T_PLAIN },
  { "undo_nesting", t_undo_nesting, T_SWEEP },
  { "undo_random", t_undo_random, T_PLAIN },
  { "undo_limit", t_undo_limit, T_PLAIN },
  { "queue_threads", t_queue_threads, T_PLAIN },
  { "queue_limits", t_queue_limits, T_SWEEP },
  { "random_range", t_random_range, T_PLAIN },
  { "log", t_log, T_SWEEP },
  { NULL, NULL, 0 }
};
