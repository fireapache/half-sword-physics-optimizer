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
		bool capture;
		bool perRcx;
		int captureArg;
		Fn8 original;
		uintptr_t rva;
		wchar_t label[64];
		bool used;
	};

	const int kSlots = 8;
	Slot g_slots[kSlots] = {};

	// First-argument capture ring (rcx) for slots in capture mode.
	const int kCaptureMax = 512;
	uint64_t g_capture[kCaptureMax] = {};
	volatile LONG g_captureCount = 0;
	volatile LONG g_captureArmed = 0;
	int g_nextCaptureArg = 0;

	// Per-'this' (rcx) breakdown for slots in perRcx mode: up to 16 distinct objects.
	const int kRcxMax = 16;
	volatile LONG64 g_rcxKey[kRcxMax] = {};
	volatile LONG64 g_rcxCalls[kRcxMax] = {};
	volatile LONG64 g_rcxCycles[kRcxMax] = {};

	int RcxIndex(uint64_t key)
	{
		for (int i = 0; i < kRcxMax; ++i)
		{
			const LONG64 cur = g_rcxKey[i];
			if (cur == static_cast<LONG64>(key))
			{
				return i;
			}
			if (cur == 0 && InterlockedCompareExchange64(&g_rcxKey[i], static_cast<LONG64>(key), 0) == 0)
			{
				return i;
			}
			if (g_rcxKey[i] == static_cast<LONG64>(key))
			{
				return i;
			}
		}
		return -1;
	}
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
		if (g_slots[N].capture && g_captureArmed != 0)
		{
			const LONG i = InterlockedIncrement(&g_captureCount) - 1;
			if (i < kCaptureMax)
			{
				const int which = g_slots[N].captureArg;
				const uint64_t raw = (which & 3) == 1 ? b : (which & 3) == 2 ? c : (which & 3) == 3 ? d : a;
				// arg index + 4: record the first qword the argument points to (by-reference handles)
				g_capture[i] = (which >= 4 && raw > 0x10000) ? *reinterpret_cast<const uint64_t*>(raw) : raw;
			}
			else
			{
				g_captureArmed = 0;
			}
		}
		const uint64_t start = __rdtsc();
		const uint64_t result = g_slots[N].original(a, b, c, d, e, f, g, h);
		const uint64_t spent = __rdtsc() - start;
		InterlockedAdd64(&g_slots[N].cycles, static_cast<LONG64>(spent));
		if (g_slots[N].perRcx)
		{
			const int k = RcxIndex(a);
			if (k >= 0)
			{
				InterlockedIncrement64(&g_rcxCalls[k]);
				InterlockedAdd64(&g_rcxCycles[k], static_cast<LONG64>(spent));
			}
		}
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

bool CallCount_Add(uintptr_t rva, const std::wstring& label, bool withDt, bool capture, bool perRcx)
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
			if (capture)
			{
				g_slots[i].capture = true;
				g_slots[i].captureArg = g_nextCaptureArg;
			}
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
		slot.capture = capture;
		slot.perRcx = perRcx;
		slot.captureArg = g_nextCaptureArg;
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
		if (slot.perRcx)
		{
			for (int k = 0; k < kRcxMax; ++k)
			{
				const LONG64 rc = InterlockedExchange64(&g_rcxCalls[k], 0);
				const LONG64 cy = InterlockedExchange64(&g_rcxCycles[k], 0);
				if (g_rcxKey[k] != 0 && rc != 0)
				{
					Log(L"COUNTRCX %ls this=%llx calls=%lld per_frame=%.1f ms_per_frame=%.3f", slot.label, static_cast<unsigned long long>(g_rcxKey[k]), rc,
						frames != 0 ? static_cast<double>(rc) / static_cast<double>(frames) : 0.0,
						frames != 0 && g_cyclesPerMs > 0.0 ? static_cast<double>(cy) / g_cyclesPerMs / static_cast<double>(frames) : 0.0);
				}
			}
		}
		Log(L"COUNT %ls calls=%lld frames=%zu per_frame=%.2f ms_per_frame=%.2f ms_per_call=%.3f", slot.label, calls, frames,
			frames != 0 ? static_cast<double>(calls) / static_cast<double>(frames) : 0.0, frames != 0 ? ms / static_cast<double>(frames) : 0.0,
			calls != 0 ? ms / static_cast<double>(calls) : 0.0);
	}
}

void CallCount_SetCaptureArg(int index)
{
	g_nextCaptureArg = index;
}

void CallCount_CaptureArm()
{
	g_captureCount = 0;
	g_captureArmed = 1;
	Log(L"capture: armed (%d first-argument values)", kCaptureMax);
}

void CallCount_CaptureDump()
{
	const LONG n = g_captureCount < kCaptureMax ? g_captureCount : kCaptureMax;
	wchar_t line[1024];
	size_t used = 0;
	line[0] = L'\0';
	Log(L"capture: %ld values", n);
	for (LONG i = 0; i < n; ++i)
	{
		used += static_cast<size_t>(_snwprintf_s(line + used, _countof(line) - used, _TRUNCATE, L"%llx ", static_cast<unsigned long long>(g_capture[i])));
		if (used > 900 || i == n - 1)
		{
			Log(L"CAPTURE %ls", line);
			used = 0;
			line[0] = L'\0';
		}
	}
}
