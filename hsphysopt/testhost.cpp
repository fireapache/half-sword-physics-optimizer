#include <d3d11.h>
#include <dxgi.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <windows.h>

namespace
{
	volatile LONG g_stop = 0;
	volatile double g_sink = 0.0;

	__declspec(noinline) void BurnA()
	{
		volatile double scratch[8] = {};
		double value = 1.0;
		for (int i = 0; i < 400000; ++i)
		{
			value = value * 1.0000001 + 0.5;
		}
		scratch[3] = value;
		g_sink = scratch[3];
	}

	__declspec(noinline) void BurnB()
	{
		volatile double scratch[8] = {};
		double value = 2.0;
		for (int i = 0; i < 200000; ++i)
		{
			value = value * 1.0000002 + 0.25;
		}
		scratch[3] = value;
		g_sink = scratch[3];
	}

	__declspec(noinline) void BurnC()
	{
		volatile double scratch[8] = {};
		double value = 3.0;
		for (int i = 0; i < 100000; ++i)
		{
			value = value * 1.0000003 + 0.125;
		}
		scratch[3] = value;
		g_sink = scratch[3];
	}

	__declspec(noinline) void GameTick()
	{
		BurnA();
		BurnA();
		BurnB();
		BurnC();
	}

	DWORD WINAPI GameThread(LPVOID)
	{
		SetThreadDescription(GetCurrentThread(), L"GameThread");
		while (g_stop == 0)
		{
			GameTick();
		}
		return 0;
	}

	void WriteFileText(const std::wstring& path, const char* text)
	{
		HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
		{
			return;
		}
		DWORD written = 0;
		WriteFile(file, text, static_cast<DWORD>(strlen(text)), &written, nullptr);
		CloseHandle(file);
	}

	LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
	{
		return DefWindowProcW(window, message, wParam, lParam);
	}

	struct Step
	{
		DWORD atMs;
		const char* text;
		bool done;
	};
}

int wmain(int argc, wchar_t** argv)
{
	wchar_t full[MAX_PATH * 2] = {};
	GetFullPathNameW(argc > 1 ? argv[1] : L"HSPhysOpt.dll", static_cast<DWORD>(_countof(full)), full, nullptr);
	std::wstring dll(full);
	const std::wstring dir = dll.substr(0, dll.find_last_of(L"\\/") + 1);

	// Fast report interval so a short run shows FPS lines; ini is edited again mid-run (hot reload).
	const char* const iniFirst = "[General]\r\nEnabled=1\r\nDumpDelaySeconds=1\r\nFpsReportSeconds=2\r\n\r\n[CVars]\r\nt.MaxFPS=60\r\n";
	const char* const iniSecond = "[General]\r\nEnabled=1\r\nDumpDelaySeconds=1\r\nFpsReportSeconds=2\r\n\r\n[CVars]\r\nt.MaxFPS=90\r\nr.VSync=0\r\n";
	WriteFileText(dir + L"HSPhysOpt.ini", iniFirst);

	HMODULE module = LoadLibraryW(dll.c_str());
	if (module == nullptr)
	{
		wprintf(L"LoadLibrary failed: %lu\n", GetLastError());
		return 1;
	}
	wprintf(L"loaded, anchor export %p\n", reinterpret_cast<void*>(GetProcAddress(module, "HSPhysOpt_Anchor")));

	const char* const base = reinterpret_cast<const char*>(GetModuleHandleW(nullptr));
	wprintf(L"burner rvas: BurnA 0x%llx BurnB 0x%llx BurnC 0x%llx GameTick 0x%llx\n", static_cast<unsigned long long>(reinterpret_cast<const char*>(&BurnA) - base),
		static_cast<unsigned long long>(reinterpret_cast<const char*>(&BurnB) - base), static_cast<unsigned long long>(reinterpret_cast<const char*>(&BurnC) - base),
		static_cast<unsigned long long>(reinterpret_cast<const char*>(&GameTick) - base));

	HANDLE burner = CreateThread(nullptr, 0, GameThread, nullptr, 0, nullptr);

	WNDCLASSW windowClass = {};
	windowClass.lpfnWndProc = WindowProc;
	windowClass.hInstance = GetModuleHandleW(nullptr);
	windowClass.lpszClassName = L"HSPhysOptTestHost";
	RegisterClassW(&windowClass);
	HWND window = CreateWindowExW(0, windowClass.lpszClassName, L"testhost", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 320, 240, nullptr, nullptr,
		windowClass.hInstance, nullptr);

	DXGI_SWAP_CHAIN_DESC desc = {};
	desc.BufferDesc.Width = 320;
	desc.BufferDesc.Height = 240;
	desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	desc.SampleDesc.Count = 1;
	desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.BufferCount = 1;
	desc.OutputWindow = window;
	desc.Windowed = TRUE;
	desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
	IDXGISwapChain* swapChain = nullptr;
	ID3D11Device* device = nullptr;
	ID3D11DeviceContext* context = nullptr;
	HRESULT result = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &swapChain, &device,
		nullptr, &context);
	if (FAILED(result))
	{
		result = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &swapChain, &device, nullptr,
			&context);
	}
	if (FAILED(result))
	{
		wprintf(L"swap chain failed: 0x%08lx\n", static_cast<unsigned long>(result));
		return 1;
	}

	Step steps[] = {
		{ 1000, "bench start test\r\n", false },
		{ 1500, "profile start 2 GameThread\r\n", false },
		{ 3000, nullptr, false },
		{ 5000, "bench stop\r\n", false },
	};
	const std::wstring commandPath = dir + L"HSPhysOpt.cmd";

	const DWORD begin = GetTickCount();
	unsigned long presents = 0;
	for (;;)
	{
		const DWORD elapsed = GetTickCount() - begin;
		if (elapsed >= 6500)
		{
			break;
		}
		MSG message;
		while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
		{
			DispatchMessageW(&message);
		}
		for (Step& step : steps)
		{
			if (!step.done && elapsed >= step.atMs)
			{
				step.done = true;
				if (step.text != nullptr)
				{
					WriteFileText(commandPath, step.text);
					wprintf(L"t=%lu ms: wrote command %hs", elapsed, step.text);
				}
				else
				{
					WriteFileText(dir + L"HSPhysOpt.ini", iniSecond);
					wprintf(L"t=%lu ms: rewrote ini\n", elapsed);
				}
			}
		}
		swapChain->Present(1, 0);
		++presents;
	}
	wprintf(L"presents: %lu\n", presents);

	InterlockedExchange(&g_stop, 1);
	WaitForSingleObject(burner, 2000);
	FILETIME created;
	FILETIME exited;
	FILETIME kernel;
	FILETIME user;
	GetThreadTimes(burner, &created, &exited, &kernel, &user);
	wprintf(L"burner cpu: kernel %llu ms, user %llu ms\n", ((static_cast<unsigned long long>(kernel.dwHighDateTime) << 32) | kernel.dwLowDateTime) / 10000,
		((static_cast<unsigned long long>(user.dwHighDateTime) << 32) | user.dwLowDateTime) / 10000);
	context->Release();
	swapChain->Release();
	device->Release();
	wprintf(L"done\n");
	return 0;
}
