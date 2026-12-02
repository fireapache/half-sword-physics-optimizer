#include "patches.h"

#include "log.h"
#include "pe_scan.h"

#include <stdint.h>
#include <string.h>

namespace
{
	struct Pattern
	{
		const char* name;
		// -1 = wildcard
		short bytes[32];
		int length;
		int patchOffset;
	};

	// lock cmpxchg [r13+0x200], ebx ; mov ecx, 3 ; sub ecx, eax ; cmp r8d, ecx ; cmovg r8d, ecx
	const Pattern kInFlightCap = { "async_inflight_cap",
		{ 0xF0, 0x41, 0x0F, 0xB1, 0x9D, -1, -1, 0x00, 0x00, 0xB9, 0x03, 0x00, 0x00, 0x00, 0x2B, 0xC8, 0x44, 0x3B, 0xC1, 0x44, 0x0F, 0x4F, 0xC1 },
		23, 10 };

	bool TextSection(uint8_t*& start, size_t& size)
	{
		uint8_t* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
		const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
		const IMAGE_NT_HEADERS64* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
		const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
		for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
		{
			if (memcmp(section->Name, ".text", 5) == 0)
			{
				start = base + section->VirtualAddress;
				size = section->Misc.VirtualSize;
				return true;
			}
		}
		return false;
	}

	// Returns the number of matches; `first` receives the first match.
	int Find(const Pattern& pattern, uint8_t* start, size_t size, uint8_t*& first)
	{
		int count = 0;
		first = nullptr;
		const uint8_t lead = static_cast<uint8_t>(pattern.bytes[0]);
		for (size_t i = 0; i + pattern.length <= size; ++i)
		{
			if (start[i] != lead)
			{
				continue;
			}
			bool match = true;
			for (int k = 1; k < pattern.length && match; ++k)
			{
				match = pattern.bytes[k] < 0 || start[i + k] == static_cast<uint8_t>(pattern.bytes[k]);
			}
			if (match)
			{
				if (count == 0)
				{
					first = start + i;
				}
				++count;
			}
		}
		return count;
	}

	bool WriteByte(uint8_t* address, uint8_t value)
	{
		DWORD oldProtect = 0;
		if (!VirtualProtect(address, 1, PAGE_EXECUTE_READWRITE, &oldProtect))
		{
			return false;
		}
		*address = value;
		VirtualProtect(address, 1, oldProtect, &oldProtect);
		FlushInstructionCache(GetCurrentProcess(), address, 1);
		return true;
	}
}

void Patches_Apply(HMODULE self, int inFlightSteps)
{
	(void)self;
	if (inFlightSteps <= 0)
	{
		Log(L"patch async_inflight_cap: disabled (AsyncInFlightSteps=0)");
		return;
	}
	if (inFlightSteps > 64)
	{
		inFlightSteps = 64;
	}
	uint8_t* text = nullptr;
	size_t size = 0;
	if (!TextSection(text, size))
	{
		Log(L"patch: .text not found");
		return;
	}
	const ULONGLONG t0 = GetTickCount64();
	uint8_t* site = nullptr;
	const int matches = Find(kInFlightCap, text, size, site);
	const uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
	if (matches != 1)
	{
		Log(L"patch %hs: %d matches (need exactly 1), skipped", kInFlightCap.name, matches);
		return;
	}
	uint8_t* immediate = site + kInFlightCap.patchOffset;
	if (!WriteByte(immediate, static_cast<uint8_t>(inFlightSteps)))
	{
		Log(L"patch %hs: VirtualProtect failed", kInFlightCap.name);
		return;
	}
	Log(L"patch %hs: in-flight step cap 3 -> %d at rva 0x%llx (%llu ms scan)", kInFlightCap.name, inFlightSteps,
		static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(immediate) - base), GetTickCount64() - t0);
}
