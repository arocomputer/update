/* update.c: the .update and .release formats and the install decision; see update.h. */
#include "update.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* In crypto.c. */
int update_signature_ok(const struct update_policy *p, const void *msg, size_t len, const char *sig);
#define signature_ok update_signature_ok

typedef int (*directive_fn)(void *ctx, const char *key, const char *value, char *err, size_t errlen);

static int fail(char *err, size_t errlen, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(err, errlen, fmt, ap);
	va_end(ap);
	return -1;
}

static int is_space(char c) { return c == ' ' || c == '\t'; }

/* Cut a "//" comment that starts a token, so URLs like https://x survive. */
static void strip_comment(char *s)
{
	for (char *c = s; (c = strstr(c, "//")) != NULL; c += 2)
		if (c == s || is_space(c[-1])) {
			*c = '\0';
			return;
		}
}

static char *trim(char *s)
{
	while (is_space(*s))
		s++;
	size_t n = strlen(s);
	while (n > 0 && (is_space(s[n - 1]) || s[n - 1] == '\r'))
		s[--n] = '\0';
	return s;
}

/* Split "key rest of line" in place; value is "" when there is none. */
static void split(char *line, char **key, char **value)
{
	*key = line;
	while (*line && !is_space(*line))
		line++;
	if (*line)
		*line++ = '\0';
	*value = trim(line);
}

/* Walk the shared syntax and call fn once per directive. A block "key ("
 * turns each following line into "key <line>" until ")". */
static int walk(const char *text, size_t len, directive_fn fn, void *ctx, char *err, size_t errlen)
{
	char line[UPDATE_LINE_MAX], block[UPDATE_NAME_MAX] = "", msg[256];
	int lineno = 0, block_line = 0;
	size_t i = 0;

	while (i < len) {
		size_t start = i;
		while (i < len && text[i] != '\n')
			i++;
		size_t n = i - start;
		i++; /* skip the newline */
		lineno++;
		if (n >= sizeof line)
			return fail(err, errlen, "line %d: line is too long", lineno);
		memcpy(line, text + start, n);
		line[n] = '\0';
		if (memchr(line, '\0', n))
			return fail(err, errlen, "line %d: contains a NUL byte", lineno);
		strip_comment(line);
		char *s = trim(line), *key, *value;
		if (*s == '\0')
			continue;

		if (block[0]) {
			if (strcmp(s, ")") == 0) {
				block[0] = '\0';
				continue;
			}
			key = block;
			value = s;
		} else {
			split(s, &key, &value);
			if (strcmp(value, "(") == 0) {
				if (strlen(key) >= sizeof block)
					return fail(err, errlen, "line %d: \"%s\" is too long", lineno, key);
				strcpy(block, key);
				block_line = lineno;
				continue;
			}
			if (strcmp(key, ")") == 0)
				return fail(err, errlen, "line %d: \")\" without a block to close", lineno);
		}
		if (fn(ctx, key, value, msg, sizeof msg) != 0)
			return fail(err, errlen, "line %d: %s", lineno, msg);
	}
	if (block[0])
		return fail(err, errlen, "line %d: \"%s (\" is never closed", block_line, block);
	return 0;
}

static int copy(char *dst, size_t dstlen, const char *src, const char *what, char *err, size_t errlen)
{
	if (*src == '\0')
		return fail(err, errlen, "%s needs a value", what);
	if (strlen(src) >= dstlen)
		return fail(err, errlen, "%s is too long", what);
	strcpy(dst, src);
	return 0;
}

/* Program and file names: letters, digits, ".", "_", "-"; never "." or "..". */
static int plain_name(const char *s)
{
	if (*s == '\0' || strcmp(s, ".") == 0 || strcmp(s, "..") == 0)
		return 0;
	for (; *s; s++)
		if (!isalnum((unsigned char)*s) && *s != '.' && *s != '_' && *s != '-' && *s != '+')
			return 0;
	return 1;
}

/* Parse "24h", "30m", "2d", "90s" (at most ten years) into seconds; -1 on error. */
static long long parse_duration(const char *s)
{
	char *end;
	if (!isdigit((unsigned char)*s))
		return -1;
	long long n = strtoll(s, &end, 10), unit;
	if (end[0] == '\0' || end[1] != '\0')
		return -1;
	switch (*end) {
	case 's': unit = 1; break;
	case 'm': unit = 60; break;
	case 'h': unit = 3600; break;
	case 'd': unit = 86400; break;
	default: return -1;
	}
	if (n > 3650LL * 86400 / unit) /* at most ten years */
		return -1;
	return n * unit;
}

