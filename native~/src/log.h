#pragma once
// Logging to Unity's log (Player.log) with an "OXRL" prefix, and to stderr before IUnityLog is available.
struct IUnityInterfaces;

namespace oxrl
{
void LogInit(IUnityInterfaces* interfaces);
void Log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void LogWarning(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void LogError(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
} // namespace oxrl
