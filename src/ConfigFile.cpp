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
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <cstdio>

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

namespace {

// Splits a line into its parts: '[' header or key = value; comments dropped.
struct Line {
    enum Kind { Empty, Header, Pair, Bad } kind = Empty;
    std::string name;  // header name (trimmed, as written)
    std::string key;   // lower case
    std::string value;
    std::string error;
};

Line parseLine(std::string line)
{
    Line l;
    size_t hash = line.find_first_of("#;");
    if (hash != std::string::npos) line.resize(hash);
    line = trim(line);
    if (line.empty()) return l;
    if (line.front() == '[') {
        if (line.back() != ']') {
            l.kind = Line::Bad;
            l.error = "missing ']'";
            return l;
        }
        l.kind = Line::Header;
        l.name = trim(line.substr(1, line.size() - 2));
        return l;
    }
    size_t eq = line.find('=');
    if (eq == std::string::npos) {
        l.kind = Line::Bad;
        l.error = "expected key = value";
        return l;
    }
    l.key = lower(trim(line.substr(0, eq)));
    l.value = trim(line.substr(eq + 1));
    if (l.key.empty()) {
        l.kind = Line::Bad;
        l.error = "empty key";
        return l;
    }
    l.kind = Line::Pair;
    return l;
}

// "profile Evening DX" -> "Evening DX"; "" if the header is no profile.
std::string profileOf(const std::string &header)
{
    if (header.size() < 8 || lower(header.substr(0, 7)) != "profile" || !std::isspace(static_cast<unsigned char>(header[7])))
        return std::string();
    return trim(header.substr(8));
}

std::vector<std::string> splitLines(const std::string &text)
{
    std::vector<std::string> lines;
    std::istringstream in(text);
    for (std::string l; std::getline(in, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        lines.push_back(l);
    }
    return lines;
}

std::string joinLines(const std::vector<std::string> &lines, const std::string &original)
{
    const std::string eol = original.find("\r\n") != std::string::npos ? "\r\n" :
#ifdef _WIN32
                            original.empty() ? "\r\n" : "\n";
#else
                            "\n";
#endif
    std::string out;
    for (const auto &l : lines) out += l + eol;
    return out;
}

// Line range [begin, end) of section 'match' (header line included);
// begin == end == lines.size() if missing. The range stops before blank and
// comment lines that come right before the next header, so those stay with it.
template <typename Match>
void findSection(const std::vector<std::string> &lines, Match match, size_t &begin, size_t &end)
{
    begin = end = lines.size();
    for (size_t i = 0; i < lines.size(); i++) {
        Line l = parseLine(lines[i]);
        if (l.kind != Line::Header) continue;
        if (begin == lines.size()) {
            if (match(l.name)) begin = i;
        } else {
            end = i;
            break;
        }
    }
    if (begin == lines.size()) return;
    while (end > begin + 1 && parseLine(lines[end - 1]).kind == Line::Empty) end--;
}

} // namespace

ConfigFile parseConfig(const std::string &text, const std::string &program)
{
    ConfigFile cfg;
    cfg.section = program;
    ConfigValues common, own;
    std::string commonProfile, ownProfile, commonBandAuto, ownBandAuto;
    enum { Common, Own, Profile, Other } where = Common; // lines before the first section apply everywhere
    std::string profileKey;
    int lineNo = 0;
    for (const auto &raw : splitLines(text)) {
        lineNo++;
        Line l = parseLine(raw);
        if (l.kind == Line::Empty) continue;
        if (l.kind == Line::Bad) {
            cfg.warnings.push_back("line " + std::to_string(lineNo) + ": " + l.error);
            if (l.error == "missing ']'") where = Other;
            continue;
        }
        if (l.kind == Line::Header) {
            std::string p = profileOf(l.name);
            if (!p.empty()) {
                where = Profile;
                profileKey = lower(p);
                if (!cfg.profileValues.count(profileKey)) {
                    cfg.profiles.push_back(p);
                    cfg.profileValues[profileKey];
                }
                continue;
            }
            std::string name = withoutExe(l.name);
            where = name == "*" ? Common : (!program.empty() && name == program) ? Own : Other;
            continue;
        }
        switch (where) {
        case Common:
            if (l.key == "profile") commonProfile = l.value;
            else if (l.key == "band_auto") commonBandAuto = l.value;
            else common[l.key] = l.value;
            break;
        case Own:
            if (l.key == "profile") ownProfile = l.value;
            else if (l.key == "band_auto") ownBandAuto = l.value;
            else own[l.key] = l.value;
            break;
        case Profile: cfg.profileValues[profileKey][l.key] = l.value; break;
        case Other: break;
        }
    }
    cfg.startupProfile = ownProfile.empty() ? commonProfile : ownProfile;
    cfg.bandAuto = ownBandAuto.empty() ? commonBandAuto : ownBandAuto;
    cfg.values = common;
    if (!cfg.startupProfile.empty()) {
        ConfigValues pv;
        if (findProfile(cfg, cfg.startupProfile, pv, &cfg.loadedProfile)) {
            for (const auto &kv : pv)
                if (kv.first != "band") cfg.values[kv.first] = kv.second; // band is for the panel, not the receiver
        } else {
            cfg.warnings.push_back("profile \"" + cfg.startupProfile + "\" not found");
        }
    }
    for (const auto &kv : own) cfg.values[kv.first] = kv.second;
    return cfg;
}

bool parseBand(const std::string &text, double &loHz, double &hiHz)
{
    std::string t = lower(trim(text));
    double unit = 1e6;
    if (t.size() > 3 && t.compare(t.size() - 3, 3, "khz") == 0) { unit = 1e3; t = trim(t.substr(0, t.size() - 3)); }
    else if (t.size() > 3 && t.compare(t.size() - 3, 3, "mhz") == 0) t = trim(t.substr(0, t.size() - 3));
    for (auto &c : t)
        if (c == ',') c = '.';
    const size_t dash = t.find('-', 1);
    if (dash == std::string::npos) return false;
    char *end = nullptr;
    const std::string a = trim(t.substr(0, dash)), b = trim(t.substr(dash + 1));
    const double lo = std::strtod(a.c_str(), &end);
    if (a.empty() || *end) return false;
    const double hi = std::strtod(b.c_str(), &end);
    if (b.empty() || *end) return false;
    if (!(lo >= 0 && hi > lo && hi * unit <= 1e9)) return false;
    loHz = lo * unit;
    hiHz = hi * unit;
    return true;
}

bool findProfile(const ConfigFile &cfg, const std::string &name, ConfigValues &values, std::string *realName)
{
    auto it = cfg.profileValues.find(lower(trim(name)));
    if (it == cfg.profileValues.end()) return false;
    values = it->second;
    if (realName) {
        for (const auto &p : cfg.profiles)
            if (lower(p) == it->first) *realName = p;
    }
    return true;
}

std::string checkProfileName(const std::string &name)
{
    if (trim(name).empty()) return "empty name";
    if (trim(name) != name) return "no spaces at the start or end";
    if (name.size() > 40) return "at most 40 characters";
    for (char c : name)
        if (std::string("#;|[]=\r\n\t").find(c) != std::string::npos) return std::string("no '") + c + "' in names";
    return "";
}

std::string setProfileSection(const std::string &text, const std::string &name, const ConfigValues &values)
{
    std::vector<std::string> lines = splitLines(text);
    size_t b, e;
    findSection(lines, [&](const std::string &h) { return lower(profileOf(h)) == lower(name); }, b, e);
    std::vector<std::string> block;
    block.push_back("[profile " + name + "]");
    for (const auto &kv : values) block.push_back(kv.first + " = " + kv.second);
    if (b == lines.size()) {
        if (!lines.empty() && !trim(lines.back()).empty()) lines.push_back("");
        lines.insert(lines.end(), block.begin(), block.end());
    } else {
        lines.erase(lines.begin() + long(b), lines.begin() + long(e));
        lines.insert(lines.begin() + long(b), block.begin(), block.end());
    }
    return joinLines(lines, text);
}

// Lines "profile = <name>" (case ignored) outside profile sections: their indices.
static std::vector<size_t> profileRefs(const std::vector<std::string> &lines, const std::string &name)
{
    std::vector<size_t> out;
    bool inProfile = false;
    for (size_t i = 0; i < lines.size(); i++) {
        Line l = parseLine(lines[i]);
        if (l.kind == Line::Header) inProfile = !profileOf(l.name).empty();
        else if (!inProfile && l.kind == Line::Pair && l.key == "profile" && lower(l.value) == lower(name)) out.push_back(i);
    }
    return out;
}

std::string removeProfileSection(const std::string &text, const std::string &name)
{
    std::vector<std::string> lines = splitLines(text);
    std::vector<size_t> refs = profileRefs(lines, name);
    for (auto it = refs.rbegin(); it != refs.rend(); ++it) lines.erase(lines.begin() + long(*it));
    size_t b, e;
    findSection(lines, [&](const std::string &h) { return lower(profileOf(h)) == lower(name); }, b, e);
    if (b != lines.size()) {
        // with one blank line before it, if there is one
        if (b > 0 && trim(lines[b - 1]).empty()) b--;
        lines.erase(lines.begin() + long(b), lines.begin() + long(e));
    }
    return joinLines(lines, text);
}

std::string renameProfileSection(const std::string &text, const std::string &from, const std::string &to)
{
    std::vector<std::string> lines = splitLines(text);
    for (size_t i : profileRefs(lines, from)) lines[i] = "profile = " + to;
    size_t b, e;
    findSection(lines, [&](const std::string &h) { return lower(profileOf(h)) == lower(from); }, b, e);
    if (b != lines.size()) lines[b] = "[profile " + to + "]";
    return joinLines(lines, text);
}

std::string setSectionKey(const std::string &text, const std::string &section, const std::string &key, const std::string &value)
{
    std::vector<std::string> lines = splitLines(text);
    size_t b, e;
    findSection(lines, [&](const std::string &h) { return profileOf(h).empty() && withoutExe(h) == withoutExe(section); }, b, e);
    const std::string newLine = key + " = " + value;
    if (b == lines.size()) {
        if (value.empty()) return text;
        if (!lines.empty() && !trim(lines.back()).empty()) lines.push_back("");
        lines.push_back("[" + section + "]");
        lines.push_back(newLine);
        return joinLines(lines, text);
    }
    for (size_t i = e; i-- > b + 1;) {
        Line l = parseLine(lines[i]);
        if (l.kind == Line::Pair && l.key == lower(key)) {
            if (value.empty()) lines.erase(lines.begin() + long(i));
            else lines[i] = newLine;
            return joinLines(lines, text);
        }
    }
    if (!value.empty()) lines.insert(lines.begin() + long(b) + 1, newLine);
    return joinLines(lines, text);
}

bool readConfigText(const std::string &path, std::string &text)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    text = ss.str();
    if (text.size() >= 3 && text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3); // Notepad's UTF-8 BOM
    return true;
}

bool writeConfigText(const std::string &path, const std::string &text, std::string &error)
{
    if (path.empty()) {
        error = "no settings file (config=none)";
        return false;
    }
    size_t slash = path.find_last_of("/\\");
    if (slash != std::string::npos && slash > 0) {
        std::string dir = path.substr(0, slash);
#ifdef _WIN32
        CreateDirectoryA(dir.c_str(), nullptr);
#else
        mkdir(dir.c_str(), 0755);
#endif
    }
    // Write next to it, then replace: a crash never leaves half a file
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) {
            error = "cannot write " + tmp;
            return false;
        }
        f << text;
        if (!f) {
            error = "cannot write " + tmp;
            return false;
        }
    }
#ifdef _WIN32
    if (!MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
#else
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
#endif
        error = "cannot replace " + path;
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

ConfigFile loadConfig(const std::string &path, const std::string &section)
{
    ConfigFile cfg;
    if (path.empty()) return cfg;
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        cfg.path = path;
        cfg.section = effectiveSection(section);
        return cfg;
    }
    f.close();
    std::string text;
    readConfigText(path, text);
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
