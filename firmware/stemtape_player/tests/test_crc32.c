/*
 * test_crc32.c -- st_crc32.c (st79, table-driven) against the definition.
 *
 * The reference below is the bit-at-a-time loop st_crc32.c was until st79,
 * kept here word for word. The table-driven one must agree with it for every
 * input: a CRC that is fast and different is a transfer that fails, or worse,
 * one that passes on the device and fails on the companion.
 *
 * PURE: host only, no model. What it does not say is how fast either is on
 * the device.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "st_crc32.h"
#include "st_transfer_protocol.h"

static int g_checks, g_fail;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { g_fail++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t ref_update(uint32_t crc, const uint8_t *data, size_t len)
{
	size_t i;
	int b;

	for (i = 0; i < len; i++) {
		crc ^= data[i];
		for (b = 0; b < 8; b++) {
			uint32_t mask = (uint32_t)(-(int32_t)(crc & 1u));

			crc = (crc >> 1) ^ (ST_CRC32_POLY_REFLECTED & mask);
		}
	}
	return crc;
}

static uint32_t g_seed = 0x1234ABCDu;
static uint32_t rnd(void)
{
	g_seed = g_seed * 1664525u + 1013904223u;
	return g_seed >> 8;
}

int main(void)
{
	static uint8_t buf[8192 + 16];
	size_t len, off, i;
	unsigned t;

	/* the standard check value */
	CHECK(st_crc32_compute((const uint8_t *)"123456789", 9) == 0xCBF43926u,
	      "CRC-32 of \"123456789\" is %08X, want CBF43926",
	      (unsigned)st_crc32_compute((const uint8_t *)"123456789", 9));
	CHECK(st_crc32_compute(buf, 0) == 0u, "CRC-32 of nothing is %08X",
	      (unsigned)st_crc32_compute(buf, 0));

	for (i = 0; i < sizeof buf; i++) {
		buf[i] = (uint8_t)rnd();
	}
	/* every short length at every alignment: the four-byte loop's entry,
	 * its exit, and the byte loop behind it */
	for (off = 0; off < 8; off++) {
		for (len = 0; len <= 67; len++) {
			CHECK(st_crc32_update(ST_CRC32_INIT, buf + off, len) ==
			      ref_update(ST_CRC32_INIT, buf + off, len),
			      "offset %u length %u differs", (unsigned)off, (unsigned)len);
		}
	}
	/* the sizes the firmware actually hashes */
	{
		static const size_t sizes[] = { 3, 8, 12, 16, 316, 324, 508, 512, 1024, 8192 };

		for (t = 0; t < sizeof sizes / sizeof sizes[0]; t++) {
			CHECK(st_crc32_compute(buf, sizes[t]) ==
			      (ref_update(ST_CRC32_INIT, buf, sizes[t]) ^ 0xFFFFFFFFu),
			      "length %u differs", (unsigned)sizes[t]);
		}
	}
	/* STREAMING: any split of a buffer gives the one-shot value -- the
	 * fast upload hashes a sector in whatever pieces USB delivers it */
	for (t = 0; t < 2000; t++) {
		uint32_t c = ST_CRC32_INIT;
		size_t done = 0;

		len = 1 + rnd() % 8192;
		while (done < len) {
			size_t n = 1 + rnd() % 1100;

			if (n > len - done) {
				n = len - done;
			}
			c = st_crc32_update(c, buf + done, n);
			done += n;
		}
		CHECK(c == ref_update(ST_CRC32_INIT, buf, len), "a %u-byte buffer hashed in pieces differs",
		      (unsigned)len);
	}
	/* a carried-in state that is not the initial one */
	for (t = 0; t < 200; t++) {
		const uint32_t c0 = rnd() * 2654435761u;

		len = rnd() % 300;
		CHECK(st_crc32_update(c0, buf, len) == ref_update(c0, buf, len),
		      "from state %08X, length %u differs", (unsigned)c0, (unsigned)len);
	}
	/* random content, random lengths */
	for (t = 0; t < 500; t++) {
		len = rnd() % sizeof buf;
		for (i = 0; i < len; i++) {
			buf[i] = (uint8_t)rnd();
		}
		CHECK(st_crc32_compute(buf, len) == (ref_update(ST_CRC32_INIT, buf, len) ^ 0xFFFFFFFFu),
		      "random buffer of %u differs", (unsigned)len);
	}

	printf("\nCRC32 %s (%d checks, %d failures)\n", g_fail ? "FAILED" : "PASSED", g_checks, g_fail);
	printf("NOTE: the table-driven CRC-32 against the bit-at-a-time definition, on the host. "
	       "It says the two agree; it does not time either.\n");
	return g_fail ? 1 : 0;
}
