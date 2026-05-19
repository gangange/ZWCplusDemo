#pragma once

#include <cstdint>

#ifdef MESSAGE_DLL_EXPORTS
#define MESSAGE_DLL_API extern "C" __declspec(dllexport)
#else
#define MESSAGE_DLL_API extern "C" __declspec(dllimport)
#endif

MESSAGE_DLL_API bool __cdecl StartMessageServer(std::uint16_t port);
MESSAGE_DLL_API void __cdecl StopMessageServer();
MESSAGE_DLL_API const char* __cdecl GetLastErrorMessage();
