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
    ConfigValues values;               // key -> value for this program
    std::vector<std::string> warnings; // lines that could not be read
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

} // namespace rsr200
