#include "frametime.h"

#include "callcount.h"

#include "log.h"
#include "stats.h"

#include "MinHook.h"

#include <atomic>
#include <d3d11.h>
#include <dxgi.h>

namespace
{
	const size_t kRingSize = 16384;
	const int kPresentVtableSlot = 8;

	typedef HRESULT(STDMETHODCALLTYPE* PresentFn)(IDXGISwapChain*, UINT, UINT);
	typedef HRESULT(WINAPI* CreateDeviceAndSwapChainFn)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT,
		const DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);

	float g_ring[kRingSize];
	std::atomic<uint64_t> g_head(0);
	uint64_t g_lastTick = 0;
	double g_msPerTick = 0.0;
	PresentFn g_original = nullptr;
	bool g_active = false;

	FrameCursor g_reportCursor;
	std::vector<float> g_window;
	double g_reportIntervalMs = 10000.0;
	double g_nextReportMs = 0.0;

	// Runs on the game's render path: no allocation, no locks, no logging.
	HRESULT STDMETHODCALLTYPE PresentDetour(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags)
	{
		LARGE_INTEGER now;
		QueryPerformanceCounter(&now);
		const uint64_t tick = static_cast<uint64_t>(now.QuadPart);
		if (g_lastTick != 0)
		{
			const uint64_t head = g_head.load(std::memory_order_relaxed);
			g_ring[head & (kRingSize - 1)] = static_cast<float>(static_cast<double>(tick - g_lastTick) * g_msPerTick);
			g_head.store(head + 1, std::memory_order_release);
		}
		g_lastTick = tick;
		return g_original(swapChain, syncInterval, flags);
	}

	LRESULT CALLBACK ProbeWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
	{
		return DefWindowProcW(window, message, wParam, lParam);
	}

	// Creates a throwaway device + swap chain and reads the shared Present implementation from its vtable.
	void* FindPresentAddress()
	{
		HMODULE d3d11 = LoadLibraryW(L"d3d11.dll");
		HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
		if (d3d11 == nullptr || dxgi == nullptr)
		{
			Log(L"frametime: could not load d3d11.dll / dxgi.dll");
			return nullptr;
		}
		CreateDeviceAndSwapChainFn create = reinterpret_cast<CreateDeviceAndSwapChainFn>(GetProcAddress(d3d11, "D3D11CreateDeviceAndSwapChain"));
		if (create == nullptr)
		{
			Log(L"frametime: D3D11CreateDeviceAndSwapChain not found");
			return nullptr;
		}

		WNDCLASSW windowClass = {};
		windowClass.lpfnWndProc = ProbeWindowProc;
		windowClass.hInstance = GetModuleHandleW(nullptr);
		windowClass.lpszClassName = L"HSPhysOptProbe";
		RegisterClassW(&windowClass);
		HWND window = CreateWindowExW(0, windowClass.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 16, 16, nullptr, nullptr, windowClass.hInstance, nullptr);
		if (window == nullptr)
		{
			Log(L"frametime: probe window failed (error %lu)", GetLastError());
			UnregisterClassW(windowClass.lpszClassName, windowClass.hInstance);
			return nullptr;
		}

		DXGI_SWAP_CHAIN_DESC desc = {};
		desc.BufferDesc.Width = 16;
		desc.BufferDesc.Height = 16;
		desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		desc.BufferCount = 1;
		desc.OutputWindow = window;
		desc.Windowed = TRUE;
		desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

		const D3D_DRIVER_TYPE drivers[] = { D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP };
		IDXGISwapChain* swapChain = nullptr;
		ID3D11Device* device = nullptr;
		ID3D11DeviceContext* context = nullptr;
		HRESULT result = E_FAIL;
		for (const D3D_DRIVER_TYPE driver : drivers)
		{
			result = create(nullptr, driver, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &swapChain, &device, nullptr, &context);
			if (SUCCEEDED(result))
			{
				break;
			}
			Log(L"frametime: probe device (driver type %d) failed: 0x%08lx", static_cast<int>(driver), static_cast<unsigned long>(result));
		}

		void* address = nullptr;
		if (SUCCEEDED(result) && swapChain != nullptr)
		{
			void** vtable = *reinterpret_cast<void***>(swapChain);
			address = vtable[kPresentVtableSlot];
		}
		if (context != nullptr)
		{
			context->Release();
		}
		if (swapChain != nullptr)
		{
			swapChain->Release();
		}
		if (device != nullptr)
		{
			device->Release();
		}
		DestroyWindow(window);
		UnregisterClassW(windowClass.lpszClassName, windowClass.hInstance);
		return address;
	}

	void ReportWindow()
	{
		g_window.clear();
		const uint64_t lost = FrameTime_Drain(g_reportCursor, g_window);
		const FrameStats stats = Stats_Compute(g_window);
		if (stats.frames == 0)
		{
			Log(L"FPS frames=0 (no Present calls in this window)");
			return;
		}
		Log(L"FPS frames=%zu avg=%.1f fps avg_ms=%.2f p50=%.2f p95=%.2f p99=%.2f max=%.2f%ls", stats.frames, stats.avgFps, stats.avgMs, stats.p50Ms,
			stats.p95Ms, stats.p99Ms, stats.maxMs, lost != 0 ? L" (ring overrun)" : L"");
		CallCount_Report(stats.frames, stats.avgMs * static_cast<double>(stats.frames));
	}
}

