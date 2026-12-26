/* SPDX-License-Identifier: GPL-2.0-only */
/* The server itself: its state, backups, settings, maintenance, the countdown. */
#include <stdio.h>
#include <string.h>

#include "admin_int.h"
#include "log.h"
#include "platform_file.h"
#include "platform_time.h"

#define DAY 86400
#define BACKUP_AGAIN_SEC 3600          /* after a failure */
#define SETTLED_MS 60000u              /* nothing by itself right after the start */
#define MINUTE_MS 60000u

/* Backups ------------------------------------------------------------------ */

#define BACKUP_NAME "mud-%04d%02d%02d-%02d%02d%02d.db"
#define BACKUP_NAME_LEN 22u

static void backup_dir(const admin *a, char out[PATH_TEXT_MAX]) { config_path(a->cfg, a->cfg->var_dir, "backups", out, PATH_TEXT_MAX); }

/* Seconds since 1970 for a date in UTC. */
static int64_t date_sec(int year, int month, int day, int hour, int minute, int second)
{
  int64_t y = month <= 2 ? year - 1 : year, era = y / 400, yoe = y - era * 400;
  int64_t doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return (era * 146097 + doe - 719468) * DAY + hour * 3600 + minute * 60 + second;
}

/* 0 when it is not the name of a backup. */
static int64_t backup_date(const char *name)
{
  int v[6], i;
  static const int at[6] = { 4, 8, 10, 13, 15, 17 }, len[6] = { 4, 2, 2, 2, 2, 2 };
  if (strlen(name) != BACKUP_NAME_LEN || strncmp(name, "mud-", 4) != 0 || name[12] != '-' || strcmp(name + 19, ".db") != 0) return 0;
  for (i = 0; i < 6; i++) {
    int k;
    v[i] = 0;
    for (k = 0; k < len[i]; k++) { char c = name[at[i] + k]; if (c < '0' || c > '9') return 0; v[i] = v[i] * 10 + (c - '0'); }
  }
  if (v[0] < 1970 || v[1] < 1 || v[1] > 12 || v[2] < 1 || v[2] > 31) return 0;
  return date_sec(v[0], v[1], v[2], v[3], v[4], v[5]);
}

/* made is the date of the one that was just made. Those that seem to be newer
 * come from a clock that was wrong: they go before the oldest, or no new one
 * would last. */
typedef struct backups { const char *dir; unsigned count, later, drop, drop_later; int64_t made, newest; buffer *rows; } backups;

static err see_backup(void *ctx, const char *name)
{
  backups *b = ctx;
  char path[PATH_TEXT_MAX * 2];
  int64_t date = backup_date(name);
  if (!date) return ERR_OK;
  b->count++;
  if (date > b->newest) b->newest = date;
  (void)snprintf(path, sizeof path, "%s/%s", b->dir, name);
  if (b->made && date > b->made) {
    b->later++;
    if (b->drop_later > 0) { b->drop_later--; return file_remove(path); }
    return ERR_OK;
  }
  if (b->drop > 0) { b->drop--; return file_remove(path); }           /* the oldest come first */
  if (b->rows) {
    char when[TIME_TEXT_MAX];
    time_format(date, when);
    buf_addf(b->rows, "%s\t%s\t%ld KB\n", name, when, (long)(file_size(path) / 1024));
  }
  return ERR_OK;
}

static err drop_part(void *ctx, const char *name)
{
  char path[PATH_TEXT_MAX * 2];
  (void)snprintf(path, sizeof path, "%s/%s", (const char *)ctx, name);
  return file_remove(path);
}

static err look_at_backups(const char *dir, backups *b)
{
  err e = dir_each(dir, ".db", see_backup, b);
  return e == ERR_NOT_FOUND ? ERR_OK : e;
}

void backup_look(admin *a)
{
  char dir[PATH_TEXT_MAX];
  backups b;
  memset(&b, 0, sizeof b);
  backup_dir(a, dir);
  b.dir = dir;
  if (look_at_backups(dir, &b) == ERR_OK) a->backup_at = b.newest;
}

