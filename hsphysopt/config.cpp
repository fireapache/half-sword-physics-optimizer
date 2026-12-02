#include "config.h"
#include "log.h"
#include "util.h"

#include <string.h>

namespace
{
	const char* const kDefaultIni =
		"[General]\r\n"
		"Enabled=1\r\n"
		"DumpDelaySeconds=25\r\n"
		"DumpPrefixes=p.,t.MaxFPS\r\n"
		"ReapplyAfterDump=1\r\n"
		"FpsReportSeconds=10\r\n"
		"\r\n"
		"[CVars]\r\n"
		"; name=value, applied in file order with SetBy=Code.\r\n"
		"; The file is polled every 500 ms: saving it re-applies every entry.\r\n"
		"; p.Chaos.Solver.IslandGroups.MaxWorkers=4\r\n"
		"; t.MaxFPS=144\r\n";

	void WriteDefaultIni(const std::wstring& path)
	{
		HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
		{
			Log(L"could not create default ini (error %lu)", GetLastError());
			return;
		}
		DWORD written = 0;
		WriteFile(file, kDefaultIni, static_cast<DWORD>(strlen(kDefaultIni)), &written, nullptr);
		CloseHandle(file);
		Log(L"created default ini: %ls", path.c_str());
	}

	std::wstring Trim(const std::wstring& text)
	{
		const wchar_t* whitespace = L" \t\r\n";
		const size_t first = text.find_first_not_of(whitespace);
		if (first == std::wstring::npos)
		{
			return std::wstring();
		}
		const size_t last = text.find_last_not_of(whitespace);
		return text.substr(first, last - first + 1);
	}

	std::vector<std::wstring> SplitComma(const std::wstring& text)
	{
		std::vector<std::wstring> parts;
		size_t start = 0;
		while (start <= text.size())
		{
			size_t end = text.find(L',', start);
			if (end == std::wstring::npos)
			{
				end = text.size();
			}
			const std::wstring part = Trim(text.substr(start, end - start));
			if (!part.empty())
			{
				parts.push_back(part);
			}
			start = end + 1;
		}
		return parts;
	}

	void ParseCVars(const std::wstring& path, Config& config)
	{
		std::vector<wchar_t> buffer(32768);
		const DWORD length = GetPrivateProfileSectionW(L"CVars", buffer.data(), static_cast<DWORD>(buffer.size()), path.c_str());
		const wchar_t* cursor = buffer.data();
		const wchar_t* end = buffer.data() + length;
		while (cursor < end && *cursor != L'\0')
		{
			const std::wstring line(cursor);
			cursor += line.size() + 1;
			const std::wstring trimmed = Trim(line);
			if (trimmed.empty() || trimmed[0] == L';' || trimmed[0] == L'#')
			{
				continue;
			}
			const size_t equals = trimmed.find(L'=');
			if (equals == std::wstring::npos)
			{
				continue;
			}
			const std::wstring name = Trim(trimmed.substr(0, equals));
			const std::wstring value = Trim(trimmed.substr(equals + 1));
			if (!name.empty())
			{
				config.cvars.emplace_back(name, value);
			}
		}
	}
}

Config Config_Load(HMODULE self)
{
	const std::wstring path = SiblingPath(self, L"HSPhysOpt.ini");
	if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
	{
		WriteDefaultIni(path);
	}

	Config config;
	config.enabled = GetPrivateProfileIntW(L"General", L"Enabled", 1, path.c_str()) != 0;
	config.dumpDelaySeconds = static_cast<int>(GetPrivateProfileIntW(L"General", L"DumpDelaySeconds", 25, path.c_str()));
	config.reapplyAfterDump = GetPrivateProfileIntW(L"General", L"ReapplyAfterDump", 1, path.c_str()) != 0;
	config.fpsReportSeconds = static_cast<int>(GetPrivateProfileIntW(L"General", L"FpsReportSeconds", 10, path.c_str()));
	config.asyncInFlightSteps = static_cast<int>(GetPrivateProfileIntW(L"General", L"AsyncInFlightSteps", 8, path.c_str()));

	wchar_t prefixes[1024] = {};
	GetPrivateProfileStringW(L"General", L"DumpPrefixes", L"p.,t.MaxFPS", prefixes, static_cast<DWORD>(_countof(prefixes)), path.c_str());
	config.dumpPrefixes = SplitComma(prefixes);

	ParseCVars(path, config);
	return config;
}

bool Config_Stamp(HMODULE self, FILETIME* stamp)
{
	const std::wstring path = SiblingPath(self, L"HSPhysOpt.ini");
	WIN32_FILE_ATTRIBUTE_DATA data = {};
	if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
	{
		return false;
	}
	*stamp = data.ftLastWriteTime;
	return true;
}
