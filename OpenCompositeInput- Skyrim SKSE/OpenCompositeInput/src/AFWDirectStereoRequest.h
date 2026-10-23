#pragma once
#include <Windows.h>
#include <filesystem>
namespace afw_direct {
inline std::filesystem::path Directory(){wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);return std::filesystem::path(exe).parent_path();}
inline bool Requested(){static const bool requested=[]{std::error_code ec;return std::filesystem::exists(Directory()/"AFWDirectStereo.request",ec)&&!ec;}();return requested;}
}