static int parse_clock(const char *s)
{
	if (!isdigit((unsigned char)s[0]) || !isdigit((unsigned char)s[1]) || s[2] != ':' ||
	    !isdigit((unsigned char)s[3]) || !isdigit((unsigned char)s[4]))
		return -1;
	int h = (s[0] - '0') * 10 + s[1] - '0', m = (s[3] - '0') * 10 + s[4] - '0';
	return h < 24 && m < 60 ? h * 60 + m : -1;
}

struct policy_ctx {
	struct update_policy *p;
	int seen_update, seen_source, seen_wait, seen_window, seen_every, seen_pin, seen_before, seen_restart, seen_check, seen_path, seen_request;
};

static int once(int *seen, const char *what, char *err, size_t errlen)
{
	if ((*seen)++)
		return fail(err, errlen, "\"%s\" is given twice", what);
	return 0;
}

static int policy_schedule(struct policy_ctx *c, char *value, char *err, size_t errlen)
{
	char *key, *arg;
	split(value, &key, &arg);
	if (strcmp(key, "wait") == 0) {
		if (once(&c->seen_wait, "schedule wait", err, errlen))
			return -1;
		if ((c->p->wait = parse_duration(arg)) < 0)
			return fail(err, errlen, "wait \"%s\" isn't a duration like 30m, 24h or 2d", arg);
		return 0;
	}
	if (strcmp(key, "window") == 0) {
		if (once(&c->seen_window, "schedule window", err, errlen))
			return -1;
		if (strlen(arg) != 11 || arg[5] != '-' ||
		    (c->p->window_start = parse_clock(arg)) < 0 ||
		    (c->p->window_end = parse_clock(arg + 6)) < 0 ||
		    c->p->window_start == c->p->window_end)
			return fail(err, errlen, "window \"%s\" isn't a range like 04:00-05:00", arg);
		return 0;
	}
	if (strcmp(key, "every") == 0) {
		if (once(&c->seen_every, "schedule every", err, errlen))
			return -1;
		if ((c->p->every = parse_duration(arg)) < 60)
			return fail(err, errlen, "every \"%s\" isn't a duration of at least 1m", arg);
		return 0;
	}
	return fail(err, errlen, "unknown schedule setting \"%s\" (wait, window or every)", key);
}

static int policy_directive(void *ctx, const char *key, const char *value, char *err, size_t errlen)
{
	struct policy_ctx *c = ctx;
	struct update_policy *p = c->p;
	char v[UPDATE_LINE_MAX];
	snprintf(v, sizeof v, "%s", value);

	if (!c->seen_update && strcmp(key, "update") != 0)
		return fail(err, errlen, "a .update file starts with \"update NAME\"");
	if (strcmp(key, "update") == 0) {
		if (once(&c->seen_update, "update", err, errlen))
			return -1;
		if (!plain_name(v) || strlen(v) >= sizeof p->name)
			return fail(err, errlen, "\"%s\" isn't a program name", v);
		strcpy(p->name, v);
		return 0;
	}
	if (strcmp(key, "source") == 0) {
		if (once(&c->seen_source, "source", err, errlen))
			return -1;
		const char *gh = "github.com/";
		if (strncmp(v, gh, strlen(gh)) == 0) {
			const char *repo = v + strlen(gh), *slash = strchr(repo, '/');
			if (!slash || slash == repo || !plain_name(slash + 1) || strchr(slash + 1, '/'))
				return fail(err, errlen, "source \"%s\" isn't github.com/OWNER/REPO", v);
			char owner[256];
			if ((size_t)(slash - repo) >= sizeof owner)
				return fail(err, errlen, "source is too long");
			memcpy(owner, repo, slash - repo);
			owner[slash - repo] = '\0';
			if (!plain_name(owner))
				return fail(err, errlen, "source \"%s\" isn't github.com/OWNER/REPO", v);
			int n = snprintf(p->source, sizeof p->source, "https://github.com/%s/releases/latest/download/", repo);
			return n < (int)sizeof p->source ? 0 : fail(err, errlen, "source is too long");
		}
		if (strncmp(v, "https://", 8) != 0 && v[0] != '/')
			return fail(err, errlen, "source must be github.com/OWNER/REPO, an https:// URL or an absolute directory");
		if (strpbrk(v, " \t"))
			return fail(err, errlen, "source can't contain spaces");
		size_t n = strlen(v);
		int slash = n > 0 && v[n - 1] == '/';
		if (n + !slash >= sizeof p->source)
			return fail(err, errlen, "source is too long");
		memcpy(p->source, v, n);
		if (!slash)
			p->source[n++] = '/';
		p->source[n] = '\0';
		return 0;
	}
	if (strcmp(key, "key") == 0) {
		if (p->nkeys == UPDATE_MAX_KEYS)
			return fail(err, errlen, "at most %d keys", UPDATE_MAX_KEYS);
		if (strncmp(v, "ed25519:", 8) != 0 || update_base64_decode(v + 8, p->keys[p->nkeys], 32) != 0)
			return fail(err, errlen, "key must be ed25519:<base64 public key>");
		p->nkeys++;
		return 0;
	}
	if (strcmp(key, "schedule") == 0)
		return policy_schedule(c, v, err, errlen);
	if (strcmp(key, "pin") == 0) {
		if (once(&c->seen_pin, "pin", err, errlen))
			return -1;
		if (!update_version_valid(v) || strlen(v) >= sizeof p->pin)
			return fail(err, errlen, "pin \"%s\" isn't a version like 1 or 1.4", v);
		strcpy(p->pin, v);
		return 0;
	}
	if (strcmp(key, "before") == 0)
		return once(&c->seen_before, "before", err, errlen) ? -1 :
		       copy(p->before, sizeof p->before, v, "before", err, errlen);
	if (strcmp(key, "restart") == 0)
		return once(&c->seen_restart, "restart", err, errlen) ? -1 :
		       copy(p->restart, sizeof p->restart, v, "restart", err, errlen);
	if (strcmp(key, "check") == 0)
		return once(&c->seen_check, "check", err, errlen) ? -1 :
		       copy(p->check, sizeof p->check, v, "check", err, errlen);
	if (strcmp(key, "path") == 0) {
		if (once(&c->seen_path, "path", err, errlen))
			return -1;
		if (v[0] != '/')
			return fail(err, errlen, "path must be absolute");
		return copy(p->path, sizeof p->path, v, "path", err, errlen);
	}
	if (strcmp(key, "request") == 0) {
		if (once(&c->seen_request, "request", err, errlen))
			return -1;
		if (v[0] != '/')
			return fail(err, errlen, "request must be absolute");
		return copy(p->request, sizeof p->request, v, "request", err, errlen);
	}
	return fail(err, errlen, "unknown directive \"%s\" (this file may need a newer update)", key);
}

