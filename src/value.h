/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The one value model for object data, modifiers and saves. Strings and
 * tables never change once made, so they are shared by counting, and undoing
 * a change is putting the old pointer back.
 */
#ifndef MUD_VALUE_H
#define MUD_VALUE_H

#include <stddef.h>
#include <stdint.h>

#include "error.h"
#include "memory.h"

enum { VAL_NIL, VAL_BOOL, VAL_INT, VAL_NUM, VAL_STR, VAL_REF, VAL_TABLE, VAL_KINDS };

typedef struct str {
  uint32_t refs;
  uint32_t len;
  char data[4];          /* len bytes and a zero, for debugging only */
} str;

typedef struct vtable vtable;

typedef struct value {
  uint8_t kind;
  union {
    int64_t i;           /* also bool */
    double n;
    str *s;
    uint64_t ref_id;
    vtable *t;
  } as;
} value;

typedef struct ventry { value key; value val; } ventry;   /* key: int or string */

struct vtable {
  uint32_t refs;
  uint32_t count;
  uint64_t hash;         /* of everything in it, so that most differing tables differ here */
  ventry e[1];           /* integers in order, then strings in byte order */
};

str *str_new(const char *p, size_t n);        /* for the world, in its share of the memory; NULL when that is used up */
str *str_in(mem_area area, const char *p, size_t n);      /* for anything else, which must work when the world is full */
str *str_ref(str *s);
void str_unref(str *s);                       /* NULL is fine */
int str_is(const str *s, const char *p, size_t n);

value val_nil(void);
value val_bool(int b);
value val_int(int64_t i);
value val_num(double n);
value val_ref(uint64_t ref_id);
value val_str(str *s);                        /* takes over the caller's count */
value val_table(vtable *t);                   /* takes over the caller's count */
value val_retain(value v);                    /* returns v, counted once more */
void val_release(value v);

int val_same(const value *a, const value *b);   /* same kind, same content */
int val_equal(const value *a, const value *b);  /* 1 equals 1.0, as in Lua */

/* Size as it would be stored, and depth of nested tables. */
void val_measure(const value *v, size_t *bytes, unsigned *depth);

/* Building: make room for count entries, set each e[i], then seal. Unfilled
 * entries must stay nil. Sealing sorts; ERR_EXISTS if a key appears twice. */
vtable *vtable_new(size_t count);
err vtable_seal(vtable *t);
vtable *vtable_ref(vtable *t);                 /* NULL is fine */
void vtable_unref(vtable *t);                 /* NULL is fine */
const value *vtable_get(const vtable *t, const char *key, size_t n);   /* t may be NULL */
/* A copy of t (which may be NULL) with one key changed; nil removes it. *out
 * is NULL when nothing is left. key and val gain their own counts. */
err vtable_with(const vtable *t, str *key, const value *val, vtable **out);
int vtable_same(const vtable *a, const vtable *b);   /* NULL equals empty */

#endif
