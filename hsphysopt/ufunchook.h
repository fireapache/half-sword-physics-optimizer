#pragma once

#include "reflect.h"

// Swaps the native entry (UFunction::Func) of Blueprint-callable engine functions, so every call made through
// the Blueprint VM or ProcessEvent passes through a replacement first. Game thread only.
typedef void (*UFuncNative)(UObject* context, void* stack, void* result);

// Replaces the native entry of `function`; *original receives the previous entry (call it from the
// replacement). False (nothing changed) if the UFunction layout could not be calibrated or the entry is empty.
bool UFuncHook_Swap(UObject* function, UFuncNative replacement, UFuncNative* original);
