# Changelog

Versions follow [Semantic Versioning](https://semver.org). The version is set in
`CMakeLists.txt` (`project(... VERSION ...)`) and `src/Version.hpp`.

## 1.2.0 - 2026-12-17

* **New names:** `rsr200_tcp.exe` is now `rsr200_server.exe` (its own section in
  `rsr200.conf` is `[rsr200_server]`), and the panel app is `rsr200_control.exe`
  (desktop shortcut "RSR200 Control"). The RSR200 folder has a layout:
  `C:\radio\RSR200\bin`, `config` and `modules` (build-all's `Root`). build-all
  moves an old single folder such as `C:\radio\RSR200_CONFIG` once by itself
  (`tools/migrate-install.ps1`). `-Only` names are now `server` and `control`.
* **Band profiles:** a profile can have a frequency range (`band = 3.5-3.8`);
  tuning the program into it loads the profile by itself while the panel is in
  control (`profile_band`, `profile_bands`, `band_auto`, `band_profile`).
* **Two receivers** (`dsp_mode=dual`): channel 1 (HF1/VHF) and channel 2
  (HF2) each with its own frequency, ATT, supply and direction, as two streams:
  SoapySDR channels 0 and 1 (SDRangel), or `rsr200_server`'s second port
  (`port2`, default main port + 1). The panel's HF1+2 tab shows CH1 and CH2
  side by side with a level meter each.
* **LAN** connection: `lan=<ip>[:port]` uses the RSR200's TCP port 55557
  instead of USB, in the driver, `rsr200_server` and the SDR++ module ("RSR200
  over LAN" in its device list). The panel switches between USB and LAN while
  the program runs (Receiver > Settings > Connection, key `lan`) and saves the
  choice. Tested against a simulated RSR200 only.
* **IQ recording** in `rsr200_server`: 16-bit WAV with HDSDR-style names, by
  hand or scheduled (start time and length), channel 1, 2 or both; panel
  Receiver > Record and a REC chip in the head (`record*` keys).
* **Warnings** in the panel: the head turns amber, then red, when the receiver
  gets warm or hot (65 / 75 °C, adjustable), and amber when GPS control is on
  but the GPS correction is missing. **Update check:** the panel asks GitHub
  once a day for a newer release and shows "X.Y.Z available" with a link; it
  never downloads or installs anything (can be turned off).

* **Control panel** (`panel/index.html`): a window or a strip next to the
  program for antenna, supply, RLA4 direction, ATT, the five combining modes
  with plain explanations, diversity mixing (drag pad, level meter, Find
  null / peak), and a Receiver tab (status and log, settings, profiles,
  diagnostics). Built into the driver and `rsr200_server` (served at
  http://127.0.0.1:55590/), stay on top with the pin button (Chrome/Edge),
  launchers `rsr200-control.cmd` and `rsr200-control.sh`. The profile selection
  sits at the bottom; the window follows its content's height.
* **Panel app** `rsr200_control` (`tools/rsr200_control`): the panel in a window of
  its own, without a browser (WebView2 on Windows, WebKitGTK on Linux), with
  real stay on top, remembered position, and a desktop shortcut from
  `build-rsr200-control.ps1` / `build-all` (step `panel`).
* The **SoapySDR driver** opens the control port too, with profiles from the
  settings file it read, and passes its log to the panel. New first setting
  `control` (This program / External panel): with External panel the
  program's antenna, ATT, direction and diversity values are ignored and the
  panel's apply.
* The **SDR++ module** opens the control port too while the source runs, with
  a new **Control** choice in its menu (This program / External panel). With
  External panel the menu follows the panel and keeps its values for the next
  start.
* `rsr200_server.exe` and `rsr200_control.exe` have an antenna icon.
* `rsr200_server` is a hub: next to the rtl_tcp client, any number of control
  tools connect to its **control port** (127.0.0.1:55590) and change antenna,
  antenna power, RLA4 direction, diversity, ATT and VHF preamp while the stream
  runs. Text lines over TCP for scripts; HTTP on the same port serves the
  control panel (`panel_dir=`) or a built-in page, and a WebSocket at `/ws`
  carries the same lines. Protocol: `docs/control-protocol.md`; the code
  (`src/ControlServer.cpp`) is shared with the driver.
  New settings: `control_port`, `control_address`, `panel_dir`.
* `rsr200_server` runs on **Linux** with FTDI's D3XX for Linux (`libftd3xx.so`,
  loaded at run time): `tools/rsr200_server/build-linux.sh`, udev rule
  `60-rsr200.rules`. The SoapySDR driver uses the same USB code. Not yet tried
  on a real RSR200 under Linux.
* What the server window shows is on the control port too: `log` lines and
  keys for the client, requested and actual rate, resampling, ADC clock,
  decimation, bits, channels, ATT, packets (with `packets_reset`), GPS lock,
  driver version. The built-in page shows them in a status table and a log.
* Profiles in `rsr200.conf`: `[profile NAME]` sections, `profile = NAME` in a
  program's section loads one at start (after the common lines, before the
  program's own lines). The control port lists, loads, saves, renames and
  deletes them (`profiles`, `profile`, `profile_dirty`, `profile_startup`,
  `profile_save`, `profile_rename`, `profile_delete`); saving rewrites only
  that section. In `rsr200_server` now; the driver gets it with its control port.
  A program's own section now always wins over `[*]` lines, wherever they are.
* New sensors `level` (power of the delivered I/Q in dBFS), `packets`,
  `gps_locked`, `decimation`, `channels`; new setting `auto_att_hold` (µs).
* Writable over the control port too: `adc_clock`, `auto_clock`,
  `gps_control`, `bits`, `iq_swap`.
* Once a control tool picks the input or diversity, `rsr200_server` no longer
  switches HF1/VHF by frequency (`auto_input=true` turns that back on).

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
