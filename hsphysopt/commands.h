#pragma once

#include <windows.h>
#include <functional>
#include <string>

// Actions that need the console manager are supplied by the worker.
struct CommandHandlers
{
	std::function<void()> apply;
	std::function<void()> dump;
	std::function<void(const std::wstring& name, const std::wstring& value)> set;
};

// If HSPhysOpt.cmd exists next to the DLL: reads it (ASCII lines), deletes it, executes and logs each command.
void Commands_Poll(HMODULE self, const CommandHandlers& handlers);