/* On the loader thread. ops holds the directory, tag how many to keep. */
static err make_backup(db_job *j, db_conn *c)
{
  const char *dir = j->ops.data;
  char path[PATH_TEXT_MAX * 2];
  wall_date d;
  backups b;
  err e = dir_make(dir);
  if (e != ERR_OK) { buf_addf(&j->report, "cannot make the directory for backups: %s\n", err_text(e)); return e; }
  (void)dir_each(dir, ".part", drop_part, j->ops.data);
  time_utc(time_wall_sec(), &d);
  (void)snprintf(path, sizeof path, "%s/" BACKUP_NAME, dir, d.year, d.month, d.day, d.hour, d.minute, d.second);
  e = db_backup(c, path, &j->report);
  if (e != ERR_OK) return e;
  buf_addf(&j->report, "%s, %ld KB, checked", strrchr(path, '/') + 1, (long)(file_size(path) / 1024));
  memset(&b, 0, sizeof b);
  b.dir = dir;
  b.made = backup_date(strrchr(path, '/') + 1);
  if (look_at_backups(dir, &b) == ERR_OK && b.count > j->tag) {
    unsigned drop = b.count - (unsigned)j->tag;
    b.drop_later = drop < b.later ? drop : b.later;
    b.drop = drop - b.drop_later;
    (void)look_at_backups(dir, &b);                       /* the backup is good, whatever happens to the old ones */
  }
  return ERR_OK;
}

static void backup_over(admin *a, op *o, err e, const buffer *report)
{
  int n = (int)(report->len < 180 ? report->len : 180);
  const char *text = report->data ? report->data : "";
  a->backing_up = 0;
  a->backup_op = NULL;
  if (e == ERR_OK) {
    a->backup_at = time_wall_sec();
    a->backup_failed[0] = 0;
    log_info("backup: %.*s", n, text);
    if (o) (void)op_say(o, e, "The backup is ready: %.*s.", n, text);
  } else {
    while (n > 0 && text[n - 1] == '\n') n--;
    (void)snprintf(a->backup_failed, sizeof a->backup_failed, "%.*s", n, n ? text : err_text(e));
    if (n == 0) strcpy(a->backup_failed, err_text(e));
    log_error("the backup failed: %s", a->backup_failed);
    if (o) (void)op_say(o, e, "The backup failed: %s", a->backup_failed);
    else { char line[260]; (void)snprintf(line, sizeof line, "The daily backup failed: %s", a->backup_failed); admin_trouble(a, line); }
  }
  if (o) op_end(o, e);
}

static int backup_done(void *ctx, db_job *j)
{
  admin *a = ctx;
  backup_over(a, a->backup_op, buf_err(&j->report) != ERR_OK ? ERR_NOMEM : j->result, &j->report);
  return 0;
}

void backup_start(admin *a, op *o)
{
  char dir[PATH_TEXT_MAX];
  db_job *j = db_job_new(backup_done, a, (uint64_t)a->cfg->v[CFG_DB_BACKUP_KEEP]);
  buffer none;
  err e = j ? ERR_OK : ERR_NOMEM;
  a->backup_tried = time_wall_sec();
  a->backing_up = 1;
  if (e == ERR_OK) {
    a->backup_op = o;
    backup_dir(a, dir);
    buf_add(&j->ops, dir, strlen(dir) + 1);
    j->work = make_backup;
    e = db_send_loader(a->d, j);
  }
  if (e == ERR_OK) return;
  db_job_free(j);
  buf_init(&none, MEM_GENERAL, 0);
  backup_over(a, o, e, &none);
}

static err can_back_up(op *o) { return o->a->backing_up ? op_say(o, ERR_BUSY, "A backup is being made already.") : ERR_OK; }

static void run_backup(op *o)
{
  session *s = op_session(o);
  if (s) session_tell_z(s, "The backup has begun.");
  backup_start(o->a, o);
}

