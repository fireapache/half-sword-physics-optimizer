#include "config.h"
#include "log.h"
#include "util.h"

#include <string.h>
#include <wctype.h>

namespace
{
	const char* const kDefaultIni =
		"[General]\r\n"
		"; Master switch for CVar changes below (code patches are controlled by AsyncInFlightSteps).\r\n"
		"Enabled=1\r\n"
		"; Physics pipelining: the game thread keeps running while physics steps are in flight. The engine\r\n"
		"; normally drops simulation time beyond 3 in-flight steps (slow motion); this raises the cap so physics\r\n"
		"; stays real time. 0 = leave the engine code untouched (stock behaviour).\r\n"
		"AsyncInFlightSteps=8\r\n"
		"; Polearm freeze / fly-away fix: on frames where the game teleports a simulating body (it does this to\r\n"
		"; polearms every frame during some moves), wait for physics like the stock game does. 0 = off.\r\n"
		"TeleportSync=1\r\n"
		"; Extra engine command-line switches (e.g. -foregroundworkers=6). Empty = none.\r\n"
		"ExtraCommandLine=\r\n"
		"; Diagnostics: FPS summary line in HSPhysOpt.log every N seconds; CVar dump N seconds after start.\r\n"
		"FpsReportSeconds=10\r\n"
		"DumpDelaySeconds=25\r\n"
		"DumpPrefixes=p.,t.MaxFPS\r\n"
		"ReapplyAfterDump=1\r\n"
		"\r\n"
		"[CVars]\r\n"
		"; name=value, applied on the game thread at Code priority (Console priority if the game set it there).\r\n"
		"; Saving this file while the game runs re-applies every entry.\r\n"
		"; 2 = never block the game thread on physics (requires AsyncInFlightSteps > 3, see above).\r\n"
		"p.AsyncPhysicsBlockMode=2\r\n"
		"\r\n"
		"[ArmorCollision]\r\n"
		"; Changes collision responses of matching PrimitiveComponents at runtime (SetCollisionResponseToChannel via\r\n"
		"; ProcessEvent). Hot reloaded. Use the objdump command to find what to match, see README.\r\n"
		"Enabled=0\r\n"
		"; Components match if ANY of these case-insensitive substrings occurs in the component name, component class,\r\n"
		"; mesh asset name or the outer chain names (comma list).\r\n"
		"MatchComponent=\r\n"
		"; Only components whose owner actor class contains one of these (comma list); empty = any owner.\r\n"
		"MatchOwnerClass=\r\n"
		"; Only components with this collision object type (ECollisionChannel number), -1 = any.\r\n"
		"MatchObjectType=-1\r\n"
		"; Channels the matching components should IGNORE (comma list of ECollisionChannel numbers),\r\n"
		"; e.g. 0 (WorldStatic), 1 (WorldDynamic) and the armor's own channel.\r\n"
		"IgnoreChannels=\r\n";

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

	std::wstring Lower(std::wstring text)
	{
		for (wchar_t& c : text)
		{
			c = static_cast<wchar_t>(towlower(c));
		}
		return text;
	}

	void ParseArmor(const std::wstring& path, ArmorConfig& armor)
	{
		wchar_t buffer[2048] = {};
		const wchar_t* section = L"ArmorCollision";
		armor.enabled = GetPrivateProfileIntW(section, L"Enabled", 0, path.c_str()) != 0;
		armor.matchObjectType = static_cast<int>(GetPrivateProfileIntW(section, L"MatchObjectType", static_cast<UINT>(-1), path.c_str()));
		GetPrivateProfileStringW(section, L"MatchComponent", L"", buffer, static_cast<DWORD>(_countof(buffer)), path.c_str());
		for (const std::wstring& part : SplitComma(buffer))
		{
			armor.matchComponent.push_back(Lower(part));
		}
		GetPrivateProfileStringW(section, L"MatchOwnerClass", L"", buffer, static_cast<DWORD>(_countof(buffer)), path.c_str());
		for (const std::wstring& part : SplitComma(buffer))
		{
			armor.matchOwnerClass.push_back(Lower(part));
		}
		GetPrivateProfileStringW(section, L"IgnoreChannels", L"", buffer, static_cast<DWORD>(_countof(buffer)), path.c_str());
		for (const std::wstring& part : SplitComma(buffer))
		{
			const int channel = _wtoi(part.c_str());
			if (channel >= 0 && channel <= 31)
			{
				armor.ignoreChannels.push_back(channel);
			}
		}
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
	config.teleportSync = GetPrivateProfileIntW(L"General", L"TeleportSync", 1, path.c_str()) != 0;

	wchar_t prefixes[1024] = {};
	GetPrivateProfileStringW(L"General", L"DumpPrefixes", L"p.,t.MaxFPS", prefixes, static_cast<DWORD>(_countof(prefixes)), path.c_str());
	config.dumpPrefixes = SplitComma(prefixes);

	ParseCVars(path, config);
	ParseArmor(path, config.armor);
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
