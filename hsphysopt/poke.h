#pragma once

#include <stdint.h>
#include <string>

// Overwrites bytes at host-exe RVA after verifying the current bytes equal `expectedHex`
// (hex string, spaces allowed). Logs the outcome. Used for experiments before a change becomes a
// signature-based patch.
bool Poke_Apply(uintptr_t rva, const std::wstring& expectedHex, const std::wstring& newHex);
