/* crypto.c: SHA-256 (FIPS 180-4), base64, and ed25519 via the vendored Monocypher. */
#include "update.h"
#include "../vendor/monocypher/monocypher-ed25519.h"

#include <ctype.h>
#include <string.h>

int update_signature_ok(const struct update_policy *p, const void *msg, size_t len, const char *sig_text);

static const uint32_t K[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
	0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
	0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
	0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
	0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
	0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

#define ROR(x, n) ((x) >> (n) | (x) << (32 - (n)))

static void sha256_block(struct update_sha256 *c, const unsigned char *p)
{
	uint32_t w[64], s[8];
	for (int i = 0; i < 16; i++)
		w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
	for (int i = 16; i < 64; i++) {
		uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	memcpy(s, c->h, sizeof s);
	for (int i = 0; i < 64; i++) {
		uint32_t t1 = s[7] + (ROR(s[4], 6) ^ ROR(s[4], 11) ^ ROR(s[4], 25)) + ((s[4] & s[5]) ^ (~s[4] & s[6])) + K[i] + w[i];
		uint32_t t2 = (ROR(s[0], 2) ^ ROR(s[0], 13) ^ ROR(s[0], 22)) + ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
		memmove(s + 1, s, 7 * sizeof s[0]);
		s[4] += t1;
		s[0] = t1 + t2;
	}
	for (int i = 0; i < 8; i++)
		c->h[i] += s[i];
}

void update_sha256_init(struct update_sha256 *c)
{
	static const uint32_t h0[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
	                                0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
	memcpy(c->h, h0, sizeof h0);
	c->len = 0;
	c->used = 0;
}

void update_sha256_add(struct update_sha256 *c, const void *data, size_t len)
{
	const unsigned char *p = data;
	c->len += len;
	while (len > 0) {
		size_t n = 64 - c->used < len ? 64 - c->used : len;
		memcpy(c->buf + c->used, p, n);
		c->used += n;
		p += n;
		len -= n;
		if (c->used == 64) {
			sha256_block(c, c->buf);
			c->used = 0;
		}
	}
}

void update_sha256_end(struct update_sha256 *c, uint8_t out[32])
{
	uint64_t bits = c->len * 8;
	unsigned char pad = 0x80, zero = 0, lenbuf[8];
	update_sha256_add(c, &pad, 1);
	while (c->used != 56)
		update_sha256_add(c, &zero, 1);
	for (int i = 0; i < 8; i++)
		lenbuf[i] = (unsigned char)(bits >> (56 - 8 * i));
	update_sha256_add(c, lenbuf, 8);
	for (int i = 0; i < 8; i++)
		for (int j = 0; j < 4; j++)
			out[4 * i + j] = (unsigned char)(c->h[i] >> (24 - 8 * j));
}

void update_sha256(const void *data, size_t len, uint8_t out[32])
{
	struct update_sha256 c;
	update_sha256_init(&c);
	update_sha256_add(&c, data, len);
	update_sha256_end(&c, out);
}

static int b64val(char c)
{
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c >= 'a' && c <= 'z') return c - 'a' + 26;
	if (c >= '0' && c <= '9') return c - '0' + 52;
	if (c == '+') return 62;
	if (c == '/') return 63;
	return -1;
}

/* Decode standard padded base64 into exactly outlen bytes; -1 otherwise. */
int update_base64_decode(const char *s, uint8_t *out, size_t outlen)
{
	size_t n = strlen(s), o = 0;
	if (n % 4 != 0)
		return -1;
	for (size_t i = 0; i < n; i += 4) {
		int v[4];
		for (int j = 0; j < 4; j++) {
			if (s[i + j] == '=' && i + 4 == n && j >= 2 && (j == 3 || s[i + 3] == '=')) {
				v[j] = 0;
				continue;
			}
			if ((v[j] = b64val(s[i + j])) < 0)
				return -1;
		}
		unsigned long w = (unsigned long)v[0] << 18 | v[1] << 12 | v[2] << 6 | v[3];
		int bytes = s[i + 2] == '=' ? 1 : s[i + 3] == '=' ? 2 : 3;
		for (int j = 0; j < bytes; j++) {
			if (o >= outlen)
				return -1;
			out[o++] = (unsigned char)(w >> (16 - 8 * j));
		}
	}
	return o == outlen ? 0 : -1;
}

void update_base64_encode(const uint8_t *in, size_t len, char *out)
{
	static const char abc[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t o = 0;
	for (size_t i = 0; i < len; i += 3) {
		unsigned long w = (unsigned long)in[i] << 16 | (i + 1 < len ? in[i + 1] << 8 : 0) | (i + 2 < len ? in[i + 2] : 0);
		out[o++] = abc[w >> 18 & 63];
		out[o++] = abc[w >> 12 & 63];
		out[o++] = i + 1 < len ? abc[w >> 6 & 63] : '=';
		out[o++] = i + 2 < len ? abc[w & 63] : '=';
	}
	out[o] = '\0';
}

int update_signature_ok(const struct update_policy *p, const void *msg, size_t len, const char *sig_text)
{
	char text[128];
	unsigned char sig[64];
	while (isspace((unsigned char)*sig_text))
		sig_text++;
	size_t n = 0;
	while (sig_text[n] && !isspace((unsigned char)sig_text[n]))
		n++;
	if (n >= sizeof text)
		return 0;
	memcpy(text, sig_text, n);
	text[n] = '\0';
	for (const char *rest = sig_text + n; *rest; rest++)
		if (!isspace((unsigned char)*rest))
			return 0;
	if (update_base64_decode(text, sig, sizeof sig) != 0)
		return 0;
	for (int i = 0; i < p->nkeys; i++)
		if (crypto_ed25519_check(sig, p->keys[i], msg, len) == 0)
			return 1;
	return 0;
}

void update_keypair(uint8_t secret[64], uint8_t public_key[32], uint8_t seed[32])
{
	crypto_ed25519_key_pair(secret, public_key, seed); /* wipes seed */
}

void update_sign(uint8_t sig[64], const uint8_t secret[64], const void *msg, size_t len)
{
	crypto_ed25519_sign(sig, secret, msg, len);
}
