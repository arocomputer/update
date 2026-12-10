/* Unit tests for what conformance/ doesn't cover: hashing, base64, times,
 * signing, and finding versions in program output. Run with "make test". */
#include "../lib/update.h"

#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); } } while (0)

static int hash_is(const void *data, size_t len, const char *hex)
{
	uint8_t out[32];
	char got[65];
	update_sha256(data, len, out);
	for (int i = 0; i < 32; i++)
		snprintf(got + 2 * i, 3, "%02x", out[i]);
	return strcmp(got, hex) == 0;
}

static void test_sha256(void)
{
	char many[1000];
	memset(many, 'a', sizeof many);
	CHECK(hash_is("", 0, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
	CHECK(hash_is("abc", 3, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
	CHECK(hash_is(many, sizeof many, "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3"));

	/* Streaming in odd pieces gives the same digest. */
	struct update_sha256 c;
	uint8_t a[32], b[32];
	update_sha256_init(&c);
	for (size_t i = 0; i < sizeof many; i += 7)
		update_sha256_add(&c, many + i, sizeof many - i < 7 ? sizeof many - i : 7);
	update_sha256_end(&c, a);
	update_sha256(many, sizeof many, b);
	CHECK(memcmp(a, b, 32) == 0);
}

static void test_base64(void)
{
	uint8_t in[5] = { 0xff, 0x00, 0x10, 0x80, 0x7f }, out[5];
	char text[16];
	for (size_t n = 0; n <= sizeof in; n++) {
		update_base64_encode(in, n, text);
		CHECK(update_base64_decode(text, out, n) == 0 && memcmp(in, out, n) == 0);
	}
	CHECK(update_base64_decode("AB=C", out, 2) != 0);
	CHECK(update_base64_decode("AAAA", out, 2) != 0); /* wrong length */
}

static void test_time(void)
{
	char buf[32];
	long long times[] = { 0, 951782400, 1709208000, 4102444799 };
	for (size_t i = 0; i < sizeof times / sizeof times[0]; i++) {
		update_format_time(times[i], buf, sizeof buf);
		CHECK(update_parse_time(buf) == times[i]);
	}
	CHECK(update_parse_time("2024-02-29T12:00:00Z") == 1709208000);
	CHECK(update_parse_time("2024-02-29 12:00:00Z") < 0);
	CHECK(update_parse_time("2024-13-01T00:00:00Z") < 0);
}

static void test_sign(void)
{
	uint8_t seed[32] = { 1 }, secret[64], pub[32], sig[64];
	char b64[128], src[256], err[256];
	struct update_policy p;
	static struct update_release r;
	const char *rel = "release mux 1.0.0\npublished 2026-12-01T10:00:00Z\nfiles linux/amd64 mux sha256:"
	                  "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855\n";
	update_keypair(secret, pub, seed);
	CHECK(seed[0] == 0); /* wiped */
	update_base64_encode(pub, 32, b64);
	snprintf(src, sizeof src, "update mux\nsource /x\nkey ed25519:%s\n", b64);
	CHECK(update_parse_policy(src, strlen(src), &p, err, sizeof err) == 0);
	update_sign(sig, secret, rel, strlen(rel));
	update_base64_encode(sig, 64, b64);
	CHECK(update_open(&p, rel, strlen(rel), b64, &r, err, sizeof err) == UPDATE_OK);
}

static void test_version_find(void)
{
	char v[64];
	CHECK(update_version_find("mux version v0.4.1 (linux/amd64)", v, sizeof v) == 0 && strcmp(v, "0.4.1") == 0);
	CHECK(update_version_find("built for x86_64, release 2.10", v, sizeof v) == 0 && strcmp(v, "2.10") == 0);
	CHECK(update_version_find("no version here", v, sizeof v) != 0);
}

int main(void)
{
	test_sha256();
	test_base64();
	test_time();
	test_sign();
	test_version_find();
	if (failures)
		return 1;
	puts("unit tests: ok");
	return 0;
}
