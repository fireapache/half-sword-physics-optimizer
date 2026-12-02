#pragma once

#include "reflect.h"

#include <string>

// PrimitiveComponent helpers on top of the reflection layer (game thread only).
struct CompInfo
{
	UObject* component = nullptr;
	UObject* owner = nullptr;
	std::wstring name;
	std::wstring className;
	std::wstring ownerName;
	std::wstring ownerClass;
	// Name of the StaticMesh / SkinnedAsset the component points at, if the property exists and is set.
	std::wstring mesh;
	// Outer names from the component's outer up to the package, '/'-separated.
	std::wstring chain;
	uint32_t flags = 0;
	// Component or owner is a class default object / archetype (changing it would alter future spawns).
	bool templateObject = false;
};

// Resolves classes, functions and parameter offsets; false (logged) disables the helpers.
bool Comp_Ensure();

// Cached per class pointer.
bool Comp_ClassIsPrimitive(UObject* cls);

// Fills the info for a PrimitiveComponent; false if the object cannot be read.
bool Comp_Describe(UObject* component, CompInfo& info);

// Case-insensitive substring match; lowerNeedle must be lower case. Fields: component name/class, owner
// name/class, mesh asset name and the outer chain. An empty needle matches everything.
bool Comp_MatchesText(const CompInfo& info, const std::wstring& lowerNeedle);

std::wstring Comp_Lower(const std::wstring& text);

// Collision getters/setters through ProcessEvent. Getters return -1 on failure.
int Comp_ObjectType(UObject* component);
int Comp_CollisionEnabled(UObject* component);
int Comp_Response(UObject* component, int channel);
bool Comp_SetResponse(UObject* component, int channel, int response);
