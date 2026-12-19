//go:build fuzz

// Package core calls the C core, so the fuzz tests can compare it with the Go
// package. Results are text in conformance/'s format. Only "make fuzz" builds it.
package core

/*
#include <stdlib.h>
#include "../../../c/tests/describe.h"

static void policy(const char *text, size_t len, char *out)
{
	struct update_policy p;
	char err[512];
	if (update_parse_policy(text, len, &p, err, sizeof err) != 0)
		describe_error(err, out, DESCRIBE_MAX);
	else
		describe_policy(&p, out, DESCRIBE_MAX);
}

static void release(const char *text, size_t len, char *out)
{
	static struct update_release r;
	char err[512];
	if (update_parse_release(text, len, &r, err, sizeof err) != 0)
		describe_error(err, out, DESCRIBE_MAX);
	else
		describe_release(&r, out, DESCRIBE_MAX);
}

static int open_release(const char *policy, size_t policylen, const char *text, size_t len, const char *sig)
{
	static struct update_release r;
	struct update_policy p;
	char err[512];
	if (update_parse_policy(policy, policylen, &p, err, sizeof err) != 0)
		return -1;
	return update_open(&p, text, len, sig, &r, err, sizeof err);
}

static int decide(const char *policy, size_t policylen, const char *text, size_t len, const char *installed,
                  long long now, int minute, long long *after)
{
	static struct update_release r;
	struct update_policy p;
	char err[512];
	if (update_parse_policy(policy, policylen, &p, err, sizeof err) != 0 ||
	    update_parse_release(text, len, &r, err, sizeof err) != 0)
		return -1;
	return update_decide(&p, &r, installed, now, minute, after);
}
*/
import "C"

import "unsafe"

// bytes copies b to memory of exactly its size, so AddressSanitizer catches
// a read past its end.
func bytes(b []byte) (*C.char, C.size_t, func()) {
	p := C.CBytes(b)
	return (*C.char)(p), C.size_t(len(b)), func() { C.free(p) }
}

func describe(text []byte, fn func(*C.char, C.size_t, *C.char)) string {
	in, n, free := bytes(text)
	defer free()
	out := (*C.char)(C.malloc(C.DESCRIBE_MAX))
	defer C.free(unsafe.Pointer(out))
	fn(in, n, out)
	return C.GoString(out)
}

// Policy parses a .update file and describes it, or its error.
func Policy(text []byte) string {
	return describe(text, func(in *C.char, n C.size_t, out *C.char) { C.policy(in, n, out) })
}

// Release parses a .release file and describes it, or its error.
func Release(text []byte) string {
	return describe(text, func(in *C.char, n C.size_t, out *C.char) { C.release(in, n, out) })
}

// Open opens a release: "ok", "signature", "invalid" or "name". sig can't
// hold a NUL byte, and policy must be valid.
func Open(policy, release []byte, sig string) string {
	p, pn, freePolicy := bytes(policy)
	defer freePolicy()
	r, rn, freeRelease := bytes(release)
	defer freeRelease()
	s := C.CString(sig)
	defer C.free(unsafe.Pointer(s))
	return [...]string{"bad policy", "ok", "signature", "invalid", "name"}[C.open_release(p, pn, r, rn, s)+1]
}

// Decide returns the action as a number in the order both implementations
// share, and when a wait ends. installed can't hold a NUL byte; policy and
// release must be valid, or the action is -1.
func Decide(policy, release []byte, installed string, now int64, minute int) (int, int64) {
	p, pn, freePolicy := bytes(policy)
	defer freePolicy()
	r, rn, freeRelease := bytes(release)
	defer freeRelease()
	v := C.CString(installed)
	defer C.free(unsafe.Pointer(v))
	var after C.longlong
	action := C.decide(p, pn, r, rn, v, C.longlong(now), C.int(minute), &after)
	return int(action), int64(after)
}
