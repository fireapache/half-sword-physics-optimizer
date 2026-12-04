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

// Epic Games Store installs carry an .egstore folder in the game root (<root>\HalfSwordUE5\Binaries\Win64\exe).
bool IsEpicInstall()
{
	wchar_t path[1024] = {};
	const DWORD length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(_countof(path)));
	if (length == 0 || length >= _countof(path))
	{
		return false;
	}
	for (int up = 0; up < 4; ++up)
	{
		wchar_t* slash = wcsrchr(path, L'\\');
		if (slash == nullptr)
		{
			return false;
		}
		*slash = L'\0';
	}
	wcscat_s(path, L"\\.egstore");
	const DWORD attributes = GetFileAttributesW(path);
	return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
	{
		DisableThreadLibraryCalls(instance);
		Log_MarkLoad();
		// Steam copies started directly (not from Steam) need the app id, or Steam relaunches the original exe.
		if (!IsEpicInstall())
		{
			SetEnvIfMissing(L"SteamAppId", L"2397300");
			SetEnvIfMissing(L"SteamGameId", L"2397300");
		}
		Cmdline_Install(instance);
		HANDLE thread = CreateThread(nullptr, 0, Worker_Run, instance, 0, nullptr);
		if (thread != nullptr)
		{
			CloseHandle(thread);
		}
	}
	return TRUE;
}
