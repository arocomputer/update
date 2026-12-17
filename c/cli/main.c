/*
 * update: keeps programs current by reading their <program>.update files.
 * A host for the core in lib/: this file does the downloading, replacing
 * and restarting that the core leaves out.
 *
 *   update [--now] [FILE.update | DIR]   install newer signed releases
 *   update status [FILE.update | DIR]    say what update would do, doing nothing
 *   update watch [DIR]                   keep looking, as a long-running service
 *   update service [install|uninstall] [DIR]
 *                                        run "update watch" at boot (systemd, launchd)
 *   update rollback FILE.update          put the previous version back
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
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#ifndef UPDATE_VERSION
#define UPDATE_VERSION "0.0.0"
#endif

/* update's own .update file, built in for "update self". The key signs
 * update's releases; .github/release/verify.sh reads it from here. */
#define SELF_KEY "TauNTawFzQTbXYeSxDsSYt1AOx5L2srLIclpTSMfOZ0="
static const char self_policy[] = "update update\nsource github.com/arocomputer/update\nkey ed25519:" SELF_KEY "\n";

/* Where "update watch" and "update service" look by default. */
#define ROOT_DIR "/etc/update"
#define LAUNCHD_LABEL "io.github.arocomputer.update"

static char text[UPDATE_FILE_MAX], sigtext[UPDATE_FILE_MAX];

/* How update_policy runs: install, install ignoring the schedule, or only say. */
enum mode { INSTALL, NOW, STATUS };

/* What one look at a program found, so "update watch" can plan the next. */
struct look {
	long long next;   /* when to look again (Unix seconds); 0 = after the policy's every */
	int installed;    /* a new version went in and passed restart and check */
	int deferred;     /* before said "not now" */
	char refused[64]; /* a version that failed restart or check; skipped until a newer one */
};

