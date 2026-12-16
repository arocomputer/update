/*
 * update.h: the embeddable core of update.
 *
 * Reads .update and .release files, checks release signatures, and decides
 * whether a release should be installed now. It does no I/O and never
 * allocates: give it bytes, get answers. Downloading, replacing files and
 * restarting are up to the host (the update CLI in cli/ is one such host).
 *
 * Build it from the .c files in lib/ and vendor/monocypher/, or link libupdate.a.
 * See SPEC.md for the formats and conformance/ for the expected behavior.
 *
 * Typical use:
 *
 *   struct update_policy p;
 *   struct update_release r;
 *   if (update_parse_policy(dottext, n, &p, err, sizeof err) != 0) ...
 *   if (update_open(&p, reltext, m, sigtext, &r, err, sizeof err) != UPDATE_OK) ...
 *   switch (update_decide(&p, &r, installed_version, time(NULL), minute_of_day, &after)) ...
 */
#ifndef UPDATE_H
#define UPDATE_H

#include <stddef.h>
#include <stdint.h>

#define UPDATE_FORMAT 3
#define UPDATE_MAX_KEYS 8
#define UPDATE_MAX_FILES 64
#define UPDATE_NAME_MAX 64
#define UPDATE_LINE_MAX 1024
#define UPDATE_FILE_MAX 65536 /* largest .update or .release file */

/* A .update file: how one program wants to be updated. */
struct update_policy {
	char name[UPDATE_NAME_MAX];          /* "update NAME" */
	char source[UPDATE_LINE_MAX];        /* https URL or absolute directory, ending in "/" */
	uint8_t keys[UPDATE_MAX_KEYS][32];   /* ed25519 public keys; any one may sign */
	int nkeys;
	long long wait;                      /* seconds a release must age first; 0 = none */
	int window_start, window_end;        /* minutes after local midnight; -1 = any time */
	long long every;                     /* seconds between looks for a long-running host; default 3600 */
	char pin[64];                        /* install only versions that start with these parts; "" = any */
	char before[UPDATE_LINE_MAX];        /* shell command run before installing; failing means "not now" */
	char restart[UPDATE_LINE_MAX];       /* shell command run after installing; "" = none */
	char check[UPDATE_LINE_MAX];         /* shell command run after restart; failing means roll back */
	char path[UPDATE_LINE_MAX];          /* where the program lives; "" = search PATH */
	char request[UPDATE_LINE_MAX];       /* a file the program writes to ask for its update now; "" = none */
};

/* One downloadable file in a release, for one platform ("linux/amd64"). */
struct update_file {
	char platform[32];
	char name[256];
	uint8_t sha256[32];
};

/* A .release file: what a published release contains. */
struct update_release {
	char name[UPDATE_NAME_MAX];
	char version[64];
	long long published; /* Unix seconds */
	struct update_file files[UPDATE_MAX_FILES];
	int nfiles;
};

/* Parse a .update file. On failure returns -1 and writes a message into
 * err, starting with "line N: " when one line is at fault. */
int update_parse_policy(const char *text, size_t len, struct update_policy *p, char *err, size_t errlen);

/* Parse a .release file without checking any signature. Hosts that install
 * releases want update_open instead. */
int update_parse_release(const char *text, size_t len, struct update_release *r, char *err, size_t errlen);

enum update_open_result {
	UPDATE_OK,
	UPDATE_BAD_SIGNATURE, /* not signed by any of the policy's keys */
	UPDATE_INVALID,       /* signed, but not a valid release file */
	UPDATE_WRONG_NAME,    /* a valid release of some other program */
};

/* Check that text (a .release file) is signed by one of p's keys, and only
 * then parse it into r and check it is a release of p's program. sig is the
 * .release.sig file's contents, NUL-terminated. */
enum update_open_result update_open(const struct update_policy *p, const char *text, size_t len,
                                    const char *sig, struct update_release *r, char *err, size_t errlen);

enum update_action {
	UPDATE_INSTALL, /* install it now */
	UPDATE_CURRENT, /* the installed version is the same or newer */
	UPDATE_WAIT,    /* too new for the policy's wait; *after says until when */
	UPDATE_WINDOW,  /* outside the policy's window */
	UPDATE_PINNED,  /* newer, but outside the policy's pin */
};

/* What to do with an opened release. installed is the installed version, or
 * NULL when the program isn't installed (an unparseable version counts as
 * NULL). now is Unix seconds; local_minute is minutes after local midnight. */
enum update_action update_decide(const struct update_policy *p, const struct update_release *r,
                                 const char *installed, long long now, int local_minute, long long *after);

/* The release's file for platform ("linux/amd64"), or NULL. */
const struct update_file *update_file_for(const struct update_release *r, const char *platform);

/* Render r as a .release file; returns its length, or -1 if buf is too small. */
int update_format_release(const struct update_release *r, char *buf, size_t buflen);

/* Compare dotted numeric versions ("1.4.2", "v1.4"): <0, 0 or >0, or -2
 * when either isn't a version. A leading "v" is ignored; missing parts are 0. */
int update_version_compare(const char *a, const char *b);
int update_version_valid(const char *v);

/* Copy the first version-looking token in text ("mux v1.4.2" -> "1.4.2"). */
int update_version_find(const char *text, char *out, size_t outlen);

/* "2026-12-01T10:00:00Z" <-> Unix seconds; parse returns -1 on error. */
long long update_parse_time(const char *s);
void update_format_time(long long t, char *buf, size_t buflen);

/* SHA-256, all at once or streamed. */
struct update_sha256 {
	uint32_t h[8];
	uint64_t len;
	uint8_t buf[64];
	size_t used;
};
void update_sha256_init(struct update_sha256 *c);
void update_sha256_add(struct update_sha256 *c, const void *data, size_t len);
void update_sha256_end(struct update_sha256 *c, uint8_t out[32]);
void update_sha256(const void *data, size_t len, uint8_t out[32]);

/* Standard padded base64. Decoding must produce exactly outlen bytes. */
int update_base64_decode(const char *s, uint8_t *out, size_t outlen);
void update_base64_encode(const uint8_t *in, size_t len, char *out); /* 4*((len+2)/3)+1 chars */

/* Publishing: make a key pair from 32 random bytes (seed is wiped), and sign. */
void update_keypair(uint8_t secret[64], uint8_t public_key[32], uint8_t seed[32]);
void update_sign(uint8_t sig[64], const uint8_t secret[64], const void *msg, size_t len);

#endif
