#include "remote.h"

#include "components.h"
#include "log.h"
#include "reflect.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <wctype.h>
#include <string.h>
#include <string_view>
#include <algorithm>
#include <map>
#include <vector>

namespace
{
	const uint32_t kTemplateFlags = 0x10 | 0x20; // RF_ClassDefaultObject | RF_ArchetypeObject

	struct alignas(16) Parms
	{
		uint8_t bytes[512] = {};
	};

	std::wstring TakeWord(std::wstring& text)
	{
		const size_t start = text.find_first_not_of(L' ');
		if (start == std::wstring::npos)
		{
			text.clear();
			return L"";
		}
		const size_t end = text.find(L' ', start);
		std::wstring word = text.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
		text = end == std::wstring::npos ? L"" : text.substr(end + 1);
		return word;
	}

	bool IsLive(UObject* object)
	{
		return (Reflect_ObjectFlags(object) & kTemplateFlags) == 0;
	}

	// True if the object's class or a super class is named className (works for Blueprint classes).
	bool IsAName(UObject* object, const std::wstring& className)
	{
		UObject* cls = Reflect_ClassOf(object);
		for (int depth = 0; cls != nullptr && depth < 32; ++depth)
		{
			if (Reflect_Name(cls) == className)
			{
				return true;
			}
			UObject* super = nullptr;
			if (!Reflect_ReadPointer(cls, 0x40, &super))
			{
				return false;
			}
			cls = super;
		}
		return false;
	}

	UObject* FirstInstance(const wchar_t* className)
	{
		const std::wstring name = className;
		UObject* found = nullptr;
		Reflect_ForEachObject([&](int32_t, UObject* object) {
			if (IsLive(object) && IsAName(object, name))
			{
				found = object;
				return false;
			}
			return true;
		});
		return found;
	}

	// UFunction named funcName on cls or a super class.
	UObject* FindFunctionInChain(UObject* object, const std::wstring& funcName)
	{
		std::vector<std::wstring> classNames;
		UObject* cls = Reflect_ClassOf(object);
		UObject* found = nullptr;
		Reflect_ForEachObject([&](int32_t, UObject* candidate) {
			if (Reflect_ClassName(candidate) != L"Function" || Reflect_Name(candidate) != funcName)
			{
				return true;
			}
			UObject* outer = Reflect_Outer(candidate);
			if (outer != nullptr && Reflect_ClassDerivesFrom(cls, outer))
			{
				found = candidate;
				return false;
			}
			return true;
		});
		return found;
	}

	struct OverlapApi
	{
		UObject* set = nullptr;
		UObject* get = nullptr;
		int setValue = -1;
		int getValue = -1;
	};

	bool EnsureOverlapApi(OverlapApi& api)
	{
		if (api.set != nullptr)
		{
			return true;
		}
		api.set = Reflect_FindFunction(L"PrimitiveComponent", L"SetGenerateOverlapEvents");
		api.get = Reflect_FindFunction(L"PrimitiveComponent", L"GetGenerateOverlapEvents");
		if (api.set == nullptr || api.get == nullptr)
		{
			Log(L"overlaps: functions not found (set %p get %p)", static_cast<void*>(api.set), static_cast<void*>(api.get));
			api.set = nullptr;
			return false;
		}
		api.setValue = Reflect_ParamOffset(api.set, L"bInGenerateOverlapEvents");
		api.getValue = Reflect_ParamOffset(api.get, L"ReturnValue");
		Log(L"overlaps: set param %d, get return %d", api.setValue, api.getValue);
		if (api.setValue < 0 || api.getValue < 0)
		{
			api.set = nullptr;
			return false;
		}
		return true;
	}

	OverlapApi g_overlap;

