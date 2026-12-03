#pragma once

#include "pe_scan.h"

#include <windows.h>
#include <stdint.h>
#include <functional>
#include <string>

// Minimal Unreal reflection: FName decoding, object enumeration, class/function lookup and
// UObject::ProcessEvent. UObject is opaque; all reads go through here. Every engine read is under SEH:
// a bad layout is logged and the layer disables itself instead of crashing the game.
// All of it must run on the game thread (Reflect_RunOnGameThread).
struct UObject;

typedef bool (*ObjectVisitor)(void* context, int32_t index, UObject* object);

// Worker thread, once at start: remembers the image for the lazy init.
void Reflect_Setup(HMODULE self, const ImageView& image);

// Game thread: finds the anchors and calibrates the layouts on first call. False = unavailable (logged).
bool Reflect_Ensure();

// Runs fn on the game thread after Reflect_Ensure succeeded. fn must be self-contained (copied, may outlive
// the caller if the wait times out). False if the engine is not ticking, init failed or the wait timed out.
bool Reflect_RunOnGameThread(const wchar_t* what, const std::function<void()>& fn, DWORD timeoutMs = 120000);

std::wstring Reflect_Name(const UObject* object);
std::wstring Reflect_ClassName(const UObject* object);
UObject* Reflect_ClassOf(const UObject* object);
UObject* Reflect_Outer(const UObject* object);
uint32_t Reflect_ObjectFlags(const UObject* object);
bool Reflect_ReadPointer(const UObject* object, uint32_t offset, UObject** value);

// UClass named `name` (first match); cached, including misses.
UObject* Reflect_FindClass(const wchar_t* name);
bool Reflect_ClassDerivesFrom(const UObject* cls, const UObject* target);
bool Reflect_IsAClass(const UObject* object, const UObject* cls);
bool Reflect_IsA(const UObject* object, const wchar_t* className);

// Visits live objects with index in [first, last) (last < 0 = all), skipping empty and garbage/unreachable
// items. The visitor returns false to stop. Returns false if reading faulted.
bool Reflect_ForEachRange(int32_t first, int32_t last, ObjectVisitor visitor, void* context);
int32_t Reflect_ObjectCount();

template <class F>
bool Reflect_ForEachObject(F&& visitor)
{
	return Reflect_ForEachRange(0, -1, [](void* context, int32_t index, UObject* object) { return (*static_cast<F*>(context))(index, object); },
		&visitor);
}

// UFunction `funcName` whose outer is the class `className`; cached.
UObject* Reflect_FindFunction(const wchar_t* className, const wchar_t* funcName);
// Offset of the named parameter inside the ProcessEvent parameter block; -1 if absent.
int Reflect_ParamOffset(const UObject* function, const wchar_t* paramName);
// Offset of the named property on the class or a super class; -1 if absent.
int Reflect_FindPropertyOffset(const UObject* cls, const wchar_t* propertyName);

// Visits the properties of cls then its super classes: (name, field class name, offset). Return false to stop.
void Reflect_ForEachProperty(const UObject* cls, const std::function<bool(const std::wstring&, const std::wstring&, int)>& visit);
// UObject::ProcessEvent(function, parms). False on a fault.
bool Reflect_Call(UObject* object, UObject* function, void* parms);