static void list_backups(op *o)
{
  char dir[PATH_TEXT_MAX];
  buffer rows;
  backups b;
  err e;
  memset(&b, 0, sizeof b);
  buf_init(&rows, MEM_GENERAL, 0);
  backup_dir(o->a, dir);
  b.dir = dir;
  b.rows = &rows;
  e = look_at_backups(dir, &b);
  if (e == ERR_OK && b.count == 0) (void)op_say(o, e, "There are no backups yet.");
  else if (e == ERR_OK) {
    add_table(o, "File\tMade (UTC)\tSize", rows.data, rows.len);
    (void)op_say(o, e, "They are in %.900s.", dir);
  }
  buf_free(&rows);
  op_end(o, e);
}

/* State -------------------------------------------------------------------- */

static void add_since(buffer *out, int64_t at)
{
  char when[TIME_TEXT_MAX];
  int64_t now = time_wall_sec();
  if (!at) { buf_add_z(out, "never"); return; }
  time_format(at, when);
  buf_addf(out, "%s UTC, ", when);
  add_age(out, at < now ? (uint64_t)(now - at) : 0);
  buf_add_z(out, " ago");
}

static void run_status(op *o)
{
  const admin *a = o->a;
  uint64_t now = time_mono_ms();
  size_t waiting, ready;
  buffer b;
  buf_init(&b, MEM_GENERAL, 0);
#ifdef BUILD_DEBUG
  buf_addf(&b, "Program\tversion " MUD_VERSION ", built %s, debug\n", __DATE__);
#else
  buf_addf(&b, "Program\tversion " MUD_VERSION ", built %s, release\n", __DATE__);
#endif
  buf_add_z(&b, "Running for\t");
  add_age(&b, time_since(now, a->started_ms) / 1000u);
  buf_addf(&b, "\nConnected\t%lu, signed in %d\n", UL(a->net->count), people_online(a));
  buf_add_z(&b, "Last save\t");
  if (a->st->stored_at) add_since(&b, a->st->stored_at); else buf_add_z(&b, "none since the start");
  if (a->st->failed) buf_add_z(&b, " {bold red}saving fails, see @log server{/}");
  buf_add_z(&b, "\nLast backup\t");
  if (a->backing_up) buf_add_z(&b, "being made now"); else add_since(&b, a->backup_at);
  if (a->backup_failed[0]) { buf_add_z(&b, " {bold red}the last try failed: "); add_escaped(&b, a->backup_failed, strlen(a->backup_failed)); buf_add_z(&b, "{/}"); }
  buf_addf(&b, "\nMaintenance\t%s\n", a->sn->closed ? "{yellow}on: only admins can sign in{/}" : "off");
  if (a->stopping) { buf_addf(&b, "Countdown\t{yellow}%s in ", a->stop_code ? "restart" : "shutdown"); add_age(&b, a->stop_ms > now ? (a->stop_ms - now) / 1000u : 0); buf_add_z(&b, "{/}\n"); }
  script_task_counts(a->scripts, &waiting, &ready);
  buf_addf(&b, "Scripts\t%lu loaded, %lu errors since the start\n", UL(script_count(a->scripts)), UL(script_error_count(a->scripts)));
  add_table(o, NULL, b.data, b.len);
  buf_free(&b);
  op_end(o, ERR_OK);
}

static void add_memory(op *o)
{
  buffer b;
  int i;
  buf_init(&b, MEM_GENERAL, 0);
  for (i = 0; i < MEM_AREAS; i++) {
    buf_addf(&b, "%s\t%lu\t%lu\t", mem_area_name((mem_area)i), UL(mem_used((mem_area)i) / 1024), UL(mem_peak((mem_area)i) / 1024));
    if (mem_limit((mem_area)i)) buf_addf(&b, "%lu\n", UL(mem_limit((mem_area)i) / 1024)); else buf_add_z(&b, "none\n");
  }
  add_table(o, "Memory in KB\tNow\tMost\tLimit", b.data, b.len);
  buf_free(&b);
  (void)op_say(o, ERR_OK, "World: %lu chunks, %lu containers, %lu references, %lu objects, %lu characters.", UL(o->a->w->chunks.count), UL(o->a->w->containers.count),
               UL(o->a->w->refs.count), UL(o->a->w->objects.count), UL(o->a->w->pcs.count));
}

