// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.

#include "check.h"

int main() {
	auto &r = check::Registry::get();
	for (int i = 0; i < r.count; i++) {
		int before = check::failures;
		r.fns[i]();
		std::printf("%s %s\n", check::failures == before ? "ok  " : "FAIL", r.names[i]);
	}
	std::printf("%d tests, %d checks passed, %d failed\n", r.count, check::passes, check::failures);
	return check::failures == 0 ? 0 : 1;
}
