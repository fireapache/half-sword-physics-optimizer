#pragma once

#include <stddef.h>

enum class CVarType
{
	Unknown,
	Bool,
	Int,
	Float,
	String
};

struct CVarValue
{
	CVarType type = CVarType::Unknown;
	int intValue = 0;
	float floatValue = 0.0f;
	wchar_t text[256] = {};
};

// All calls below return false if the engine call raised an SEH exception.
bool Console_Find(void* manager, const wchar_t* name, void** variable);
bool Console_HasType(void* variable, CVarType type, bool* result);
bool Console_Set(void* variable, const wchar_t* value);
bool Console_Read(void* variable, CVarValue* value);

void Console_Format(const CVarValue& value, wchar_t* buffer, size_t count);
const wchar_t* Console_TypeName(CVarType type);