static void add_time(op *o)
{
  const admin *a = o->a;
  unsigned char used[SLOW_KEPT];
  buffer b;
  size_t i, k;
  int last = a->last_rounds > 0;
  uint64_t rounds = last ? a->last_rounds : a->rounds, us = last ? a->last_us : a->round_us;
  (void)op_say(o, ERR_OK, "Main loop, %s: %lu rounds, %lu us each on average, %lu us the longest.", last ? "in the last full minute" : "since the start", UL(rounds),
               UL(rounds ? us / rounds : 0), UL(last ? a->last_max : a->round_max));
  buf_init(&b, MEM_GENERAL, 0);
  memset(used, 0, sizeof used);
  for (k = 0; k < SLOW_KEPT; k++) {
    size_t best = SLOW_KEPT;
    char when[TIME_TEXT_MAX];
    for (i = 0; i < SLOW_KEPT; i++) if (!used[i] && a->slow[i].us && (best == SLOW_KEPT || a->slow[i].us > a->slow[best].us)) best = i;
    if (best == SLOW_KEPT) break;
    used[best] = 1;
    time_format(a->slow[best].at, when);
    buf_addf(&b, "%s\t%s\t%lu\t%s\n", a->slow[best].what, a->slow[best].who, UL(a->slow[best].us), when);
  }
  add_table(o, "Slowest commands\tWho\tMicroseconds\tWhen (UTC)", b.data, b.len);
  buf_free(&b);
}

static void add_db(op *o)
{
  const store *s = o->a->st;
  buffer b;
  buf_init(&b, MEM_GENERAL, 0);
  buf_addf(&b, "Batches saved\t%lu, failed %lu\n", UL(s->batches), UL(s->failures));
  buf_addf(&b, "Last batch\ttook %lu ms\n", UL(s->took_ms));
  buf_addf(&b, "Waiting to be saved\t%s\n", s->failed ? "{bold red}a batch that failed{/}" : s->in_flight ? "a batch is on its way" : store_is_dirty(s) ? "yes" : "nothing");
  buf_addf(&b, "Jobs for the database\t%lu\n", UL(db_on_its_way(o->a->d)));
  add_table(o, NULL, b.data, b.len);
  buf_free(&b);
}

static void add_scripts(op *o)
{
  const script *s = o->a->scripts;
  size_t i, k, n = script_count(s), waiting, ready;
  uint64_t below = (uint64_t)-1;
  buffer b;
  script_task_counts(s, &waiting, &ready);
  (void)op_say(o, ERR_OK, "%lu scripts, %lu errors since the start, %lu commands and tasks waiting.", UL(n), UL(script_error_count(s)), UL(waiting));
  buf_init(&b, MEM_GENERAL, 0);
  for (k = 0; k < 10; k++) {                              /* those that used most time */
    script_info best, x;
    int found = 0;
    for (i = 0; i < n; i++) {
      script_info_at(s, i, &x);
      if (x.used_us && x.used_us < below && (!found || x.used_us > best.used_us)) { best = x; found = 1; }
    }
    if (!found) break;
    below = best.used_us;
    buf_addf(&b, "%s\t%lu\t%lu\t%lu\t%lu\n", best.path, UL(best.runs), UL(best.used_us / 1000), UL(best.runs ? best.used_us / best.runs : 0), UL(best.errors));
  }
  add_table(o, "Script\tRuns\tms in all\tus each\tErrors", b.data, b.len);
  buf_free(&b);
}

static err prepare_stats(op *o)
{
  if (o->words == 0 || word_is(o, 0, "memory") || word_is(o, 0, "time") || word_is(o, 0, "db") || word_is(o, 0, "scripts")) return ERR_OK;
  return op_say(o, ERR_ARG, "Usage: @stats [memory|time|db|scripts]");
}

static void run_stats(op *o)
{
  static void (*const parts[])(op *) = { add_memory, add_time, add_db, add_scripts };
  static const char *const names[] = { "memory", "time", "db", "scripts" };
  size_t i;
  for (i = 0; i < ARRAY_LEN(parts); i++) {
    if (o->words && !word_is(o, 0, names[i])) continue;
    if (o->out.len) buf_add_c(&o->out, '\n');
    parts[i](o);
  }
  op_end(o, ERR_OK);
}

