#include <stdio.h>
#include <windows.h>

int wmain(int argc, wchar_t** argv)
{
	const wchar_t* path = argc > 1 ? argv[1] : L"HSPhysOpt.dll";
	HMODULE module = LoadLibraryW(path);
	if (module == nullptr)
	{
		wprintf(L"LoadLibrary failed: %lu\n", GetLastError());
		return 1;
	}
	wprintf(L"loaded, anchor export %p\n", reinterpret_cast<void*>(GetProcAddress(module, "HSPhysOpt_Anchor")));
	Sleep(3000);
	wprintf(L"done\n");
	return 0;
}
