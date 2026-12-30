// Private to the renderer's static MinHook build. Not part of the exported API.
#pragma once
#include "../include/MinHook.h"

typedef struct {
    LARGE_INTEGER start, locked, freezing, frozen, patched, resumed;
    UINT threads;
} EditionHookTiming;

#ifdef __cplusplus
extern "C"
#endif
MH_STATUS WINAPI EditionApplyQueued(EditionHookTiming* timing);
