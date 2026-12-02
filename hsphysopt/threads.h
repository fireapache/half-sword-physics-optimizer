#pragma once

#include <windows.h>
#include <stdint.h>
#include <string>
#include <vector>

struct ThreadInfo
{
	DWORD id = 0;
	std::wstring name;
	uint64_t cpu100ns = 0;
};

// Description set through SetThreadDescription, empty if none.
std::wstring Threads_Name(HANDLE thread);

// Name, kernel + user CPU time of every thread of this process (Toolhelp32 + GetThreadTimes).
bool Threads_Snapshot(std::vector<ThreadInfo>& threads);
