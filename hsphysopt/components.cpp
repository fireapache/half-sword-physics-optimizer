#include "components.h"

#include "log.h"

#include <unordered_map>
#include <vector>
#include <wctype.h>

namespace
{
	struct Api
	{
		int status = 0; // 0 untried, 1 ready, 2 failed
		UObject* primitiveClass = nullptr;
		UObject* actorClass = nullptr;
		UObject* setResponse = nullptr;
		UObject* getResponse = nullptr;
		UObject* getObjectType = nullptr;
		UObject* getEnabled = nullptr;
		int setChannel = -1;
		int setValue = -1;
		int getChannel = -1;
		int getValue = -1;
		int objectTypeValue = -1;
		int enabledValue = -1;
	};

	Api g_api;
	std::unordered_map<const UObject*, bool> g_primitiveClasses;
	std::unordered_map<const UObject*, std::vector<int>> g_meshOffsets;

	// ProcessEvent parameter block: 64 zeroed bytes, 16-byte aligned.
	struct alignas(16) Parms
	{
		uint8_t bytes[64] = {};
	};

	bool Resolve(const wchar_t* label, UObject* function, const wchar_t* param, int& offset)
	{
		offset = Reflect_ParamOffset(function, param);
		Log(L"components: %ls %ls offset %d", label, param, offset);
		return offset >= 0 && offset < 60;
	}

	bool EnsureImpl()
	{
		g_api.primitiveClass = Reflect_FindClass(L"PrimitiveComponent");
		g_api.actorClass = Reflect_FindClass(L"Actor");
		g_api.setResponse = Reflect_FindFunction(L"PrimitiveComponent", L"SetCollisionResponseToChannel");
		g_api.getResponse = Reflect_FindFunction(L"PrimitiveComponent", L"GetCollisionResponseToChannel");
		g_api.getObjectType = Reflect_FindFunction(L"PrimitiveComponent", L"GetCollisionObjectType");
		g_api.getEnabled = Reflect_FindFunction(L"PrimitiveComponent", L"GetCollisionEnabled");
		Log(L"components: PrimitiveComponent=%p Actor=%p Set=%p GetResp=%p GetObjType=%p GetEnabled=%p", static_cast<void*>(g_api.primitiveClass),
			static_cast<void*>(g_api.actorClass), static_cast<void*>(g_api.setResponse), static_cast<void*>(g_api.getResponse),
			static_cast<void*>(g_api.getObjectType), static_cast<void*>(g_api.getEnabled));
		if (g_api.primitiveClass == nullptr || g_api.actorClass == nullptr || g_api.setResponse == nullptr || g_api.getResponse == nullptr
			|| g_api.getObjectType == nullptr || g_api.getEnabled == nullptr)
		{
			return false;
		}
		return Resolve(L"SetCollisionResponseToChannel", g_api.setResponse, L"Channel", g_api.setChannel)
			&& Resolve(L"SetCollisionResponseToChannel", g_api.setResponse, L"NewResponse", g_api.setValue)
			&& Resolve(L"GetCollisionResponseToChannel", g_api.getResponse, L"Channel", g_api.getChannel)
			&& Resolve(L"GetCollisionResponseToChannel", g_api.getResponse, L"ReturnValue", g_api.getValue)
			&& Resolve(L"GetCollisionObjectType", g_api.getObjectType, L"ReturnValue", g_api.objectTypeValue)
			&& Resolve(L"GetCollisionEnabled", g_api.getEnabled, L"ReturnValue", g_api.enabledValue);
	}

	const std::vector<int>& MeshOffsets(UObject* cls)
	{
		const auto cached = g_meshOffsets.find(cls);
		if (cached != g_meshOffsets.end())
		{
			return cached->second;
		}
		std::vector<int> offsets;
		const wchar_t* const names[] = { L"StaticMesh", L"SkinnedAsset", L"SkeletalMeshAsset", L"SkeletalMesh" };
		for (const wchar_t* name : names)
		{
			const int offset = Reflect_FindPropertyOffset(cls, name);
			if (offset > 0)
			{
				offsets.push_back(offset);
			}
		}
		return g_meshOffsets.emplace(cls, offsets).first->second;
	}

