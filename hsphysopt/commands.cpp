#include "commands.h"

#include "armorcol.h"
#include "callcount.h"
#include "objdump.h"
#include "telesync.h"
#include "weapmon.h"
#include "poke.h"
#include "sqcache.h"
#include "remote.h"

#include "bench.h"
#include "log.h"
#include "profiler.h"
#include "util.h"

#include <string>
#include <vector>

namespace
{
	bool ReadAndDelete(const std::wstring& path, std::string& text)
	{
		HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
			FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
		{
			return false;
		}
		char buffer[4096];
		DWORD read = 0;
		while (ReadFile(file, buffer, sizeof(buffer), &read, nullptr) && read != 0)
		{
			text.append(buffer, read);
		}
		CloseHandle(file);
		return DeleteFileW(path.c_str()) != FALSE;
	}

	std::wstring Widen(const std::string& text)
	{
		std::wstring result;
		for (const char c : text)
		{
			result.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
		}
		return result;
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

	// Splits off the first whitespace-delimited word; rest receives the remainder (trimmed).
	std::wstring TakeWord(std::wstring& rest)
	{
		rest = Trim(rest);
		const size_t end = rest.find_first_of(L" \t");
		const std::wstring word = rest.substr(0, end);
		rest = end == std::wstring::npos ? std::wstring() : Trim(rest.substr(end));
		return word;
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

	void Execute(HMODULE self, const std::wstring& line, const CommandHandlers& handlers)
	{
		std::wstring rest = line;
		const std::wstring verb = TakeWord(rest);
		Log(L"command: %ls", line.c_str());

		if (verb == L"bench")
		{
			const std::wstring action = TakeWord(rest);
			if (action == L"start")
			{
				Bench_Start(self, rest.empty() ? std::wstring(L"unnamed") : rest);
			}
			else if (action == L"stop")
			{
				Bench_Stop();
			}
			else
			{
				Log(L"command: usage: bench start <label> | bench stop");
			}
		}
		else if (verb == L"profile")
		{
			const std::wstring action = TakeWord(rest);
			const std::wstring seconds = TakeWord(rest);
			if (action != L"start" || seconds.empty())
			{
				Log(L"command: usage: profile start <seconds> [thread-name-prefix,...]");
				return;
			}
			Profiler_Start(self, _wtoi(seconds.c_str()), SplitComma(rest));
		}
		else if (verb == L"overlaps" || verb == L"exec" || verb == L"funcs" || verb == L"call" || verb == L"instances" || verb == L"names" || verb == L"props" || verb == L"setp" || verb == L"callv")
		{
			Remote_Command(verb, rest);
		}
		else if (verb == L"telesync")
		{
			TeleSync_Enable(TakeWord(rest) == L"on");
		}
		else if (verb == L"weapmon")
		{
			const std::wstring action = TakeWord(rest);
			WeapMon_Command(self, action, rest);
		}
		else if (verb == L"sqprobe")
		{
			SqCache_Probe(_wtoi(TakeWord(rest).c_str()));
		}
		else if (verb == L"capture")
		{
			const std::wstring action = TakeWord(rest);
			if (action == L"arm")
			{
				CallCount_CaptureArm();
			}
			else if (action == L"dump")
			{
				CallCount_CaptureDump();
			}
			else if (action == L"arg")
			{
				CallCount_SetCaptureArg(_wtoi(TakeWord(rest).c_str()));
			}
			else
			{
				const std::wstring label = rest;
				CallCount_Add(static_cast<uintptr_t>(wcstoull(action.c_str(), nullptr, 16)), label.empty() ? std::wstring(L"capture") : label, false, true);
			}
		}
		else if (verb == L"count" || verb == L"countdt" || verb == L"countrcx")
		{
			const std::wstring rvaText = TakeWord(rest);
			if (rvaText.empty())
			{
				Log(L"command: usage: count <rva-hex> [label]");
				return;
			}
			CallCount_Add(static_cast<uintptr_t>(wcstoull(rvaText.c_str(), nullptr, 16)), rest, verb == L"countdt", false, verb == L"countrcx");
		}
		else if (verb == L"poke")
		{
			const std::wstring rvaText = TakeWord(rest);
			const std::wstring expected = TakeWord(rest);
			const std::wstring replacement = TakeWord(rest);
			if (rvaText.empty() || expected.empty() || replacement.empty())
			{
				Log(L"command: usage: poke <rva-hex> <expected-hex> <new-hex>   (hex without spaces)");
				return;
			}
			Poke_Apply(static_cast<uintptr_t>(wcstoull(rvaText.c_str(), nullptr, 16)), expected, replacement);
		}
		else if (verb == L"objdump")
		{
			ObjDump_Run(self, TakeWord(rest));
		}
		else if (verb == L"collresp")
		{
			const std::wstring substring = TakeWord(rest);
			const std::wstring channel = TakeWord(rest);
			const std::wstring response = TakeWord(rest);
			if (substring.empty() || channel.empty() || response.empty())
			{
				Log(L"command: usage: collresp <substring> <channel 0..31> <response 0=ignore 1=overlap 2=block>");
				return;
			}
			CollResp_Run(substring, _wtoi(channel.c_str()), _wtoi(response.c_str()));
		}
		else if (verb == L"armorcol")
		{
			ArmorCol_Command(rest);
		}
		else if (verb == L"apply")
		{
			handlers.apply();
		}
		else if (verb == L"dump")
		{
			handlers.dump();
		}
		else if (verb == L"set")
		{
			const std::wstring name = TakeWord(rest);
			if (name.empty() || rest.empty())
			{
				Log(L"command: usage: set <name> <value>");
				return;
			}
			handlers.set(name, rest);
		}
		else
		{
			Log(L"command: unknown command '%ls'", verb.c_str());
		}
	}
}

void Commands_Poll(HMODULE self, const CommandHandlers& handlers)
{
	const std::wstring path = SiblingPath(self, L"HSPhysOpt.cmd");
	if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
	{
		return;
	}
	std::string text;
	if (!ReadAndDelete(path, text))
	{
		return;
	}

	size_t start = 0;
	while (start <= text.size())
	{
		size_t end = text.find('\n', start);
		if (end == std::string::npos)
		{
			end = text.size();
		}
		const std::wstring line = Trim(Widen(text.substr(start, end - start)));
		if (!line.empty() && line[0] != L';' && line[0] != L'#')
		{
			Execute(self, line, handlers);
		}
		start = end + 1;
	}
}
