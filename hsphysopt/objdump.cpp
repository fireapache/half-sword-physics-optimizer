#include "objdump.h"

#include "components.h"
#include "log.h"
#include "util.h"

#include <algorithm>
#include <map>
#include <stdio.h>
#include <vector>

namespace
{
	const size_t kMaxComponents = 20000;

	struct DumpState
	{
		std::wstring needle;
		std::wstring text;
		size_t matched = 0;
		size_t primitives = 0;
		bool capped = false;
		std::map<std::wstring, int> perClass;
		std::map<int, int> perObjectType;
	};

	bool DumpVisit(void* context, int32_t index, UObject* object)
	{
		(void)index;
		DumpState& state = *static_cast<DumpState*>(context);
		UObject* cls = Reflect_ClassOf(object);
		if (cls == nullptr || !Comp_ClassIsPrimitive(cls))
		{
			return true;
		}
		++state.primitives;
		CompInfo info;
		if (!Comp_Describe(object, info) || !Comp_MatchesText(info, state.needle))
		{
			return true;
		}
		if (state.matched >= kMaxComponents)
		{
			state.capped = true;
			return false;
		}
		++state.matched;

		const int objectType = Comp_ObjectType(object);
		const int enabled = Comp_CollisionEnabled(object);
		std::wstring responses;
		for (int channel = 0; channel < 32; ++channel)
		{
			const int response = Comp_Response(object, channel);
			responses.push_back(response >= 0 && response <= 2 ? static_cast<wchar_t>(L'0' + response) : L'?');
		}
		++state.perClass[info.className];
		++state.perObjectType[objectType];

		wchar_t head[64];
		_snwprintf_s(head, _countof(head), _TRUNCATE, L" objtype=%d enabled=%d resp=", objectType, enabled);
		wchar_t tail[64];
		_snwprintf_s(tail, _countof(tail), _TRUNCATE, L" flags=0x%x%ls", info.flags, info.templateObject ? L" template=1" : L"");
		state.text += L"COMP owner=" + info.ownerName + L"(" + info.ownerClass + L") comp=" + info.name + L"(" + info.className + L")" + head
			+ responses + L" mesh=" + (info.mesh.empty() ? std::wstring(L"-") : info.mesh) + L" chain=" + info.chain + tail + L"\n";
		return true;
	}

	bool WriteUtf8(const std::wstring& path, const std::wstring& text)
	{
		const int bytes = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
		std::string utf8(static_cast<size_t>(bytes > 0 ? bytes : 0), '\0');
		if (bytes > 0)
		{
			WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), &utf8[0], bytes, nullptr, nullptr);
		}
		HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
		{
			return false;
		}
		DWORD written = 0;
		const BOOL ok = WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
		CloseHandle(file);
		return ok != FALSE;
	}

	void RunDump(HMODULE self, const std::wstring& substring)
	{
		const double start = Log_ElapsedMs();
		if (!Comp_Ensure())
		{
			return;
		}
		DumpState state;
		state.needle = Comp_Lower(substring);
		state.text.reserve(1 << 20);
		if (!Reflect_ForEachRange(0, -1, DumpVisit, &state))
		{
			Log(L"objdump: enumeration faulted, partial dump (%zu components)", state.matched);
		}

		std::vector<std::pair<std::wstring, int>> classes(state.perClass.begin(), state.perClass.end());
		std::sort(classes.begin(), classes.end(), [](const auto& a, const auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });

		std::wstring summary = L"SUMMARY components=" + std::to_wstring(state.matched) + L" primitives_total=" + std::to_wstring(state.primitives)
			+ L" filter='" + substring + L"'" + (state.capped ? L" CAPPED" : L"") + L"\n";
		for (const auto& entry : classes)
		{
			summary += L"CLASS " + entry.first + L" " + std::to_wstring(entry.second) + L"\n";
		}
		for (const auto& entry : state.perObjectType)
		{
			summary += L"OBJTYPE " + std::to_wstring(entry.first) + L" " + std::to_wstring(entry.second) + L"\n";
		}

		const std::wstring path = SiblingPath(self, L"HSPhysOpt_objdump.txt");
		const bool written = WriteUtf8(path, state.text + summary);

		Log(L"objdump: %zu of %zu primitive components matched '%ls'%ls (%.0f ms), %zu classes", state.matched, state.primitives, substring.c_str(),
			state.capped ? L", CAPPED at 20000" : L"", Log_ElapsedMs() - start, classes.size());
		for (size_t i = 0; i < classes.size() && i < 25; ++i)
		{
			Log(L"objdump:   class %ls = %d", classes[i].first.c_str(), classes[i].second);
		}
		for (const auto& entry : state.perObjectType)
		{
			Log(L"objdump:   objtype %d = %d", entry.first, entry.second);
		}
		Log(L"objdump: %ls %ls", written ? L"wrote" : L"FAILED to write", path.c_str());
	}

	struct RespState
	{
		std::wstring needle;
		int channel = 0;
		int response = 0;
		size_t matched = 0;
		size_t changed = 0;
		size_t skippedTemplates = 0;
	};

	bool RespVisit(void* context, int32_t index, UObject* object)
	{
		(void)index;
		RespState& state = *static_cast<RespState*>(context);
		UObject* cls = Reflect_ClassOf(object);
		if (cls == nullptr || !Comp_ClassIsPrimitive(cls))
		{
			return true;
		}
		CompInfo info;
		if (!Comp_Describe(object, info) || !Comp_MatchesText(info, state.needle))
		{
			return true;
		}
		if (info.templateObject)
		{
			++state.skippedTemplates;
			return true;
		}
		++state.matched;
		if (Comp_Response(object, state.channel) != state.response && Comp_SetResponse(object, state.channel, state.response))
		{
			++state.changed;
		}
		return true;
	}

	void RunCollResp(const std::wstring& substring, int channel, int response)
	{
		if (!Comp_Ensure())
		{
			return;
		}
		RespState state;
		state.needle = Comp_Lower(substring);
		state.channel = channel;
		state.response = response;
		Reflect_ForEachRange(0, -1, RespVisit, &state);
		Log(L"collresp: '%ls' channel %d -> %d: %zu components matched, %zu changed, %zu templates skipped", substring.c_str(), channel, response,
			state.matched, state.changed, state.skippedTemplates);
	}
}

void ObjDump_Run(HMODULE self, const std::wstring& substring)
{
	Reflect_RunOnGameThread(L"objdump", [self, substring]() { RunDump(self, substring); });
}

void CollResp_Run(const std::wstring& substring, int channel, int response)
{
	if (channel < 0 || channel > 31 || response < 0 || response > 2)
	{
		Log(L"collresp: channel must be 0..31 and response 0 (ignore), 1 (overlap) or 2 (block)");
		return;
	}
	Reflect_RunOnGameThread(L"collresp", [substring, channel, response]() { RunCollResp(substring, channel, response); });
}
