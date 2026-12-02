#pragma once

#include <windows.h>
#include <string>

// Returns "<directory of module>\<fileName>".
std::wstring SiblingPath(HMODULE module, const wchar_t* fileName);