	void RunOverlaps(const std::wstring& match, const std::wstring& mode)
	{
		if (!Comp_Ensure() || !EnsureOverlapApi(g_overlap))
		{
			return;
		}
		const std::wstring needle = Comp_Lower(match);
		const int want = mode == L"on" ? 1 : (mode == L"off" ? 0 : -1);
		size_t matched = 0;
		size_t enabled = 0;
		size_t changed = 0;
		size_t allEnabled = 0;
		size_t allPrimitives = 0;
		std::map<std::wstring, size_t> groups;
		Reflect_ForEachObject([&](int32_t, UObject* object) {
			UObject* cls = Reflect_ClassOf(object);
			if (cls == nullptr || !Comp_ClassIsPrimitive(cls) || !IsLive(object))
			{
				return true;
			}
			Parms parms;
			const bool on = Reflect_Call(object, g_overlap.get, parms.bytes) && parms.bytes[g_overlap.getValue] != 0;
			++allPrimitives;
			allEnabled += on ? 1 : 0;
			CompInfo info;
			if (!Comp_Describe(object, info) || info.templateObject || !Comp_MatchesText(info, needle))
			{
				return true;
			}
			++matched;
			enabled += on ? 1 : 0;
			if (on)
			{
				std::wstring key;
				for (wchar_t ch : info.name)
				{
					if (!iswdigit(ch))
					{
						key.push_back(ch);
					}
				}
				++groups[info.className + L" " + key.substr(0, 40) + L" @" + info.ownerClass];
			}
			if (want >= 0 && (on ? 1 : 0) != want)
			{
				Parms set;
				set.bytes[g_overlap.setValue] = static_cast<uint8_t>(want);
				if (Reflect_Call(object, g_overlap.set, set.bytes))
				{
					++changed;
				}
			}
			return true;
		});
		if (want < 0)
		{
			std::vector<std::pair<size_t, std::wstring>> sorted;
			for (const auto& g : groups)
			{
				sorted.emplace_back(g.second, g.first);
			}
			std::sort(sorted.rbegin(), sorted.rend());
			for (size_t i = 0; i < sorted.size() && i < 60; ++i)
			{
				Log(L"OVGROUP %zu %ls", sorted[i].first, sorted[i].second.c_str());
			}
		}
		Log(L"overlaps: '%ls' %ls: %zu matched, %zu had overlap events, %zu changed; all primitives %zu, with overlap events %zu",
			match.c_str(), mode.c_str(), matched, enabled, changed, allPrimitives, allEnabled);
	}

	void RunExec(const std::wstring& command)
	{
		UObject* function = Reflect_FindFunction(L"KismetSystemLibrary", L"ExecuteConsoleCommand");
		UObject* cdo = nullptr;
		Reflect_ForEachObject([&](int32_t, UObject* object) {
			if (Reflect_Name(object) == L"Default__KismetSystemLibrary")
			{
				cdo = object;
				return false;
			}
			return true;
		});
		UObject* controller = FirstInstance(L"PlayerController");
		if (function == nullptr || cdo == nullptr || controller == nullptr)
		{
			Log(L"exec: missing function %p cdo %p controller %p", static_cast<void*>(function), static_cast<void*>(cdo), static_cast<void*>(controller));
			return;
		}
		const int world = Reflect_ParamOffset(function, L"WorldContextObject");
		const int text = Reflect_ParamOffset(function, L"Command");
		const int player = Reflect_ParamOffset(function, L"SpecificPlayer");
		if (world < 0 || text < 0)
		{
			Log(L"exec: parameter offsets %d %d", world, text);
			return;
		}
		std::wstring buffer = command;
		buffer.push_back(L'\0');
		Parms parms;
		memcpy(parms.bytes + world, &controller, sizeof(controller));
		wchar_t* data = buffer.data();
		const int32_t count = static_cast<int32_t>(buffer.size());
		memcpy(parms.bytes + text, &data, sizeof(data));
		memcpy(parms.bytes + text + 8, &count, sizeof(count));
		memcpy(parms.bytes + text + 12, &count, sizeof(count));
		if (player >= 0)
		{
			memcpy(parms.bytes + player, &controller, sizeof(controller));
		}
		const bool ok = Reflect_Call(cdo, function, parms.bytes);
		// The engine copies the FString; ours must not be freed by it (Max == Num, owned by `buffer`).
		Log(L"exec: '%ls' %ls", command.c_str(), ok ? L"done" : L"FAILED");
	}

	void RunFuncs(const std::wstring& match)
	{
		const std::wstring needle = Comp_Lower(match);
		size_t shown = 0;
		Reflect_ForEachObject([&](int32_t, UObject* object) {
			if (Reflect_ClassName(object) != L"Function")
			{
				return true;
			}
			UObject* outer = Reflect_Outer(object);
			const std::wstring name = Reflect_Name(object);
			const std::wstring owner = outer != nullptr ? Reflect_Name(outer) : L"?";
			if (Comp_Lower(name).find(needle) == std::wstring::npos && Comp_Lower(owner).find(needle) == std::wstring::npos)
			{
				return true;
			}
			Log(L"FUNC %ls.%ls", owner.c_str(), name.c_str());
			return ++shown < 400;
		});
		Log(L"funcs: '%ls' %zu shown", match.c_str(), shown);
	}

