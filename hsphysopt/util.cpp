#include "util.h"

std::wstring SiblingPath(HMODULE module, const wchar_t* fileName)
{
	wchar_t path[MAX_PATH * 2] = {};
	GetModuleFileNameW(module, path, static_cast<DWORD>(_countof(path)));
	std::wstring result(path);
	const size_t slash = result.find_last_of(L"\\/");
	result.resize(slash == std::wstring::npos ? 0 : slash + 1);
	result += fileName;
	return result;
}
