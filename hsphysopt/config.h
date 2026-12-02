#pragma once

#include <windows.h>
#include <string>
#include <utility>
#include <vector>

struct Config
{
	bool enabled = true;
	int dumpDelaySeconds = 25;
	bool reapplyAfterDump = true;
	std::vector<std::wstring> dumpPrefixes;
	std::vector<std::pair<std::wstring, std::wstring>> cvars;
};

// Loads HSPhysOpt.ini next to the DLL, writing a default one first if it is missing.
Config Config_Load(HMODULE self);
