#pragma once

#include <windows.h>
#include <string>
#include <utility>
#include <vector>

// [ArmorCollision]: see armorcol.h. Match strings are stored lower case.
struct ArmorConfig
{
	bool enabled = false;
	std::vector<std::wstring> matchComponent;
	std::vector<std::wstring> matchOwnerClass;
	int matchObjectType = -1;
	std::vector<int> ignoreChannels;
};

struct Config
{
	bool enabled = true;
	int dumpDelaySeconds = 25;
	bool reapplyAfterDump = true;
	int fpsReportSeconds = 10;
	// In-flight physics step cap for AsyncPhysicsBlockMode=2 (engine default 3); 0 = leave the engine as is.
	int asyncInFlightSteps = 8;
	// Wait for physics on frames where Blueprints teleport a simulating body (see telesync.h).
	bool teleportSync = true;
	std::vector<std::wstring> dumpPrefixes;
	std::vector<std::pair<std::wstring, std::wstring>> cvars;
	ArmorConfig armor;
};

// Loads HSPhysOpt.ini next to the DLL, writing a default one first if it is missing.
Config Config_Load(HMODULE self);

// Last-write time of HSPhysOpt.ini; false if the file cannot be read.
bool Config_Stamp(HMODULE self, FILETIME* stamp);
