#include "cmdline.h"

#include "util.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>

namespace
{
	wchar_t g_commandLine[8192] = {};
	wchar_t g_status[512] = L"cmdline: not installed";

	LPWSTR WINAPI GetCommandLineWDetour()
	{
		return g_commandLine;
	}

	int PatchImports(HMODULE host, const char* functionName, void* replacement)
	{
		BYTE* base = reinterpret_cast<BYTE*>(host);
		const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
		const IMAGE_NT_HEADERS64* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
		const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
		if (dir.VirtualAddress == 0)
		{
			return 0;
		}
		int patched = 0;
		for (const IMAGE_IMPORT_DESCRIPTOR* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); desc->Name != 0; ++desc)
		{
			if (desc->OriginalFirstThunk == 0)
			{
				continue;
			}
			const IMAGE_THUNK_DATA64* names = reinterpret_cast<const IMAGE_THUNK_DATA64*>(base + desc->OriginalFirstThunk);
			IMAGE_THUNK_DATA64* slots = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + desc->FirstThunk);
			for (; names->u1.AddressOfData != 0; ++names, ++slots)
			{
				if (IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal))
				{
					continue;
				}
				const IMAGE_IMPORT_BY_NAME* byName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
				if (strcmp(reinterpret_cast<const char*>(byName->Name), functionName) != 0)
				{
					continue;
				}
				DWORD oldProtect = 0;
				if (VirtualProtect(&slots->u1.Function, sizeof(ULONGLONG), PAGE_READWRITE, &oldProtect))
				{
					slots->u1.Function = reinterpret_cast<ULONGLONG>(replacement);
					VirtualProtect(&slots->u1.Function, sizeof(ULONGLONG), oldProtect, &oldProtect);
					++patched;
				}
			}
		}
		return patched;
	}
}

void Cmdline_Install(HMODULE self)
{
	const std::wstring ini = SiblingPath(self, L"HSPhysOpt.ini");
	wchar_t extra[2048] = {};
	GetPrivateProfileStringW(L"General", L"ExtraCommandLine", L"", extra, _countof(extra), ini.c_str());
	if (extra[0] == L'\0')
	{
		wcscpy_s(g_status, L"cmdline: no ExtraCommandLine configured");
		return;
	}
	const wchar_t* original = GetCommandLineW();
	if (wcslen(original) + wcslen(extra) + 2 >= _countof(g_commandLine))
	{
		wcscpy_s(g_status, L"cmdline: command line too long, not changed");
		return;
	}
	_snwprintf_s(g_commandLine, _countof(g_commandLine), _TRUNCATE, L"%ls %ls", original, extra);
	const int patched = PatchImports(GetModuleHandleW(nullptr), "GetCommandLineW", reinterpret_cast<void*>(&GetCommandLineWDetour));
	_snwprintf_s(g_status, _countof(g_status), _TRUNCATE, L"cmdline: appended '%ls' (%d import slot%ls patched)", extra, patched,
		patched == 1 ? L"" : L"s");
}

const wchar_t* Cmdline_Status()
{
	return g_status;
}
