/*
 * update: keeps programs current by reading their <program>.update files.
 * A host for the core in lib/: this file does the downloading, replacing
 * and restarting that the core leaves out.
 *
 *   update [--now] [FILE.update | DIR]   install newer signed releases
 *   update self                          install a newer update
 *   update check FILE...                 report mistakes in .update files
 *   update keygen [KEYFILE]              make a signing key
 *   update release KEYFILE NAME VERSION FILE...
 *                                        write and sign NAME.release
 */
#define _DEFAULT_SOURCE
#define _DARWIN_C_SOURCE
#include "../lib/update.h"
#include "sys.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef UPDATE_VERSION
#define UPDATE_VERSION "0.0.0"
#endif

/* update's own .update file, built in for "update self". The key signs
 * update's releases; .github/release/verify.sh reads it from here. */
#define SELF_KEY "Vy/1MiTSq0bulmFoyGqoz5jASjevL4LhLsYeXeu4YVA="
static const char self_policy[] = "update update\nsource github.com/arocomputer/update\nkey ed25519:" SELF_KEY "\n";

static char text[UPDATE_FILE_MAX], sigtext[UPDATE_FILE_MAX];

static int usage(void)
{
	fputs("usage:\n"
	      "  update [--now] [FILE.update | DIR]  install newer signed releases (default: the .update file here)\n"
	      "  update self                         install a newer update\n"
	      "  update check FILE...                check .update files for mistakes\n"
	      "  update keygen [KEYFILE]             make a signing key (default update.key)\n"
	      "  update release KEYFILE NAME VERSION [PLATFORM=]FILE...\n"
	      "                                      write and sign NAME.release for those files\n"
	      "  update --version\n",
	      stderr);
	return 2;
}

static int has_suffix(const char *s, const char *suffix)
{
	size_t n = strlen(s), m = strlen(suffix);
	return n >= m && strcmp(s + n - m, suffix) == 0;
}

static int load_policy(const char *path, struct update_policy *p)
{
	char err[512];
	long n = read_file(path, text, sizeof text);
	if (n < 0) {
		fprintf(stderr, "update: can't read %s\n", path);
		return -1;
	}
	if (update_parse_policy(text, (size_t)n, p, err, sizeof err) != 0) {
		fprintf(stderr, "%s: %s\n", path, err);
		return -1;
	}
	return 0;
}

/* The program's version from "PROGRAM --version": 1 if it isn't installed,
 * 0 when found, -1 when it can't be told. */
static int installed_version(const char *path, char *out, size_t outlen)
{
	char buf[4096];
	if (access(path, F_OK) != 0)
		return 1;
	char *argv[] = { (char *)path, "--version", NULL };
	if (run(argv, buf, sizeof buf) != 0 || update_version_find(buf, out, outlen) != 0) {
		fprintf(stderr, "update: can't tell which version \"%s --version\" is\n", path);
		return -1;
	}
	return 0;
}

/* Download f, check its hash, unpack it if it's an archive, and put the
 * program at path with one rename. */
static int install(const struct update_policy *p, const struct update_file *f, const char *dir, const char *path)
{
	char download[2048], binary[2048 + UPDATE_NAME_MAX + 16], tmp[sizeof binary + 16];
	uint8_t sum[32];
	snprintf(download, sizeof download, "%s/%s", dir, f->name);
	if (fetch(p->source, f->name, download) != 0) {
		fprintf(stderr, "update: can't download %s%s\n", p->source, f->name);
		return -1;
	}
	if (sha256_file(download, sum) != 0 || memcmp(sum, f->sha256, 32) != 0) {
		fprintf(stderr, "update: %s doesn't match its signed hash; not installing it\n", f->name);
		return -1;
	}
	if (has_suffix(f->name, ".tar.gz") || has_suffix(f->name, ".tgz")) {
		char unpacked[2048 + 16];
		snprintf(unpacked, sizeof unpacked, "%s/unpacked", dir);
		char *argv[] = { "tar", "-xzf", download, "-C", unpacked, (char *)p->name, NULL };
		if (mkdir(unpacked, 0700) != 0 || run(argv, NULL, 0) != 0) {
			fprintf(stderr, "update: %s has no file named %s at its top\n", f->name, p->name);
			return -1;
		}
		snprintf(binary, sizeof binary, "%s/%s", unpacked, p->name);
	} else
		snprintf(binary, sizeof binary, "%s", download);

	if ((size_t)snprintf(tmp, sizeof tmp, "%s.update-new", path) >= sizeof tmp ||
	    copy_file(binary, tmp, 0755) != 0 || rename(tmp, path) != 0) {
		fprintf(stderr, "update: can't write %s: %s\n", path, strerror(errno));
		unlink(tmp);
		return -1;
	}
	return 0;
}

