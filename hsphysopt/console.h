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
// setBy defaults to ECVF_SetByCode; use kConsoleSetByConsole for values the game itself sets at console priority.
const unsigned int kConsoleSetByCode = 0x0C000000;
const unsigned int kConsoleSetByConsole = 0x0D000000;
bool Console_Set(void* variable, const wchar_t* value, unsigned int setBy = kConsoleSetByCode);
bool Console_Read(void* variable, CVarValue* value);

void Console_Format(const CVarValue& value, wchar_t* buffer, size_t count);
const wchar_t* Console_TypeName(CVarType type);