static void saved(op *o) { (void)op_say(o, ERR_OK, "Everything is saved."); op_end(o, ERR_OK); }

static void run_save(op *o)
{
  if (op_store_fails(o)) return;
  o->after = saved;
  op_ride(o, NULL, 0);
}

static err check_db(db_job *j, db_conn *c)
{
  return admin_check(c, &j->report);
}

static void checked_db(op *o)
{
  if (o->read == ERR_OK) (void)op_say(o, ERR_OK, "The database is good.");
  else (void)op_say(o, o->read, "The database has problems: %s.", err_text(o->read));
  op_end(o, o->read);
}

static void run_check(op *o) { op_load(o, check_db, checked_db); }

/* Settings ----------------------------------------------------------------- */

static err find_key(op *o, config_id *id)
{
  *id = config_find(o->word[0].p, o->word[0].n);
  return *id < CFG_COUNT ? ERR_OK : op_say(o, ERR_ARG, "There is no such setting. @config list shows all of them.");
}

static void list_config(op *o)
{
  buffer b;
  int i;
  buf_init(&b, MEM_GENERAL, 0);
  for (i = 0; i < CFG_COUNT; i++) {
    const char *name = config_name((config_id)i);
    if (o->words && (strlen(name) < o->word[0].n || strncmp(name, o->word[0].p, o->word[0].n) != 0)) continue;
    buf_addf(&b, "%s\t", name);
    config_show(o->a->cfg, (config_id)i, &b);
    buf_add_c(&b, '\t');
    config_show_default((config_id)i, &b);
    buf_addf(&b, "\t%s\n", config_needs_restart((config_id)i) ? "restart" : "");
  }
  if (b.len) add_table(o, "Setting\tNow\tDefault\tChange needs", b.data, b.len); else (void)op_say(o, ERR_OK, "No setting begins with that.");
  buf_free(&b);
  op_end(o, ERR_OK);
}

static void get_config(op *o)
{
  config_id id;
  if (find_key(o, &id) != ERR_OK) { op_end(o, ERR_ARG); return; }
  buf_addf(&o->out, "%s = ", config_name(id));
  config_show(o->a->cfg, id, &o->out);
  buf_addf(&o->out, "\n%s.\nDefault: ", config_meaning(id));
  config_show_default(id, &o->out);
  buf_add_z(&o->out, ". Allowed: ");
  config_show_range(id, &o->out);
  buf_add_z(&o->out, config_needs_restart(id) ? ". A change needs a restart.\n" : ".\n");
  op_end(o, ERR_OK);
}

static void add_change(buffer *out, const config *from, const config *to, config_id id)
{
  if (out->len) buf_add_c(out, '\n');
  buf_addf(out, "%s: ", config_name(id));
  config_show(from, id, out);
  buf_add_z(out, " becomes ");
  config_show(to, id, out);
}

static err prepare_set(op *o)
{
  config_id id;
  err e = find_key(o, &id);
  if (e != ERR_OK) return e;
  if (config_needs_restart(id)) return op_say(o, ERR_ARG, "%s cannot change while the server runs. Change it in the configuration file, then use @restart.", config_name(id));
  o->changed = *o->a->cfg;
  if (config_set(&o->changed, id, o->word[1].p, o->word[1].n, &o->out) != ERR_OK) return ERR_ARG;
  add_change(&o->effect, o->a->cfg, &o->changed, id);
  buf_add_z(&o->effect, " until the next reload or restart.");
  return ERR_OK;
}

static int same_setting(const config *a, const config *b, config_id id)
{
  buffer x, y;
  int same;
  buf_init(&x, MEM_GENERAL, 0);
  buf_init(&y, MEM_GENERAL, 0);
  config_show(a, id, &x);
  config_show(b, id, &y);
  same = x.len == y.len && (x.len == 0 || memcmp(x.data, y.data, x.len) == 0);
  buf_free(&x);
  buf_free(&y);
  return same;
}

