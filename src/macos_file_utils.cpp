#include "file_utils.h"

#include <dlfcn.h>
#include <libproc.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <limits.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

bool file_exists(const std::string& path)
{
    struct stat info {};
    return stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode);
}

bool dir_exists(const std::string& path)
{
    struct stat info {};
    return stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

std::string read_symlink(const char* path)
{
    char value[PATH_MAX] {};
    const auto size = readlink(path, value, sizeof(value));
    return size > 0 ? std::string(value, static_cast<size_t>(size)) : std::string {};
}

std::string read_symlink(const std::string&& path)
{
    return read_symlink(path.c_str());
}

std::string get_exe_path()
{
    char path[PROC_PIDPATHINFO_MAXSIZE] {};
    const int size = proc_pidpath(getpid(), path, sizeof(path));
    return size > 0 ? std::string(path, static_cast<size_t>(size)) : std::string {};
}

namespace {

std::string extract_path_basename(const std::string& raw)
{
    size_t start = 0;
    size_t end = raw.size();
    while (start < end && (std::isspace(static_cast<unsigned char>(raw[start])) || raw[start] == '"' || raw[start] == '\''))
        ++start;
    while (end > start && (std::isspace(static_cast<unsigned char>(raw[end - 1])) || raw[end - 1] == '"' || raw[end - 1] == '\''))
        --end;
    if (start >= end)
        return {};

    const std::string trimmed = raw.substr(start, end - start);
    const size_t sep = trimmed.find_last_of("/\\");
    if (sep == std::string::npos)
        return trimmed;
    if (sep + 1 >= trimmed.size())
        return {};
    return trimmed.substr(sep + 1);
}

bool ends_with_icase(const std::string& text, const std::string& suffix)
{
    if (text.size() < suffix.size())
        return false;
    const size_t offset = text.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(text[offset + i])) !=
            std::tolower(static_cast<unsigned char>(suffix[i])))
            return false;
    }
    return true;
}

bool is_wine_host_binary(const std::string& exe_path)
{
    const std::string base = to_lower(extract_path_basename(exe_path));
    return base == "wine" || base == "wine64" ||
           base == "wineloader" || base == "wine-loader" ||
           base == "wine-preloader" || base == "wine64-preloader";
}

std::string format_exe_name(const std::string& base, bool keep_ext)
{
    if (base.empty())
        return {};
    if (keep_ext)
        return base;
    const size_t dot = base.find_last_of('.');
    if (dot == std::string::npos || dot == 0)
        return base;
    return base.substr(0, dot);
}

std::string wine_exe_from_procargs(bool keep_ext)
{
    int mib[3] = { CTL_KERN, KERN_PROCARGS2, getpid() };
    size_t size = 0;
    if (sysctl(mib, 3, nullptr, &size, nullptr, 0) != 0 || size <= sizeof(int))
        return {};

    std::vector<char> buf(size);
    if (sysctl(mib, 3, buf.data(), &size, nullptr, 0) != 0 || size <= sizeof(int))
        return {};

    int argc = 0;
    std::memcpy(&argc, buf.data(), sizeof(argc));
    if (argc <= 0)
        return {};

    size_t pos = sizeof(int);
    // Skip exec_path string and NUL padding.
    while (pos < size && buf[pos] != '\0')
        ++pos;
    while (pos < size && buf[pos] == '\0')
        ++pos;

    std::string fallback_win_path;
    for (int i = 0; i < argc && pos < size; ++i) {
        const size_t arg_start = pos;
        while (pos < size && buf[pos] != '\0')
            ++pos;
        const std::string arg(buf.data() + arg_start, pos - arg_start);
        if (pos < size)
            ++pos;

        if (arg.empty())
            continue;

        const std::string base = extract_path_basename(arg);
        if (base.empty())
            continue;

        const std::string lower_base = to_lower(base);
        if (lower_base == "wine" || lower_base == "wine64" ||
            lower_base == "wineloader" || lower_base == "wine-loader" ||
            lower_base == "wine-preloader" || lower_base == "wine64-preloader" ||
            lower_base == "wineserver")
            continue;

        if (ends_with_icase(base, ".exe"))
            return format_exe_name(base, keep_ext);

        const bool looks_windows_path =
            arg.find('\\') != std::string::npos ||
            (arg.size() >= 2 && std::isalpha(static_cast<unsigned char>(arg[0])) && arg[1] == ':');
        if (fallback_win_path.empty() && looks_windows_path)
            fallback_win_path = base;
    }

    return format_exe_name(fallback_win_path, keep_ext);
}

std::string wine_exe_from_peb(bool keep_ext)
{
    using rtl_get_current_peb_fn = void* (*)();
    auto get_peb = reinterpret_cast<rtl_get_current_peb_fn>(dlsym(RTLD_DEFAULT, "RtlGetCurrentPeb"));
    if (!get_peb)
        return {};

    void* peb = get_peb();
    if (!peb)
        return {};

    // Wine x86_64 PEB -> ProcessParameters (+0x20) -> ImagePathName UNICODE_STRING (+0x60 Length, +0x68 Buffer).
    const auto* params = *reinterpret_cast<const uint8_t* const*>(reinterpret_cast<const uint8_t*>(peb) + 0x20);
    if (!params)
        return {};

    const uint16_t length_bytes = *reinterpret_cast<const uint16_t*>(params + 0x60);
    const auto* utf16_buf = *reinterpret_cast<const uint16_t* const*>(params + 0x68);
    if (!utf16_buf || length_bytes < 2 || length_bytes > 2048)
        return {};

    const size_t count = length_bytes / 2;
    std::string path;
    path.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const uint16_t ch = utf16_buf[i];
        if (ch == 0)
            break;
        path.push_back(ch < 0x80 ? static_cast<char>(ch) : '?');
    }

    const std::string base = extract_path_basename(path);
    return format_exe_name(base, keep_ext);
}

} // namespace

std::string get_wine_exe_name(bool keep_ext)
{
    const std::string exe_path = get_exe_path();
    const bool looks_like_wine =
        is_wine_host_binary(exe_path) ||
        exe_path.find("/winetemp-") != std::string::npos ||
        dlsym(RTLD_DEFAULT, "RtlGetCurrentPeb") != nullptr;
    if (!looks_like_wine)
        return {};

    std::string name = wine_exe_from_procargs(keep_ext);
    if (!name.empty())
        return name;
    return wine_exe_from_peb(keep_ext);
}

std::string get_home_dir()
{
    const char* value = std::getenv("HOME");
    return value ? value : "";
}

std::string get_data_dir()
{
    return get_home_dir() + "/Library/Application Support";
}

std::string get_config_dir()
{
    return get_home_dir() + "/Library/Application Support";
}

bool lib_loaded(const std::string&, pid_t)
{
    return false;
}

std::string remove_parentheses(const std::string& text)
{
    std::string result;
    bool inside = false;
    for (char c : text) {
        if (c == '(') inside = true;
        else if (c == ')') inside = false;
        else if (!inside) result.push_back(c);
    }
    return result;
}

std::string to_lower(const std::string& text)
{
    std::string result = text;
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return result;
}
