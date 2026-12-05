#pragma once

#include "pe_scan.h"

#include <windows.h>
#include <functional>

// Runs work on Unreal's game thread by hooking UGameEngine::Tick (found via its
// "UGameEngine::Tick.ViewportClosed" string). Needed because FConsoleVariableRef only writes the
// backing global (what engine code reads) when it is set on the game thread.
bool GameThread_Install(const ImageView& image);
bool GameThread_Active();

// True once the hooked tick has run at least once.
bool GameThread_Ticking();

// Queues fn for the next game-thread tick and waits for it (up to timeoutMs). Returns false on timeout
// or when the hook is not active (fn is then not run).
// fn runs on the game thread after every engine tick (up to 4 callbacks; add/remove on the game thread
// or before the first tick).
void GameThread_AddFrameCallback(void (*fn)());
void GameThread_RemoveFrameCallback(void (*fn)());
bool GameThread_Run(const std::function<void()>& fn, DWORD timeoutMs);
