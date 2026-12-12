// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// Written from ADR-0002 §5.2 step 4 and §5.3 steps 7-8, and the ACPI 6.5 spec; the facts are listed in CStateTable.h.

#include "CStateTable.h"

namespace RyzentoshCPUModel {

namespace {
constexpr uint8_t kGenericRegisterTag = 0x82;
constexpr uint16_t kGenericRegisterMinLength = 0x0C;   // the descriptor's own length field
constexpr uint32_t kGenericRegisterBytes = 15;         // 3-byte header + 12 bytes of body
constexpr uint8_t kSpaceSystemIo = 0x01;
constexpr uint8_t kSpaceFfh = 0x7F;
constexpr uint8_t kFfhClassNativeCState = 2;
constexpr uint64_t kMaxIoPort = 0xFFFF;

struct Register {
	uint8_t space;
	uint8_t bitOffset;
	uint64_t address;
};

bool decodeRegister(const AcpiObject &buf, Register &reg) {
	if (buf.bytes == nullptr || buf.length < kGenericRegisterBytes)
		return false;
	const uint8_t *b = buf.bytes;
	uint16_t length = static_cast<uint16_t>(b[1] | (b[2] << 8));
	if (b[0] != kGenericRegisterTag || length < kGenericRegisterMinLength)
		return false;
	reg.space = b[3];
	reg.bitOffset = b[5];
	reg.address = 0;
	for (uint32_t i = 0; i < 8; i++)
		reg.address |= static_cast<uint64_t>(b[7 + i]) << (8 * i);
	return true;
}

// The verdict on one entry; on Kept, `state` is filled in.
CstVerdict parseEntry(const AcpiObject &entry, CState &state) {
	if (entry.kind != AcpiKind::Package || entry.count != 4 || entry.elements == nullptr)
		return CstVerdict::BadShape;
	const AcpiObject *e = entry.elements;
	if (e[0].kind != AcpiKind::Buffer || e[1].kind != AcpiKind::Integer || e[2].kind != AcpiKind::Integer ||
	    e[3].kind != AcpiKind::Integer)
		return CstVerdict::BadShape;
	Register reg;
	if (!decodeRegister(e[0], reg))
		return CstVerdict::BadRegister;
	if (e[1].integer < 1 || e[1].integer > 3)
		return CstVerdict::BadType;
	if (e[2].integer > 0xFFFFFFFFu || e[3].integer > 0xFFFFFFFFu)
		return CstVerdict::BadShape;

	state.acpiType = static_cast<uint8_t>(e[1].integer);
	state.latencyUs = static_cast<uint32_t>(e[2].integer);
	state.powerMw = static_cast<uint32_t>(e[3].integer);
	if (reg.space == kSpaceFfh) {
		if (reg.bitOffset == kFfhClassNativeCState) {
			state.method = CStateMethod::Mwait;
			state.address = reg.address;
		} else if (state.acpiType == 1) {
			// The address of a HALT entry means nothing to B1; 0 makes every HALT C1 compare equal.
			state.method = CStateMethod::Halt;
			state.address = 0;
		} else {
			return CstVerdict::UnsupportedFfhClass;
		}
	} else if (reg.space == kSpaceSystemIo) {
		if (reg.address == 0 || reg.address > kMaxIoPort)
			return CstVerdict::BadPort;
		state.method = CStateMethod::Port;
		state.address = reg.address;
	} else {
		return CstVerdict::UnknownSpace;
	}
	return CstVerdict::Kept;
}

bool sameState(const CState &a, const CState &b) {
	return a.acpiType == b.acpiType && a.method == b.method && a.address == b.address;
}

void note(CstReport &report, uint32_t entry, CstVerdict v) {
	if (entry < kCstReportEntries)
		report.verdicts[entry] = v;
	report.verdictCount[static_cast<uint32_t>(v)]++;
}

void resetReport(CstReport &report) {
	report.status = CstStatus::Ok;
	report.declaredCount = 0;
	report.entriesSeen = 0;
	report.kept = 0;
	for (uint32_t i = 0; i < kCstReportEntries; i++)
		report.verdicts[i] = CstVerdict::Kept;
	for (uint32_t i = 0; i < kCstVerdictCount; i++)
		report.verdictCount[i] = 0;
}

// Insertion sort by latency: stable, and at most kMaxCStates elements.
void sortByLatency(CStateTable &t) {
	for (uint32_t i = 1; i < t.count; i++) {
		CState s = t.states[i];
		uint32_t j = i;
		for (; j > 0 && t.states[j - 1].latencyUs > s.latencyUs; j--)
			t.states[j] = t.states[j - 1];
		t.states[j] = s;
	}
}
} // namespace

bool parseCst(const AcpiObject &cst, CStateTable &out, CstReport &report) {
	out.count = 0;
	resetReport(report);
	if (cst.kind != AcpiKind::Package || cst.count == 0 || cst.elements == nullptr) {
		report.status = CstStatus::NotPackage;
		return false;
	}
	const AcpiObject &countObj = cst.elements[0];
	if (countObj.kind != AcpiKind::Integer) {
		report.status = CstStatus::BadCount;
		return false;
	}
	report.declaredCount = countObj.integer;
	if (countObj.integer == 0) {
		report.status = CstStatus::BadCount;
		return false;
	}
	uint32_t entries = cst.count - 1;
	if (countObj.integer != entries) {
		report.status = CstStatus::CountMismatch;
		return false;
	}

	report.entriesSeen = entries;
	for (uint32_t i = 0; i < entries; i++) {
		CState s {};
		CstVerdict v = parseEntry(cst.elements[i + 1], s);
		if (v == CstVerdict::Kept) {
			for (uint32_t k = 0; k < out.count; k++) {
				if (sameState(out.states[k], s)) {
					v = CstVerdict::Duplicate;
					break;
				}
			}
		}
		if (v == CstVerdict::Kept && out.count == kMaxCStates)
			v = CstVerdict::TooMany;
		if (v == CstVerdict::Kept)
			out.states[out.count++] = s;
		note(report, i, v);
	}
	report.kept = out.count;
	sortByLatency(out);
	return true;
}

void applyCpuIdleCaps(CStateTable &table, const CpuIdleCaps &caps, DropReport &report) {
	report = DropReport {};
	uint32_t kept = 0;
	uint32_t count = table.count < kMaxCStates ? table.count : kMaxCStates;
	for (uint32_t i = 0; i < count; i++) {
		CState s = table.states[i];
		if (s.acpiType >= 2 && !caps.arat) {
			report.noArat++;
			continue;
		}
		if (s.method == CStateMethod::Mwait && !mwaitHintUsable(caps, s.address)) {
			if (s.acpiType != 1) {
				report.mwaitDropped++;
				continue;
			}
			report.mwaitToHalt++;
			s.method = CStateMethod::Halt;
			s.address = 0;
		}
		// The parser left no duplicates, but a HALT fallback can equal a HALT C1 that _CST also lists. As in the
		// parser, the first one (here: by latency) is kept.
		bool duplicate = false;
		for (uint32_t k = 0; k < kept && !duplicate; k++)
			duplicate = sameState(table.states[k], s);
		if (duplicate) {
			report.duplicates++;
			continue;
		}
		table.states[kept++] = s;
	}
	table.count = kept;
}

void ensureHaltC1(CStateTable &table, DropReport &report) {
	uint32_t count = table.count < kMaxCStates ? table.count : kMaxCStates;
	table.count = count;
	if (count == 0)
		return;
	const CState c1 = {1, CStateMethod::Halt, 0, 0, 0};
	if (table.states[0].acpiType == 1) {
		if (table.states[0].method != CStateMethod::Mwait)
			return;
		// Revision 5 (§12 item 36): state 0 by MWAIT is entered by HLT; its latency and power stay as parsed.
		table.states[0].method = CStateMethod::Halt;
		table.states[0].address = 0;
		report.c1MwaitToHalt++;
		// A later HALT C1 from _CST is now its duplicate; the first by latency stays, as in the parser.
		uint32_t kept = 1;
		for (uint32_t i = 1; i < count; i++) {
			if (sameState(table.states[i], c1)) {
				report.duplicates++;
				continue;
			}
			table.states[kept++] = table.states[i];
		}
		table.count = kept;
		return;
	}
	// A later HALT C1 (a firmware with a state faster than its C1) would equal the inserted one.
	uint32_t kept = 0;
	for (uint32_t i = 0; i < count; i++) {
		if (sameState(table.states[i], c1)) {
			report.duplicates++;
			continue;
		}
		table.states[kept++] = table.states[i];
	}
	count = kept;
	if (count == kMaxCStates) {
		count--;   // the deepest, the last by latency
		report.droppedForC1++;
	}
	for (uint32_t i = count; i > 0; i--)
		table.states[i] = table.states[i - 1];
	table.states[0] = c1;
	table.count = count + 1;
	report.haltC1Inserted++;
}

} // namespace RyzentoshCPUModel
