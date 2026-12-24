#pragma once
#define LogDebug(...) ((void)0)
#define LogMessage(...) ((void)0)
#define LogInfo(...) ((void)0)
#define LogWarning(...) ((void)0)
#define LogError(...) ((void)0)
inline void Log(unsigned, const char*, ...) {}
