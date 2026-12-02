#pragma once

#include <windows.h>

// Captures the time base for log timestamps. Safe under loader lock.
void Log_MarkLoad();

// Creates (truncates) HSPhysOpt.log next to the DLL.
void Log_Open(HMODULE self);

// Timestamped, UTF-8, written through on every call. Use %ls for wide and %hs for narrow strings.
void Log(const wchar_t* format, ...);

double Log_ElapsedMs();
