// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// smckey: read SMC keys through AppleSMC's user client, read-only, and print each key's type, attributes, size, raw
// bytes and, for spXY types (sp78, spa5, ...), the decoded value. For the RyzentoshCPU bench checks (tools/pcheck/p-checks.sh).
//
// Interface facts (not code) from public SMC tools, e.g. VirtualSMC Tools/smcread (BSD-3-Clause): AppleSMC user
// client, struct method selector 2, an 80-byte parameter block, command 9 = key info, command 5 = read bytes. The key
// and type are four-character codes as big-endian 32-bit values; the data bytes are big-endian.
//
// Usage: smckey KEY [KEY...]   Prints one line per key; exit 1 if any key can't be read.

#include <IOKit/IOKitLib.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct {
	uint8_t major, minor, build, reserved;
	uint16_t release;
} SmcVersion;

typedef struct {
	uint16_t version, length;
	uint32_t cpuLimit, gpuLimit, memLimit;
} SmcLimits;

typedef struct {
	uint32_t size;
	uint32_t type;
	uint8_t attributes;
} SmcKeyInfo;

typedef struct {
	uint32_t key;
	SmcVersion version;
	SmcLimits limits;
	SmcKeyInfo info;
	uint8_t result;
	uint8_t status;
	uint8_t command;
	uint32_t data32;
	uint8_t bytes[32];
} SmcParam;

_Static_assert(sizeof(SmcParam) == 80, "AppleSMC parameter block is 80 bytes");

enum { kSelector = 2, kCmdReadBytes = 5, kCmdKeyInfo = 9 };

static uint32_t fourcc(const char *s) {
	return ((uint32_t)(uint8_t)s[0] << 24) | ((uint32_t)(uint8_t)s[1] << 16) | ((uint32_t)(uint8_t)s[2] << 8) |
	       (uint32_t)(uint8_t)s[3];
}

static void unfourcc(uint32_t v, char out[5]) {
	for (int i = 0; i < 4; i++) {
		char c = (char)((v >> (24 - 8 * i)) & 0xFF);
		out[i] = (c >= 0x20 && c < 0x7F) ? c : '?';
	}
	out[4] = 0;
}

static kern_return_t call(io_connect_t con, SmcParam *in, SmcParam *out) {
	size_t outSize = sizeof(*out);
	memset(out, 0, sizeof(*out));
	return IOConnectCallStructMethod(con, kSelector, in, sizeof(*in), out, &outSize);
}

// Returns 0 on success, prints one line either way.
static int readKey(io_connect_t con, const char *name) {
	if (strlen(name) != 4) {
		printf("%s error=bad-key-name\n", name);
		return 1;
	}
	SmcParam in, out;
	memset(&in, 0, sizeof(in));
	in.key = fourcc(name);
	in.command = kCmdKeyInfo;
	kern_return_t kr = call(con, &in, &out);
	if (kr != KERN_SUCCESS || out.result != 0) {
		printf("%s error=keyinfo kr=0x%x smc=0x%x\n", name, kr, out.result);
		return 1;
	}
	SmcKeyInfo info = out.info;
	char type[5];
	unfourcc(info.type, type);
	if (info.size == 0 || info.size > sizeof(out.bytes)) {
		printf("%s type=%s attr=0x%02x size=%u error=bad-size\n", name, type, info.attributes, info.size);
		return 1;
	}

	memset(&in, 0, sizeof(in));
	in.key = fourcc(name);
	in.info.size = info.size;
	in.command = kCmdReadBytes;
	kr = call(con, &in, &out);
	if (kr != KERN_SUCCESS || out.result != 0) {
		printf("%s type=%s attr=0x%02x size=%u error=read kr=0x%x smc=0x%x\n", name, type, info.attributes, info.size,
		       kr, out.result);
		return 1;
	}

	char hex[3 * 32 + 1] = {0};
	for (uint32_t i = 0; i < info.size; i++)
		snprintf(hex + 2 * i, 3, "%02x", out.bytes[i]);
	printf("%s type=%s attr=0x%02x size=%u raw=%s", name, type, info.attributes, info.size, hex);
	// spXY: signed fixed point, Y (hex) fraction bits (sp78, sp96, spa5, ...).
	int fracBits = -1;
	if (info.size == 2 && type[0] == 's' && type[1] == 'p') {
		char y = type[3];
		fracBits = (y >= '0' && y <= '9') ? y - '0' : (y >= 'a' && y <= 'f') ? y - 'a' + 10 : -1;
	}
	if (fracBits >= 0 && fracBits <= 15) {
		int16_t code = (int16_t)(((uint16_t)out.bytes[0] << 8) | out.bytes[1]);
		printf(" value=%.3f", (double)code / (double)(1 << fracBits));
		if (!strcmp(type, "sp78") && (uint16_t)code == 0x8000)
			printf(" note=cant-be-read");
	}
	printf("\n");
	return 0;
}

int main(int argc, char **argv) {
	if (argc < 2) {
		fprintf(stderr, "usage: %s KEY [KEY...]\n", argv[0]);
		return 2;
	}
	io_service_t smc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSMC"));
	if (!smc) {
		fprintf(stderr, "smckey: no AppleSMC service\n");
		return 2;
	}
	io_connect_t con = 0;
	kern_return_t kr = IOServiceOpen(smc, mach_task_self(), 0, &con);
	IOObjectRelease(smc);
	if (kr != KERN_SUCCESS) {
		fprintf(stderr, "smckey: IOServiceOpen failed 0x%x\n", kr);
		return 2;
	}
	int failed = 0;
	for (int i = 1; i < argc; i++)
		failed |= readKey(con, argv[i]);
	IOServiceClose(con);
	return failed;
}
