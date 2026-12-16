/*
 * Runs every case in conformance/ against the C core.
 * Usage: conformance DIR (the conformance directory). See conformance/README.md.
 */
#define _DEFAULT_SOURCE
#include "../lib/update.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *root;
static int failures, cases;
static char text[UPDATE_FILE_MAX], other[UPDATE_FILE_MAX];

static long slurp(const char *dir, const char *name, char *buf)
{
	char path[2048];
	snprintf(path, sizeof path, "%s/%s/%s", root, dir, name);
	FILE *f = fopen(path, "rb");
	if (!f) {
		fprintf(stderr, "conformance: can't read %s\n", path);
		exit(2);
	}
	size_t n = fread(buf, 1, UPDATE_FILE_MAX - 1, f);
	fclose(f);
	buf[n] = '\0';
	return (long)n;
}

static void report(const char *what, const char *got, const char *want)
{
	cases++;
	if (strcmp(got, want) != 0) {
		failures++;
		fprintf(stderr, "FAIL %s\n--- got\n%s--- want\n%s", what, got, want);
	}
}

/* "error line N" from an error message, or "error" when no line is named. */
static void describe_error(const char *err, char *out, size_t outlen)
{
	int line;
	if (sscanf(err, "line %d:", &line) == 1)
		snprintf(out, outlen, "error line %d\n", line);
	else
		snprintf(out, outlen, "error\n");
}

static void describe_policy(const struct update_policy *p, char *out, size_t outlen)
{
	char window[32] = "-";
	if (p->window_start >= 0)
		snprintf(window, sizeof window, "%02d:%02d-%02d:%02d", p->window_start / 60, p->window_start % 60,
		         p->window_end / 60, p->window_end % 60);
#define OR(s) ((s)[0] ? (s) : "-")
	snprintf(out, outlen, "name %s\nsource %s\nkeys %d\nwait %lld\nwindow %s\nevery %lld\npin %s\n"
	         "before %s\nrestart %s\ncheck %s\npath %s\nrequest %s\n",
	         p->name, p->source, p->nkeys, p->wait, window, p->every, OR(p->pin), OR(p->before),
	         OR(p->restart), OR(p->check), OR(p->path), OR(p->request));
#undef OR
}

static void describe_release(const struct update_release *r, char *out, size_t outlen)
{
	size_t o = (size_t)snprintf(out, outlen, "name %s\nversion %s\npublished %lld\n", r->name, r->version, r->published);
	for (int i = 0; i < r->nfiles && o < outlen; i++) {
		o += (size_t)snprintf(out + o, outlen - o, "file %s %s ", r->files[i].platform, r->files[i].name);
		for (int j = 0; j < 32 && o < outlen; j++)
			o += (size_t)snprintf(out + o, outlen - o, "%02x", r->files[i].sha256[j]);
		o += (size_t)snprintf(out + o, outlen - o, "\n");
	}
}

static void parse_cases(const char *dir, const char *suffix)
{
	char path[1024], got[8192], err[512];
	DIR *d;
	struct dirent *e;
	snprintf(path, sizeof path, "%s/%s", root, dir);
	if (!(d = opendir(path))) {
		fprintf(stderr, "conformance: can't read %s\n", path);
		exit(2);
	}
	while ((e = readdir(d)) != NULL) {
		size_t n = strlen(e->d_name), m = strlen(suffix);
		if (n <= m || strcmp(e->d_name + n - m, suffix) != 0)
			continue;
		char expect[512];
		snprintf(expect, sizeof expect, "%.*s.expect", (int)(n - m), e->d_name);
		long len = slurp(dir, e->d_name, text);
		slurp(dir, expect, other);
		static struct update_policy p;
		static struct update_release r;
		int bad = strcmp(suffix, ".update") == 0 ? update_parse_policy(text, (size_t)len, &p, err, sizeof err)
		                                         : update_parse_release(text, (size_t)len, &r, err, sizeof err);
		if (bad)
			describe_error(err, got, sizeof got);
		else if (strcmp(suffix, ".update") == 0)
			describe_policy(&p, got, sizeof got);
		else
			describe_release(&r, got, sizeof got);
		snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
		report(path, got, other);
	}
	closedir(d);
}

