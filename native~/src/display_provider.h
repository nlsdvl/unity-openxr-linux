#pragma once
struct IUnityInterfaces;

namespace oxrl
{
bool RegisterDisplayLifecycle(IUnityInterfaces* interfaces, const char* pluginName, const char* id);
} // namespace oxrl
