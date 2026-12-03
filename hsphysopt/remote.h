#pragma once

#include <string>

// Hands-off game control through reflection (no input injection, no window focus). Game thread only work;
// every command posts a job and logs its result.
//   overlaps <match> off|on|count  SetGenerateOverlapEvents on matching non-template PrimitiveComponents
//   exec <console command>         KismetSystemLibrary::ExecuteConsoleCommand with a PlayerController
//   funcs <match>                  lists UFunctions whose name or class name contains the text
//   call <ClassName> <Function>    calls a parameterless function on the first live instance
//   instances <ClassName>          counts live instances (IsA)
void Remote_Command(const std::wstring& verb, const std::wstring& args);
