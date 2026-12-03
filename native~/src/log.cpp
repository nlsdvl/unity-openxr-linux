#include "log.h"

#include <cstdarg>
#include <cstdio>

#include "IUnityInterface.h"
#include "IUnityLog.h"

namespace oxrl
{
static IUnityLog* s_log = nullptr;

void LogInit(IUnityInterfaces* interfaces)
{
    if (!s_log && interfaces) s_log = interfaces->Get<IUnityLog>();
}

static void Write(UnityLogType type, const char* fmt, va_list args)
{
    char buf[1024];
    int n = snprintf(buf, sizeof(buf), "OXRL ");
    vsnprintf(buf + n, sizeof(buf) - n, fmt, args);
    if (s_log)
        s_log->Log(type, buf, "", 0);
    else
        fprintf(stderr, "%s\n", buf);
}

#define OXRL_WRITE(TYPE)            \
    va_list args;                   \
    va_start(args, fmt);            \
    Write(TYPE, fmt, args);         \
    va_end(args)

void Log(const char* fmt, ...) { OXRL_WRITE(kUnityLogTypeLog); }
void LogWarning(const char* fmt, ...) { OXRL_WRITE(kUnityLogTypeWarning); }
void LogError(const char* fmt, ...) { OXRL_WRITE(kUnityLogTypeError); }
} // namespace oxrl
