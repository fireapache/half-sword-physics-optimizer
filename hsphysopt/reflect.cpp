#include "reflect.h"

#include "gamethread.h"
#include "log.h"

#include <map>
#include <memory>
#include <string.h>
#include <vector>

namespace
{
	// UObject layout (UE 5.4)
	const uint32_t kOffVtable = 0x00;
	const uint32_t kOffFlags = 0x08;
	const uint32_t kOffIndex = 0x0C;
	const uint32_t kOffClass = 0x10;
	const uint32_t kOffName = 0x18;
	const uint32_t kOffOuter = 0x20;

	// FUObjectArray / FChunkedFixedUObjectArray
	const uint32_t kOffObjects = 0x10;
	const uint32_t kOffNumElements = 0x24;
	const uint32_t kOffNumChunks = 0x2C;
	const uint32_t kItemSize = 24;
	const uint32_t kChunkItems = 65536;
	// EInternalObjectFlags: Unreachable (1<<28) and Garbage (1<<29)
	const int32_t kSkipItemFlags = (1 << 28) | (1 << 29);

	const uint32_t kPoolBlocksOffset = 0x10;
	const uint32_t kProcessEventSlot = 77;

	// FField / FProperty
	// FField Next/NamePrivate: 0x20/0x28 in stock 5.4, 0x18/0x20 in the Halfsword fork; calibrated below.
	uint32_t kFieldNext = 0x20;
	uint32_t kFieldName = 0x28;
	const uint32_t kPropElementSize = 0x3C;

	struct State
	{
		HMODULE self = nullptr;
		ImageView image;
		bool haveImage = false;
		int status = 0; // 0 untried, 1 ready, 2 failed

		const uint8_t* namePool = nullptr;
		const uint8_t* objArray = nullptr;
		uint32_t superOffset = 0x40;
		uint32_t childPropsOffset = 0x50;
		uint32_t propOffsetOffset = 0x4C;
		UObject* actorClass = nullptr;
	};

	State g_state;
	std::map<std::wstring, UObject*> g_classCache;
	std::map<std::wstring, UObject*> g_functionCache;

