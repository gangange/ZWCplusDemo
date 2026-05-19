#include <windows.h>

#include <cstdint>
#include <iostream>
#include <limits>
#include <string>

using StartMessageServerFn = bool(__cdecl*)(std::uint16_t port);
using StopMessageServerFn = void(__cdecl*)();
using GetLastErrorMessageFn = const char*(__cdecl*)();

namespace {

std::wstring GetExecutableDirectory()
{
    wchar_t path[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (length == 0 || length == MAX_PATH) {
        return L".";
    }

    std::wstring result(path, length);
    const auto slash = result.find_last_of(L"\\/");
    if (slash == std::wstring::npos) {
        return L".";
    }

    return result.substr(0, slash);
}

FARPROC LoadRequiredProc(HMODULE dll, const char* name)
{
    FARPROC proc = GetProcAddress(dll, name);
    if (!proc) {
        std::cerr << "Missing DLL export: " << name << "\n";
    }
    return proc;
}

} // namespace

int main()
{
    constexpr std::uint16_t kPort = 18080;
    const std::wstring dll_path = GetExecutableDirectory() + L"\\MessageDll.dll";

    std::wcout << L"Loading DLL: " << dll_path << L"\n";
    HMODULE dll = LoadLibraryW(dll_path.c_str());
    if (!dll) {
        std::cerr << "LoadLibraryW failed with Win32 error " << GetLastError() << ".\n";
        return 1;
    }

    const auto start_server = reinterpret_cast<StartMessageServerFn>(LoadRequiredProc(dll, "StartMessageServer"));
    const auto stop_server = reinterpret_cast<StopMessageServerFn>(LoadRequiredProc(dll, "StopMessageServer"));
    const auto get_last_error = reinterpret_cast<GetLastErrorMessageFn>(LoadRequiredProc(dll, "GetLastErrorMessage"));

    if (!start_server || !stop_server || !get_last_error) {
        FreeLibrary(dll);
        return 1;
    }

    if (!start_server(kPort)) {
        const char* error = get_last_error();
        std::cerr << "Failed to start message server: " << (error && *error ? error : "unknown error") << "\n";
        FreeLibrary(dll);
        return 1;
    }

    std::cout << "MessageDll is listening on http://127.0.0.1:" << kPort << "\n";
    std::cout << "Open web/index.html, send a message, then press Enter here to stop.\n";
    std::cin.ignore(std::numeric_limits<std::streamsize>::max(), '\n');

    stop_server();
    FreeLibrary(dll);

    std::cout << "Message server stopped and DLL unloaded.\n";
    return 0;
}
