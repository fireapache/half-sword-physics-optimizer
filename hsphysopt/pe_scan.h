#pragma once

#include <windows.h>
#include <stdint.h>
#include <set>
#include <string>
#include <vector>

struct ImageView
{
	const uint8_t* base = nullptr;
	uint32_t size = 0;
	const IMAGE_NT_HEADERS64* nt = nullptr;
	const IMAGE_SECTION_HEADER* sections = nullptr;
	uint16_t sectionCount = 0;
};

struct SingletonInfo
{
	uint32_t stringRva = 0;
	uint32_t refRva = 0;
	uint32_t functionRva = 0;
	uint32_t singletonRva = 0;
	int refsTried = 0;
};

struct CaseInsensitiveLess
{
	bool operator()(const std::wstring& a, const std::wstring& b) const;
};

typedef std::set<std::wstring, CaseInsensitiveLess> NameSet;

bool Pe_Open(HMODULE module, ImageView& image);

// Locates the global IConsoleManager* via a UTF-16 CVar name referenced from its registering initializer.
bool Pe_FindSingleton(const ImageView& image, const wchar_t* cvarName, SingletonInfo& info);

// Collects NUL-terminated UTF-16 identifiers in .rdata that start with one of the prefixes.
void Pe_CollectCVarNames(const ImageView& image, const std::vector<std::wstring>& prefixes, NameSet& names);

// RVA of the (primary) function that references the UTF-16 string `text` via a rip-relative lea; 0 if none.
uint32_t Pe_FindFunctionByString(const ImageView& image, const wchar_t* text);

// Same for an ANSI string (the engine keeps its predefined FName table as ANSI).
uint32_t Pe_FindFunctionByAnsiString(const ImageView& image, const char* text);

// Appends the RVA of every `E8 rel32` call instruction in executable sections that targets functionRva.
void Pe_FindCallers(const ImageView& image, uint32_t functionRva, std::vector<uint32_t>& callers);