	void RunCall(const std::wstring& className, const std::wstring& funcName)
	{
		UObject* object = FirstInstance(className.c_str());
		if (object == nullptr)
		{
			Log(L"call: no live %ls", className.c_str());
			return;
		}
		UObject* function = FindFunctionInChain(object, funcName);
		if (function == nullptr)
		{
			Log(L"call: %ls has no function %ls", className.c_str(), funcName.c_str());
			return;
		}
		Parms parms;
		const bool ok = Reflect_Call(object, function, parms.bytes);
		Log(L"call: %ls(%ls).%ls %ls", className.c_str(), Reflect_Name(object).c_str(), funcName.c_str(), ok ? L"done" : L"FAILED");
	}

	// "f:1.5" / "i:4" / "b:1" written at dst; false if malformed.
	bool WriteValue(uint8_t* dst, const std::wstring& spec)
	{
		if (spec.size() < 3 || spec[1] != L':')
		{
			return false;
		}
		const std::wstring v = spec.substr(2);
		if (spec[0] == L'f')
		{
			const float f = static_cast<float>(_wtof(v.c_str()));
			memcpy(dst, &f, 4);
		}
		else if (spec[0] == L'd')
		{
			const double d = _wtof(v.c_str());
			memcpy(dst, &d, 8);
		}
		else if (spec[0] == L'i')
		{
			const int32_t i = _wtoi(v.c_str());
			memcpy(dst, &i, 4);
		}
		else if (spec[0] == L'b')
		{
			dst[0] = static_cast<uint8_t>(_wtoi(v.c_str()));
		}
		else
		{
			return false;
		}
		return true;
	}

	void FormatRaw(const uint8_t* p, const wchar_t* typeText, wchar_t* text, size_t textCount)
	{
		const std::wstring_view type(typeText);
		__try
		{
			if (type == L"FloatProperty")
			{
				_snwprintf_s(text, textCount, _TRUNCATE, L"%g", *reinterpret_cast<const float*>(p));
			}
			else if (type == L"DoubleProperty")
			{
				_snwprintf_s(text, textCount, _TRUNCATE, L"%g", *reinterpret_cast<const double*>(p));
			}
			else if (type == L"IntProperty")
			{
				_snwprintf_s(text, textCount, _TRUNCATE, L"%d", *reinterpret_cast<const int32_t*>(p));
			}
			else if (type == L"BoolProperty" || type == L"ByteProperty" || type == L"EnumProperty")
			{
				_snwprintf_s(text, textCount, _TRUNCATE, L"%u", static_cast<unsigned>(*p));
			}
			else if (type == L"ObjectProperty" || type == L"ClassProperty")
			{
				_snwprintf_s(text, textCount, _TRUNCATE, L"%p", *reinterpret_cast<void* const*>(p));
			}
			else
			{
				_snwprintf_s(text, textCount, _TRUNCATE, L"[%02x %02x %02x %02x %02x %02x %02x %02x]", p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]);
			}
		}
		__except (1)
		{
			wcscpy_s(text, textCount, L"<fault>");
		}
	}

	std::wstring FormatValue(const uint8_t* p, const std::wstring& type)
	{
		wchar_t text[96] = L"";
		FormatRaw(p, type.c_str(), text, 96);
		return text;
	}

	void RunProps(const std::wstring& className, const std::wstring& match)
	{
		UObject* object = FirstInstance(className.c_str());
		if (object == nullptr)
		{
			Log(L"props: no live %ls", className.c_str());
			return;
		}
		const std::wstring needle = Comp_Lower(match);
		size_t shown = 0;
		Reflect_ForEachProperty(Reflect_ClassOf(object), [&](const std::wstring& name, const std::wstring& type, int offset) {
			if (!needle.empty() && Comp_Lower(name).find(needle) == std::wstring::npos)
			{
				return true;
			}
			const std::wstring value = offset >= 0 ? FormatValue(reinterpret_cast<const uint8_t*>(object) + offset, type) : L"?";
			Log(L"PROP %ls.%ls (%ls @0x%x) = %ls", className.c_str(), name.c_str(), type.c_str(), offset, value.c_str());
			return ++shown < 400;
		});
		Log(L"props: %ls %zu shown", className.c_str(), shown);
	}

	void RunSetProp(const std::wstring& className, const std::wstring& prop, const std::wstring& spec)
	{
		UObject* object = FirstInstance(className.c_str());
		int offset = -1;
		if (object != nullptr)
		{
			Reflect_ForEachProperty(Reflect_ClassOf(object), [&](const std::wstring& name, const std::wstring&, int at) {
				if (name == prop)
				{
					offset = at;
					return false;
				}
				return true;
			});
		}
		uint8_t value[8] = {};
		if (offset < 0 || !WriteValue(value, spec))
		{
			Log(L"setp: %ls.%ls not found or bad value '%ls'", className.c_str(), prop.c_str(), spec.c_str());
			return;
		}
		const size_t size = spec[0] == L'b' ? 1 : (spec[0] == L'd' ? 8 : 4);
		memcpy(reinterpret_cast<uint8_t*>(object) + offset, value, size);
		Log(L"setp: %ls.%ls = %ls", className.c_str(), prop.c_str(), spec.c_str());
	}

	void RunCallValue(const std::wstring& className, const std::wstring& spec, const std::wstring& funcName)
	{
		UObject* object = FirstInstance(className.c_str());
		UObject* function = object != nullptr ? FindFunctionInChain(object, funcName) : nullptr;
		Parms parms;
		if (function == nullptr || !WriteValue(parms.bytes, spec))
		{
			Log(L"call: %ls.%ls not found or bad value", className.c_str(), funcName.c_str());
			return;
		}
		const bool ok = Reflect_Call(object, function, parms.bytes);
		Log(L"call: %ls.%ls(%ls) %ls", className.c_str(), funcName.c_str(), spec.c_str(), ok ? L"done" : L"FAILED");
	}

	void RunInstances(const std::wstring& className)
	{
		size_t count = 0;
		Reflect_ForEachObject([&](int32_t, UObject* object) {
			count += (IsLive(object) && IsAName(object, className)) ? 1 : 0;
			return true;
		});
		Log(L"INSTANCES %ls %zu", className.c_str(), count);
	}
	void RunNames(const std::wstring& match)
	{
		const std::wstring needle = Comp_Lower(match);
		size_t shown = 0;
		Reflect_ForEachObject([&](int32_t, UObject* object) {
			const std::wstring name = Reflect_Name(object);
			if (Comp_Lower(name).find(needle) == std::wstring::npos)
			{
				return true;
			}
			Log(L"NAME %ls : %ls", name.c_str(), Reflect_ClassName(object).c_str());
			return ++shown < 300;
		});
		Log(L"names: '%ls' %zu shown", match.c_str(), shown);
	}
}

