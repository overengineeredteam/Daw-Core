#include "cli_app.hpp"

#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

int main(int argc, char** argv) {
#ifdef _WIN32
    // argv is UTF-16 on Windows; convert to UTF-8 so non-ASCII paths work
    // regardless of the active console code page.
    int wideCount = 0;
    LPWSTR* wideArgs = CommandLineToArgvW(GetCommandLineW(), &wideCount);
    if (wideArgs != nullptr) {
        std::vector<std::string> utf8;
        utf8.reserve(static_cast<std::size_t>(wideCount));
        for (int i = 0; i < wideCount; ++i) {
            const int size = WideCharToMultiByte(
                CP_UTF8, 0, wideArgs[i], -1, nullptr, 0, nullptr, nullptr);
            std::string text;
            if (size > 0) {
                text.resize(static_cast<std::size_t>(size - 1));
                WideCharToMultiByte(
                    CP_UTF8, 0, wideArgs[i], -1, text.data(), size, nullptr, nullptr);
            }
            utf8.push_back(std::move(text));
        }
        LocalFree(wideArgs);
        std::vector<char*> pointers;
        pointers.reserve(utf8.size());
        for (auto& arg : utf8) pointers.push_back(arg.data());
        return daw::cli::run(static_cast<int>(pointers.size()), pointers.data());
    }
#endif
    return daw::cli::run(argc, argv);
}