/* Split the next non-comment line of a cases file into words; 0 at the end. */
static int next_case(char **cursor, char *words[], int max)
{
	while (**cursor) {
		char *line = *cursor, *end = strchr(line, '\n');
		*cursor = end ? end + 1 : line + strlen(line);
		if (end)
			*end = '\0';
		char *comment = strstr(line, "//");
		if (comment)
			*comment = '\0';
		int n = 0;
		for (char *w = strtok(line, " \t"); w && n < max; w = strtok(NULL, " \t"))
			words[n++] = w;
		if (n > 0)
			return n;
	}
	return 0;
}

static void load_policy(const char *dir, const char *name, struct update_policy *p)
{
	char err[512];
	long n = slurp(dir, name, other);
	if (update_parse_policy(other, (size_t)n, p, err, sizeof err) != 0) {
		fprintf(stderr, "conformance: %s/%s: %s\n", dir, name, err);
		exit(2);
	}
}

static void open_cases(void)
{
	static char list[UPDATE_FILE_MAX], sig[UPDATE_FILE_MAX];
	static struct update_policy p;
	static struct update_release r;
	static const char *names[] = { "ok", "signature", "invalid", "name" };
	char *cursor = list, *w[8], file[512], got[64], want[64], err[512];
	load_policy("open", "mux.update", &p);
	slurp("open", "cases", list);
	while (next_case(&cursor, w, 8) == 2) {
		snprintf(file, sizeof file, "%s.release", w[0]);
		long n = slurp("open", file, text);
		strcat(file, ".sig");
		slurp("open", file, sig);
		snprintf(got, sizeof got, "%s\n", names[update_open(&p, text, (size_t)n, sig, &r, err, sizeof err)]);
		snprintf(want, sizeof want, "%s\n", w[1]);
		snprintf(file, sizeof file, "open/%s", w[0]);
		report(file, got, want);
	}
}

static void decide_cases(void)
{
	static char list[UPDATE_FILE_MAX];
	static struct update_policy p;
	static struct update_release r;
	char *cursor = list, *w[8], file[512], got[128], want[128], err[512];
	long n = slurp("decide", "mux.release", text);
	if (update_parse_release(text, (size_t)n, &r, err, sizeof err) != 0) {
		fprintf(stderr, "conformance: decide/mux.release: %s\n", err);
		exit(2);
	}
	slurp("decide", "cases", list);
	int words;
	while ((words = next_case(&cursor, w, 8)) >= 5) {
		long long after = 0, now = update_parse_time(w[2]);
		int local = atoi(w[3]) * 60 + atoi(w[3] + 3);
		snprintf(file, sizeof file, "%s.update", w[0]);
		load_policy("decide", file, &p);
		enum update_action a = update_decide(&p, &r, strcmp(w[1], "-") ? w[1] : NULL, now, local, &after);
		static const char *names[] = { "install", "current", "wait", "window", "pinned" };
		if (a == UPDATE_WAIT) {
			char when[32];
			update_format_time(after, when, sizeof when);
			snprintf(got, sizeof got, "wait %s\n", when);
		} else
			snprintf(got, sizeof got, "%s\n", names[a]);
		snprintf(want, sizeof want, "%s%s%s\n", w[4], words > 5 ? " " : "", words > 5 ? w[5] : "");
		snprintf(file, sizeof file, "decide %s %s %s", w[0], w[1], w[2]);
		report(file, got, want);
	}
}

int main(int argc, char **argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage: conformance DIR\n");
		return 2;
	}
	root = argv[1];
	parse_cases("policy", ".update");
	parse_cases("release", ".release");
	open_cases();
	decide_cases();
	printf("conformance: %d of %d cases pass\n", cases - failures, cases);
	return failures ? 1 : 0;
}
