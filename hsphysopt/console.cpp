#include "console.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

namespace
{
	const size_t kSlotFind = 0xb8;
	const size_t kSlotIsBool = 0x38;
	const size_t kSlotIsInt = 0x40;
	const size_t kSlotIsFloat = 0x48;
	const size_t kSlotIsString = 0x50;
	const size_t kSlotSet = 0x88;
	const size_t kSlotGetBool = 0x98;
	const size_t kSlotGetInt = 0xa0;
	const size_t kSlotGetFloat = 0xa8;
	const size_t kSlotGetString = 0xb0;
	const uint32_t kSetByCode = 0x0C000000;

	struct FString
	{
		wchar_t* data;
		int32_t num;
		int32_t max;
	};

	typedef void* (*FindFn)(void* self, const wchar_t* name, bool trackFrequentCalls);
	typedef bool (*BoolFn)(void* self);
	typedef int32_t (*IntFn)(void* self);
	typedef float (*FloatFn)(void* self);
	typedef FString* (*StringFn)(void* self, FString* out);
	typedef void (*SetFn)(void* self, const wchar_t* value, uint32_t setBy);

	void* Slot(void* object, size_t offset)
	{
		void** vtable = *reinterpret_cast<void***>(object);
		return vtable[offset / sizeof(void*)];
	}

	bool CallBool(void* variable, size_t offset)
	{
		return reinterpret_cast<BoolFn>(Slot(variable, offset))(variable);
	}

	void ReadString(void* variable, CVarValue* value)
	{
		FString result = {};
		reinterpret_cast<StringFn>(Slot(variable, kSlotGetString))(variable, &result);
		size_t length = 0;
		if (result.data != nullptr && result.num > 1)
		{
			length = static_cast<size_t>(result.num - 1);
			if (length > _countof(value->text) - 1)
			{
				length = _countof(value->text) - 1;
			}
			memcpy(value->text, result.data, length * sizeof(wchar_t));
		}
		value->text[length] = L'\0';
	}
}

bool Console_Find(void* manager, const wchar_t* name, void** variable)
{
	__try
	{
		*variable = reinterpret_cast<FindFn>(Slot(manager, kSlotFind))(manager, name, false);
		return true;
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		*variable = nullptr;
		return false;
	}
}

bool Console_HasType(void* variable, CVarType type, bool* result)
{
	__try
	{
		switch (type)
		{
		case CVarType::Bool:
			*result = CallBool(variable, kSlotIsBool);
			break;
		case CVarType::Int:
			*result = CallBool(variable, kSlotIsInt);
			break;
		case CVarType::Float:
			*result = CallBool(variable, kSlotIsFloat);
			break;
		case CVarType::String:
			*result = CallBool(variable, kSlotIsString);
			break;
		default:
			*result = false;
			break;
		}
		return true;
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		return false;
	}
}

bool Console_Set(void* variable, const wchar_t* value)
{
	__try
	{
		reinterpret_cast<SetFn>(Slot(variable, kSlotSet))(variable, value, kSetByCode);
		return true;
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		return false;
	}
}

bool Console_Read(void* variable, CVarValue* value)
{
	__try
	{
		value->type = CVarType::Unknown;
		value->text[0] = L'\0';
		if (CallBool(variable, kSlotIsBool))
		{
			value->type = CVarType::Bool;
			value->intValue = CallBool(variable, kSlotGetBool) ? 1 : 0;
		}
		else if (CallBool(variable, kSlotIsInt))
		{
			value->type = CVarType::Int;
			value->intValue = reinterpret_cast<IntFn>(Slot(variable, kSlotGetInt))(variable);
		}
		else if (CallBool(variable, kSlotIsFloat))
		{
			value->type = CVarType::Float;
			value->floatValue = reinterpret_cast<FloatFn>(Slot(variable, kSlotGetFloat))(variable);
		}
		else
		{
			value->type = CallBool(variable, kSlotIsString) ? CVarType::String : CVarType::Unknown;
			ReadString(variable, value);
		}
		return true;
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		return false;
	}
}

void Console_Format(const CVarValue& value, wchar_t* buffer, size_t count)
{
	switch (value.type)
	{
	case CVarType::Bool:
	case CVarType::Int:
		_snwprintf_s(buffer, count, _TRUNCATE, L"%d", value.intValue);
		break;
	case CVarType::Float:
		_snwprintf_s(buffer, count, _TRUNCATE, L"%g", static_cast<double>(value.floatValue));
		break;
	default:
		_snwprintf_s(buffer, count, _TRUNCATE, L"%ls", value.text);
		break;
	}
}

const wchar_t* Console_TypeName(CVarType type)
{
	switch (type)
	{
	case CVarType::Bool:
		return L"bool";
	case CVarType::Int:
		return L"int";
	case CVarType::Float:
		return L"float";
	case CVarType::String:
		return L"string";
	default:
		return L"unknown";
	}
}
