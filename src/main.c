#include <stdio.h>

#include "lua.h"
#include "sqlite3.h"

int main(void)
{
  printf("mud, with %s and SQLite %s\n", LUA_RELEASE, sqlite3_libversion());
  return 0;
}
