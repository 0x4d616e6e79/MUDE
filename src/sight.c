/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * What an action reaches, who can see whom, and how to walk there. The spread
 * is symmetric shadowcasting: if a floor location sees another, that one sees it.
 */
#include "world.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

void seen_free(seen_list *l) { mem_free(l->v); memset(l, 0, sizeof *l); }

err seen_add(seen_list *l, const location *at, uint32_t distance)
{
  if (l->count == l->cap) {
    size_t cap = l->cap ? l->cap * 2 : 64;
    seen *grown = mem_resize(MEM_WORLD, l->v, cap * sizeof *grown);
    if (!grown) return ERR_NOMEM;
    l->v = grown;
    l->cap = cap;
  }
  l->v[l->count].at = *at;
  l->v[l->count++].distance = distance;
  return ERR_OK;
}

#define RADIUS_MAX 32
#define GRID (2 * RADIUS_MAX + 1)

enum { LOOKED = 1, OPAQUE = 2, SEEN = 4 };

typedef struct view_field {
  world *w;
  location from;
  int radius, quadrant;
  unsigned char grid[GRID][GRID];
  err failed;
} view_field;

typedef struct slope { int num, den; } slope;        /* den > 0 */

static int floor_div(int a, int b) { return a >= 0 ? a / b : -((b - 1 - a) / b); }

static unsigned char *spot(view_field *f, int depth, int col, location *at)
{
  int dx, dy;
  switch (f->quadrant) {
    case 0: dx = col; dy = -depth; break;
    case 1: dx = depth; dy = col; break;
    case 2: dx = col; dy = depth; break;
    default: dx = -depth; dy = col; break;
  }
  at->x = f->from.x + dx;
  at->y = f->from.y + dy;
  at->z = f->from.z;
  return &f->grid[dy + RADIUS_MAX][dx + RADIUS_MAX];
}

static int opaque(view_field *f, int depth, int col)
{
  location at;
  unsigned char *g = spot(f, depth, col, &at);
  if (!(*g & LOOKED)) {
    unsigned b = 0;
    err e = world_tired(f->w, 100) ? ERR_TIMEOUT : location_blocks(f->w, &at, &b);
    if (e != ERR_OK) f->failed = e;
    *g = (unsigned char)(*g | LOOKED | ((b & BLOCKS_ACTIONS) ? OPAQUE : 0));
  }
  return (*g & OPAQUE) != 0;
}

static void scan(view_field *f, int depth, slope start, slope end)
{
  int col, first, last, before = -1;             /* before: was the last location opaque? */
  if (depth > f->radius || f->failed != ERR_OK) return;
  first = floor_div(2 * depth * start.num + start.den, 2 * start.den);
  last = -floor_div(-(2 * depth * end.num - end.den), 2 * end.den);
  for (col = first; col <= last; col++) {
    int wall = opaque(f, depth, col);
    if (wall || (col * start.den >= depth * start.num && col * end.den <= depth * end.num)) {
      location at;
      unsigned char *g = spot(f, depth, col, &at);
      *g = (unsigned char)(*g | SEEN);
    }
    if (before == 1 && !wall) { start.num = 2 * col - 1; start.den = 2 * depth; }
    if (before == 0 && wall) {
      slope until;
      until.num = 2 * col - 1;
      until.den = 2 * depth;
      scan(f, depth + 1, start, until);
    }
    before = wall;
  }
  if (before == 0) scan(f, depth + 1, start, end);
}

static int in_cone(const world *w, int dx, int dy, int dir)
{
  location zero, one;
  double dot, len, half;
  if (dir == DIR_ALL) return 1;
  memset(&zero, 0, sizeof zero);
  (void)location_step(&zero, dir, &one);
  dot = (double)dx * one.x + (double)dy * one.y;
  len = sqrt((double)(dx * dx + dy * dy)) * sqrt((double)(one.x * one.x + one.y * one.y));
  half = (double)w->cfg->v[CFG_ACT_CONE_DEGREES] / 2 * 3.14159265358979323846 / 180;
  return len > 0 && dot / len >= cos(half) - 1e-9;
}

static err look(world *w, view_field *f, const location *from, unsigned distance)
{
  static const slope low = { -1, 1 }, high = { 1, 1 };
  memset(f, 0, sizeof *f);
  f->w = w;
  f->from = *from;
  f->radius = (int)(distance > RADIUS_MAX ? RADIUS_MAX : distance);
  f->grid[RADIUS_MAX][RADIUS_MAX] = SEEN;
  for (f->quadrant = 0; f->quadrant < 4; f->quadrant++) scan(f, 1, low, high);
  return f->failed;
}