int update_parse_policy(const char *text, size_t len, struct update_policy *p, char *err, size_t errlen)
{
	struct policy_ctx c = { .p = p };
	memset(p, 0, sizeof *p);
	p->window_start = p->window_end = -1;
	p->every = 3600;
	if (walk(text, len, policy_directive, &c, err, errlen) != 0)
		return -1;
	if (!c.seen_update)
		return fail(err, errlen, "missing \"update NAME\"");
	if (!c.seen_source)
		return fail(err, errlen, "missing \"source\"");
	if (p->nkeys == 0)
		return fail(err, errlen, "missing \"key\": releases must be signed");
	return 0;
}

struct release_ctx {
	struct update_release *r;
	int seen_release, seen_published;
};

static int hexval(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	return -1;
}

static int release_directive(void *ctx, const char *key, const char *value, char *err, size_t errlen)
{
	struct release_ctx *c = ctx;
	struct update_release *r = c->r;
	char v[UPDATE_LINE_MAX];
	snprintf(v, sizeof v, "%s", value);

	if (!c->seen_release && strcmp(key, "release") != 0)
		return fail(err, errlen, "a .release file starts with \"release NAME VERSION\"");
	if (strcmp(key, "release") == 0) {
		char *name, *version;
		if (once(&c->seen_release, "release", err, errlen))
			return -1;
		split(v, &name, &version);
		if (!plain_name(name) || strlen(name) >= sizeof r->name)
			return fail(err, errlen, "\"%s\" isn't a program name", name);
		if (!update_version_valid(version) || strlen(version) >= sizeof r->version)
			return fail(err, errlen, "\"%s\" isn't a version like 1.4.2", version);
		strcpy(r->name, name);
		strcpy(r->version, version);
		return 0;
	}
	if (strcmp(key, "published") == 0) {
		if (once(&c->seen_published, "published", err, errlen))
			return -1;
		if ((r->published = update_parse_time(v)) < 0)
			return fail(err, errlen, "published \"%s\" isn't a time like 2026-12-01T10:00:00Z", v);
		return 0;
	}
	if (strcmp(key, "files") == 0) {
		char *platform, *rest, *name, *sum;
		split(v, &platform, &rest);
		split(rest, &name, &sum);
		if (r->nfiles == UPDATE_MAX_FILES)
			return fail(err, errlen, "at most %d files", UPDATE_MAX_FILES);
		struct update_file *f = &r->files[r->nfiles];
		if (!strchr(platform, '/') || strlen(platform) >= sizeof f->platform)
			return fail(err, errlen, "\"%s\" isn't a platform like linux/amd64", platform);
		if (!plain_name(name) || strlen(name) >= sizeof f->name)
			return fail(err, errlen, "\"%s\" isn't a plain file name", name);
		if (strncmp(sum, "sha256:", 7) != 0 || strlen(sum) != 7 + 64)
			return fail(err, errlen, "file hash must be sha256:<64 hex digits>");
		for (int i = 0; i < 32; i++) {
			int hi = hexval(sum[7 + 2 * i]), lo = hexval(sum[8 + 2 * i]);
			if (hi < 0 || lo < 0)
				return fail(err, errlen, "file hash must be lowercase hex");
			f->sha256[i] = (unsigned char)(hi << 4 | lo);
		}
		for (int i = 0; i < r->nfiles; i++)
			if (strcmp(r->files[i].platform, platform) == 0)
				return fail(err, errlen, "%s is listed twice", platform);
		strcpy(f->platform, platform);
		strcpy(f->name, name);
		r->nfiles++;
		return 0;
	}
	return fail(err, errlen, "unknown directive \"%s\" (this release may need a newer update)", key);
}

