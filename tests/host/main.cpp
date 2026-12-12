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
	if (r.dropped > 0)
		std::printf("FAIL: %d tests not registered (raise check::Registry::kMax)\n", r.dropped);
	return check::failures == 0 && r.dropped == 0 ? 0 : 1;
}