void Remote_Command(const std::wstring& verb, const std::wstring& args)
{
	std::wstring rest = args;
	if (verb == L"overlaps")
	{
		const std::wstring match = TakeWord(rest);
		const std::wstring mode = TakeWord(rest);
		Reflect_RunOnGameThread(L"overlaps", [match, mode]() { RunOverlaps(match, mode); });
	}
	else if (verb == L"exec")
	{
		Reflect_RunOnGameThread(L"exec", [args]() { RunExec(args); });
	}
	else if (verb == L"props")
	{
		const std::wstring cls = TakeWord(rest);
		const std::wstring match = TakeWord(rest);
		Reflect_RunOnGameThread(L"props", [cls, match]() { RunProps(cls, match); });
	}
	else if (verb == L"setp")
	{
		const std::wstring cls = TakeWord(rest);
		const std::wstring spec = TakeWord(rest);
		std::wstring prop = rest;
		while (!prop.empty() && iswspace(prop.back()))
		{
			prop.pop_back();
		}
		Reflect_RunOnGameThread(L"setp", [cls, prop, spec]() { RunSetProp(cls, prop, spec); });
	}
	else if (verb == L"callv")
	{
		const std::wstring cls = TakeWord(rest);
		const std::wstring spec = TakeWord(rest);
		const std::wstring fn = rest;
		Reflect_RunOnGameThread(L"callv", [cls, spec, fn]() { RunCallValue(cls, spec, fn); });
	}
	else if (verb == L"names")
	{
		Reflect_RunOnGameThread(L"names", [args]() { RunNames(args); });
	}
	else if (verb == L"funcs")
	{
		Reflect_RunOnGameThread(L"funcs", [args]() { RunFuncs(args); });
	}
	else if (verb == L"call")
	{
		const std::wstring cls = TakeWord(rest);
		const std::wstring fn = rest;
		Reflect_RunOnGameThread(L"call", [cls, fn]() { RunCall(cls, fn); });
	}
	else if (verb == L"instances")
	{
		const std::wstring cls = TakeWord(rest);
		Reflect_RunOnGameThread(L"instances", [cls]() { RunInstances(cls); });
	}
}