int update_parse_release(const char *text, size_t len, struct update_release *r, char *err, size_t errlen)
{
	struct release_ctx c = { .r = r };
	memset(r, 0, sizeof *r);
	if (walk(text, len, release_directive, &c, err, errlen) != 0)
		return -1;
	if (!c.seen_release)
		return fail(err, errlen, "missing \"release NAME VERSION\"");
	if (!c.seen_published)
		return fail(err, errlen, "missing \"published\"");
	if (r->nfiles == 0)
		return fail(err, errlen, "missing \"files\"");
	return 0;
}

int update_format_release(const struct update_release *r, char *buf, size_t buflen)
{
	char when[32];
	size_t o = 0;
	update_format_time(r->published, when, sizeof when);
	int n = snprintf(buf, buflen, "release %s %s\npublished %s\n\nfiles (\n", r->name, r->version, when);
	if (n < 0 || (size_t)n >= buflen)
		return -1;
	o = (size_t)n;
	for (int i = 0; i < r->nfiles; i++) {
		char hex[65];
		for (int j = 0; j < 32; j++)
			snprintf(hex + 2 * j, 3, "%02x", r->files[i].sha256[j]);
		n = snprintf(buf + o, buflen - o, "\t%-14s %s  sha256:%s\n", r->files[i].platform, r->files[i].name, hex);
		if (n < 0 || (size_t)n >= buflen - o)
			return -1;
		o += (size_t)n;
	}
	n = snprintf(buf + o, buflen - o, ")\n");
	if (n < 0 || (size_t)n >= buflen - o)
		return -1;
	return (int)(o + (size_t)n);
}

/* Read the next numeric part of a version; returns 0 at the end, -1 on junk. */
static int version_part(const char **s, long *out)
{
	if (**s == '\0')
		return 0;
	if (!isdigit((unsigned char)**s))
		return -1;
	long n = 0;
	int digits = 0;
	while (isdigit((unsigned char)**s)) {
		if (++digits > 9)
			return -1;
		n = n * 10 + (*(*s)++ - '0');
	}
	if (**s == '.') {
		(*s)++;
		if (!isdigit((unsigned char)**s))
			return -1;
	} else if (**s != '\0')
		return -1;
	*out = n;
	return 1;
}

int update_version_valid(const char *v)
{
	if (*v == 'v')
		v++;
	long n;
	int r, parts = 0;
	while ((r = version_part(&v, &n)) == 1)
		parts++;
	return r == 0 && parts > 0;
}

int update_version_compare(const char *a, const char *b)
{
	if (!update_version_valid(a) || !update_version_valid(b))
		return -2;
	if (*a == 'v') a++;
	if (*b == 'v') b++;
	for (;;) {
		long x = 0, y = 0;
		int ra = version_part(&a, &x), rb = version_part(&b, &y);
		if (ra == 0 && rb == 0)
			return 0;
		if (x != y)
			return x < y ? -1 : 1;
	}
}

int update_version_find(const char *text, char *out, size_t outlen)
{
	for (const char *s = text; *s; s++) {
		if (!isdigit((unsigned char)*s) || (s > text && (isalnum((unsigned char)s[-1]) && s[-1] != 'v')))
			continue;
		const char *e = s;
		int dots = 0;
		while (isdigit((unsigned char)*e) || (*e == '.' && isdigit((unsigned char)e[1]) && ++dots))
			e++;
		if (dots == 0 || (size_t)(e - s) >= outlen)
			continue;
		memcpy(out, s, e - s);
		out[e - s] = '\0';
		return 0;
	}
	return -1;
}

