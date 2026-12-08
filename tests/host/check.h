// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// A minimal test harness: no dependencies, so the host tests build anywhere a C++17 compiler exists.

#pragma once

#include <cstdio>
#include <cstdint>

namespace check {
inline int failures = 0;
inline int passes = 0;
using TestFn = void (*)();
struct Registry {
	static constexpr int kMax = 512;
	const char *names[kMax];
	TestFn fns[kMax];
	int count = 0;
	int dropped = 0;   // registrations beyond kMax; main() fails the run if any
	static Registry &get() { static Registry r; return r; }
};
struct Register {
	Register(const char *name, TestFn fn) {
		auto &r = Registry::get();
		if (r.count < Registry::kMax) { r.names[r.count] = name; r.fns[r.count] = fn; r.count++; }
		else { r.dropped++; }
	}
};
} // namespace check

#define TEST(name) \
	static void name(); \
	static check::Register name##_reg(#name, name); \
	static void name()

#define CHECK(cond) do { \
	if (cond) { check::passes++; } else { check::failures++; \
		std::fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

#define CHECK_EQ(a, b) do { \
	auto va_ = (a); auto vb_ = (b); \
	if (va_ == vb_) { check::passes++; } else { check::failures++; \
		std::fprintf(stderr, "  FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, \
		             static_cast<long long>(va_), static_cast<long long>(vb_)); } \
} while (0)