static err prepare_reload(op *o)
{
  config fresh;
  int i;
  if (!o->a->cfg->path[0]) return op_say(o, ERR_NOT_FOUND, "The server was started without a configuration file.");
  config_defaults(&fresh);
  if (config_read_file(&fresh, o->a->cfg->path, &o->out) != ERR_OK) return op_say(o, ERR_SCRIPT, "Nothing was changed.");
  o->changed = *o->a->cfg;
  for (i = 0; i < CFG_COUNT; i++) {
    config_id id = (config_id)i;
    if (same_setting(o->a->cfg, &fresh, id)) continue;
    if (config_needs_restart(id)) { (void)op_say(o, ERR_OK, "{yellow}%s is another in the file, which needs a restart.{/}", config_name(id)); continue; }
    o->changed.v[i] = fresh.v[i];
    add_change(&o->effect, o->a->cfg, &fresh, id);
  }
  if (o->effect.len == 0) buf_add_z(&o->effect, "Nothing changes.");
  return ERR_OK;
}

static void run_set(op *o)
{
  admin *a = o->a;
  link *l;
  *a->cfg = o->changed;
  log_set_limits((uint64_t)a->cfg->v[CFG_LOG_BYTES_MAX], (unsigned)a->cfg->v[CFG_LOG_KEEP]);
  for (l = a->sn->live.next; l != &a->sn->live; l = l->next) { account *acc = LINK_OWNER(account, all, l); signin_level(a->sn, acc, acc->level); }
  op_end(o, ERR_OK);
}

/* What everybody is told --------------------------------------------------- */

static db_job *setting_job(op *o, const char *key, const char *p, size_t n)
{
  db_job *j = op_job(o);
  if (!j) return NULL;
  db_put(j, p ? WRITE_SETTING_PUT : WRITE_SETTING_DELETE);
  db_put_text(j, key, strlen(key));
  if (p) db_put_text(j, p, n);
  return j;
}

/* \n in what was typed begins a new line. */
static void take_text(char out[MOTD_MAX + 1], const char *p, size_t n)
{
  size_t i, k = 0;
  for (i = 0; i < n && k < MOTD_MAX; i++) {
    if (p[i] == '\\' && i + 1 < n && p[i + 1] == 'n') { out[k++] = '\n'; i++; } else out[k++] = p[i];
  }
  out[k] = 0;
}

static err text_fits(op *o)
{
  return o->words == 0 || o->word[0].n <= MOTD_MAX ? ERR_OK : op_say(o, ERR_ARG, "That is too long.");
}

static err prepare_close(op *o)
{
  err e = text_fits(o);
  if (e != ERR_OK) return e;
  buf_add_z(&o->effect, "From now on only admins can sign in, and nobody can make an account. Those who play go on playing.");
  return ERR_OK;
}

static err prepare_open(op *o) { buf_add_z(&o->effect, "Everybody can sign in again."); return ERR_OK; }

static void closed(op *o)
{
  signin *sn = o->a->sn;
  sn->closed = 1;
  if (o->words) take_text(sn->closed_text, o->word[0].p, o->word[0].n); else sn->closed_text[0] = 0;
  log_warn("%s turned maintenance on", o->who);
  op_end(o, ERR_OK);
}

static void opened(op *o)
{
  o->a->sn->closed = 0;
  o->a->sn->closed_text[0] = 0;
  log_info("%s turned maintenance off", o->who);
  op_end(o, ERR_OK);
}

static void run_close(op *o)
{
  char text[MOTD_MAX + 1];
  db_job *j;
  take_text(text, o->words ? o->word[0].p : "", o->words ? o->word[0].n : 0);
  j = setting_job(o, "maintenance", text, strlen(text));
  if (j) op_commit(o, j, 1, closed);
}

static void run_open(op *o)
{
  db_job *j = setting_job(o, "maintenance", NULL, 0);
  if (j) op_commit(o, j, 1, opened);
}

static void show_motd(op *o)
{
  const char *motd = o->a->sn->motd;
  buf_add_z(&o->out, motd[0] ? motd : "There is no message of the day.");
  op_end(o, ERR_OK);
}