static int update_policy(struct update_policy *pp, const char *file, int now_flag);

static int update_one(const char *file, int now_flag)
{
	struct update_policy p;
	if (load_policy(file, &p) != 0)
		return 1;
	return update_policy(&p, file, now_flag);
}

/* "update self": the built-in policy, for the binary that is running. */
static int update_self(const char *argv0)
{
	struct update_policy p;
	char err[512];
	if (update_parse_policy(self_policy, sizeof self_policy - 1, &p, err, sizeof err) != 0) {
		fprintf(stderr, "update: built-in policy: %s\n", err);
		return 1;
	}
	if (strchr(argv0, '/'))
		snprintf(p.path, sizeof p.path, "%s", argv0);
	else if (find_on_path(argv0, p.path, sizeof p.path) != 0) {
		fprintf(stderr, "update: can't find %s on PATH\n", argv0);
		return 1;
	}
	return update_policy(&p, "update self", 1);
}

/* Install p's newest release if it's newer and the schedule allows (or
 * now_flag says to skip the schedule). label names p in messages. */
static int update_policy(struct update_policy *pp, const char *file, int now_flag)
{
	struct update_policy p = *pp;
	static struct update_release r;
	char dir[] = "/tmp/update-XXXXXX", path[UPDATE_LINE_MAX], here[64], err[512], current[64];
	char relname[UPDATE_NAME_MAX + 16], signame[UPDATE_NAME_MAX + 20];
	char relpath[2048], sigpath[2048];
	int status = 1;

	if (p.path[0])
		snprintf(path, sizeof path, "%s", p.path);
	else if (find_on_path(p.name, path, sizeof path) != 0) {
		fprintf(stderr, "update: can't find %s on PATH; add \"path /where/it/lives\" to %s\n", p.name, file);
		return 1;
	}
	struct stat st;
	if (lstat(path, &st) == 0 && S_ISLNK(st.st_mode)) {
		fprintf(stderr, "update: %s is a symlink, likely owned by a package manager; update it there, or set path to the real file\n", path);
		return 1;
	}
	int missing = installed_version(path, current, sizeof current);
	if (missing < 0)
		return 1;

	if (!mkdtemp(dir)) {
		perror("update: mkdtemp");
		return 1;
	}
	snprintf(relname, sizeof relname, "%s.release", p.name);
	snprintf(signame, sizeof signame, "%s.sig", relname);
	snprintf(relpath, sizeof relpath, "%s/%s", dir, relname);
	snprintf(sigpath, sizeof sigpath, "%s/%s", dir, signame);
	if (fetch(p.source, relname, relpath) != 0 || fetch(p.source, signame, sigpath) != 0) {
		fprintf(stderr, "update: can't download %s%s and its signature\n", p.source, relname);
		goto done;
	}
	long n = read_file(relpath, text, sizeof text);
	if (n < 0 || read_file(sigpath, sigtext, sizeof sigtext) < 0) {
		fprintf(stderr, "update: %s or its signature is unreadable or too large\n", relname);
		goto done;
	}
	if (update_open(&p, text, (size_t)n, sigtext, &r, err, sizeof err) != UPDATE_OK) {
		fprintf(stderr, "update: %s: %s; not installing it\n", relname, err);
		goto done;
	}

	time_t now = time(NULL);
	struct tm local;
	long long after = 0;
	localtime_r(&now, &local);
	enum update_action action = update_decide(&p, &r, missing ? NULL : current, (long long)now,
	                                          local.tm_hour * 60 + local.tm_min, &after);
	if (now_flag && (action == UPDATE_WAIT || action == UPDATE_WINDOW))
		action = UPDATE_INSTALL;
	if (action == UPDATE_CURRENT) {
		printf("%s is up to date (%s).\n", p.name, current);
		status = 0;
		goto done;
	}
	if (action == UPDATE_WAIT) {
		char when[32];
		update_format_time(after, when, sizeof when);
		printf("%s %s is newer than the schedule's wait; it installs after %s.\n", p.name, r.version, when);
		status = 0;
		goto done;
	}
	if (action == UPDATE_WINDOW) {
		printf("%s %s is ready; it installs during the schedule's window (%02d:%02d-%02d:%02d).\n", p.name,
		       r.version, p.window_start / 60, p.window_start % 60, p.window_end / 60, p.window_end % 60);
		status = 0;
		goto done;
	}

	platform(here, sizeof here);
	const struct update_file *f = update_file_for(&r, here);
	if (!f) {
		fprintf(stderr, "update: %s %s has no file for %s\n", p.name, r.version, here);
		goto done;
	}
	if (install(&p, f, dir, path) != 0)
		goto done;
	printf("Updated %s to %s.\n", path, r.version);
	if (p.restart[0]) {
		char *argv[] = { "/bin/sh", "-c", p.restart, NULL };
		printf("Running: %s\n", p.restart);
		fflush(stdout);
		if (run(argv, NULL, 0) != 0) {
			fprintf(stderr, "update: the restart command failed\n");
			goto done;
		}
	}
	status = 0;
done:
	remove_tree(dir);
	return status;
}

