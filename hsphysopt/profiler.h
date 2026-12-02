#pragma once

#include <windows.h>
#include <string>
#include <vector>

// Starts the sampling profiler on its own thread for the given duration. Targets are the threads whose
// description starts with one of the prefixes (empty list = default set). Returns false if a run is
// already active. Results go to HSPhysOpt_profile_<n>.csv and HSPhysOpt_profile_<n>_stacks.csv.
bool Profiler_Start(HMODULE self, int seconds, const std::vector<std::wstring>& prefixes);

bool Profiler_Running();