static void motd_set(op *o)
{
  if (o->words) take_text(o->a->sn->motd, o->word[0].p, o->word[0].n); else o->a->sn->motd[0] = 0;
  (void)op_say(o, ERR_OK, o->words ? "Everybody who signs in sees:" : "The message of the day is gone.");
  if (o->words) buf_add_z(&o->out, o->a->sn->motd);
  op_end(o, ERR_OK);
}

static void run_motd(op *o)
{
  char text[MOTD_MAX + 1];
  db_job *j;
  take_text(text, o->words ? o->word[0].p : "", o->words ? o->word[0].n : 0);
  j = setting_job(o, "motd", o->words ? text : NULL, strlen(text));
  if (j) op_commit(o, j, 1, motd_set);
}

/* The countdown ------------------------------------------------------------ */

static void say_countdown(admin *a, unsigned long sec)
{
  char line[400], when[40];
  if (sec == 0) strcpy(when, "now");
  else if (sec < 120) (void)snprintf(when, sizeof when, "in %lu seconds", sec);
  else (void)snprintf(when, sizeof when, "in %lu minutes", (sec + 30) / 60);
  (void)snprintf(line, sizeof line, "{bold yellow}[Server]{/} The server %s %s.%s%s", a->stop_code ? "restarts" : "stops", when, a->stop_why[0] ? " " : "", a->stop_why);
  a->told_sec = sec;
  tell_all(a, line, strlen(line));
}

static void countdown(admin *a, uint64_t now)
{
  static const unsigned long marks[] = { 10, 30, 60, 120, 300, 600, 900, 1800, 3600 };
  unsigned long left = a->stop_ms > now ? UL((a->stop_ms - now + 999) / 1000) : 0;
  size_t i;
  if (left == 0) {
    say_countdown(a, 0);
    log_warn("the countdown is over");
    a->stopping = 0;
    a->stop(a->ctx, a->stop_code);
    return;
  }
  for (i = 0; i < ARRAY_LEN(marks) && marks[i] < a->told_sec; i++) if (left <= marks[i]) { say_countdown(a, left); return; }
}

static err prepare_stop(op *o)
{
  int restart = strcmp(o->cmd->noun, "restart") == 0;
  err e = word_number(o, 0, 0, 1440, &o->number);
  if (e != ERR_OK) return e;
  (void)op_say(o, ERR_OK, "%d %s signed in.", people_online(o->a), people_online(o->a) == 1 ? "person is" : "people are");
  if (o->a->stopping) (void)op_say(o, ERR_OK, "This replaces the countdown that is running.");
  if (o->number) buf_addf(&o->effect, "The server %s in %ld minute%s. Everybody is warned, and everything is saved first.", restart ? "restarts" : "stops", (long)o->number, o->number == 1 ? "" : "s");
  else buf_addf(&o->effect, "The server %s at once. Everything is saved first.", restart ? "restarts" : "stops");
  return ERR_OK;
}

static void run_stop(op *o)
{
  admin *a = o->a;
  a->stopping = 1;
  a->stop_code = strcmp(o->cmd->noun, "restart") == 0 ? RESTART_CODE : 0;
  a->stop_ms = time_mono_ms() + (uint64_t)o->number * 60000u;
  a->stop_why[0] = 0;
  if (o->words > 1) (void)snprintf(a->stop_why, sizeof a->stop_why, "%.*s", (int)(o->word[1].n < 190 ? o->word[1].n : 190), o->word[1].p);
  log_warn("%s starts a countdown: %s in %ld min", o->who, a->stop_code ? "restart" : "shutdown", (long)o->number);
  if (o->number) say_countdown(a, UL(o->number) * 60);
  op_end(o, ERR_OK);
}

static err prepare_cancel(op *o)
{
  int restart = strcmp(o->cmd->noun, "restart") == 0;
  if (o->a->stopping && (o->a->stop_code != 0) == restart) return ERR_OK;
  return op_say(o, ERR_NOT_FOUND, "There is no countdown to a %s.", restart ? "restart" : "shutdown");
}

static void run_cancel(op *o)
{
  static const char text[] = "{bold yellow}[Server]{/} The countdown is cancelled. The server goes on running.";
  o->a->stopping = 0;
  log_warn("%s cancelled the countdown", o->who);
  tell_all(o->a, text, sizeof text - 1);
  op_end(o, ERR_OK);
}

