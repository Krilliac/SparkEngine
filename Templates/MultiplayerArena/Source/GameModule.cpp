/**
 * @file GameModule.cpp
 * @brief MultiplayerArena module registration
 */

#include "GameModule.h"

// ModuleDllMain also gates the optional injection hook on this definition.
#if defined(SPARK_HAS_IMGUI) && !__has_include(<imgui.h>)
#undef SPARK_HAS_IMGUI
#endif
#include <Spark/ModuleDllMain.h>

SPARK_IMPLEMENT_MODULE(MultiplayerArenaModule)