static int usage(void)
{
	fputs("usage:\n"
	      "  update [--now] [FILE.update | DIR]  install newer signed releases (default: the .update file here)\n"
	      "  update status [FILE.update | DIR]   say what update would do, without doing it\n"
	      "  update watch [DIR]                  keep programs current until stopped (default: " ROOT_DIR
	      " as root,\n"
	      "                                      else ~/.config/update); SIGHUP looks right away\n"
	      "  update service [install|uninstall] [DIR]\n"
	      "                                      show, install or remove the service that runs \"update watch\"\n"
	      "  update rollback FILE.update         put back the version before the last update\n"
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

/* As root, a .update file's commands run as root, so refuse one that anyone
 * but root could have written. Other users run their own files. */
static int trusted(const char *path)
{
	struct stat st;
	if (geteuid() != 0)
		return 1;
	if (stat(path, &st) == 0 && st.st_uid == 0 && !(st.st_mode & 022))
		return 1;
	fprintf(stderr, "update: %s runs commands as root, so it must be owned and writable only by root\n", path);
	return 0;
}

static int load_policy(const char *path, struct update_policy *p)
{
	char err[512];
	if (!trusted(path))
		return -1;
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

/* The default directory of .update files for watch and service. */
static void default_dir(char *out, size_t outlen)
{
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (geteuid() == 0)
		snprintf(out, outlen, ROOT_DIR);
	else if (xdg && *xdg)
		snprintf(out, outlen, "%s/update", xdg);
	else
		snprintf(out, outlen, "%s/.config/update", home ? home : "");
}

/* path made absolute against the working directory (symlinks kept). */
static int absolute(const char *path, char *out, size_t outlen)
{
	char cwd[PATH_MAX];
	if (path[0] == '/')
		return (size_t)snprintf(out, outlen, "%s", path) < outlen ? 0 : -1;
	if (!getcwd(cwd, sizeof cwd))
		return -1;
	while (path[0] == '.' && path[1] == '/')
		path += 2;
	return (size_t)snprintf(out, outlen, "%s/%s", cwd, path) < outlen ? 0 : -1;
}

/* The running update binary, from argv[0] or PATH, as an absolute path. */
static int self_path(const char *argv0, char *out, size_t outlen)
{
	char found[PATH_MAX];
	if (strchr(argv0, '/'))
		return absolute(argv0, out, outlen);
	if (find_on_path(argv0, found, sizeof found) != 0)
		return -1;
	return absolute(found, out, outlen);
}

/* Where p's program lives: its path directive, or its name on PATH. */
static int program_path(const struct update_policy *p, const char *label, char *out, size_t outlen)
{
	if (p->path[0])
		return snprintf(out, outlen, "%s", p->path) < (int)outlen ? 0 : -1;
	if (find_on_path(p->name, out, outlen) == 0)
		return 0;
	fprintf(stderr, "update: can't find %s on PATH; add \"path /where/it/lives\" to %s\n", p->name, label);
	return -1;
}

/* Tell a policy's commands what is going on, through the environment. */
static void command_env(const struct update_policy *p, const char *path, const char *version, const char *previous)
{
	setenv("UPDATE_NAME", p->name, 1);
	setenv("UPDATE_PATH", path, 1);
	setenv("UPDATE_VERSION", version, 1);
	setenv("UPDATE_PREVIOUS", previous, 1);
}

/* Run one of a policy's shell commands, saying so first; its exit status. */
static int shell(const char *what, const char *cmd)
{
	char *argv[] = { "/bin/sh", "-c", (char *)cmd, NULL };
	printf("Running %s: %s\n", what, cmd);
	fflush(stdout);
	return run(argv, NULL, 0);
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

static int update_policy(struct update_policy *pp, const char *file, enum mode mode, struct look *look);

static int update_one(const char *file, enum mode mode)
{
	struct update_policy p;
	if (load_policy(file, &p) != 0)
		return 1;
	return update_policy(&p, file, mode, NULL);
}

/* The built-in policy, for the update binary at argv0. */
static int self_policy_for(const char *argv0, struct update_policy *p)
{
	char err[512];
	if (update_parse_policy(self_policy, sizeof self_policy - 1, p, err, sizeof err) != 0) {
		fprintf(stderr, "update: built-in policy: %s\n", err);
		return -1;
	}
	if (self_path(argv0, p->path, sizeof p->path) != 0) {
		fprintf(stderr, "update: can't find %s on PATH\n", argv0);
		return -1;
	}
	return 0;
}

/* "update self": the built-in policy, for the binary that is running. */
static int update_self(const char *argv0)
{
	struct update_policy p;
	if (self_policy_for(argv0, &p) != 0)
		return 1;
	return update_policy(&p, "update self", NOW, NULL);
}

/* Look at p's newest release and act on it as mode says: install it when
 * it's newer, the pin takes it, the schedule allows (NOW skips the schedule)
 * and before agrees; keep the old version as PATH.previous; run restart and
 * check, and roll back if either fails. STATUS only says what would happen.
 * file names p in messages; look, when given, is filled in for watch. */
static int update_policy(struct update_policy *pp, const char *file, enum mode mode, struct look *look)
{
	struct update_policy p = *pp;
	static struct update_release r;
	char dir[] = "/tmp/update-XXXXXX", path[UPDATE_LINE_MAX], here[64], err[512], current[64] = "";
	char relname[UPDATE_NAME_MAX + 16], signame[UPDATE_NAME_MAX + 20];
	char relpath[2048], sigpath[2048], previous[UPDATE_LINE_MAX + 16];
	int status = 1;

	if (program_path(&p, file, path, sizeof path) != 0)
		return 1;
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
	if (mode == NOW && (action == UPDATE_WAIT || action == UPDATE_WINDOW))
		action = UPDATE_INSTALL;
	status = 0;
	if (action == UPDATE_CURRENT) {
		printf("%s is up to date (%s).\n", p.name, current);
		goto done;
	}
	if (look && look->refused[0] && update_version_compare(r.version, look->refused) <= 0) {
		printf("%s %s failed its restart or check; waiting for a newer release.\n", p.name, r.version);
		goto done;
	}
	if (action == UPDATE_PINNED) {
		printf("%s %s is outside \"pin %s\"; staying on %s.\n", p.name, r.version, p.pin, current);
		goto done;
	}
	if (action == UPDATE_WAIT) {
		char when[32];
		update_format_time(after, when, sizeof when);
		printf("%s %s is newer than the schedule's wait; it installs after %s.\n", p.name, r.version, when);
		if (look)
			look->next = after;
		goto done;
	}
	if (action == UPDATE_WINDOW) {
		printf("%s %s is ready; it installs during the schedule's window (%02d:%02d-%02d:%02d).\n", p.name,
		       r.version, p.window_start / 60, p.window_start % 60, p.window_end / 60, p.window_end % 60);
		if (look) {
			int minute = local.tm_hour * 60 + local.tm_min;
			look->next = (long long)now - local.tm_sec + 60LL * ((p.window_start - minute + 1440) % 1440);
		}
		goto done;
	}
	if (mode == STATUS) {
		printf("%s %s is ready to install (installed: %s).\n", p.name, r.version, missing ? "none" : current);
		goto done;
	}
	status = 1;
	command_env(&p, path, r.version, current);
	if (p.before[0]) {
		int code = shell("before", p.before);
		if (code != 0) {
			printf("%s %s: before exited %d, so not now; trying again later.\n", p.name, r.version, code);
			if (look)
				look->deferred = 1;
			status = 0;
			goto done;
		}
	}

	platform(here, sizeof here);
	const struct update_file *f = update_file_for(&r, here);
	if (!f) {
		fprintf(stderr, "update: %s %s has no file for %s\n", p.name, r.version, here);
		goto done;
	}
	snprintf(previous, sizeof previous, "%s.previous", path);
	if (!missing && copy_file(path, previous, 0755) != 0) {
		fprintf(stderr, "update: can't keep the old version at %s: %s\n", previous, strerror(errno));
		goto done;
	}
	if (install(&p, f, dir, path) != 0)
		goto done;
	printf("Updated %s to %s.\n", path, r.version);
	if ((!p.restart[0] || shell("restart", p.restart) == 0) && (!p.check[0] || shell("check", p.check) == 0)) {
		if (p.check[0])
			printf("%s %s passed its check.\n", p.name, r.version);
		if (look)
			look->installed = 1;
		status = 0;
		goto done;
	}
	if (look)
		snprintf(look->refused, sizeof look->refused, "%s", r.version);
	if (missing) {
		fprintf(stderr, "update: %s %s failed its restart or check, and there is no earlier version to go back to\n",
		        p.name, r.version);
		goto done;
	}
	if (rename(previous, path) != 0) {
		fprintf(stderr, "update: %s %s failed its restart or check, and putting %s back failed: %s\n", p.name,
		        r.version, previous, strerror(errno));
		goto done;
	}
	fprintf(stderr, "update: %s %s failed its restart or check; rolled back to %s\n", p.name, r.version, current);
	command_env(&p, path, current, r.version);
	if (p.restart[0])
		shell("restart", p.restart);
done:
	remove_tree(dir);
	return status;
}

/* The *.update files in dir, at most UPDATE_MAX_FILES; -1 if it can't be read. */
static int list_updates(const char *dir, char found[][1024])
{
	int n = 0;
	DIR *d = opendir(dir);
	struct dirent *e;
	if (!d)
		return -1;
	while ((e = readdir(d)) != NULL && n < UPDATE_MAX_FILES)
		if (has_suffix(e->d_name, ".update") && strlen(e->d_name) > 7)
			snprintf(found[n++], 1024, "%s/%s", dir, e->d_name);
	closedir(d);
	return n;
}

/* Every *.update file in dir (or, with dir NULL, the only one here). */
static int update_dir(const char *dir, enum mode mode)
{
	static char found[UPDATE_MAX_FILES][1024];
	int status = 0, n = list_updates(dir ? dir : ".", found);
	if (n < 0) {
		fprintf(stderr, "update: can't read %s\n", dir ? dir : ".");
		return 1;
	}
	if (dir && !trusted(dir))
		return 1;
	if (!dir && n != 1) {
		fprintf(stderr, n ? "update: more than one .update file here; name one, or the directory\n"
		                  : "update: no .update file here; name one\n");
		return 1;
	}
	for (int i = 0; i < n; i++)
		if (update_one(found[i], mode) != 0)
			status = 1;
	return status;
}

/* "update rollback": put PATH.previous back and run restart. */
static int do_rollback(const char *file)
{
	struct update_policy p;
	char path[UPDATE_LINE_MAX], previous[UPDATE_LINE_MAX + 16], from[64] = "", to[64] = "";
	if (load_policy(file, &p) != 0 || program_path(&p, file, path, sizeof path) != 0)
		return 1;
	snprintf(previous, sizeof previous, "%s.previous", path);
	if (access(previous, F_OK) != 0) {
		fprintf(stderr, "update: no earlier version of %s is kept at %s\n", p.name, previous);
		return 1;
	}
	installed_version(path, from, sizeof from);
	if (rename(previous, path) != 0) {
		fprintf(stderr, "update: can't put %s back: %s\n", previous, strerror(errno));
		return 1;
	}
	if (installed_version(path, to, sizeof to) != 0)
		snprintf(to, sizeof to, "the previous version");
	printf("Rolled %s back from %s to %s.\n", path, from[0] ? from : "?", to);
	command_env(&p, path, to, from);
	if (p.restart[0] && shell("restart", p.restart) != 0)
		return 1;
	printf("update installs the newer release again on its next look; to stay, add \"pin %s\" to %s.\n", to, file);
	return 0;
}

static volatile sig_atomic_t got_hup, got_stop;

static void on_signal(int sig)
{
	if (sig == SIGHUP)
		got_hup = 1;
	else
		got_stop = 1;
}

/* A random number of seconds in [0, span], so many machines don't look at once. */
static long long jitter(long long span)
{
	uint32_t x = 0;
	random_bytes(&x, sizeof x);
	return span > 0 ? (long long)(x % (uint32_t)(span + 1)) : 0;
}

/* "update watch": look after every .update file in dir until SIGTERM. Each
 * program is looked at every "schedule every" (1h by default), at the exact
 * moment its wait ends or its window opens, and right away when its file
 * changes or update gets SIGHUP. When a program writes its "request" file,
 * it's looked at within a minute ignoring the schedule, as --now does; if
 * before puts that off, the request stands and it looks again five minutes
 * later. Files may come and go while it runs. A released update also keeps
 * itself current, then restarts in place. */
static int do_watch(const char *dir, char **argv)
{
	struct entry {
		char file[1024];
		long long due, mtime;
		char request[UPDATE_LINE_MAX]; /* the policy's request file, from its last load */
		long long asked;               /* the request acted on last (its mtime), or when first seen */
		int now;                       /* a request stands: the next look ignores the schedule */
		struct look look;
	};
	static struct entry e[UPDATE_MAX_FILES], old[UPDATE_MAX_FILES];
	static char found[UPDATE_MAX_FILES][1024];
	struct look self_look = { 0 };
	long long self_due = 0;
	int n = 0, unreadable = 0;
	int self = strcmp(UPDATE_VERSION, "0.0.0") != 0;

	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_signal;
	sa.sa_flags = SA_RESTART;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGHUP, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	setvbuf(stdout, NULL, _IOLBF, 0);
	printf("update %s: watching %s\n", UPDATE_VERSION, dir);

	while (!got_stop) {
		int m = list_updates(dir, found);
		if (m < 0 || !trusted(dir)) {
			if (!unreadable++)
				fprintf(stderr, "update: can't use %s; looking again every minute\n", dir);
			m = 0;
		} else
			unreadable = 0;
		memcpy(old, e, sizeof e);
		int was = n;
		n = m;
		for (int i = 0; i < n; i++) {
			struct stat st;
			int j = 0;
			while (j < was && strcmp(old[j].file, found[i]) != 0)
				j++;
			if (j < was)
				e[i] = old[j];
			else {
				memset(&e[i], 0, sizeof e[i]);
				memcpy(e[i].file, found[i], sizeof e[i].file);
				e[i].asked = (long long)time(NULL);
			}
			if (stat(e[i].file, &st) == 0 && (long long)st.st_mtime != e[i].mtime)
				e[i].due = 0, e[i].mtime = (long long)st.st_mtime;
			if (e[i].request[0] && stat(e[i].request, &st) == 0 && (long long)st.st_mtime > e[i].asked) {
				printf("update: %s asks for its update now\n", e[i].request);
				e[i].asked = (long long)st.st_mtime;
				e[i].due = 0, e[i].now = 1;
			}
		}
		if (got_hup) {
			got_hup = 0;
			printf("update: SIGHUP; looking at everything now\n");
			for (int i = 0; i < n; i++)
				e[i].due = 0;
			self_due = 0;
		}

		long long now = (long long)time(NULL), wake = now + 60;
		for (int i = 0; i < n && !got_stop; i++) {
			struct update_policy p;
			if (e[i].due > now)
				goto planned;
			if (load_policy(e[i].file, &p) != 0) {
				e[i].due = now + 3600;
				goto planned;
			}
			memcpy(e[i].request, p.request, sizeof e[i].request);
			e[i].look.next = 0;
			e[i].look.deferred = 0;
			update_policy(&p, e[i].file, e[i].now ? NOW : INSTALL, &e[i].look);
			now = (long long)time(NULL);
			if (e[i].now && e[i].look.deferred) {
				e[i].due = now + 300;
			} else {
				e[i].now = 0;
				e[i].due = e[i].look.next > now ? e[i].look.next : now + p.every + jitter(p.every / 10);
			}
		planned:
			if (e[i].due < wake)
				wake = e[i].due;
		}
		if (self && self_due <= now && !got_stop) {
			struct update_policy p;
			if (self_policy_for(argv[0], &p) == 0) {
				self_look.installed = 0;
				update_policy(&p, "update self", INSTALL, &self_look);
				if (self_look.installed) {
					printf("update: restarting as the new version\n");
					execv(p.path, argv);
					fprintf(stderr, "update: can't restart as %s: %s\n", p.path, strerror(errno));
				}
			}
			now = (long long)time(NULL);
			self_due = now + 3600 + jitter(360);
		}
		if (self && self_due < wake)
			wake = self_due;
		if (wake > now && !got_stop && !got_hup)
			sleep((unsigned)(wake - now));
	}
	printf("update: stopping\n");
	return 0;
}

/* Run systemctl (as --user unless root); its exit status. */
static int systemctl(int user, const char *a, const char *b)
{
	char *argv[5];
	int i = 0;
	argv[i++] = "systemctl";
	if (user)
		argv[i++] = "--user";
	argv[i++] = (char *)a;
	if (b)
		argv[i++] = (char *)b;
	argv[i] = NULL;
	return run(argv, NULL, 0);
}

/* "update service": show, install or remove the service that runs "update
 * watch DIR" at boot: a systemd unit on Linux, a launchd job on macOS, for
 * the whole system as root or for this user otherwise. */
static int do_service(int argc, char **argv, const char *argv0)
{
	static char file[8192];
	char dir[PATH_MAX], self[PATH_MAX], unit[PATH_MAX], log[PATH_MAX], domain[64];
	const char *action = argc > 0 ? argv[0] : "show", *home = getenv("HOME");
	const char *xdg = getenv("XDG_CONFIG_HOME");
	int root = geteuid() == 0, n;
	struct utsname u;

	if ((strcmp(action, "show") && strcmp(action, "install") && strcmp(action, "uninstall")) || argc > 2)
		return usage();
	if (argc > 1 ? absolute(argv[1], dir, sizeof dir) != 0 : (default_dir(dir, sizeof dir), 0))
		return usage();
	if (self_path(argv0, self, sizeof self) != 0) {
		fprintf(stderr, "update: can't find %s on PATH\n", argv0);
		return 1;
	}
	if (strpbrk(self, " \t\n\"'\\$%<>&") || strpbrk(dir, " \t\n\"'\\$%<>&")) {
		fprintf(stderr, "update: %s or %s has spaces or special characters; write the service yourself, running \"update watch DIR\"\n", self, dir);
		return 1;
	}
	if (!root && !home) {
		fprintf(stderr, "update: HOME isn't set\n");
		return 1;
	}
	uname(&u);

	if (strcmp(u.sysname, "Darwin") == 0) {
		if (root)
			snprintf(unit, sizeof unit, "/Library/LaunchDaemons/" LAUNCHD_LABEL ".plist"),
			snprintf(log, sizeof log, "/var/log/update.log"), snprintf(domain, sizeof domain, "system");
		else
			snprintf(unit, sizeof unit, "%s/Library/LaunchAgents/" LAUNCHD_LABEL ".plist", home),
			snprintf(log, sizeof log, "%s/Library/Logs/update.log", home),
			snprintf(domain, sizeof domain, "gui/%u", (unsigned)getuid());
		n = snprintf(file, sizeof file,
		             "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
		             "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
		             "<!-- Written by \"update service install\"; edit it freely, or run that again to reset it. -->\n"
		             "<plist version=\"1.0\">\n<dict>\n"
		             "\t<key>Label</key><string>" LAUNCHD_LABEL "</string>\n"
		             "\t<key>ProgramArguments</key>\n"
		             "\t<array><string>%s</string><string>watch</string><string>%s</string></array>\n"
		             "\t<key>RunAtLoad</key><true/>\n\t<key>KeepAlive</key><true/>\n"
		             "\t<key>StandardOutPath</key><string>%s</string>\n"
		             "\t<key>StandardErrorPath</key><string>%s</string>\n"
		             "</dict>\n</plist>\n",
		             self, dir, log, log);
	} else if (access("/run/systemd/system", F_OK) == 0) {
		if (root)
			snprintf(unit, sizeof unit, "/etc/systemd/system/update.service");
		else if (xdg && *xdg)
			snprintf(unit, sizeof unit, "%s/systemd/user/update.service", xdg);
		else
			snprintf(unit, sizeof unit, "%s/.config/systemd/user/update.service", home);
		n = snprintf(file, sizeof file,
		             "# Written by \"update service install\"; edit it freely, or run that again to reset it.\n"
		             "# Logs: journalctl %s-u update. Look now: systemctl %sreload update.\n"
		             "[Unit]\n"
		             "Description=update: keeps the programs in %s current\n"
		             "Wants=network-online.target\n"
		             "After=network-online.target\n\n"
		             "[Service]\n"
		             "ExecStart=%s watch %s\n"
		             "ExecReload=/bin/kill -HUP $MAINPID\n"
		             "Restart=always\n"
		             "RestartSec=60\n\n"
		             "[Install]\n"
		             "WantedBy=%s\n",
		             root ? "" : "--user ", root ? "" : "--user ", dir, self, dir,
		             root ? "multi-user.target" : "default.target");
	} else {
		printf("No systemd or launchd here. Start this at boot with your init system:\n\n  %s watch %s\n", self, dir);
		return strcmp(action, "show") == 0 ? 0 : 1;
	}
	if (n < 0 || (size_t)n >= sizeof file)
		return 1;

	if (strcmp(action, "show") == 0) {
		printf("# %s\n%s", unit, file);
		printf("\n# \"update service install\" writes this and starts it; put .update files in %s.\n", dir);
		return 0;
	}
	int mac = strcmp(u.sysname, "Darwin") == 0;
	if (strcmp(action, "uninstall") == 0) {
		if (mac) {
			char target[128];
			snprintf(target, sizeof target, "%s/" LAUNCHD_LABEL, domain);
			char *argv_[] = { "launchctl", "bootout", target, NULL };
			run(argv_, NULL, 0);
		} else
			systemctl(!root, "stop", "update.service"), systemctl(!root, "disable", "update.service");
		if (unlink(unit) != 0 && errno != ENOENT) {
			fprintf(stderr, "update: can't remove %s: %s\n", unit, strerror(errno));
			return 1;
		}
		if (!mac)
			systemctl(!root, "daemon-reload", NULL);
		printf("Removed %s. The .update files in %s are untouched.\n", unit, dir);
		return 0;
	}

	char unitdir[PATH_MAX];
	snprintf(unitdir, sizeof unitdir, "%s", unit);
	*strrchr(unitdir, '/') = '\0';
	if (make_dirs(dir, 0755) != 0 || make_dirs(unitdir, 0755) != 0 || write_file(unit, file, (size_t)n, 0644) != 0) {
		fprintf(stderr, "update: can't write %s: %s\n", unit, strerror(errno));
		return 1;
	}
	int bad;
	if (mac) {
		char target[128];
		snprintf(target, sizeof target, "%s/" LAUNCHD_LABEL, domain);
		char *out_[] = { "launchctl", "bootout", target, NULL };
		char *in_[] = { "launchctl", "bootstrap", domain, unit, NULL };
		run(out_, sigtext, sizeof sigtext);
		bad = run(in_, NULL, 0) != 0;
	} else
		bad = systemctl(!root, "daemon-reload", NULL) != 0 || systemctl(!root, "enable", "update.service") != 0 ||
		      systemctl(!root, "restart", "update.service") != 0;
	if (bad) {
		fprintf(stderr, "update: wrote %s, but couldn't start it\n", unit);
		return 1;
	}
	printf("Installed and started %s.\nIt runs \"update watch %s\": put .update files there.\n", unit, dir);
	if (!root && !mac)
		printf("As a user service it runs while you're logged in; \"loginctl enable-linger\" keeps it running.\n");
	return 0;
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
	if (argc >= 2 && strcmp(argv[1], "status") == 0) {
		struct stat st;
		if (argc > 3)
			return usage();
		if (argc == 2)
			return update_dir(NULL, STATUS);
		return stat(argv[2], &st) == 0 && S_ISDIR(st.st_mode) ? update_dir(argv[2], STATUS) : update_one(argv[2], STATUS);
	}
	if (argc >= 2 && strcmp(argv[1], "watch") == 0) {
		char dir[PATH_MAX];
		if (argc > 3)
			return usage();
		if (argc == 3)
			snprintf(dir, sizeof dir, "%s", argv[2]);
		else
			default_dir(dir, sizeof dir);
		return do_watch(dir, argv);
	}
	if (argc >= 2 && strcmp(argv[1], "service") == 0)
		return do_service(argc - 2, argv + 2, argv[0]);
	if (argc >= 2 && strcmp(argv[1], "rollback") == 0)
		return argc == 3 ? do_rollback(argv[2]) : usage();
	if (argc >= 2 && strcmp(argv[1], "check") == 0)
		return argc > 2 ? do_check(argc - 2, argv + 2) : usage();
	if (argc >= 2 && strcmp(argv[1], "keygen") == 0)
		return argc <= 3 ? do_keygen(argc == 3 ? argv[2] : "update.key") : usage();
	if (argc >= 2 && strcmp(argv[1], "release") == 0)
		return do_release(argc - 2, argv + 2);

	enum mode mode = INSTALL;
	int i = 1;
	if (i < argc && strcmp(argv[i], "--now") == 0)
		mode = NOW, i++;
	if (argc - i > 1 || (i < argc && argv[i][0] == '-'))
		return usage();
	if (i == argc)
		return update_dir(NULL, mode);
	struct stat st;
	if (stat(argv[i], &st) == 0 && S_ISDIR(st.st_mode))
		return update_dir(argv[i], mode);
	return update_one(argv[i], mode);
}
