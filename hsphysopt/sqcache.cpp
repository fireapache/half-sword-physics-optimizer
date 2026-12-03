#include "sqcache.h"

#include "log.h"

#include <windows.h>
#include <stdio.h>

#include "third_party/minhook/include/MinHook.h"

namespace
{
	// Virtual "update element" on the per-owner acceleration object: (this, const TAABB<double,3>* bounds, payload).
	const uintptr_t kUpdateRva = 0x1d07fe0;

	typedef uint64_t (*UpdateFn)(void* self, const double* bounds, uint64_t payload);
	UpdateFn g_original = nullptr;
	volatile LONG g_probe = 0;
	bool g_installed = false;

	bool Readable(uint64_t p)
	{
		return p > 0x10000 && p < 0x00007fffffffffffull && !IsBadReadPtr(reinterpret_cast<const void*>(p), 64);
	}

	uint64_t UpdateDetour(void* self, const double* bounds, uint64_t payload)
	{
		if (g_probe > 0 && InterlockedDecrement(&g_probe) >= 0)
		{
			wchar_t bytes[512] = L"";
			if (Readable(payload))
			{
				const uint64_t* q = reinterpret_cast<const uint64_t*>(payload);
				_snwprintf_s(bytes, _countof(bytes), _TRUNCATE, L"%llx %llx %llx %llx %llx %llx %llx %llx",
					q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[7]);
			}
			Log(L"SQPROBE self=%p pl=%llx b=[%.1f %.1f %.1f | %.1f %.1f %.1f] *pl=%ls", self,
				static_cast<unsigned long long>(payload), bounds[0], bounds[1], bounds[2], bounds[3], bounds[4], bounds[5], bytes);
		}
		return g_original(self, bounds, payload);
	}
}

bool SqCache_Install()
{
	if (g_installed)
	{
		return true;
	}
	MH_STATUS status = MH_Initialize();
	if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)
	{
		Log(L"sqcache: MH_Initialize failed (%hs)", MH_StatusToString(status));
		return false;
	}
	void* target = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + kUpdateRva);
	status = MH_CreateHook(target, reinterpret_cast<void*>(&UpdateDetour), reinterpret_cast<void**>(&g_original));
	if (status == MH_OK)
	{
		status = MH_EnableHook(target);
	}
	if (status != MH_OK)
	{
		Log(L"sqcache: hook failed (%hs)", MH_StatusToString(status));
		return false;
	}
	g_installed = true;
	Log(L"sqcache: hooked update at rva 0x%llx", static_cast<unsigned long long>(kUpdateRva));
	return true;
}

void SqCache_Probe(int count)
{
	if (SqCache_Install())
	{
		InterlockedExchange(&g_probe, count);
	}
}
