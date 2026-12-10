/*
 * sys.h: the operating-system side of the update CLI: files, child
 * processes, downloads, randomness and the current platform. POSIX only
 * (Linux, macOS, BSDs).
 */
#ifndef UPDATE_SYS_H
#define UPDATE_SYS_H

#include <stddef.h>
#include <stdint.h>

/* Read a whole file into buf and NUL-terminate it; returns the length, or
 * -1 if it can't be read or doesn't fit in cap - 1 bytes. */
long read_file(const char *path, char *buf, size_t cap);

/* Create or replace path with data and the given mode. */
int write_file(const char *path, const void *data, size_t len, int mode);

int copy_file(const char *from, const char *to, int mode);

/* Run argv[0] (searched on PATH) and wait. With out, its stdout and stderr
 * are captured into out (cut at outlen - 1); otherwise they pass through.
 * Returns the exit status, or -1 if it couldn't run. */
int run(char *const argv[], char *out, size_t outlen);

/* Get name from source (an https URL or a local directory, ending in "/")
 * into dest. Downloads go through curl, https only. */
int fetch(const char *source, const char *name, const char *dest);

/* Create dir and any missing parents with mode; 0 if it exists after. */
int make_dirs(const char *dir, int mode);

/* Remove a directory and everything in it. */
void remove_tree(const char *dir);

/* This machine as "os/arch", like "linux/amd64" or "darwin/arm64". */
void platform(char *out, size_t outlen);

/* Find an executable named name on PATH; 0 and its path in out when found. */
int find_on_path(const char *name, char *out, size_t outlen);

/* SHA-256 of a whole file; -1 if it can't be read. */
int sha256_file(const char *path, uint8_t out[32]);

/* Fill buf from the system's random source (at most 256 bytes). */
int random_bytes(void *buf, size_t len);

#endif