/* Every *.update file in dir (or, with dir NULL, the only one here). */
static int update_dir(const char *dir, int now_flag)
{
	char found[UPDATE_MAX_FILES][1024];
	int n = 0, status = 0;
	DIR *d = opendir(dir ? dir : ".");
	struct dirent *e;
	if (!d) {
		fprintf(stderr, "update: can't read %s\n", dir ? dir : ".");
		return 1;
	}
	while ((e = readdir(d)) != NULL && n < UPDATE_MAX_FILES)
		if (has_suffix(e->d_name, ".update") && strlen(e->d_name) > 7)
			snprintf(found[n++], sizeof found[0], "%s/%s", dir ? dir : ".", e->d_name);
	closedir(d);
	if (!dir && n != 1) {
		fprintf(stderr, n ? "update: more than one .update file here; name one, or the directory\n"
		                  : "update: no .update file here; name one\n");
		return 1;
	}
	for (int i = 0; i < n; i++)
		if (update_one(found[i], now_flag) != 0)
			status = 1;
	return status;
}

static int do_check(int argc, char **argv)
{
	int status = 0;
	for (int i = 0; i < argc; i++) {
		struct update_policy p;
		if (load_policy(argv[i], &p) != 0)
			status = 1;
		else
			printf("%s: ok\n", argv[i]);
	}
	return status;
}

static int do_keygen(const char *keyfile)
{
	uint8_t seed[32], secret[64], pub[32];
	char b64[128], line[160];
	if (access(keyfile, F_OK) == 0) {
		fprintf(stderr, "update: %s already exists; not overwriting it\n", keyfile);
		return 1;
	}
	if (random_bytes(seed, sizeof seed) != 0) {
		fprintf(stderr, "update: no randomness available\n");
		return 1;
	}
	update_keypair(secret, pub, seed);
	update_base64_encode(secret, sizeof secret, b64);
	int n = snprintf(line, sizeof line, "ed25519-secret:%s\n", b64);
	memset(secret, 0, sizeof secret);
	memset(b64, 0, sizeof b64);
	int bad = write_file(keyfile, line, (size_t)n, 0600);
	memset(line, 0, sizeof line);
	if (bad) {
		fprintf(stderr, "update: can't write %s\n", keyfile);
		return 1;
	}
	update_base64_encode(pub, sizeof pub, b64);
	printf("Wrote %s. Keep it secret. Add this line to your .update file:\n\nkey ed25519:%s\n", keyfile, b64);
	return 0;
}

/* Find "linux/amd64" and the like in a release file's name
 * ("mux_1.4.2_linux_amd64.tar.gz"); -1 if it doesn't say. */
static int guess_platform(const char *name, char *out, size_t outlen)
{
	static const char *oses[][2] = { { "linux", "linux" }, { "darwin", "darwin" }, { "macos", "darwin" },
	                                 { "freebsd", "freebsd" }, { "openbsd", "openbsd" }, { "netbsd", "netbsd" } };
	static const char *arches[][2] = { { "amd64", "amd64" }, { "x86_64", "amd64" }, { "arm64", "arm64" },
	                                   { "aarch64", "arm64" }, { "386", "386" }, { "i386", "386" },
	                                   { "armv7", "arm" }, { "arm", "arm" } };
	const char *os = NULL, *arch = NULL;
	char word[64];
	for (const char *s = name; *s;) {
		size_t n = strcspn(s, "_-.");
		if (n > 0 && n < sizeof word) {
			memcpy(word, s, n);
			word[n] = '\0';
			for (size_t i = 0; i < sizeof oses / sizeof oses[0]; i++)
				if (!os && strcmp(word, oses[i][0]) == 0)
					os = oses[i][1];
			for (size_t i = 0; i < sizeof arches / sizeof arches[0]; i++)
				if (!arch && strcmp(word, arches[i][0]) == 0)
					arch = arches[i][1];
		}
		s += n + (s[n] != '\0');
	}
	/* "x86_64" splits on "_"; catch it whole too. */
	if (!arch && strstr(name, "x86_64"))
		arch = "amd64";
	if (!os || !arch)
		return -1;
	snprintf(out, outlen, "%s/%s", os, arch);
	return 0;
}

