# Changelog

Versions follow [Semantic Versioning](https://semver.org). The version is set in
`CMakeLists.txt` (`project(... VERSION ...)`) and `src/Version.hpp`.

## 1.1.1 - 2026-12-16

* FoxSDR script: no longer sets the user's `SOAPY_SDR_PLUGIN_PATH`, which made
  every SoapySDR program load the driver and broke WavViewDX's own `rsr200`
  driver. It removes that entry again and writes `start-foxsdr.cmd` plus a
  desktop shortcut "FoxSDR (RSR200)" that set the variable for FoxSDR alone.
  The starter runs `foxsdr-slint.exe` and sets `RSR200_SECTION=cascade`.
* Environment variable `RSR200_SECTION` picks the section of `rsr200.conf`
  (after `section=`, before the program name).

## 1.1.0 - 2026-12-16

* FoxSDR: build script `foxsdr/build-foxsdr-module.ps1` (MSVC, follows the
  SoapySDR ABI of FoxSDR's `SoapySDR.dll`, 0.9 today). It installs the driver
  through `SOAPY_SDR_PLUGIN_PATH` and creates a settings file to start from.
* Settings file `rsr200.conf` (`%APPDATA%\SoapyRSR200\` on Windows, or
  `RSR200_CONFIG`, or `config=<path>`), with sections per program, for
  programs that show no driver settings. Read each time the receiver opens;
  device arguments win over it.
* The DLLs are named after their program: `rsr200_onair.dll`,
  `rsr200_sdrangel.dll`, `rsr200_foxsdr.dll`, `rsr200_sdrpp.dll`. The build
  scripts remove the files with the old names when they install.
* `build-all.cmd` / `build-all.ps1`: builds and installs for all programs set
  in `build-all.json`, including the MSYS2 build for OnAir.
* `rsr200_tcp.exe` (tools/rsr200_tcp): the RSR200 as an rtl_tcp server for
  welle.io and other rtl_tcp clients. Resamples to the exact rate asked for,
  maps the client's gain to the ATT, picks HF1/VHF by frequency. Tested against
  the simulated receiver only.
* `section=<name>` picks the section of `rsr200.conf` (driver and
  `rsr200_tcp.exe`), so every rtl_tcp program can have its own settings;
  `start-welle-io.cmd` uses `[welle-io]`.
* Settings folder (`Settings` in `build-all.json`, e.g. `C:\radio\RSR200_CONFIG`)
  for `rsr200.conf` and the FoxSDR module; `tools/setup-settings.ps1` sets
  `RSR200_CONFIG`. `rsr200.conf.example` with a `[welle-io]` section that
  keeps welle.io on the VHF input.
* Tested with a real receiver in FoxSDR 0.99.120 and welle.io 2.7 (through
  the rtl_tcp server).

## 1.0.0 - 2026-12-16

First public release.

* SoapySDR driver `rsr200` for the Reuter RSR200(B), firmware 2.25, over USB
  (FTDI FT601, D3XX library loaded at run time).
* Builds for OnAir-SDR (SoapySDR 0.8, MSYS2 UCRT64), SDRangel (SoapySDR 0.8-3,
  MSVC) and as a native SDR++ source module.
* Inputs HF1, VHF and HF2; sample rates ADC clock / 2 ... / 64; 16 or 24 bit.
* Per channel: input, antenna (Off, +12 V, RLA4), RLA4 direction in 15 degree
  steps and ATT. VHF preamp, auto ATT, ADC clock, GPS clock control, I/Q swap.
* ADC combining: Parallel, Serial (lower/upper), Diversity with magnitude and
  phase, and CH2 alone (Separate).
* Sensors: temperature, GPS correction, overload per channel, auto ATT, lost
  and dropped packets.
* Tested on a real RSR200 with an RLA4 in OnAir-SDR 5.2, SDRangel 8.3.0 and
  SDR++ 1.3.2 (partial test).
* Known issue in OnAir-SDR 5.2: a setting set back to its default is not sent
  to a running radio (adswill/OnAir-SDR#945); stop and start the radio.
