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

	// Solver constructor: mov eax, [rip+CVarGlobal] ; mov [rbx+0x258], eax  (copies p.AsyncPhysicsBlockMode)
	const Pattern kBlockModeCopy = { "blockmode_cvar_global",
		{ 0x8B, 0x05, -1, -1, -1, -1, 0x89, 0x83, 0x58, 0x02, 0x00, 0x00 }, 12, 2 };

	bool WriteBytes(uint8_t* address, const uint8_t* bytes, size_t count)
	{
		DWORD oldProtect = 0;
		if (!VirtualProtect(address, count, PAGE_EXECUTE_READWRITE, &oldProtect))
		{
			return false;
		}
		memcpy(address, bytes, count);
		VirtualProtect(address, count, oldProtect, &oldProtect);
		FlushInstructionCache(GetCurrentProcess(), address, count);
		return true;
	}

	// The dispatch function reads the per-solver copy of AsyncPhysicsBlockMode (solver+0x258) at three
	// sites; something resets that copy for solvers created after startup, so new fights fell back to
	// blocking mode. Rewrites each `cmp dword [r13+0x258], imm8` (8 bytes) to
	// `cmp dword [rip->p.AsyncPhysicsBlockMode], imm8 ; nop` so every solver follows the CVar live.
	int* g_blockModeGlobal = nullptr;

	void PatchBlockModeReads(uint8_t* text, size_t size, uint8_t* capSite, uintptr_t base)
	{
		uint8_t* copySite = nullptr;
		const int copies = Find(kBlockModeCopy, text, size, copySite);
		if (copies != 1)
		{
			Log(L"patch blockmode_from_cvar: CVar global pattern has %d matches (need 1), skipped", copies);
			return;
		}
		int32_t disp = 0;
		memcpy(&disp, copySite + 2, 4);
		uint8_t* cvarGlobal = copySite + 6 + disp;

		const uint8_t cmpPrefix[7] = { 0x41, 0x83, 0xBD, 0x58, 0x02, 0x00, 0x00 };
		uint8_t* lo = capSite - 0x400;
		uint8_t* hi = capSite + 0x1000;
		if (lo < text)
		{
			lo = text;
		}
		if (hi > text + size - 8)
		{
			hi = text + size - 8;
		}
		uint8_t* sites[8] = {};
		int count = 0;
		for (uint8_t* p = lo; p < hi; ++p)
		{
			if (memcmp(p, cmpPrefix, sizeof(cmpPrefix)) == 0 && (p[7] == 1 || p[7] == 2) && p[8] == 0x75)
			{
				if (count < 8)
				{
					sites[count] = p;
				}
				++count;
			}
		}
		if (count != 3)
		{
			Log(L"patch blockmode_from_cvar: found %d compare sites (need 3), skipped", count);
			return;
		}
		for (int i = 0; i < count; ++i)
		{
			uint8_t* site = sites[i];
			const int64_t rel = cvarGlobal - (site + 7);
			if (rel > INT32_MAX || rel < INT32_MIN)
			{
				Log(L"patch blockmode_from_cvar: displacement out of range, skipped");
				return;
			}
			const int32_t newDisp = static_cast<int32_t>(rel);
			uint8_t bytes[8] = { 0x83, 0x3D, 0, 0, 0, 0, site[7], 0x90 };
			memcpy(bytes + 2, &newDisp, 4);
			if (!WriteBytes(site, bytes, sizeof(bytes)))
			{
				Log(L"patch blockmode_from_cvar: VirtualProtect failed at site %d", i);
				return;
			}
		}
		g_blockModeGlobal = reinterpret_cast<int*>(cvarGlobal);
		Log(L"patch blockmode_from_cvar: 3 reads now use p.AsyncPhysicsBlockMode (global rva 0x%llx; sites 0x%llx 0x%llx 0x%llx)",
			static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(cvarGlobal) - base),
			static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(sites[0]) - base),
			static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(sites[1]) - base),
			static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(sites[2]) - base));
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
	PatchBlockModeReads(text, size, site, base);
}

int* Patches_BlockModeGlobal()
{
	return g_blockModeGlobal;
}
