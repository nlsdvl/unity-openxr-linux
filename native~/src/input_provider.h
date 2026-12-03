#pragma once
#include "IUnityInterface.h"

namespace oxrl
{
// Registers the input lifecycle provider (head-mounted display). Call from UnityPluginLoad.
bool RegisterInputLifecycle(IUnityInterfaces* interfaces, const char* pluginName, const char* id);
} // namespace oxrl
