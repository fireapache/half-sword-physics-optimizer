#include "log.h"
#include "util.h"

#include <stdarg.h>
#include <stdio.h>
#include <wchar.h>

namespace
{
	HANDLE g_file = INVALID_HANDLE_VALUE;
	LARGE_INTEGER g_frequency = {};
	LARGE_INTEGER g_start = {};
}

void Log_MarkLoad()
{
	QueryPerformanceFrequency(&g_frequency);
	QueryPerformanceCounter(&g_start);
}

double Log_ElapsedMs()
{
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	if (g_frequency.QuadPart == 0)
	{
		return 0.0;
	}
	return static_cast<double>(now.QuadPart - g_start.QuadPart) * 1000.0 / static_cast<double>(g_frequency.QuadPart);
}

void Log_Open(HMODULE self)
{
	const std::wstring path = SiblingPath(self, L"HSPhysOpt.log");
	g_file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
		FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
}

void Log(const wchar_t* format, ...)
{
	if (g_file == INVALID_HANDLE_VALUE)
	{
		return;
	}

	wchar_t message[1024];
	va_list args;
	va_start(args, format);
	_vsnwprintf_s(message, _countof(message), _TRUNCATE, format, args);
	va_end(args);

	wchar_t line[1100];
	_snwprintf_s(line, _countof(line), _TRUNCATE, L"[%10.3f] %ls\n", Log_ElapsedMs(), message);

	char utf8[4400];
	const int bytes = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, static_cast<int>(sizeof(utf8)), nullptr, nullptr);
	if (bytes > 1)
	{
		DWORD written = 0;
		WriteFile(g_file, utf8, static_cast<DWORD>(bytes - 1), &written, nullptr);
	}
}
