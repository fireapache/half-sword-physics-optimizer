#include "pe_scan.h"

#include <string.h>
#include <wchar.h>

namespace
{
	bool SectionSpan(const ImageView& image, const IMAGE_SECTION_HEADER& section, const uint8_t*& data, uint32_t& length)
	{
		uint32_t span = section.Misc.VirtualSize != 0 ? section.Misc.VirtualSize : section.SizeOfRawData;
		if (section.VirtualAddress >= image.size)
		{
			return false;
		}
		if (span > image.size - section.VirtualAddress)
		{
			span = image.size - section.VirtualAddress;
		}
		data = image.base + section.VirtualAddress;
		length = span;
		return true;
	}

	bool IsScannableData(const IMAGE_SECTION_HEADER& section)
	{
		const DWORD flags = section.Characteristics;
		return (flags & IMAGE_SCN_MEM_DISCARDABLE) == 0 && (flags & IMAGE_SCN_MEM_READ) != 0
			&& (flags & IMAGE_SCN_CNT_UNINITIALIZED_DATA) == 0;
	}

	bool IsExecutable(const IMAGE_SECTION_HEADER& section)
	{
		return (section.Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0 && (section.Characteristics & IMAGE_SCN_MEM_DISCARDABLE) == 0;
	}

	// Finds a string (UTF-16 when unit is 2, ANSI when 1) that is preceded and followed by a NUL of its unit size;
	// returns its RVA or 0.
	uint32_t FindStringBytes(const ImageView& image, const uint8_t* needle, size_t byteCount, uint32_t unit)
	{
		for (uint16_t s = 0; s < image.sectionCount; ++s)
		{
			const uint8_t* data = nullptr;
			uint32_t length = 0;
			if (!IsScannableData(image.sections[s]) || !SectionSpan(image, image.sections[s], data, length) || length < byteCount + 2 * unit)
			{
				continue;
			}
			for (uint32_t i = unit; i + byteCount + unit <= length; i += unit)
			{
				if (data[i] != needle[0] || memcmp(data + i, needle, byteCount) != 0)
				{
					continue;
				}
				bool bounded = true;
				for (uint32_t k = 0; k < unit; ++k)
				{
					bounded = bounded && data[i - 1 - k] == 0 && data[i + byteCount + k] == 0;
				}
				if (bounded)
				{
					return image.sections[s].VirtualAddress + i;
				}
			}
		}
		return 0;
	}

	uint32_t FindWideString(const ImageView& image, const wchar_t* text)
	{
		return FindStringBytes(image, reinterpret_cast<const uint8_t*>(text), wcslen(text) * sizeof(wchar_t), 2);
	}

	const RUNTIME_FUNCTION* FindFunction(const ImageView& image, uint32_t rva)
	{
		const IMAGE_DATA_DIRECTORY& directory = image.nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
		if (directory.VirtualAddress == 0 || directory.VirtualAddress + directory.Size > image.size)
		{
			return nullptr;
		}
		const RUNTIME_FUNCTION* table = reinterpret_cast<const RUNTIME_FUNCTION*>(image.base + directory.VirtualAddress);
		size_t low = 0;
		size_t high = directory.Size / sizeof(RUNTIME_FUNCTION);
		while (low < high)
		{
			const size_t mid = low + (high - low) / 2;
			if (rva < table[mid].BeginAddress)
			{
				high = mid;
			}
			else if (rva >= table[mid].EndAddress)
			{
				low = mid + 1;
			}
			else
			{
				return &table[mid];
			}
		}
		return nullptr;
	}

	// Looks for "mov rcx,[rip+disp]" immediately followed by "test rcx,rcx" in the function prologue.
	uint32_t FindSingletonInPrologue(const ImageView& image, uint32_t functionRva)
	{
		const uint8_t* code = image.base + functionRva;
		const uint32_t available = image.size - functionRva;
		const uint32_t limit = available < 0x20 ? available : 0x20;
		for (uint32_t i = 0; i + 10 <= limit; ++i)
		{
			if (code[i] == 0x48 && code[i + 1] == 0x8B && code[i + 2] == 0x0D
				&& code[i + 7] == 0x48 && code[i + 8] == 0x85 && code[i + 9] == 0xC9)
			{
				int32_t displacement = 0;
				memcpy(&displacement, code + i + 3, sizeof(displacement));
				const int64_t target = static_cast<int64_t>(functionRva) + i + 7 + displacement;
				if (target > 0 && target + 8 <= static_cast<int64_t>(image.size))
				{
					return static_cast<uint32_t>(target);
				}
			}
		}
		return 0;
	}

	// rip-relative lea r64,[rip+disp32] with REX.W (48) or REX.WR (4C).
	bool IsRipLea(const uint8_t* p)
	{
		return (p[0] == 0x48 || p[0] == 0x4C) && p[1] == 0x8D && (p[2] & 0xC7) == 0x05;
	}

	bool ResolveFromReference(const ImageView& image, uint32_t refRva, SingletonInfo& info)
	{
		const RUNTIME_FUNCTION* function = FindFunction(image, refRva);
		if (function == nullptr)
		{
			return false;
		}
		const uint32_t singleton = FindSingletonInPrologue(image, function->BeginAddress);
		if (singleton == 0)
		{
			return false;
		}
		info.refRva = refRva;
		info.functionRva = function->BeginAddress;
		info.singletonRva = singleton;
		return true;
	}

	bool IsNameChar(wchar_t c)
	{
		return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'.' || c == L'_';
	}

	bool HasPrefix(const wchar_t* text, size_t length, const std::vector<std::wstring>& prefixes)
	{
		for (const std::wstring& prefix : prefixes)
		{
			if (length >= prefix.size() && _wcsnicmp(text, prefix.c_str(), prefix.size()) == 0)
			{
				return true;
			}
		}
		return false;
	}
}

bool CaseInsensitiveLess::operator()(const std::wstring& a, const std::wstring& b) const
{
	return _wcsicmp(a.c_str(), b.c_str()) < 0;
}

bool Pe_Open(HMODULE module, ImageView& image)
{
	const uint8_t* base = reinterpret_cast<const uint8_t*>(module);
	if (base == nullptr)
	{
		return false;
	}
	const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
	if (dos->e_magic != IMAGE_DOS_SIGNATURE)
	{
		return false;
	}
	const IMAGE_NT_HEADERS64* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
	if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
	{
		return false;
	}
	image.base = base;
	image.size = nt->OptionalHeader.SizeOfImage;
	image.nt = nt;
	image.sections = IMAGE_FIRST_SECTION(nt);
	image.sectionCount = nt->FileHeader.NumberOfSections;
	return true;
}

bool Pe_FindSingleton(const ImageView& image, const wchar_t* cvarName, SingletonInfo& info)
{
	info = SingletonInfo();
	info.stringRva = FindWideString(image, cvarName);
	if (info.stringRva == 0)
	{
		return false;
	}

	for (uint16_t s = 0; s < image.sectionCount; ++s)
	{
		const uint8_t* code = nullptr;
		uint32_t length = 0;
		if (!IsExecutable(image.sections[s]) || !SectionSpan(image, image.sections[s], code, length) || length < 8)
		{
			continue;
		}
		const uint32_t sectionRva = image.sections[s].VirtualAddress;
		for (uint32_t i = 0; i + 7 <= length; ++i)
		{
			if ((code[i] != 0x48 && code[i] != 0x4C) || !IsRipLea(code + i))
			{
				continue;
			}
			int32_t displacement = 0;
			memcpy(&displacement, code + i + 3, sizeof(displacement));
			const int64_t target = static_cast<int64_t>(sectionRva) + i + 7 + displacement;
			if (target != static_cast<int64_t>(info.stringRva))
			{
				continue;
			}
			++info.refsTried;
			if (ResolveFromReference(image, sectionRva + i, info))
			{
				return true;
			}
		}
	}
	return false;
}

void Pe_CollectCVarNames(const ImageView& image, const std::vector<std::wstring>& prefixes, NameSet& names)
{
	for (uint16_t s = 0; s < image.sectionCount; ++s)
	{
		const IMAGE_SECTION_HEADER& section = image.sections[s];
		if (memcmp(section.Name, ".rdata", 7) != 0)
		{
			continue;
		}
		const uint8_t* data = nullptr;
		uint32_t length = 0;
		if (!SectionSpan(image, section, data, length))
		{
			continue;
		}
		const wchar_t* text = reinterpret_cast<const wchar_t*>(data);
		const size_t count = length / sizeof(wchar_t);
		size_t i = 0;
		while (i < count)
		{
			if (!IsNameChar(text[i]))
			{
				++i;
				continue;
			}
			size_t end = i;
			while (end < count && IsNameChar(text[end]))
			{
				++end;
			}
			const size_t runLength = end - i;
			if (end < count && text[end] == 0 && runLength >= 3 && runLength <= 120 && HasPrefix(text + i, runLength, prefixes))
			{
				names.insert(std::wstring(text + i, runLength));
			}
			i = end;
		}
	}
}

namespace
{
	// Primary (.pdata, chain-info followed) function of the first rip-relative lea that references stringRva.
	uint32_t FunctionReferencing(const ImageView& image, uint32_t stringRva)
	{
		if (stringRva == 0)
		{
			return 0;
		}
		for (uint16_t s = 0; s < image.sectionCount; ++s)
		{
			const uint8_t* code = nullptr;
			uint32_t length = 0;
			if (!IsExecutable(image.sections[s]) || !SectionSpan(image, image.sections[s], code, length) || length < 8)
			{
				continue;
			}
			const uint32_t sectionRva = image.sections[s].VirtualAddress;
			for (uint32_t i = 0; i + 7 <= length; ++i)
			{
				if ((code[i] != 0x48 && code[i] != 0x4C) || !IsRipLea(code + i))
				{
					continue;
				}
				int32_t displacement = 0;
				memcpy(&displacement, code + i + 3, sizeof(displacement));
				if (static_cast<int64_t>(sectionRva) + i + 7 + displacement != static_cast<int64_t>(stringRva))
				{
					continue;
				}
				const RUNTIME_FUNCTION* function = FindFunction(image, sectionRva + i);
				// follow UNW_FLAG_CHAININFO back to the primary (hookable) entry
				for (int depth = 0; function != nullptr && depth < 16; ++depth)
				{
					const uint8_t* unwind = image.base + function->UnwindData;
					const uint8_t flags = unwind[0] >> 3;
					if ((flags & 0x4) == 0)
					{
						return function->BeginAddress;
					}
					const uint8_t codes = unwind[2];
					function = reinterpret_cast<const RUNTIME_FUNCTION*>(unwind + 4 + ((codes + 1) & ~1) * 2);
				}
			}
		}
		return 0;
	}
}

uint32_t Pe_FindFunctionByString(const ImageView& image, const wchar_t* text)
{
	return FunctionReferencing(image, FindWideString(image, text));
}

uint32_t Pe_FindFunctionByAnsiString(const ImageView& image, const char* text)
{
	return FunctionReferencing(image, FindStringBytes(image, reinterpret_cast<const uint8_t*>(text), strlen(text), 1));
}

void Pe_FindCallers(const ImageView& image, uint32_t functionRva, std::vector<uint32_t>& callers)
{
	for (uint16_t s = 0; s < image.sectionCount; ++s)
	{
		const uint8_t* code = nullptr;
		uint32_t length = 0;
		if (!IsExecutable(image.sections[s]) || !SectionSpan(image, image.sections[s], code, length) || length < 5)
		{
			continue;
		}
		const uint32_t sectionRva = image.sections[s].VirtualAddress;
		for (uint32_t i = 0; i + 5 <= length; ++i)
		{
			if (code[i] != 0xE8)
			{
				continue;
			}
			int32_t displacement = 0;
			memcpy(&displacement, code + i + 1, sizeof(displacement));
			if (static_cast<int64_t>(sectionRva) + i + 5 + displacement == static_cast<int64_t>(functionRva))
			{
				callers.push_back(sectionRva + i);
			}
		}
	}
}
