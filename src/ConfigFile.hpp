// Optional settings file for the RSR200 driver.
//
// Some SoapySDR programs (FoxSDR for one) show no driver settings, only the
// antenna, gain, sample rate and frequency. For them the driver reads its
// settings from a plain text file when the receiver opens:
//
//   # comment
//   ant1 = rla4
//   rla4_dir1 = 90
//
//   [cascade]          # only in the program cascade.exe (FoxSDR)
//   vhf_preamp = true
//
// Lines before the first [section] apply in every program. A [section] names
// a program by its file name, with or without ".exe", case ignored; "[*]"
// starts lines for every program again. Keys are the same as the device
// arguments and settings in the README. Arguments given in the device string
// win over the file.
//
// Where the file is: the device argument config=<path>, else the environment
// variable RSR200_CONFIG, else %APPDATA%\SoapyRSR200\rsr200.conf on Windows
// and $XDG_CONFIG_HOME/SoapyRSR200/rsr200.conf (~/.config/...) elsewhere.
// config=none turns the file off. section=<name> (or the environment variable
// RSR200_SECTION) reads [name] instead of the program's own section, e.g. one
// per rtl_tcp client.
//
// Profiles: a section [profile Evening DX] holds settings under a name. A
// program's section (or the lines before the first section) picks the one
// loaded at start with "profile = Evening DX". Order, later wins: lines for
// every program, the profile, the program's section, the device arguments.
// The control panel saves, renames and deletes profiles; that rewrites only
// the one section (or the one "profile =" line) and keeps the rest of the file.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <map>
#include <string>
#include <vector>

namespace rsr200 {

typedef std::map<std::string, std::string> ConfigValues;

struct ConfigFile {
    std::string path;                  // the file looked for, empty if turned off
    bool found = false;                // the file exists and was read
    std::string section;               // the program section that was read
    ConfigValues values;               // key -> value for this program, profile included
    std::vector<std::string> warnings; // lines that could not be read
    std::vector<std::string> profiles;            // names of all [profile ...] sections, file order
    std::map<std::string, ConfigValues> profileValues; // by lower-case name
    std::string startupProfile;        // "profile =" for this program, as written there; "" = none
    std::string loadedProfile;         // the profile's name as in its section header, "" if none was loaded
    std::string bandAuto;              // "band_auto =" for this program ("false" turns band profiles off), "" = not set
};

// The file name the driver uses, from the config argument, RSR200_CONFIG or the
// default location. Empty if config=none.
std::string configPath(const std::string &configArg);

// The current program's file name without folder and ".exe", lower case
// ("cascade" for FoxSDR). Empty if it cannot be found out.
std::string programName();

// The section to read: 'section' if given, else the environment variable
// RSR200_SECTION (set by a starter such as start-foxsdr.cmd), else programName().
std::string effectiveSection(const std::string &section);

// Parses the text of a settings file for the program 'program' (lower case).
ConfigFile parseConfig(const std::string &text, const std::string &program);

// Reads the file at 'path' for the section effectiveSection(section). A missing file is not an error.
ConfigFile loadConfig(const std::string &path, const std::string &section = std::string());

// 'args' with the file's values added; a key already in 'args' wins. 'added'
// receives "key=value, ..." of what came from the file.
ConfigValues mergeConfig(const ConfigValues &args, const ConfigFile &cfg, std::string &added);

// --- Profiles ---------------------------------------------------------------

// Band profiles: "band = 3.5-3.8" in a profile (MHz) loads it by itself when the
// program tunes into that range. True and the range in Hz if 'text' is one.
bool parseBand(const std::string &text, double &loHz, double &hiHz);

// "" if 'name' can be a profile name, else why not (empty, too long, or one of # ; | [ ] =).
std::string checkProfileName(const std::string &name);

// The values of profile 'name' (case ignored); false if there is none.
bool findProfile(const ConfigFile &cfg, const std::string &name, ConfigValues &values, std::string *realName = nullptr);

// Text edits that keep everything else: comments, other sections, order.
// The section [profile name] gets exactly 'values' (created at the end if new).
std::string setProfileSection(const std::string &text, const std::string &name, const ConfigValues &values);
// Removes [profile name] with its lines, and "profile = name" lines that pick it.
std::string removeProfileSection(const std::string &text, const std::string &name);
// Renames the section and the "profile =" lines that pick it.
std::string renameProfileSection(const std::string &text, const std::string &from, const std::string &to);
// Sets key = value in [section] (created if missing); an empty value removes the line.
std::string setSectionKey(const std::string &text, const std::string &section, const std::string &key, const std::string &value);

// Reads / writes the whole file (the folder is created if missing). False and 'error' on failure.
bool readConfigText(const std::string &path, std::string &text);
bool writeConfigText(const std::string &path, const std::string &text, std::string &error);

} // namespace rsr200