bool FrameTime_Init(int reportSeconds)
{
	LARGE_INTEGER frequency;
	QueryPerformanceFrequency(&frequency);
	g_msPerTick = 1000.0 / static_cast<double>(frequency.QuadPart);
	g_reportIntervalMs = (reportSeconds > 0 ? reportSeconds : 10) * 1000.0;

	void* target = FindPresentAddress();
	if (target == nullptr)
	{
		Log(L"frametime: Present address not found, frame timing disabled");
		return false;
	}
	Log(L"frametime: IDXGISwapChain::Present at %p", target);

	const MH_STATUS init = MH_Initialize();
	if (init != MH_OK && init != MH_ERROR_ALREADY_INITIALIZED)
	{
		Log(L"frametime: MH_Initialize failed (%hs), frame timing disabled", MH_StatusToString(init));
		return false;
	}
	const MH_STATUS created = MH_CreateHook(target, reinterpret_cast<void*>(&PresentDetour), reinterpret_cast<void**>(&g_original));
	if (created != MH_OK)
	{
		Log(L"frametime: MH_CreateHook failed (%hs), frame timing disabled", MH_StatusToString(created));
		return false;
	}
	const MH_STATUS enabled = MH_EnableHook(target);
	if (enabled != MH_OK)
	{
		Log(L"frametime: MH_EnableHook failed (%hs), frame timing disabled", MH_StatusToString(enabled));
		return false;
	}

	g_reportCursor = FrameTime_Now();
	g_nextReportMs = Log_ElapsedMs() + g_reportIntervalMs;
	g_active = true;
	Log(L"frametime: hook installed, reporting every %d s", static_cast<int>(g_reportIntervalMs / 1000.0));
	return true;
}

bool FrameTime_Active()
{
	return g_active;
}

FrameCursor FrameTime_Now()
{
	FrameCursor cursor;
	cursor.next = g_head.load(std::memory_order_acquire);
	return cursor;
}

uint64_t FrameTime_Drain(FrameCursor& cursor, std::vector<float>& out)
{
	const uint64_t head = g_head.load(std::memory_order_acquire);
	uint64_t lost = 0;
	if (head - cursor.next > kRingSize)
	{
		lost = head - cursor.next - kRingSize;
		cursor.next = head - kRingSize;
	}
	for (uint64_t i = cursor.next; i < head; ++i)
	{
		out.push_back(g_ring[i & (kRingSize - 1)]);
	}
	cursor.next = head;
	return lost;
}

void FrameTime_Poll()
{
	if (!g_active || Log_ElapsedMs() < g_nextReportMs)
	{
		return;
	}
	g_nextReportMs += g_reportIntervalMs;
	ReportWindow();
}
