#include "threads.h"

#include <tlhelp32.h>

std::wstring Threads_Name(HANDLE thread)
{
	std::wstring name;
	PWSTR description = nullptr;
	if (SUCCEEDED(GetThreadDescription(thread, &description)) && description != nullptr)
	{
		name = description;
	}
	if (description != nullptr)
	{
		LocalFree(description);
	}
	return name;
}

bool Threads_Snapshot(std::vector<ThreadInfo>& threads)
{
	threads.clear();
	HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	if (snapshot == INVALID_HANDLE_VALUE)
	{
		return false;
	}

	const DWORD process = GetCurrentProcessId();
	THREADENTRY32 entry = {};
	entry.dwSize = sizeof(entry);
	for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry))
	{
		if (entry.th32OwnerProcessID != process)
		{
			continue;
		}
		HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID);
		if (thread == nullptr)
		{
			continue;
		}
		FILETIME created;
		FILETIME exited;
		FILETIME kernel;
		FILETIME user;
		if (GetThreadTimes(thread, &created, &exited, &kernel, &user))
		{
			ThreadInfo info;
			info.id = entry.th32ThreadID;
			info.name = Threads_Name(thread);
			info.cpu100ns = ((static_cast<uint64_t>(kernel.dwHighDateTime) << 32) | kernel.dwLowDateTime)
				+ ((static_cast<uint64_t>(user.dwHighDateTime) << 32) | user.dwLowDateTime);
			threads.push_back(std::move(info));
		}
		CloseHandle(thread);
		entry.dwSize = sizeof(entry);
	}
	CloseHandle(snapshot);
	return true;
}
