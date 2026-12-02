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
	int fpsReportSeconds = 10;
	std::vector<std::wstring> dumpPrefixes;
	std::vector<std::pair<std::wstring, std::wstring>> cvars;
};

// Loads HSPhysOpt.ini next to the DLL, writing a default one first if it is missing.
Config Config_Load(HMODULE self);

// Last-write time of HSPhysOpt.ini; false if the file cannot be read.
bool Config_Stamp(HMODULE self, FILETIME* stamp);