	int CallGetter(UObject* component, UObject* function, int valueOffset, int channelOffset, int channel)
	{
		Parms parms;
		if (channelOffset >= 0)
		{
			parms.bytes[channelOffset] = static_cast<uint8_t>(channel);
		}
		if (!Reflect_Call(component, function, parms.bytes))
		{
			return -1;
		}
		return parms.bytes[valueOffset];
	}
}

bool Comp_Ensure()
{
	if (g_api.status == 0)
	{
		g_api.status = Reflect_Ensure() && EnsureImpl() ? 1 : 2;
		if (g_api.status == 2)
		{
			Log(L"components: DISABLED (class/function/parameter lookup failed)");
		}
	}
	return g_api.status == 1;
}

std::wstring Comp_Lower(const std::wstring& text)
{
	std::wstring lower = text;
	for (wchar_t& c : lower)
	{
		c = static_cast<wchar_t>(towlower(c));
	}
	return lower;
}

bool Comp_ClassIsPrimitive(UObject* cls)
{
	const auto cached = g_primitiveClasses.find(cls);
	if (cached != g_primitiveClasses.end())
	{
		return cached->second;
	}
	const bool result = Reflect_ClassDerivesFrom(cls, g_api.primitiveClass);
	g_primitiveClasses.emplace(cls, result);
	return result;
}

bool Comp_Describe(UObject* component, CompInfo& info)
{
	UObject* cls = Reflect_ClassOf(component);
	if (cls == nullptr)
	{
		return false;
	}
	info = CompInfo();
	info.component = component;
	info.name = Reflect_Name(component);
	info.className = Reflect_Name(cls);
	info.flags = Reflect_ObjectFlags(component);

	UObject* outer = Reflect_Outer(component);
	for (int depth = 0; outer != nullptr && depth < 12; ++depth)
	{
		if (!info.chain.empty())
		{
			info.chain += L"/";
		}
		info.chain += Reflect_Name(outer);
		if (info.owner == nullptr && Reflect_IsAClass(outer, g_api.actorClass))
		{
			info.owner = outer;
		}
		outer = Reflect_Outer(outer);
	}
	if (info.owner != nullptr)
	{
		info.ownerName = Reflect_Name(info.owner);
		info.ownerClass = Reflect_ClassName(info.owner);
	}

	// RF_ClassDefaultObject (0x10) | RF_ArchetypeObject (0x20)
	info.templateObject = (info.flags & 0x30) != 0 || (info.owner != nullptr && (Reflect_ObjectFlags(info.owner) & 0x30) != 0);

	for (const int offset : MeshOffsets(cls))
	{
		UObject* mesh = nullptr;
		if (Reflect_ReadPointer(component, static_cast<uint32_t>(offset), &mesh) && mesh != nullptr)
		{
			info.mesh = Reflect_Name(mesh);
			break;
		}
	}
	return true;
}

bool Comp_MatchesText(const CompInfo& info, const std::wstring& lowerNeedle)
{
	if (lowerNeedle.empty())
	{
		return true;
	}
	const std::wstring* fields[] = { &info.name, &info.className, &info.ownerName, &info.ownerClass, &info.mesh, &info.chain };
	for (const std::wstring* field : fields)
	{
		if (Comp_Lower(*field).find(lowerNeedle) != std::wstring::npos)
		{
			return true;
		}
	}
	return false;
}

int Comp_ObjectType(UObject* component)
{
	return CallGetter(component, g_api.getObjectType, g_api.objectTypeValue, -1, 0);
}

int Comp_CollisionEnabled(UObject* component)
{
	return CallGetter(component, g_api.getEnabled, g_api.enabledValue, -1, 0);
}

int Comp_Response(UObject* component, int channel)
{
	return CallGetter(component, g_api.getResponse, g_api.getValue, g_api.getChannel, channel);
}

bool Comp_SetResponse(UObject* component, int channel, int response)
{
	Parms parms;
	parms.bytes[g_api.setChannel] = static_cast<uint8_t>(channel);
	parms.bytes[g_api.setValue] = static_cast<uint8_t>(response);
	return Reflect_Call(component, g_api.setResponse, parms.bytes);
}