static int window_contains(const struct update_policy *p, int m)
{
	if (p->window_start < 0)
		return 1;
	if (p->window_start < p->window_end)
		return m >= p->window_start && m < p->window_end;
	return m >= p->window_start || m < p->window_end; /* wraps past midnight */
}

/* Days since 1970-01-01 for a proleptic Gregorian date (Howard Hinnant's algorithm). */
static long long days_from_civil(int y, int m, int d)
{
	y -= m <= 2;
	long long era = (y >= 0 ? y : y - 399) / 400;
	unsigned yoe = (unsigned)(y - era * 400);
	unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + (long long)doe - 719468;
}

long long update_parse_time(const char *s)
{
	int y, mo, d, h, mi, sec;
	char z;
	if (strlen(s) != 20 || sscanf(s, "%4d-%2d-%2dT%2d:%2d:%2d%c", &y, &mo, &d, &h, &mi, &sec, &z) != 7 ||
	    z != 'Z' || s[4] != '-' || s[7] != '-' || s[10] != 'T' || s[13] != ':' || s[16] != ':')
		return -1;
	for (int i = 0; i < 19; i++)
		if (i != 4 && i != 7 && i != 10 && i != 13 && i != 16 && !isdigit((unsigned char)s[i]))
			return -1;
	static const int mdays[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	int leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
	if (y < 1970 || mo < 1 || mo > 12 || d < 1 || d > mdays[mo - 1] + (mo == 2 && leap) || h > 23 || mi > 59 || sec > 59)
		return -1;
	return days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + sec;
}

void update_format_time(long long t, char *buf, size_t buflen)
{
	/* Inverse of days_from_civil (Howard Hinnant's civil_from_days). */
	long long days = t / 86400, secs = t % 86400;
	if (secs < 0)
		secs += 86400, days--;
	days += 719468;
	long long era = (days >= 0 ? days : days - 146096) / 146097;
	unsigned doe = (unsigned)(days - era * 146097);
	unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	unsigned mp = (5 * doy + 2) / 153;
	unsigned d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
	long long y = (long long)yoe + era * 400 + (m <= 2);
	snprintf(buf, buflen, "%04lld-%02u-%02uT%02lld:%02lld:%02lldZ", y, m, d, secs / 3600, secs / 60 % 60, secs % 60);
}

const struct update_file *update_file_for(const struct update_release *r, const char *platform)
{
	for (int i = 0; i < r->nfiles; i++)
		if (strcmp(r->files[i].platform, platform) == 0)
			return &r->files[i];
	return NULL;
}

enum update_open_result update_open(const struct update_policy *p, const char *text, size_t len,
                                    const char *sig, struct update_release *r, char *err, size_t errlen)
{
	if (!signature_ok(p, text, len, sig)) {
		fail(err, errlen, "not signed by any key in the .update file");
		return UPDATE_BAD_SIGNATURE;
	}
	if (update_parse_release(text, len, r, err, errlen) != 0)
		return UPDATE_INVALID;
	if (strcmp(r->name, p->name) != 0) {
		fail(err, errlen, "a release of %s, not %s", r->name, p->name);
		return UPDATE_WRONG_NAME;
	}
	return UPDATE_OK;
}

/* Whether version starts with pin's parts: pin "1.4" takes 1.4 and 1.4.x
 * (a missing part counts as 0, as in update_version_compare). */
static int pin_matches(const char *pin, const char *version)
{
	if (*pin == 'v')
		pin++;
	if (*version == 'v')
		version++;
	for (;;) {
		long want = 0, got = 0;
		if (version_part(&pin, &want) != 1)
			return 1;
		if (version_part(&version, &got) < 0 || got != want)
			return 0;
	}
}

enum update_action update_decide(const struct update_policy *p, const struct update_release *r,
                                 const char *installed, long long now, int local_minute, long long *after)
{
	if (installed && update_version_valid(installed) && update_version_compare(r->version, installed) <= 0)
		return UPDATE_CURRENT;
	if (p->pin[0] && !pin_matches(p->pin, r->version))
		return UPDATE_PINNED;
	if (now < r->published + p->wait) {
		if (after)
			*after = r->published + p->wait;
		return UPDATE_WAIT;
	}
	if (!window_contains(p, local_minute))
		return UPDATE_WINDOW;
	return UPDATE_INSTALL;
}
