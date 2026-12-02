#pragma once

#include <windows.h>

// Thread entry: resolves the console manager, applies configured CVars, then dumps live values.
DWORD WINAPI Worker_Run(LPVOID parameter);
