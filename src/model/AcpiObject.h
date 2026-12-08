// SPDX-License-Identifier: MIT
// Copyright (c) 2026 ownback and the Ryzentosh contributors.
//
// A non-owning view of an evaluated ACPI object, so the parsers in this directory stay pure and host-testable. The
// kext adapter builds it from the OSObject tree that IOACPIPlatformDevice::evaluateObject returns (OSNumber ->
// Integer, OSData -> Buffer, OSArray -> Package, OSString -> String); the tree must outlive the view.
//
// The kinds are the ACPI 6.5 object types _CST and _UID use; nothing else here is a fact.

#pragma once

#include <stdint.h>

namespace RyzentoshCPUModel {

enum class AcpiKind : uint8_t { Integer, Buffer, Package, String, Other };

struct AcpiObject {
	AcpiKind kind;
	uint64_t integer;              // Integer
	const uint8_t *bytes;          // Buffer, String (not NUL-terminated)
	uint32_t length;               // Buffer, String: bytes
	const AcpiObject *elements;    // Package
	uint32_t count;                // Package: elements
};

constexpr AcpiObject acpiInteger(uint64_t v) { return {AcpiKind::Integer, v, nullptr, 0, nullptr, 0}; }
constexpr AcpiObject acpiBuffer(const uint8_t *p, uint32_t n) { return {AcpiKind::Buffer, 0, p, n, nullptr, 0}; }
constexpr AcpiObject acpiPackage(const AcpiObject *e, uint32_t n) { return {AcpiKind::Package, 0, nullptr, 0, e, n}; }

} // namespace RyzentoshCPUModel
