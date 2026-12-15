#include "file_utils.h"

#include <libproc.h>
#include <sys/stat.h>
#include <limits.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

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

std::string get_wine_exe_name(bool)
{
    return {};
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