	bool ReadMem(const void* source, void* destination, size_t size)
	{
		__try
		{
			memcpy(destination, source, size);
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	template <class T>
	bool Read(const void* address, T* value)
	{
		return ReadMem(address, value, sizeof(T));
	}

	const uint8_t* Bytes(const UObject* object)
	{
		return reinterpret_cast<const uint8_t*>(object);
	}

	// ---- FName ----

	// Copies up to cap-1 characters of the pool entry into out; returns the count, -1 on a bad index/fault.
	int DecodeNameRaw(uint32_t index, wchar_t* out, int cap)
	{
		__try
		{
			const uint32_t block = index >> 16;
			if (block >= 8192 || cap < 2)
			{
				return -1;
			}
			const uint8_t* base = reinterpret_cast<const uint8_t* const*>(g_state.namePool + kPoolBlocksOffset)[block];
			if (base == nullptr)
			{
				return -1;
			}
			const uint8_t* entry = base + static_cast<size_t>(index & 0xFFFF) * 2;
			const uint16_t header = *reinterpret_cast<const uint16_t*>(entry);
			const bool wide = (header & 1) != 0;
			int length = header >> 6;
			if (length > cap - 1)
			{
				length = cap - 1;
			}
			for (int i = 0; i < length; ++i)
			{
				out[i] = wide ? reinterpret_cast<const wchar_t*>(entry + 2)[i] : static_cast<wchar_t>(entry[2 + i]);
			}
			out[length] = L'\0';
			return length;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return -1;
		}
	}

	// Exact (case-sensitive) comparison with an ANSI literal, without copying.
	bool NameIsRaw(uint32_t index, const char* text, size_t length)
	{
		__try
		{
			const uint32_t block = index >> 16;
			if (block >= 8192)
			{
				return false;
			}
			const uint8_t* base = reinterpret_cast<const uint8_t* const*>(g_state.namePool + kPoolBlocksOffset)[block];
			if (base == nullptr)
			{
				return false;
			}
			const uint8_t* entry = base + static_cast<size_t>(index & 0xFFFF) * 2;
			const uint16_t header = *reinterpret_cast<const uint16_t*>(entry);
			if ((header & 1) != 0 || static_cast<size_t>(header >> 6) != length)
			{
				return false;
			}
			return memcmp(entry + 2, text, length) == 0;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	bool ObjNameIs(const UObject* object, const char* text)
	{
		uint32_t name[2] = {};
		return object != nullptr && Read(Bytes(object) + kOffName, &name) && name[1] == 0 && NameIsRaw(name[0], text, strlen(text));
	}

	bool ClassNameIs(const UObject* object, const char* text)
	{
		return object != nullptr && ObjNameIs(Reflect_ClassOf(object), text);
	}

	std::wstring FormatName(uint32_t index, uint32_t number)
	{
		wchar_t buffer[1100];
		const int length = DecodeNameRaw(index, buffer, 1024);
		if (length < 0)
		{
			return L"<bad name>";
		}
		std::wstring name(buffer, static_cast<size_t>(length));
		if (number > 0)
		{
			name += L"_" + std::to_wstring(number - 1);
		}
		return name;
	}

	std::string Narrow(const wchar_t* text)
	{
		std::string result;
		for (; *text != L'\0'; ++text)
		{
			result.push_back(*text < 128 ? static_cast<char>(*text) : '?');
		}
		return result;
	}

	// ---- anchors ----

	// Last `lea rcx,[rip+disp32]` (48 8D 0D) ending before callRva within `window` bytes; its target RVA or 0.
	uint32_t LeaBefore(const ImageView& image, uint32_t callRva, uint32_t window)
	{
		const uint32_t lowest = callRva > window ? callRva - window : 0;
		for (uint32_t k = callRva - 7; k >= lowest && k > 0; --k)
		{
			const uint8_t* p = image.base + k;
			if (p[0] == 0x48 && p[1] == 0x8D && p[2] == 0x0D)
			{
				int32_t displacement = 0;
				memcpy(&displacement, p + 3, sizeof(displacement));
				const int64_t target = static_cast<int64_t>(k) + 7 + displacement;
				return target > 0 && target < static_cast<int64_t>(image.size) ? static_cast<uint32_t>(target) : 0;
			}
		}
		return 0;
	}

	bool FindAnchors()
	{
		const ImageView& image = g_state.image;

		const wchar_t* poolMessage = L"Max UObject count is invalid. It must be a number that is greater than 0.";
		const uint32_t allocate = Pe_FindFunctionByString(image, poolMessage);
		std::vector<uint32_t> callers;
		if (allocate != 0)
		{
			Pe_FindCallers(image, allocate, callers);
		}
		Log(L"reflect: FUObjectArray::AllocateObjectPool rva 0x%x, %zu callers", allocate, callers.size());
		if (allocate == 0 || callers.size() != 1)
		{
			return false;
		}
		const uint32_t objArray = LeaBefore(image, callers[0], 0x20);
		if (objArray == 0)
		{
			Log(L"reflect: no lea rcx,[rip+x] before the AllocateObjectPool call at 0x%x", callers[0]);
			return false;
		}
		g_state.objArray = image.base + objArray;
		Log(L"reflect: GUObjectArray rva 0x%x", objArray);

		const uint32_t constructor = Pe_FindFunctionByAnsiString(image, "ByteProperty");
		callers.clear();
		if (constructor != 0)
		{
			Pe_FindCallers(image, constructor, callers);
		}
		std::map<uint32_t, int> votes;
		for (const uint32_t call : callers)
		{
			const uint32_t target = LeaBefore(image, call, 0x10);
			if (target != 0)
			{
				++votes[target];
			}
		}
		Log(L"reflect: FNamePool constructor rva 0x%x, %zu callers, %zu distinct lea targets", constructor, callers.size(), votes.size());
		uint32_t pool = 0;
		int best = 0;
		for (const auto& vote : votes)
		{
			Log(L"reflect:   FNamePool candidate rva 0x%x from %d callers", vote.first, vote.second);
			if (vote.second > best)
			{
				best = vote.second;
				pool = vote.first;
			}
		}
		if (pool == 0)
		{
			return false;
		}
		g_state.namePool = image.base + pool;
		Log(L"reflect: FNamePool rva 0x%x (%d of %zu callers agree)", pool, best, callers.size());
		return true;
	}

	// ---- layout checks ----

	bool VerifyNamePool()
	{
		wchar_t buffer[64];
		const int length = DecodeNameRaw(0, buffer, _countof(buffer));
		Log(L"reflect: FName index 0 decodes to '%ls'", length >= 0 ? buffer : L"<fault>");
		return length >= 0 && NameIsRaw(0, "None", 4);
	}

	bool ItemAt(int32_t index, const uint8_t** item)
	{
		const uint8_t* const* chunks = nullptr;
		if (!Read(g_state.objArray + kOffObjects, &chunks) || chunks == nullptr)
		{
			return false;
		}
		const uint8_t* chunk = nullptr;
		if (!Read(chunks + (index >> 16), &chunk) || chunk == nullptr)
		{
			return false;
		}
		*item = chunk + static_cast<size_t>(index & 0xFFFF) * kItemSize;
		return true;
	}

	UObject* ObjectAt(int32_t index)
	{
		const uint8_t* item = nullptr;
		UObject* object = nullptr;
		return ItemAt(index, &item) && Read(item, &object) ? object : nullptr;
	}

	bool VerifyObjectArray()
	{
		int32_t num = 0;
		int32_t chunkCount = 0;
		if (!Read(g_state.objArray + kOffNumElements, &num) || !Read(g_state.objArray + kOffNumChunks, &chunkCount))
		{
			return false;
		}
		Log(L"reflect: FUObjectArray NumElements=%d NumChunks=%d", num, chunkCount);
		if (num < 10000 || num > 2000000 || chunkCount < 1 || chunkCount > 64)
		{
			Log(L"reflect: NumElements/NumChunks out of the expected range");
			return false;
		}
		int checked = 0;
		int bad = 0;
		for (int32_t i = 0; i < 400; ++i)
		{
			const UObject* object = ObjectAt(i);
			if (object == nullptr)
			{
				continue;
			}
			int32_t internalIndex = -1;
			++checked;
			if (!Read(Bytes(object) + kOffIndex, &internalIndex) || internalIndex != i)
			{
				++bad;
			}
		}
		Log(L"reflect: InternalIndex == array index for %d of %d first objects", checked - bad, checked);
		if (checked < 50 || bad != 0)
		{
			return false;
		}
		const UObject* first = ObjectAt(0);
		const UObject* firstClass = first != nullptr ? Reflect_ClassOf(first) : nullptr;
		const std::wstring firstName = Reflect_Name(first);
		const std::wstring className = Reflect_Name(firstClass);
		Log(L"reflect: object 0 '%ls' has class '%ls'", firstName.c_str(), className.c_str());
		return className == L"Package" || className == L"Class";
	}

	struct ScanState
	{
		std::string text;
		std::vector<UObject*>* out = nullptr;
	};

	bool ScanVisit(void* context, int32_t index, UObject* object)
	{
		(void)index;
		ScanState* state = static_cast<ScanState*>(context);
		const uint32_t* name = reinterpret_cast<const uint32_t*>(Bytes(object) + kOffName);
		if (name[1] == 0 && NameIsRaw(name[0], state->text.c_str(), state->text.size()))
		{
			state->out->push_back(object);
		}
		return true;
	}

	// All live objects whose FName is exactly `text` (number 0).
	bool ScanByName(const char* text, std::vector<UObject*>& out)
	{
		ScanState state;
		state.text = text;
		state.out = &out;
		return Reflect_ForEachRange(0, -1, ScanVisit, &state);
	}

	bool ReadSuper(const UObject* cls, UObject** super)
	{
		return Read(Bytes(cls) + g_state.superOffset, super);
	}

	// UClass named `name`: an object of that name whose class is named "Class" or "BlueprintGeneratedClass".
	UObject* ScanClass(const char* name)
	{
		std::vector<UObject*> candidates;
		if (!ScanByName(name, candidates))
		{
			return nullptr;
		}
		UObject* found = nullptr;
		size_t matches = 0;
		for (UObject* candidate : candidates)
		{
			if (ClassNameIs(candidate, "Class") || ClassNameIs(candidate, "BlueprintGeneratedClass"))
			{
				++matches;
				found = found != nullptr ? found : candidate;
			}
		}
		if (matches > 1)
		{
			Log(L"reflect: %hs: %zu UClass objects share the name, using the first", name, matches);
		}
		return found;
	}

	bool CalibrateSuperOffset()
	{
		UObject* actor = ScanClass("Actor");
		UObject* object = ScanClass("Object");
		UObject* pawn = ScanClass("Pawn");
		Log(L"reflect: UClass Actor=%p Object=%p Pawn=%p", static_cast<void*>(actor), static_cast<void*>(object), static_cast<void*>(pawn));
		if (actor == nullptr || object == nullptr || pawn == nullptr)
		{
			return false;
		}
		g_state.actorClass = actor;
		for (uint32_t offset = 0x30; offset <= 0x68; offset += 8)
		{
			UObject* super = nullptr;
			if (!Read(Bytes(actor) + offset, &super) || super != object)
			{
				continue;
			}
			UObject* pawnSuper = nullptr;
			Log(L"reflect: SuperStruct candidate offset 0x%x (Actor -> Object)", offset);
			if (Read(Bytes(pawn) + offset, &pawnSuper) && pawnSuper == actor)
			{
				g_state.superOffset = offset;
				Log(L"reflect: UStruct::SuperStruct offset 0x%x (Pawn -> Actor confirmed)", offset);
				return true;
			}
		}
		Log(L"reflect: UStruct::SuperStruct offset not found in 0x30..0x68");
		return false;
	}

	bool VerifyProcessEvent()
	{
		void** vtable = nullptr;
		void* target = nullptr;
		if (g_state.actorClass == nullptr || !Read(Bytes(g_state.actorClass) + kOffVtable, &vtable) || vtable == nullptr
			|| !Read(vtable + kProcessEventSlot, &target))
		{
			return false;
		}
		const ImageView& image = g_state.image;
		const uint8_t* address = static_cast<const uint8_t*>(target);
		for (uint16_t s = 0; s < image.sectionCount; ++s)
		{
			const IMAGE_SECTION_HEADER& section = image.sections[s];
			const uint8_t* begin = image.base + section.VirtualAddress;
			if ((section.Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0 && address >= begin && address < begin + section.Misc.VirtualSize)
			{
				Log(L"reflect: vtable[%u] = rva 0x%x (ProcessEvent, host code)", kProcessEventSlot, static_cast<uint32_t>(address - image.base));
				return true;
			}
		}
		Log(L"reflect: vtable[%u] = %p is not inside executable code of the host", kProcessEventSlot, target);
		return false;
	}

	bool ReadFieldName(const uint8_t* field, std::wstring& name)
	{
		uint32_t value[2] = {};
		if (field == nullptr || !Read(field + kFieldName, &value))
		{
			return false;
		}
		name = FormatName(value[0], value[1]);
		return true;
	}

	// First FField of the struct's property list, using the calibrated offset.
	const uint8_t* FirstProperty(const UObject* structure)
	{
		const uint8_t* field = nullptr;
		return Read(Bytes(structure) + g_state.childPropsOffset, &field) ? field : nullptr;
	}

	bool CalibrateProperties(UObject* getResponse, UObject* setResponse)
	{
		// ChildProperties: SuperStruct+0x10 normally; probe the neighbourhood otherwise.
		const uint32_t childCandidates[] = { g_state.superOffset + 0x10, g_state.superOffset + 0x08, g_state.superOffset + 0x18,
			g_state.superOffset + 0x20 };
		bool found = false;
		const uint32_t layouts[][2] = { { 0x28, 0x20 }, { 0x20, 0x18 } };
		for (const auto& layout : layouts)
		{
			kFieldName = layout[0];
			kFieldNext = layout[1];
			for (const uint32_t candidate : childCandidates)
			{
				const uint8_t* field = nullptr;
				std::wstring name;
				if (Read(Bytes(setResponse) + candidate, &field) && field != nullptr && ReadFieldName(field, name) && name == L"Channel")
				{
					g_state.childPropsOffset = candidate;
					found = true;
					break;
				}
			}
			if (found)
			{
				Log(L"reflect: FField NamePrivate +0x%x, Next +0x%x", kFieldName, kFieldNext);
				break;
			}
		}
		if (!found)
		{
			Log(L"reflect: UStruct::ChildProperties not found (first parameter of SetCollisionResponseToChannel is not 'Channel')");
			return false;
		}
		Log(L"reflect: UStruct::ChildProperties offset 0x%x", g_state.childPropsOffset);

		// Parameter list of GetCollisionResponseToChannel: Channel, ReturnValue.
		const uint8_t* first = FirstProperty(getResponse);
		const uint8_t* second = nullptr;
		std::wstring firstName;
		std::wstring secondName;
		if (first == nullptr || !Read(first + kFieldNext, &second) || second == nullptr || !ReadFieldName(first, firstName)
			|| !ReadFieldName(second, secondName) || firstName != L"Channel" || secondName != L"ReturnValue")
		{
			Log(L"reflect: GetCollisionResponseToChannel parameter list is not (Channel, ReturnValue)");
			return false;
		}
		// FProperty::Offset_Internal: expect +0x4C; the first parameter sits at 0, the second right after it.
		const uint32_t offsetCandidates[] = { 0x4C, 0x48, 0x50, 0x44, 0x40 };
		bool propertyOk = false;
		for (const uint32_t candidate : offsetCandidates)
		{
			int32_t firstOffset = -1;
			int32_t secondOffset = -1;
			int32_t firstSize = -1;
			Read(first + candidate, &firstOffset);
			Read(second + candidate, &secondOffset);
			Read(first + kPropElementSize, &firstSize);
			Log(L"reflect:   Offset_Internal probe +0x%x: Channel=%d ReturnValue=%d (ElementSize %d)", candidate, firstOffset, secondOffset, firstSize);
			if (!propertyOk && firstOffset == 0 && secondOffset > 0 && secondOffset <= 8)
			{
				g_state.propOffsetOffset = candidate;
				propertyOk = true;
			}
		}
		if (!propertyOk)
		{
			Log(L"reflect: FProperty::Offset_Internal not found");
			return false;
		}
		Log(L"reflect: FProperty::Offset_Internal offset 0x%x", g_state.propOffsetOffset);
		return true;
	}

	bool InitImpl()
	{
		if (!g_state.haveImage)
		{
			Log(L"reflect: no image, disabled");
			return false;
		}
		const double start = Log_ElapsedMs();
		if (!FindAnchors())
		{
			Log(L"reflect: anchors not found, disabled");
			return false;
		}
		if (!VerifyNamePool())
		{
			Log(L"reflect: FNamePool layout check failed, disabled");
			return false;
		}
		if (!VerifyObjectArray())
		{
			Log(L"reflect: FUObjectArray layout check failed, disabled");
			return false;
		}
		if (!CalibrateSuperOffset() || !VerifyProcessEvent())
		{
			Log(L"reflect: UObject/UStruct calibration failed, disabled");
			return false;
		}
		UObject* get = Reflect_FindFunction(L"PrimitiveComponent", L"GetCollisionResponseToChannel");
		UObject* set = Reflect_FindFunction(L"PrimitiveComponent", L"SetCollisionResponseToChannel");
		Log(L"reflect: PrimitiveComponent::GetCollisionResponseToChannel=%p SetCollisionResponseToChannel=%p", static_cast<void*>(get),
			static_cast<void*>(set));
		if (get == nullptr || set == nullptr)
		{
			return false;
		}
		if (!CalibrateProperties(get, set))
		{
			return false;
		}
		Log(L"reflect: ready (%.1f ms)", Log_ElapsedMs() - start);
		return true;
	}

	bool InitGuarded()
	{
		__try
		{
			return InitImpl();
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			Log(L"reflect: exception 0x%08lx during init", GetExceptionCode());
			return false;
		}
	}

	bool ClassDerivesRaw(const uint8_t* cls, const uint8_t* target)
	{
		__try
		{
			for (int depth = 0; cls != nullptr && depth < 64; ++depth)
			{
				if (cls == target)
				{
					return true;
				}
				cls = *reinterpret_cast<const uint8_t* const*>(cls + g_state.superOffset);
			}
			return false;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}
}

void Reflect_Setup(HMODULE self, const ImageView& image)
{
	g_state.self = self;
	g_state.image = image;
	g_state.haveImage = true;
}

bool Reflect_Ensure()
{
	if (g_state.status == 0)
	{
		g_state.status = InitGuarded() ? 1 : 2;
		if (g_state.status == 2)
		{
			Log(L"reflect: DISABLED (see the lines above); objdump/armorcol/collresp are unavailable");
		}
	}
	return g_state.status == 1;
}

bool Reflect_RunOnGameThread(const wchar_t* what, const std::function<void()>& fn, DWORD timeoutMs)
{
	if (!GameThread_Ticking())
	{
		Log(L"%ls: the engine is not ticking yet (game-thread hook idle)", what);
		return false;
	}
	std::shared_ptr<bool> ran = std::make_shared<bool>(false);
	const std::function<void()> copy = fn;
	const bool finished = GameThread_Run(
		[copy, ran]() {
			if (Reflect_Ensure())
			{
				*ran = true;
				copy();
			}
		},
		timeoutMs);
	if (!finished)
	{
		Log(L"%ls: timed out waiting for the game thread", what);
		return false;
	}
	if (!*ran)
	{
		Log(L"%ls: reflection layer unavailable", what);
	}
	return *ran;
}

std::wstring Reflect_Name(const UObject* object)
{
	uint32_t name[2] = {};
	if (object == nullptr || !Read(Bytes(object) + kOffName, &name))
	{
		return L"<null>";
	}
	return FormatName(name[0], name[1]);
}

UObject* Reflect_ClassOf(const UObject* object)
{
	UObject* cls = nullptr;
	return object != nullptr && Read(Bytes(object) + kOffClass, &cls) ? cls : nullptr;
}

std::wstring Reflect_ClassName(const UObject* object)
{
	return Reflect_Name(Reflect_ClassOf(object));
}

UObject* Reflect_Outer(const UObject* object)
{
	UObject* outer = nullptr;
	return object != nullptr && Read(Bytes(object) + kOffOuter, &outer) ? outer : nullptr;
}

uint32_t Reflect_ObjectFlags(const UObject* object)
{
	uint32_t flags = 0;
	return object != nullptr && Read(Bytes(object) + kOffFlags, &flags) ? flags : 0;
}

bool Reflect_ReadPointer(const UObject* object, uint32_t offset, UObject** value)
{
	return object != nullptr && Read(Bytes(object) + offset, value);
}

UObject* Reflect_FindClass(const wchar_t* name)
{
	const auto cached = g_classCache.find(name);
	if (cached != g_classCache.end())
	{
		return cached->second;
	}
	UObject* cls = ScanClass(Narrow(name).c_str());
	g_classCache[name] = cls;
	return cls;
}

bool Reflect_ClassDerivesFrom(const UObject* cls, const UObject* target)
{
	return cls != nullptr && target != nullptr && ClassDerivesRaw(Bytes(cls), Bytes(target));
}

bool Reflect_IsAClass(const UObject* object, const UObject* cls)
{
	return Reflect_ClassDerivesFrom(Reflect_ClassOf(object), cls);
}

bool Reflect_IsA(const UObject* object, const wchar_t* className)
{
	return Reflect_IsAClass(object, Reflect_FindClass(className));
}

bool Reflect_ForEachRange(int32_t first, int32_t last, ObjectVisitor visitor, void* context)
{
	if (g_state.objArray == nullptr)
	{
		return false;
	}
	__try
	{
		const uint8_t* const* chunks = *reinterpret_cast<const uint8_t* const* const*>(g_state.objArray + kOffObjects);
		const int32_t count = *reinterpret_cast<const int32_t*>(g_state.objArray + kOffNumElements);
		if (last < 0 || last > count)
		{
			last = count;
		}
		for (int32_t i = first < 0 ? 0 : first; i < last; ++i)
		{
			const uint8_t* chunk = chunks[static_cast<uint32_t>(i) / kChunkItems];
			if (chunk == nullptr)
			{
				i |= static_cast<int32_t>(kChunkItems - 1);
				continue;
			}
			const uint8_t* item = chunk + static_cast<size_t>(static_cast<uint32_t>(i) % kChunkItems) * kItemSize;
			UObject* object = *reinterpret_cast<UObject* const*>(item);
			if (object == nullptr || (*reinterpret_cast<const int32_t*>(item + 8) & kSkipItemFlags) != 0)
			{
				continue;
			}
			if (!visitor(context, i, object))
			{
				break;
			}
		}
		return true;
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		Log(L"reflect: exception 0x%08lx while enumerating objects", GetExceptionCode());
		return false;
	}
}

int32_t Reflect_ObjectCount()
{
	int32_t count = 0;
	return g_state.objArray != nullptr && Read(g_state.objArray + kOffNumElements, &count) ? count : 0;
}

UObject* Reflect_FindFunction(const wchar_t* className, const wchar_t* funcName)
{
	const std::wstring key = std::wstring(className) + L"::" + funcName;
	const auto cached = g_functionCache.find(key);
	if (cached != g_functionCache.end())
	{
		return cached->second;
	}
	UObject* cls = Reflect_FindClass(className);
	UObject* found = nullptr;
	std::vector<UObject*> candidates;
	if (cls != nullptr && ScanByName(Narrow(funcName).c_str(), candidates))
	{
		for (UObject* candidate : candidates)
		{
			if (Reflect_Outer(candidate) == cls && ClassNameIs(candidate, "Function"))
			{
				found = candidate;
				break;
			}
		}
	}
	g_functionCache[key] = found;
	return found;
}

int Reflect_ParamOffset(const UObject* function, const wchar_t* paramName)
{
	const uint8_t* field = function != nullptr ? FirstProperty(function) : nullptr;
	for (int depth = 0; field != nullptr && depth < 64; ++depth)
	{
		std::wstring name;
		if (!ReadFieldName(field, name))
		{
			return -1;
		}
		if (name == paramName)
		{
			int32_t offset = -1;
			return Read(field + g_state.propOffsetOffset, &offset) ? offset : -1;
		}
		if (!Read(field + kFieldNext, &field))
		{
			return -1;
		}
	}
	return -1;
}

int Reflect_FindPropertyOffset(const UObject* cls, const wchar_t* propertyName)
{
	const UObject* current = cls;
	for (int depth = 0; current != nullptr && depth < 32; ++depth)
	{
		const int offset = Reflect_ParamOffset(current, propertyName);
		if (offset >= 0)
		{
			return offset;
		}
		UObject* super = nullptr;
		if (!ReadSuper(current, &super))
		{
			return -1;
		}
		current = super;
	}
	return -1;
}

void Reflect_ForEachProperty(const UObject* cls, const std::function<bool(const std::wstring&, const std::wstring&, int)>& visit)
{
	const UObject* current = cls;
	for (int depth = 0; current != nullptr && depth < 32; ++depth)
	{
		const uint8_t* field = FirstProperty(current);
		for (int n = 0; field != nullptr && n < 2048; ++n)
		{
			std::wstring name;
			std::wstring type = L"?";
			int32_t offset = -1;
			const uint8_t* fieldClass = nullptr;
			if (!ReadFieldName(field, name))
			{
				break;
			}
			uint32_t typeName[2] = {};
			if (Read(field + 0x8, &fieldClass) && fieldClass != nullptr && Read(fieldClass, &typeName))
			{
				type = FormatName(typeName[0], typeName[1]);
			}
			Read(field + g_state.propOffsetOffset, &offset);
			if (!visit(name, type, offset))
			{
				return;
			}
			if (!Read(field + kFieldNext, &field))
			{
				break;
			}
		}
		UObject* super = nullptr;
		if (!ReadSuper(current, &super))
		{
			return;
		}
		current = super;
	}
}

bool Reflect_Call(UObject* object, UObject* function, void* parms)
{
	if (g_state.status != 1 || object == nullptr || function == nullptr)
	{
		return false;
	}
	__try
	{
		typedef void (*ProcessEventFn)(UObject*, UObject*, void*);
		void** vtable = *reinterpret_cast<void***>(object);
		reinterpret_cast<ProcessEventFn>(vtable[kProcessEventSlot])(object, function, parms);
		return true;
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		Log(L"reflect: exception 0x%08lx in ProcessEvent", GetExceptionCode());
		return false;
	}
}
