#include "cmdline.h"
#include "log.h"
#include "worker.h"

#include <windows.h>

extern "C" __declspec(dllexport) void HSPhysOpt_Anchor(void)
{
}

namespace
{
	void SetEnvIfMissing(const wchar_t* name, const wchar_t* value)
	{
		if (GetEnvironmentVariableW(name, nullptr, 0) == 0)
		{
			SetEnvironmentVariableW(name, value);
		}
	}
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
	{
		DisableThreadLibraryCalls(instance);
		Log_MarkLoad();
		SetEnvIfMissing(L"SteamAppId", L"2397300");
		SetEnvIfMissing(L"SteamGameId", L"2397300");
		Cmdline_Install(instance);
		HANDLE thread = CreateThread(nullptr, 0, Worker_Run, instance, 0, nullptr);
		if (thread != nullptr)
		{
			CloseHandle(thread);
		}
	}
	return TRUE;
}
