/* sys.c: see sys.h. */
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#define _DARWIN_C_SOURCE
#include "sys.h"
#include "../lib/update.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/random.h>
#endif

long read_file(const char *path, char *buf, size_t cap)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return -1;
	size_t n = fread(buf, 1, cap, f);
	int bad = ferror(f) || n == cap;
	fclose(f);
	if (bad)
		return -1;
	buf[n] = '\0';
	return (long)n;
}

int write_file(const char *path, const void *data, size_t len, int mode)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, mode);
	if (fd < 0)
		return -1;
	const char *p = data;
	while (len > 0) {
		ssize_t n = write(fd, p, len);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			close(fd);
			return -1;
		}
		p += n;
		len -= (size_t)n;
	}
	if (fchmod(fd, mode) != 0 || fsync(fd) != 0) {
		close(fd);
		return -1;
	}
	return close(fd);
}

int copy_file(const char *from, const char *to, int mode)
{
	int in = open(from, O_RDONLY);
	if (in < 0)
		return -1;
	int out = open(to, O_WRONLY | O_CREAT | O_TRUNC, mode);
	if (out < 0) {
		close(in);
		return -1;
	}
	char buf[65536];
	ssize_t n;
	int ok = 1;
	while (ok && (n = read(in, buf, sizeof buf)) != 0) {
		if (n < 0) {
			ok = errno == EINTR;
			continue;
		}
		for (ssize_t o = 0, w; ok && o < n; o += w)
			if ((w = write(out, buf + o, (size_t)(n - o))) < 0)
				ok = 0;
	}
	close(in);
	if (!ok || fchmod(out, mode) != 0 || fsync(out) != 0) {
		close(out);
		return -1;
	}
	return close(out);
}

int run(char *const argv[], char *out, size_t outlen)
{
	int fds[2];
	if (out && pipe(fds) != 0)
		return -1;
	pid_t pid = fork();
	if (pid < 0) {
		if (out) {
			close(fds[0]);
			close(fds[1]);
		}
		return -1;
	}
	if (pid == 0) {
		if (out) {
			dup2(fds[1], 1);
			dup2(fds[1], 2);
			close(fds[0]);
			close(fds[1]);
		}
		execvp(argv[0], argv);
		_exit(127);
	}
	if (out) {
		size_t used = 0;
		char sink[4096];
		ssize_t n;
		close(fds[1]);
		/* Keep reading past outlen so the child never blocks on a full pipe. */
		while ((n = read(fds[0], used + 1 < outlen ? out + used : sink,
		                 used + 1 < outlen ? outlen - 1 - used : sizeof sink)) != 0) {
			if (n < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			if (used + 1 < outlen)
				used += (size_t)n;
		}
		out[used] = '\0';
		close(fds[0]);
	}
	int status;
	while (waitpid(pid, &status, 0) < 0)
		if (errno != EINTR)
			return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

int fetch(const char *source, const char *name, const char *dest)
{
	char url[2048];
	if ((size_t)snprintf(url, sizeof url, "%s%s", source, name) >= sizeof url)
		return -1;
	if (source[0] == '/')
		return copy_file(url, dest, 0600);
	char *argv[] = { "curl", "--fail", "--silent", "--show-error", "--location",
	                 "--proto", "=https", "--proto-redir", "=https", "--tlsv1.2",
	                 "--max-time", "900", "--output", (char *)dest, url, NULL };
	return run(argv, NULL, 0) == 0 ? 0 : -1;
}

int make_dirs(const char *dir, int mode)
{
	char buf[4096];
	if ((size_t)snprintf(buf, sizeof buf, "%s", dir) >= sizeof buf)
		return -1;
	for (char *s = buf + 1; *s; s++)
		if (*s == '/') {
			*s = '\0';
			if (mkdir(buf, (mode_t)mode) != 0 && errno != EEXIST)
				return -1;
			*s = '/';
		}
	return mkdir(buf, (mode_t)mode) != 0 && errno != EEXIST ? -1 : 0;
}

static int remove_one(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
	(void)st, (void)flag, (void)ftw;
	return remove(path);
}

void remove_tree(const char *dir)
{
	nftw(dir, remove_one, 16, FTW_DEPTH | FTW_PHYS);
}

void platform(char *out, size_t outlen)
{
	struct utsname u;
	char os[sizeof u.sysname];
	const char *arch;
	if (uname(&u) != 0) {
		snprintf(out, outlen, "unknown/unknown");
		return;
	}
	snprintf(os, sizeof os, "%s", u.sysname);
	for (char *c = os; *c; c++)
		*c = (char)tolower((unsigned char)*c);
	if (strcmp(u.machine, "x86_64") == 0 || strcmp(u.machine, "amd64") == 0)
		arch = "amd64";
	else if (strcmp(u.machine, "aarch64") == 0 || strcmp(u.machine, "arm64") == 0)
		arch = "arm64";
	else if (strncmp(u.machine, "armv7", 5) == 0)
		arch = "arm";
	else if (strcmp(u.machine, "i686") == 0 || strcmp(u.machine, "i386") == 0)
		arch = "386";
	else
		arch = u.machine;
	snprintf(out, outlen, "%s/%s", os, arch);
}

int find_on_path(const char *name, char *out, size_t outlen)
{
	const char *path = getenv("PATH");
	if (!path)
		return -1;
	while (*path) {
		size_t n = strcspn(path, ":");
		if (n > 0 && (size_t)snprintf(out, outlen, "%.*s/%s", (int)n, path, name) < outlen &&
		    access(out, X_OK) == 0)
			return 0;
		path += n + (path[n] == ':');
	}
	return -1;
}

int sha256_file(const char *path, uint8_t out[32])
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return -1;
	struct update_sha256 c;
	static unsigned char buf[65536];
	size_t n;
	update_sha256_init(&c);
	while ((n = fread(buf, 1, sizeof buf, f)) > 0)
		update_sha256_add(&c, buf, n);
	int bad = ferror(f);
	fclose(f);
	if (bad)
		return -1;
	update_sha256_end(&c, out);
	return 0;
}

int random_bytes(void *buf, size_t len)
{
	return getentropy(buf, len);
}
