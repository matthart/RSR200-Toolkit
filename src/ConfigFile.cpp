// SPDX-License-Identifier: GPL-3.0-or-later
#include "ConfigFile.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace rsr200 {

namespace {

std::string trim(const std::string &s)
{
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) b++;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) e--;
    return s.substr(b, e - b);
}

std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

std::string withoutExe(std::string name)
{
    name = lower(name);
    if (name.size() > 4 && name.compare(name.size() - 4, 4, ".exe") == 0) name.resize(name.size() - 4);
    return name;
}

std::string envOrEmpty(const char *name)
{
    const char *v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

} // namespace

std::string configPath(const std::string &configArg)
{
    std::string arg = trim(configArg);
    if (lower(arg) == "none") return std::string();
    if (!arg.empty()) return arg;
    std::string env = envOrEmpty("RSR200_CONFIG");
    if (lower(env) == "none") return std::string();
    if (!env.empty()) return env;
#ifdef _WIN32
    std::string base = envOrEmpty("APPDATA");
    if (base.empty()) return std::string();
    return base + "\\SoapyRSR200\\rsr200.conf";
#else
    std::string base = envOrEmpty("XDG_CONFIG_HOME");
    if (base.empty()) {
        std::string home = envOrEmpty("HOME");
        if (home.empty()) return std::string();
        base = home + "/.config";
    }
    return base + "/SoapyRSR200/rsr200.conf";
#endif
}

std::string programName()
{
    std::string path;
#ifdef _WIN32
    char buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameA(nullptr, buf, DWORD(sizeof(buf)));
    if (n > 0 && n < sizeof(buf)) path.assign(buf, n);
#else
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) path.assign(buf, size_t(n));
#endif
    size_t slash = path.find_last_of("/\\");
    if (slash != std::string::npos) path = path.substr(slash + 1);
    return withoutExe(path);
}

std::string effectiveSection(const std::string &section)
{
    std::string s = trim(section);
    if (s.empty()) s = trim(envOrEmpty("RSR200_SECTION"));
    return s.empty() ? programName() : withoutExe(s);
}

ConfigFile parseConfig(const std::string &text, const std::string &program)
{
    ConfigFile cfg;
    std::istringstream in(text);
    std::string line;
    int lineNo = 0;
    bool active = true; // lines before the first section apply everywhere
    while (std::getline(in, line)) {
        lineNo++;
        size_t hash = line.find_first_of("#;");
        if (hash != std::string::npos) line.resize(hash);
        line = trim(line);
        if (line.empty()) continue;
        if (line.front() == '[') {
            if (line.back() != ']') {
                cfg.warnings.push_back("line " + std::to_string(lineNo) + ": missing ']'");
                active = false;
                continue;
            }
            std::string name = withoutExe(trim(line.substr(1, line.size() - 2)));
            active = name == "*" || (!program.empty() && name == program);
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) {
            cfg.warnings.push_back("line " + std::to_string(lineNo) + ": expected key = value");
            continue;
        }
        std::string key = lower(trim(line.substr(0, eq)));
        std::string value = trim(line.substr(eq + 1));
        if (key.empty()) {
            cfg.warnings.push_back("line " + std::to_string(lineNo) + ": empty key");
            continue;
        }
        if (active) cfg.values[key] = value;
    }
    return cfg;
}

ConfigFile loadConfig(const std::string &path, const std::string &section)
{
    ConfigFile cfg;
    if (path.empty()) return cfg;
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        cfg.path = path;
        return cfg;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    std::string text = ss.str();
    if (text.size() >= 3 && text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3); // Notepad's UTF-8 BOM
    cfg = parseConfig(text, effectiveSection(section));
    cfg.path = path;
    cfg.found = true;
    return cfg;
}

ConfigValues mergeConfig(const ConfigValues &args, const ConfigFile &cfg, std::string &added)
{
    ConfigValues merged = args;
    added.clear();
    for (const auto &kv : cfg.values) {
        if (merged.count(kv.first)) continue;
        merged[kv.first] = kv.second;
        added += (added.empty() ? "" : ", ") + kv.first + "=" + kv.second;
    }
    return merged;
}

} // namespace rsr200
