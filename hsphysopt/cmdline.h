#pragma once

#include <windows.h>

// Reads [General] ExtraCommandLine from HSPhysOpt.ini and, if set, redirects the host exe's import of
// GetCommandLineW so the engine sees "<original command line> <extra>". Must run in DllMain
// (DLL_PROCESS_ATTACH), i.e. before the exe's CRT and WinMain read the command line.
void Cmdline_Install(HMODULE self);

// One-line description of what Cmdline_Install did, for the worker to log.
const wchar_t* Cmdline_Status();