static int do_release(int argc, char **argv)
{
	static struct update_release r, back;
	static char out[UPDATE_FILE_MAX];
	uint8_t secret[64], sig[64];
	char keytext[256], err[512], b64[128], path[UPDATE_NAME_MAX + 16];

	if (argc < 4)
		return usage();
	long kn = read_file(argv[0], keytext, sizeof keytext);
	keytext[kn < 0 ? 0 : strcspn(keytext, "\r\n")] = '\0';
	if (kn < 0 || strncmp(keytext, "ed25519-secret:", 15) != 0 ||
	    update_base64_decode(keytext + 15, secret, sizeof secret) != 0) {
		fprintf(stderr, "update: %s isn't a key from \"update keygen\"\n", argv[0]);
		return 1;
	}
	memset(keytext, 0, sizeof keytext);

	memset(&r, 0, sizeof r);
	snprintf(r.name, sizeof r.name, "%s", argv[1]);
	snprintf(r.version, sizeof r.version, "%s", argv[2][0] == 'v' ? argv[2] + 1 : argv[2]);
	r.published = (long long)time(NULL);
	for (int i = 3; i < argc; i++) {
		if (r.nfiles == UPDATE_MAX_FILES) {
			fprintf(stderr, "update: at most %d files\n", UPDATE_MAX_FILES);
			return 1;
		}
		struct update_file *f = &r.files[r.nfiles++];
		const char *eq = strchr(argv[i], '='), *file = eq ? eq + 1 : argv[i];
		const char *base = strrchr(file, '/');
		base = base ? base + 1 : file;
		snprintf(f->name, sizeof f->name, "%s", base);
		if (eq)
			snprintf(f->platform, sizeof f->platform, "%.*s", (int)(eq - argv[i]), argv[i]);
		else if (guess_platform(base, f->platform, sizeof f->platform) != 0) {
			fprintf(stderr, "update: can't tell the platform of %s; write it as linux/amd64=%s\n", base, file);
			return 1;
		}
		if (sha256_file(file, f->sha256) != 0) {
			fprintf(stderr, "update: can't read %s\n", file);
			return 1;
		}
	}
	int n = update_format_release(&r, out, sizeof out);
	/* Parse what we wrote, so a release we sign is one updaters accept. */
	if (n < 0 || update_parse_release(out, (size_t)n, &back, err, sizeof err) != 0) {
		fprintf(stderr, "update: %s\n", n < 0 ? "release is too large" : err);
		return 1;
	}
	update_sign(sig, secret, out, (size_t)n);
	memset(secret, 0, sizeof secret);
	update_base64_encode(sig, sizeof sig, b64);
	strcat(b64, "\n");
	snprintf(path, sizeof path, "%s.release", r.name);
	if (write_file(path, out, (size_t)n, 0644) != 0) {
		fprintf(stderr, "update: can't write %s\n", path);
		return 1;
	}
	strcat(path, ".sig");
	if (write_file(path, b64, strlen(b64), 0644) != 0) {
		fprintf(stderr, "update: can't write %s\n", path);
		return 1;
	}
	fputs(out, stdout);
	printf("\nWrote %s.release and %s. Publish them next to the files they list.\n", r.name, path);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 2 && (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "version") == 0)) {
		printf("update %s\n", UPDATE_VERSION);
		return 0;
	}
	if (argc == 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "help") == 0)) {
		usage();
		return 0;
	}
	if (argc == 2 && strcmp(argv[1], "self") == 0)
		return update_self(argv[0]);
	if (argc >= 2 && strcmp(argv[1], "check") == 0)
		return argc > 2 ? do_check(argc - 2, argv + 2) : usage();
	if (argc >= 2 && strcmp(argv[1], "keygen") == 0)
		return argc <= 3 ? do_keygen(argc == 3 ? argv[2] : "update.key") : usage();
	if (argc >= 2 && strcmp(argv[1], "release") == 0)
		return do_release(argc - 2, argv + 2);

	int now_flag = 0, i = 1;
	if (i < argc && strcmp(argv[i], "--now") == 0)
		now_flag = 1, i++;
	if (argc - i > 1 || (i < argc && argv[i][0] == '-'))
		return usage();
	if (i == argc)
		return update_dir(NULL, now_flag);
	struct stat st;
	if (stat(argv[i], &st) == 0 && S_ISDIR(st.st_mode))
		return update_dir(argv[i], now_flag);
	return update_one(argv[i], now_flag);
}
