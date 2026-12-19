/*
 * describe.h: what a parse produced, as the text conformance/ expects. Shared by
 * the C conformance test and the fuzz tests, which compare the C core to Go's.
 */
#ifndef DESCRIBE_H
#define DESCRIBE_H

#include "../lib/update.h"

#include <stdio.h>

#define DESCRIBE_MAX 32768 /* fits the largest policy or release */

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

#endif