/* What happens by itself --------------------------------------------------- */

void server_tick(admin *a, uint64_t now)
{
  int64_t wall = time_wall_sec();
  if (a->stopping) countdown(a, now);
  if (time_since(now, a->minute_ms) >= MINUTE_MS) {
    a->minute_ms = now;
    a->last_rounds = a->rounds;
    a->last_us = a->round_us;
    a->last_max = a->round_max;
    a->rounds = a->round_us = a->round_max = 0;
  }
  if (a->backing_up || time_since(now, a->started_ms) < SETTLED_MS) return;
  /* A date in the future comes from a clock that was wrong. */
  if ((a->backup_at > wall || wall - a->backup_at >= DAY) && (a->backup_tried > wall || wall - a->backup_tried >= BACKUP_AGAIN_SEC)) backup_start(a, NULL);
}

const admin_command server_commands[] = {
  { "status", NULL, A_VIEW, 0, 0, "", "How the server is doing.", NULL, NULL, run_status },
  { "stats", NULL, A_VIEW, 0, 1, "[memory|time|db|scripts]", "Numbers about memory, time, saving and scripts.", "@stats time", prepare_stats, run_stats },
  { "save", NULL, A_ANYWAY, 0, 0, "", "Saves now, and says when it is done.", NULL, NULL, run_save },
  { "backup", "now", A_LONG | A_ANYWAY, 0, 0, "", "Makes a backup and checks it.", NULL, can_back_up, run_backup },
  { "backup", "list", A_VIEW, 0, 0, "", "Shows the backups.", NULL, NULL, list_backups },
  { "db", "check", A_VIEW | A_LONG, 0, 0, "", "Checks everything that is stored.", NULL, NULL, run_check },
  { "config", "list", A_VIEW, 0, 1, "[prefix]", "The settings and their defaults.", "@config list rate.", NULL, list_config },
  { "config", "get", A_VIEW, 1, 1, "<key>", "One setting, and what it means.", "@config get db.save_ms", NULL, get_config },
  { "config", "set", A_ASK | A_ANYWAY, 2, 2, "<key> <value>", "Changes a setting until the next reload or restart.", "@config set rate.cmd_per_sec 6", prepare_set, run_set },
  { "config", "reload", A_ASK | A_ANYWAY, 0, 0, "", "Reads the configuration file again.", NULL, prepare_reload, run_set },
  { "maintenance", "on", A_ASK | A_REST, 0, 1, "[message]", "Lets only admins sign in.", "@maintenance on Back at eight.", prepare_close, run_close },
  { "maintenance", "off", A_ASK, 0, 0, "", "Lets everybody sign in.", NULL, prepare_open, run_open },
  { "motd", "show", A_VIEW, 0, 0, "", "The message everybody sees at sign-in.", NULL, NULL, show_motd },
  { "motd", "set", A_REST, 1, 1, "<text>", "Changes it. \\n begins a new line; colors work.", "@motd set {bold}Market day!{/}\\nCome to the harbor.", text_fits, run_motd },
  { "motd", "clear", 0, 0, 0, "", "Removes it.", NULL, NULL, run_motd },
  { "shutdown", NULL, A_ASK | A_PASS | A_REST | A_ANYWAY, 1, 2, "<minutes> [reason]", "Warns everybody, counts down, saves and stops.", "@shutdown 10 New hardware.", prepare_stop, run_stop },
  { "shutdown", "cancel", A_ANYWAY, 0, 0, "", "Stops the countdown.", NULL, prepare_cancel, run_cancel },
  { "restart", NULL, A_ASK | A_PASS | A_REST | A_ANYWAY, 1, 2, "<minutes> [reason]", "The same, but the server comes back.", "@restart 5 A new version.", prepare_stop, run_stop },
  { "restart", "cancel", A_ANYWAY, 0, 0, "", "Stops the countdown.", NULL, prepare_cancel, run_cancel },
  { NULL, NULL, 0, 0, 0, NULL, NULL, NULL, NULL, NULL }
};
