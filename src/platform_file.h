/* SPDX-License-Identifier: GPL-2.0-only */
/* Files, directories, signals and random bytes from the system. */
#ifndef MUD_PLATFORM_FILE_H
#define MUD_PLATFORM_FILE_H

#include <stddef.h>
#include <stdint.h>

#include "error.h"
#include "platform_net.h"

#define PATH_TEXT_MAX 1024

/* Reads a whole file into malloc'ed memory, with a zero byte after the end.
 * Free it with free(). ERR_LIMIT if it is longer than max. */
err file_read_all(const char *path, size_t max, char **data, size_t *len);
err file_write_all(const char *path, const char *data, size_t len);
int file_exists(const char *path);
int64_t file_size(const char *path);          /* -1 if there is none */
err file_remove(const char *path);
err file_rename(const char *from, const char *to);
err dir_make(const char *path);               /* fine if it exists; makes parents */

err file_open_append(const char *path, int *fd);
err file_append(int fd, const char *data, size_t len);
void file_close(int fd);

/* Calls fn with the name of each regular file ending in suffix, sorted. */
typedef err (*dir_fn)(void *ctx, const char *name);
err dir_each(const char *path, const char *suffix, dir_fn fn, void *ctx);
/* The same with the files in the folders below, as "forest/oak.lua". ERR_LIMIT
 * when folders lie deeper than this or lead back to where they came from, or a
 * path is too long. */
#define DIR_LEVELS 8
err dir_tree(const char *path, const char *suffix, dir_fn fn, void *ctx);

/* The folders directly in path, sorted. */
err dir_folders(const char *path, dir_fn fn, void *ctx);

/* An exclusive lock held until file_unlock or the process ends. ERR_BUSY if
 * another process has it. */
err file_lock(const char *path, int *fd);
void file_unlock(int fd);

err sys_random(void *out, size_t n);
void sys_wipe(void *p, size_t n);             /* never optimized away */

/* First of all: there is a stdin, a stdout and a stderr, writing to a closed
 * connection or past the limit for files fails instead of ending the process,
 * and writing to the terminal from the background does not stop it. */
err process_init(void);

/* To stderr, or not at all: whoever reads it may have stopped, and nobody waits for them. */
err stderr_offer(const char *data, size_t len);
/* SIGTERM, SIGINT and SIGHUP set a flag and wake the pipe. */
err signals_install(wake_pipe *w);
/* Before the pipe is closed. More signals change nothing: the end is on its way. */
void signals_quiet(void);
int signals_stop_requested(void);

#endif