err sight_locations(world *w, const location *from, unsigned distance, int dir, seen_list *out)
{
  view_field f;
  int dx, dy;
  err e;
  out->count = 0;
  if (dir == DIR_UP || dir == DIR_DOWN) {
    location to;
    return distance > 0 && location_step(from, dir, &to) ? seen_add(out, &to, 1) : ERR_OK;
  }
  if (dir == DIR_NONE) return ERR_ARG;
  e = look(w, &f, from, distance);
  for (dy = -f.radius; dy <= f.radius && e == ERR_OK; dy++)
    for (dx = -f.radius; dx <= f.radius && e == ERR_OK; dx++) {
      location at = *from;
      unsigned d;
      if (!(f.grid[dy + RADIUS_MAX][dx + RADIUS_MAX] & SEEN)) continue;
      at.x += dx;
      at.y += dy;
      d = location_distance(from, &at);
      if (d > distance || !location_valid(&at) || !in_cone(w, dx, dy, dir)) continue;
      e = seen_add(out, &at, d);
    }
  return e;
}

err sight_between(world *w, const location *a, const location *b, int *yes)
{
  view_field f;
  unsigned d = location_distance(a, b);
  err e;
  *yes = location_same(a, b);
  if (*yes || d > (unsigned)w->cfg->v[CFG_ACT_DISTANCE_MAX]) return ERR_OK;
  e = look(w, &f, a, d);
  if (e == ERR_OK) *yes = (f.grid[b->y - a->y + RADIUS_MAX][b->x - a->x + RADIUS_MAX] & SEEN) != 0;
  return e;
}

/* Walking: breadth first, so the way found is one of the shortest. */
err sight_path(world *w, const location *a, const location *b, unsigned max, unsigned char *dirs, unsigned *n)
{
  static const unsigned char tries[] = { DIR_N, DIR_E, DIR_S, DIR_W, DIR_NE, DIR_SE, DIR_SW, DIR_NW };
  int side = 2 * (int)max + 1, half = (int)max;
  unsigned char *came;                  /* 0: not reached, else the direction plus one */
  uint32_t *line;
  size_t head = 0, tail = 0, locs = (size_t)side * (size_t)side;
  err e = ERR_OK;
  int found = 0;
  *n = 0;
  if (a->z != b->z || location_same(a, b) || abs(a->x - b->x) > half || abs(a->y - b->y) > half) return ERR_OK;
  if (world_tired(w, 2 * locs)) return ERR_TIMEOUT;
  came = mem_zalloc(MEM_WORLD, locs);
  line = mem_alloc(MEM_WORLD, locs * sizeof *line);
  if (!came || !line) e = ERR_NOMEM;
  if (e == ERR_OK) { line[tail++] = (uint32_t)(half * side + half); came[line[0]] = 255; }
  while (e == ERR_OK && !found && head < tail) {
    uint32_t at = line[head++];
    location from = *a, to;
    size_t k;
    int ok;
    from.x += (int32_t)(at % (uint32_t)side) - half;
    from.y += (int32_t)(at / (uint32_t)side) - half;
    if (world_tired(w, 1000)) e = ERR_TIMEOUT;
    for (k = 0; k < sizeof tries && e == ERR_OK && !found; k++) {
      int cx, cy;
      size_t next;
      if (!location_step(&from, tries[k], &to)) continue;
      cx = to.x - a->x + half;
      cy = to.y - a->y + half;
      if (cx < 0 || cy < 0 || cx >= side || cy >= side) continue;
      next = (size_t)cy * (size_t)side + (size_t)cx;
      if (came[next]) continue;
      e = step_allowed(w, &from, tries[k], &to, &ok);
      if (e != ERR_OK || !ok) continue;
      came[next] = (unsigned char)(tries[k] + 1);
      line[tail++] = (uint32_t)next;
      found = location_same(&to, b);
    }
  }
  if (found) {
    location at = *b;
    unsigned count = 0, i;
    while (!location_same(&at, a)) {
      size_t k = (size_t)(at.y - a->y + half) * (size_t)side + (size_t)(at.x - a->x + half);
      int dir = came[k] - 1;
      if (count < max) dirs[count] = (unsigned char)dir;
      count++;
      (void)location_step(&at, dir_opposite(dir), &at);
    }
    if (count <= max) {
      *n = count;
      for (i = 0; i < count / 2; i++) { unsigned char t = dirs[i]; dirs[i] = dirs[count - 1 - i]; dirs[count - 1 - i] = t; }
    }
  }
  mem_free(came);
  mem_free(line);
  return e;
}
