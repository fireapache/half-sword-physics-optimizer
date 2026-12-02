#include "poke.h"

#include "log.h"

#include <windows.h>
#include <vector>

namespace
{
	bool ParseHex(const std::wstring& text, std::vector<uint8_t>& out)
	{
		out.clear();
		int nibbles = 0;
		uint8_t value = 0;
		for (wchar_t c : text)
		{
			int digit = -1;
			if (c >= L'0' && c <= L'9')
			{
				digit = c - L'0';
			}
			else if (c >= L'a' && c <= L'f')
			{
				digit = c - L'a' + 10;
			}
			else if (c >= L'A' && c <= L'F')
			{
				digit = c - L'A' + 10;
			}
			else if (c == L' ' || c == L'\t')
			{
				continue;
			}
			else
			{
				return false;
			}
			value = static_cast<uint8_t>((value << 4) | digit);
			if (++nibbles == 2)
			{
				out.push_back(value);
				nibbles = 0;
				value = 0;
			}
		}
		return nibbles == 0 && !out.empty();
	}
}

bool Poke_Apply(uintptr_t rva, const std::wstring& expectedHex, const std::wstring& newHex)
{
	std::vector<uint8_t> expected;
	std::vector<uint8_t> replacement;
	if (!ParseHex(expectedHex, expected) || !ParseHex(newHex, replacement) || expected.size() != replacement.size())
	{
		Log(L"poke: bad hex (expected and new must be same-length hex strings)");
		return false;
	}
	uint8_t* target = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr)) + rva;
	if (memcmp(target, expected.data(), expected.size()) != 0)
	{
		Log(L"poke: rva 0x%llx does not match the expected bytes, not patched", static_cast<unsigned long long>(rva));
		return false;
	}
	DWORD oldProtect = 0;
	if (!VirtualProtect(target, replacement.size(), PAGE_EXECUTE_READWRITE, &oldProtect))
	{
		Log(L"poke: VirtualProtect failed (%lu)", GetLastError());
		return false;
	}
	memcpy(target, replacement.data(), replacement.size());
	VirtualProtect(target, replacement.size(), oldProtect, &oldProtect);
	FlushInstructionCache(GetCurrentProcess(), target, replacement.size());
	Log(L"poke: patched %zu byte(s) at rva 0x%llx", replacement.size(), static_cast<unsigned long long>(rva));
	return true;
}
