#include "callcount.h"

#include "log.h"

#include <windows.h>
#include <intrin.h>

#include "third_party/minhook/include/MinHook.h"

namespace
{
	typedef uint64_t (*Fn8)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);

	struct Slot
	{
		volatile LONG64 calls;
		volatile LONG64 cycles;
		volatile LONG64 dtNanos;
		bool hasDt;
		Fn8 original;
		uintptr_t rva;
		wchar_t label[64];
		bool used;
	};

	const int kSlots = 8;
	Slot g_slots[kSlots] = {};
	double g_cyclesPerMs = 0.0;

	void Calibrate()
	{
		LARGE_INTEGER freq;
		LARGE_INTEGER q0;
		LARGE_INTEGER q1;
		QueryPerformanceFrequency(&freq);
		QueryPerformanceCounter(&q0);
		const uint64_t c0 = __rdtsc();
		Sleep(50);
		QueryPerformanceCounter(&q1);
		const uint64_t c1 = __rdtsc();
		const double ms = 1000.0 * static_cast<double>(q1.QuadPart - q0.QuadPart) / static_cast<double>(freq.QuadPart);
		g_cyclesPerMs = static_cast<double>(c1 - c0) / ms;
	}

	template <int N>
	uint64_t Detour(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g, uint64_t h)
	{
		// RDTSC and integer atomics only: XMM argument/return registers must stay untouched.
		const uint64_t start = __rdtsc();
		const uint64_t result = g_slots[N].original(a, b, c, d, e, f, g, h);
		InterlockedAdd64(&g_slots[N].cycles, static_cast<LONG64>(__rdtsc() - start));
		InterlockedIncrement64(&g_slots[N].calls);
		return result;
	}

	typedef uint64_t (*FnDt)(uint64_t, double, uint64_t, uint64_t);

	// For functions taking (this, double dt, ...): also sums dt so simulated time per wall second can be logged.
	template <int N>
	uint64_t DetourDt(uint64_t a, double dt, uint64_t c, uint64_t d)
	{
		const uint64_t start = __rdtsc();
		InterlockedAdd64(&g_slots[N].dtNanos, static_cast<LONG64>(dt * 1e9));
		const uint64_t result = reinterpret_cast<FnDt>(g_slots[N].original)(a, dt, c, d);
		InterlockedAdd64(&g_slots[N].cycles, static_cast<LONG64>(__rdtsc() - start));
		InterlockedIncrement64(&g_slots[N].calls);
		return result;
	}

	void* const kDetoursDt[] = { reinterpret_cast<void*>(&DetourDt<0>), reinterpret_cast<void*>(&DetourDt<1>),
		reinterpret_cast<void*>(&DetourDt<2>), reinterpret_cast<void*>(&DetourDt<3>), reinterpret_cast<void*>(&DetourDt<4>),
		reinterpret_cast<void*>(&DetourDt<5>), reinterpret_cast<void*>(&DetourDt<6>), reinterpret_cast<void*>(&DetourDt<7>) };

	void* const kDetours[kSlots] = { reinterpret_cast<void*>(&Detour<0>), reinterpret_cast<void*>(&Detour<1>),
		reinterpret_cast<void*>(&Detour<2>), reinterpret_cast<void*>(&Detour<3>), reinterpret_cast<void*>(&Detour<4>),
		reinterpret_cast<void*>(&Detour<5>), reinterpret_cast<void*>(&Detour<6>), reinterpret_cast<void*>(&Detour<7>) };
}

bool CallCount_Add(uintptr_t rva, const std::wstring& label, bool withDt)
{
	if (g_cyclesPerMs == 0.0)
	{
		Calibrate();
		Log(L"count: TSC %.0f cycles/ms", g_cyclesPerMs);
	}
	for (int i = 0; i < kSlots; ++i)
	{
		if (g_slots[i].used && g_slots[i].rva == rva)
		{
			Log(L"count: %ls (rva 0x%llx) already hooked", g_slots[i].label, static_cast<unsigned long long>(rva));
			return true;
		}
	}
	for (int i = 0; i < kSlots; ++i)
	{
		Slot& slot = g_slots[i];
		if (slot.used)
		{
			continue;
		}
		const uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
		void* target = reinterpret_cast<void*>(base + rva);
		MH_STATUS status = MH_Initialize();
		if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)
		{
			Log(L"count: MH_Initialize failed (%hs)", MH_StatusToString(status));
			return false;
		}
		status = MH_CreateHook(target, withDt ? kDetoursDt[i] : kDetours[i], reinterpret_cast<void**>(&slot.original));
		if (status != MH_OK)
		{
			Log(L"count: MH_CreateHook rva 0x%llx failed (%hs)", static_cast<unsigned long long>(rva), MH_StatusToString(status));
			return false;
		}
		wcsncpy_s(slot.label, label.empty() ? L"fn" : label.c_str(), _TRUNCATE);
		slot.rva = rva;
		slot.calls = 0;
		slot.cycles = 0;
		slot.dtNanos = 0;
		slot.hasDt = withDt;
		slot.used = true;
		status = MH_EnableHook(target);
		if (status != MH_OK)
		{
			Log(L"count: MH_EnableHook rva 0x%llx failed (%hs)", static_cast<unsigned long long>(rva), MH_StatusToString(status));
			slot.used = false;
			return false;
		}
		Log(L"count: hooked %ls at rva 0x%llx", slot.label, static_cast<unsigned long long>(rva));
		return true;
	}
	Log(L"count: no free slot (max %d)", kSlots);
	return false;
}

void CallCount_Report(size_t frames, double wallMs)
{
	for (int i = 0; i < kSlots; ++i)
	{
		Slot& slot = g_slots[i];
		if (!slot.used)
		{
			continue;
		}
		const LONG64 calls = InterlockedExchange64(&slot.calls, 0);
		const LONG64 cycles = InterlockedExchange64(&slot.cycles, 0);
		const double ms = g_cyclesPerMs > 0.0 ? static_cast<double>(cycles) / g_cyclesPerMs : 0.0;
		if (slot.hasDt)
		{
			const LONG64 dtNanos = InterlockedExchange64(&slot.dtNanos, 0);
			Log(L"COUNTDT %ls sim_ms=%.1f wall_ms=%.1f sim_per_wall=%.3f avg_dt_ms=%.4f", slot.label, static_cast<double>(dtNanos) / 1e6, wallMs,
				wallMs > 0.0 ? static_cast<double>(dtNanos) / 1e6 / wallMs : 0.0, calls != 0 ? static_cast<double>(dtNanos) / 1e6 / static_cast<double>(calls) : 0.0);
		}
		Log(L"COUNT %ls calls=%lld frames=%zu per_frame=%.2f ms_per_frame=%.2f ms_per_call=%.3f", slot.label, calls, frames,
			frames != 0 ? static_cast<double>(calls) / static_cast<double>(frames) : 0.0, frames != 0 ? ms / static_cast<double>(frames) : 0.0,
			calls != 0 ? ms / static_cast<double>(calls) : 0.0);
	}
}
