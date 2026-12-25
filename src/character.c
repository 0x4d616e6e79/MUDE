#include "character.h"

#include <string.h>

#include "log.h"

character *character_of(pc *p) { return (character *)(void *)p; }

static void forget(character *c)
{
  link_remove(&c->p.dirty);
  link_remove(&c->p.all);
  str_unref(c->p.name);
  mem_free(c);
}

typedef struct making { world *w; const character_plan *plan; character *c; } making;

static err make(void *ctx)
{
  making *m = ctx;
  const character_plan *plan = m->plan;
  pc *p = &m->c->p;
  uint32_t i;
  err e = container_new(m->w, CONT_CHARACTER, &p->body);
  if (e != ERR_OK) return e;
  p->body->version = plan->version;
  p->by_id.id = p->body->by_id.id;
  m->w->actor = p->by_id.id;                              /* it is the one who enters */
  /* In the world first: the handlers of what it carries may ask where it is. */
  e = pc_enter(m->w, p, &plan->start);
  for (i = 0; i < plan->supply_count && e == ERR_OK; i++) {
    const supply *s = &plan->supplies[i];
    object *o = object_find(m->w, s->object->data, s->object->len);
    ref *r;
    if (!o || !o->has_def) return ERR_NOT_FOUND;
    e = ref_create(m->w, p->body, o, s->mods, s->count, &r);
  }
  return e;
}

err character_make(world *w, const character_plan *plan, character **out)
{
  making m;
  err e;
  *out = NULL;
  if (world_find_pc(w, plan->name->data, plan->name->len)) return ERR_EXISTS;
  m.w = w;
  m.plan = plan;
  m.c = mem_zalloc(MEM_WORLD, sizeof *m.c);
  if (!m.c) return ERR_NOMEM;
  m.c->p.name = str_ref(plan->name);
  m.c->p.account_id = plan->account_id;
  m.c->p.level = plan->level;
  m.c->p.user = plan->user;
  e = world_command(w, 0, 0, make, &m);
  if (e != ERR_OK) { forget(m.c); return e; }
  *out = m.c;
  return ERR_OK;
}

typedef struct leaving { world *w; pc *p; } leaving;
static err leave(void *ctx) { leaving *l = ctx; return pc_leave(l->w, l->p); }

void character_leave(world *w, character *c)
{
  container *body = c->p.body;
  leaving l;
  err e;
  l.w = w;
  l.p = &c->p;
  e = world_command(w, 0, 0, leave, &l);
  if (e != ERR_OK) {
    /* Whatever a handler did wrong, the player is not kept for it. */
    log_warn("%s left the world without anybody hearing of it: %s", c->p.name->data, err_text(e));
    pc_remove(w, &c->p);
  }
  c->p.user = NULL;
  body->player = NULL;
  container_discard(w, body);
  forget(c);
}
