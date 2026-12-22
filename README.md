# SoapyRSR200: SoapySDR and rtl_tcp driver for Reuter RSR200 (OnAir-SDR, SDRangel, FoxSDR, Welle.io and SDR++)

A [SoapySDR](https://github.com/pothosware/SoapySDR) driver module for the
Reuter RSR200(B) direct-sampling receiver, so that SoapySDR programs such as
[OnAir](https://on-air.dev), SDRangel and [FoxSDR](https://github.com/wonderingStars/foxsdr)
can use it. It talks to the receiver over **USB**
through FTDI's own D3XX library, the one Reuter's ExtIO DLL uses. It does not
use the ExtIO DLL.

It also contains a native module for [SDR++](https://www.sdrpp.org) and an
[rtl_tcp server](#rtl_tcp-server-for-eg-welleio) for programs such as
[welle.io](https://www.welle.io), which share the receiver code with the
SoapySDR driver, and an external [control panel](#control-panel) that sets
antenna, RLA4 direction, ATT and diversity while a program streams.

<p align="center"><img src="docs/images/panel-hf1-rla4.png" width="300" alt="RSR200 control panel: HF1 with RLA4 direction picker"> <img src="docs/images/panel-diversity.png" width="300" alt="RSR200 control panel: diversity mixing with drag pad and level meter"></p>

> **AI notice.** This software was created with the help of AI: the code, the
> build scripts and this documentation were written largely by
> [Claude](https://claude.ai) (Anthropic's AI model), working with the maintainer.
> The maintainer directed the work, reviewed it and tested it on a real RSR200.
> AI-written code can contain mistakes that tests and a partial hardware test did
> not catch, so check that it behaves as you expect with your receiver and
> antennas. Like all of this project, it comes without any warranty (see the
> [License](#license)).

It was written from Reuter's protocol description *Datenprotokolle RSR200*,
issue 0.52, for **firmware 2.25**. Its automatic tests run against a simulated
RSR200.

**Version 1.2.0** (see [CHANGELOG.md](CHANGELOG.md)). The driver reports its
version as `driver_version` in the hardware info (`SoapySDRUtil --probe`) and
in the log line when the receiver opens.

### Tested with

It was tested on Windows with a real Reuter RSR200 (firmware 2.25) and a
Reuter RLA4 loop antenna in these programs:

| Program | Version |
|---|---|
| OnAir-SDR | 5.2 |
| SDRangel | 8.3.0 |
| SDR++ | 1.3.2 |
| FoxSDR | 0.99.120 |
| welle.io (through the rtl_tcp server) | 2.7 |

That test was partial: receiving on HF1 and VHF, the antenna power, the RLA4
and the settings were tried; HF2, diversity and every sample rate were not.
Please open an issue if something does not work with your receiver.

## Download

Ready-built files for Windows x64 are on the
[Releases](https://github.com/r0tw4n9/SoapyRSR200/releases) page:

| File | For | Copy to |
|---|---|---|
| `rsr200_onair.dll` | OnAir-SDR (SoapySDR 0.8, MinGW) | `<OnAir folder>\lib\SoapySDR\modules0.8` |
| `rsr200_sdrangel.dll` | SDRangel (SoapySDR 0.8-3, MSVC) | `<SDRangel folder>\lib\SoapySDR\modules0.8-3` |
| `rsr200_foxsdr.dll` | FoxSDR (MSVC, FoxSDR's SoapySDR ABI) | a folder that FoxSDR gets in `SOAPY_SDR_PLUGIN_PATH` from a starter, see [FoxSDR](#foxsdr) |
| `rsr200_sdrpp.dll` | SDR++ | `<SDR++ folder>\modules`, then add it in SDR++ (see below) |
| `rsr200_control.exe` | the [control panel](#control-panel) app, for every program | `C:\radio\RSR200\bin` |
| `rsr200_server.exe` | welle.io and other rtl_tcp programs | `C:\radio\RSR200\bin`, see [rtl_tcp server](#rtl_tcp-server-for-eg-welleio) |
| `rsr200.conf.example` | the [settings file](#settings-file) to start from | rename to `rsr200.conf` |

All of them except `rsr200_control.exe` also need FTDI's 64-bit `FTD3XXWU.dll`, which is not included (see
[Install for OnAir](#install-for-onair), step 1). To build them yourself, see
the sections below.

## What works

| | |
|---|---|
| Inputs ("antenna") | `HF1` (default), `VHF`, `HF2` |
| Frequency | 0 - 250 MHz. The RSR200 covers 1 kHz to about 250 MHz: HF1/HF2 up to 66 MHz, VHF above (above half the ADC clock in a higher Nyquist zone) |
| Sample rates | ADC clock / 2, 4, 8, 16, 32, 64. At the default 125 MHz that is 62.5, 31.25, 15.625, 7.8125, 3.90625 and 1.953125 MSps. With the `auto_clock` setting the ADC clock moves to reach the rate asked for |
| Gain | one element `ATT`, -28 to +7 dB in 1 dB steps (the RSR200's attenuator, 0 dB = attenuator value 7). It sets the channel you listen to: channel 2 for HF2, else channel 1. `gain1`/`gain2` set each channel |
| Sample width | 24 bit up to about 33 MSps, 16 bit above it (setting `bits`) |
| Stream formats | CF32 and CS16. One RX channel, or two with `dsp_mode=dual` (two receivers: SoapySDR channels 0 and 1) |
| Connection | USB 3, or LAN with `lan=<ip>` (see [LAN](#lan)) |
| Sensors | `temperature`, `gps_correction`, `overload`, `overload1`, `overload2`, `auto_att_active`, `lost_packets`, `dropped_packets` |

Settings (in OnAir: **Radio settings**, in this order):

| Key | Shown as | Values | |
|---|---|---|---|
| `control` | Control | host / external | Who sets antenna, supply, direction, ATT and diversity: this program (default) or the [control panel](#control-panel). With `external` the program's own values for them are ignored |
| `input1` | CH1 input | hf1 / vhf | Input of channel 1 |
| `vhf_preamp` | CH1 VHF preamp | true / false | The 24 dB VHF preamplifier |
| `ant1` | CH1 antenna | off / 12v / rla4 | Control unit 1, on HF1 or VHF (whichever channel 1 uses): off, plain +12 V, or RLA4 (+12 V with direction data) |
| `rla4_dir1` | CH1 RLA4 direction | 0 - 180 (degrees) | Direction of an RLA4 on channel 1's input, in 15 degree steps in the program menus (any value works in a device string). Reaches the antenna after about 0.1 s |
| `gain1` | CH1 ATT | -28 - 7 (dB) | ATT of channel 1 |
| `input2` | CH2 input | ch1 / hf2 | Channel 2 on channel 1's signal (default) or on HF2 |
| `dsp_mode` | CH2 ADC combining | parallel / serial_lower / serial_upper / diversity / separate / dual | Par, SerL, SerU, Div of the RSR200 panel; separate = channel 2 alone; dual = [two receivers](#two-receivers) |
| `div_magnitude` | CH2 diversity magnitude | 0.000 - 8.000 | Diversity: channel 2 is multiplied by this before it is added (1.000 = unchanged) |
| `div_phase` | CH2 diversity phase | -180.00 - 180.00 (degrees) | Diversity: phase of channel 2 |
| `ant2` | CH2 antenna | off / 12v / rla4 | Control unit 2, always on HF2 |
| `rla4_dir2` | CH2 RLA4 direction | 0 - 180 (degrees) | As `rla4_dir1`, for HF2 |
| `gain2` | CH2 ATT | -28 - 7 (dB) | ATT of channel 2. While channel 2 is on channel 1's signal in Par/SerL/SerU, it follows `gain1` |
| `adc_clock` | ADC clock | 70.0 - 200.0 (MHz) | Default 125.0. It decides the Nyquist zones (see the RSR200 manual, 5.1) |
| `auto_clock` | Exact sample rates | true / false | Change the ADC clock to hit the sample rate exactly (default false) |
| `bits` | Sample width | auto / 16 / 24 | Sample width on USB |
| `auto_att` | Auto attenuator threshold | 0 - 5 | 0 = off, 1..5 = -6 .. -30 dB threshold. When on, all data is 12 dB lower |
| `auto_att_hold` | Auto attenuator hold time | µs | Default 100000; at most 2^24 ADC clocks (about 134000 µs at 125 MHz) |
| `gps_control` | GPS clock control | true / false | GPS correction of the ADC clock (default on) |
| `iq_swap` | Swap I and Q | true / false | Mirror the spectrum, only if signals appear on the wrong side |

Still accepted in device strings, but not listed: `antenna_power=true` (= `ant1=12v`,
or `ant2=12v` while receiving HF2 alone) and `div_input2` (= `input2`).

Programs that show no driver settings (FoxSDR) can take all of these from a
[settings file](#settings-file).

The SoapySDR "antenna" (HF1, VHF, HF2) is a shortcut: HF1 and VHF set `input1`
and leave CH2 alone mode; HF2 sets `input2=hf2` and `dsp_mode=separate`.

### Two receivers

With `dsp_mode=dual` each ADC is a receiver of its own: channel 1 on HF1 or
VHF, channel 2 on HF2 (or on channel 1's input with `input2=ch1`), each with
its own ATT, antenna supply, RLA4 direction and frequency. The program gets two
streams:

* **SDRangel** (and other programs that open two SoapySDR channels): a stream
  with channels 0 and 1 switches to two receivers by itself, and channel 1
  takes HF2. Each channel has its own frequency and `ATT`.
* **rsr200_server**: the second port (main port + 1, so 1235) serves channel 2
  to a second rtl_tcp program; connecting to it switches to two receivers.
* OnAir and SDR++ take one stream; they keep using the other modes.

Both channels run at the same sample rate. In the control panel, the HF1+2 tab
shows **Two receivers** (only when the program can take the second stream) with
CH1 and CH2 side by side.

### LAN

The RSR200's LAN port (TCP 55557, one client at a time) works instead of USB:
add `lan=192.168.1.10` (the RSR200's address; `lan=on` means that default
address, `lan=<ip>:<port>` another port) to the device string or to the
program's section of the [settings file](#settings-file), or pick USB or LAN
in the control panel (Receiver > Settings > Connection): it switches while the
program runs and saves `lan` in that program's section for its next start. In
SDR++ choose **RSR200 over LAN** in the device list and enter the address. No
FTDI DLL is needed for LAN. The RSR200 takes its address by DHCP during about 5 s after power
on, else it keeps its stored one (default 192.168.1.10).

Gigabit Ethernet carries about 110 MB/s, so LAN reaches 15.6 MSps with 24-bit
samples or 31 MSps with 16 bit (`bits=auto` picks 16 bit from 15.6 MSps on);
faster rates need USB. Tested against a simulated RSR200 only so far; UDP
(port 55558) is not used.

### Antenna diversity

Set `input2=hf2` and `dsp_mode=diversity`. The RSR200 then adds channel 2
(HF2) to channel 1 (HF1 or VHF) in its own hardware and sends one stream. With
`input2=ch1` the same setting makes a variable notch filter (manual 6.4). To null an interfering signal (manual 5.4.2):

1. Bring the interferer to about the same level in both channels with `gain1`
   and `gain2` (to compare, switch between parallel and "CH2 alone").
2. In diversity mode, set `div_phase` near 180 and turn it until the
   interferer is weakest, then trim `div_magnitude` around 1.000. Alternate
   between the two in small steps.

The best phase can change after a restart of the RSR200 or a change of the ADC
clock (manual 6.4).

## Control panel

A small window next to OnAir (or SDR++, SDRangel, FoxSDR, welle.io with `rsr200_server`)
for what the programs' settings lists make clumsy: antenna and supply, RLA4
direction, ATT, the five ways the two ADCs work together, and diversity mixing
with a live level meter and "Find null". A Receiver tab shows temperature,
GPS, clock, sample rate, packets and the program's log, has the other settings,
the profiles of `rsr200.conf` and diagnostics. Two layouts: a window (collapses
to one line) and a strip across the screen in three sizes.

![The control panel as a strip across the screen](docs/images/panel-strip.png)

<p align="center"><img src="docs/images/panel-receiver.png" width="300" alt="Receiver tab: temperature, GPS, clock, rates, packets and the program's log"></p>

The driver, the SDR++ module and `rsr200_server` all serve it, the same page, from memory:

1. Start the stream in the program as usual. The driver opens its control port
   (127.0.0.1:55590) with the receiver.
2. Open the panel: the **RSR200 Control** app (desktop shortcut, see below), or
   `rsr200-control.cmd` / `panel/rsr200-control.sh` (Edge, Chrome or Chromium as a
   small app window), or http://127.0.0.1:55590/ in any browser.
3. In the program's RSR200 settings set **Control** to **External panel**.
   Until then the panel shows the values but its buttons are greyed out, and
   its banner says who is in control. `rsr200_server` has no controls of its own,
   so there the panel is always in control.

The pin button keeps the panel on top of all other windows, and the window
grows and shrinks with its content (switching from Diversity to Serial low makes
it shorter). That works best in the panel app; in an Edge/Chrome app window too,
and Chrome or Edge 116+ can pin a browser tab's panel as a small window. Firefox
shows the panel but cannot pin it. The panel reconnects by itself when the
program restarts the stream, and the app waits for the receiver if it starts
first.

**The panel app** (`tools/rsr200_control`, `rsr200_control.exe` on Windows) is a
small window without browser frame that shows the same page through the
system's web view: WebView2 on Windows 10/11 (built in), WebKitGTK on Linux.
It remembers where its window was. Build it on Windows with
`tools\rsr200_control\build-rsr200-control.ps1 -Install C:\radio\RSR200\bin`
(Visual Studio Build Tools, CMake; it also puts an "RSR200 Control" shortcut on
the desktop), or with `build-all` (step `panel`). On Linux:
`sudo apt install libgtk-3-dev libwebkit2gtk-4.1-dev`, then
`cmake -S tools/rsr200_control -B build-panel && cmake --build build-panel`.
`rsr200_control <port>` for another port. On Wayland the compositor decides
whether a window may stay on top.

Device arguments or settings file keys: `control=external` (start with the
panel in control), `control_port=<port>` (default 55590, `off` = no control
port), `control_address=<address>` (default 127.0.0.1; `0.0.0.0` lets other
computers in, without a password), `panel_dir=<folder>` (serve the panel from
files instead, for trying changes). Only one program can hold the port: a
second receiver or program runs without it and says so in its log.

The panel's source is `panel/index.html` (one file, no external files); the
protocol, for scripts and other tools, is in `docs/control-protocol.md`.

Not done yet: LAN (TCP/UDP), both channels as two streams at once, control data
for RFA2 and RAP1/RAP2 (only off, +12 V and RLA4 are offered), firmware update.
Use Reuter's own software for a firmware update.

Release 1.0.0 named the files `librsr200Support.dll` (OnAir), `rsr200Support.dll`
(SDRangel) and `rsr200_source.dll` (SDR++). Delete the old file when you install
the new one: two copies of the driver in one folder register it twice.

## Build all at once

`build-all.cmd` builds the driver for every program you use and installs it
there, one program after the other, and prints a summary at the end:

1. Install what the single builds need: MSYS2 for OnAir (see [Build](#build)),
   Visual Studio 2022 Build Tools with the C++ workload, CMake and Git for the
   others, vcpkg and PothosSDR for SDR++ (see [SDR++](#sdr)).
2. Close the programs, since Windows cannot replace a DLL that is in use.
3. Double-click `build-all.cmd`. On the first run it creates `build-all.json`
   from `build-all.example.json` and stops. Enter your folders there:

   ```json
   {
       "Root": "C:\\radio\\RSR200",
       "OnAir": "C:\\radio\\OnAir",
       "Msys2": "C:\\msys64",
       "SDRangel": "C:\\radio\\SDRangel",
       "FoxSDR": "C:\\radio\\FoxSDR",
       "SDRpp": "C:\\radio\\sdrpp_windows_x64",
       "Vcpkg": "C:\\vcpkg",
       "SdrppRef": "master",
       "WelleIo": "C:\\radio\\welle.io"
   }
   ```

   Leave a program out (or empty) to skip it. Then double-click it again.

   `Root` is the RSR200's own folder, for everything that is not inside a
   program's folder:

   | Folder | What is in it |
   |---|---|
   | `C:\radio\RSR200\bin` | `FTD3XXWU.dll`, `rsr200_server.exe`, `rsr200_control.exe`, `start-welle-io.cmd`, `start-foxsdr.cmd` |
   | `C:\radio\RSR200\config` | the [settings file](#settings-file) `rsr200.conf` |
   | `C:\radio\RSR200\modules` | the FoxSDR driver, one folder per SoapySDR ABI (`0.9`) |

   The script creates `rsr200.conf` (or moves it from `%APPDATA%\SoapyRSR200`),
   writes the DLL's path into it, and sets the user environment variable
   `RSR200_CONFIG` to it.

   **Coming from the old single folder** (`"Settings": "C:\\radio\\RSR200_CONFIG"`
   in `build-all.json`): build-all moves it once by itself
   (`tools\migrate-install.ps1`). `FTD3XXWU.dll` goes to `bin`, `rsr200.conf`
   to `config` (its `[rsr200_tcp]` section becomes `[rsr200_server]`), and
   `modules0.9` to `modules\0.9`. The old `rsr200_tcp.exe`, `rsr200_panel.exe`
   and the shortcut "RSR200 panel" are removed, because they are built again
   under their new names. `build-all.json` gets `Root` instead of `Settings`,
   `FtdiDll`, `RtlTcp` and `Panel` (the old file is kept as `build-all.json.bak`).
   Run it once without `-Only`, so every starter and shortcut points to the new place.

   Before it builds anything, the script checks that `FTD3XXWU.dll` is in
   `bin` (or at `FtdiDll`, if you set that). If it does not, it stops
   and says where to download it: FTDI does not allow passing the file on, so
   you get the 64-bit `FTD3XXWU.dll` yourself from
   <https://ftdichip.com/drivers/d3xx-drivers/>.

To build only some programs: `build-all.cmd -Only onair,sdrpp` (names: onair,
sdrangel, foxsdr, sdrpp, server, control). The OnAir build runs `build-msys2.sh` in MSYS2's
UCRT64 shell by itself; you do not need to open that shell.

## Build

You need Windows 10/11, 64 bit. The module must be built with the same
toolchain as OnAir's Windows build (MSYS2 **UCRT64**) and for the same SoapySDR
ABI. OnAir brings its own **SoapySDR 0.8** (its log says "SoapySDR 0.8.0"), so
the script builds SoapySDR 0.8.1 (same ABI "0.8" and device interface) into
`deps/` and the module against it. MSYS2's own soapysdr package is 0.9 and does
**not** fit OnAir. A module built with Visual Studio or PothosSDR will not load
either.

1. Install MSYS2 from <https://www.msys2.org>.
2. Open **MSYS2 UCRT64** from the Start menu (not "MSYS2 MSYS", not "MINGW64").
3. Go to this folder and run the build script:

   ```sh
   cd /c/Users/<you>/Desktop/SoapyRSR200
   ./build-msys2.sh
   ```

   It installs git, the compiler and CMake with pacman, builds SoapySDR 0.8.1,
   builds the module, runs the tests and puts `rsr200_onair.dll` into `out/`.
   For a program that uses SoapySDR 0.9, run `SOAPY_VERSION=0.9.0 ./build-msys2.sh`.

If the folder is in a GitHub repository, `.github/workflows/windows.yml` builds
the same DLL there and offers it for download under the workflow run.

## Install for OnAir

1. **FTDI library (64 bit).** The RSR200 must already work with Reuter's
   software, with the USB driver "FTDI SuperSpeed-FIFO Bridge". OnAir is a
   64-bit program, but the `FTD3XXWU.dll` next to HDSDR belongs to Reuter's
   32-bit ExtIO DLL and is most likely 32 bit too. Get the **x64**
   `FTD3XXWU.dll` from FTDI's D3XX driver page
   (<https://ftdichip.com/drivers/d3xx-drivers/>) and copy it next to
   `OnAir.exe`. With the old driver ("FTDI FT601 USB 3.0 Bridge Device"), use the
   x64 `FTD3XX.dll` instead. If OnAir's log says "Windows error 193", the DLL is
   the 32-bit one.
2. **The module.** Copy `out\rsr200_onair.dll` into OnAir's own module
   folder, `<OnAir folder>\lib\SoapySDR\modules0.8` (next to
   `libremoteSupport.dll`), and start OnAir again. Setting
   `SOAPY_SDR_PLUGIN_PATH` did not work with OnAir in the first test.
3. **Close HDSDR** or anything else that uses the RSR200: only one program can
   open it.
4. In OnAir the receiver appears in the source list as **Reuter RSR200 [serial]**.
   If it does not, use the SoapySDR device string `driver=rsr200`.
5. The RSR200's own settings (inputs, antennas, RLA4 direction, ATT, ADC
   combining, ...) are in OnAir's left panel under **Radio settings**
   ("Radioeinstellungen" in German). The section is collapsed at first, so it
   is easy to miss:

   ![OnAir radio settings for the RSR200](docs/onair-radio-settings.png)

### Known OnAir bug: setting a value back to its default

OnAir 5.2 does not send a radio setting to a running receiver when it is set
back to its default value. For example, CH1 antenna `RLA4` → `Off` leaves the
antenna power on, and CH1 input `VHF` → `HF1` stays on VHF. Stop the radio and
start it again: OnAir then sends all settings. This is reported as
[adswill/OnAir-SDR#945](https://github.com/adswill/OnAir-SDR/issues/945).
SDR++ and SDRangel are not affected.

Device arguments, for a device string such as `driver=rsr200,adc_clock=120`:

| Key | |
|---|---|
| `serial` | FT601 serial number, if more than one FT60x device is attached |
| `usb_index` | open the n-th FT60x device instead |
| `ftdi_dll` | file name or full path of the FTDI DLL, e.g. `C:\RSR200\FTD3XXWU.dll` |
| `antenna` | `HF1`, `VHF` or `HF2` |
| `gain` | ATT in dB, -28 .. 7 |
| any setting above | e.g. `ant1=12v`, `vhf_preamp=true`, `adc_clock=120`; applied when the device opens |

Example for an active antenna on HF1 that needs +12 V:
`driver=rsr200,input1=hf1,ant1=12v`

Example with an RLA4 on HF1 turned to 90 degrees:
`driver=rsr200,antenna=HF1,ant1=rla4,rla4_dir1=90`

Example for diversity with an RLA4 on HF1 and a +12 V antenna on HF2:
`driver=rsr200,input1=hf1,ant1=rla4,input2=hf2,ant2=12v,dsp_mode=diversity,div_phase=180`

## Settings file

Some SoapySDR programs, FoxSDR among them, show only the antenna, gain, sample
rate and frequency, and none of the driver settings above. For them the driver
reads a plain text file each time the receiver opens:

* the file named by the device argument `config=C:\path\file.conf`
  (`config=none` turns the file off),
* else the file named by the environment variable `RSR200_CONFIG`. `build-all`
  and `tools\setup-settings.ps1 -Folder C:\radio\RSR200\config` set it to
  `<folder>\rsr200.conf`,
* else `%APPDATA%\SoapyRSR200\rsr200.conf` on Windows
  (`~/.config/SoapyRSR200/rsr200.conf` on Linux).

`rsr200.conf.example` is the file to start from: sections for FoxSDR and for
welle.io.

```ini
# RSR200 settings. Keys and values as in the settings table above.
ftdi_dll = C:\radio\RSR200\bin\FTD3XXWU.dll

[cascade]          # only in FoxSDR (cascade.exe)
ant1 = rla4
rla4_dir1 = 90
vhf_preamp = false

[welle-io]         # rsr200_server.exe section=welle-io (welle.io)
input1 = vhf

[rsr200_server]       # rsr200_server.exe without section= (other rtl_tcp programs)
input1 = hf1
```

Lines before the first `[section]` apply in every program. A `[section]` names a
program by its .exe name, with or without `.exe`, or is picked with the
argument `section=<name>` (in a device string, or on the `rsr200_server.exe` command
line) or the environment variable `RSR200_SECTION`. `[*]` starts lines for every program again. Arguments in the device string
or on the command line win over the file.

Put the settings into a program's section, for example `[cascade]` for FoxSDR. A program that shows the
settings itself (OnAir, SDRangel) does not know about values from the file, so its
menu would show something else than the receiver does. The program's own choices
of input (antenna), gain and sample rate still win over the file, because the
program sets them after the receiver has opened. To apply a changed file, close the
radio in the program and open it again. The driver logs which values it took
from the file (`RSR200: settings file ...`).

### Profiles

A profile is a named set of settings in the same file, in a section
`[profile NAME]`. A program's section picks the profile it loads at start with
`profile = NAME`:

```ini
[profile Evening DX]
ant1 = rla4
rla4_dir1 = 45
dsp_mode = diversity
input2 = hf2

[profile DAB]
input1 = vhf
vhf_preamp = true

[rsr200_server]
profile = Evening DX

[welle-io]
profile = DAB
```

Order, later wins: lines for every program, the profile, the program's own
section, the device string or command line. The control panel (and the
built-in page of the control port) lists, loads, saves, renames and deletes
profiles and picks the one loaded at start; it changes only that one section
or `profile =` line and keeps comments and everything else in the file.
Names: up to 40 characters, spaces allowed, not `# ; | [ ] =`.

**Band profiles.** A profile can have a frequency range, `band = 3.5-3.8` (MHz,
or `3500-3800 kHz`). While the panel is in control, tuning the program into
that range loads the profile by itself, once; it stays until you tune into
another profile's band (the narrowest band wins where bands overlap). In the
panel: Receiver → Profiles → **+ Band** under a profile. `band_auto = false` in a
program's section (the checkbox above the list) turns it off for that program.

```ini
[profile 80 m RLA4]
band = 3.5-3.8
ant1 = rla4
rla4_dir1 = 45
gain1 = -7
```

## FoxSDR

[FoxSDR](https://github.com/wonderingStars/foxsdr) reaches radios it has no own
driver for through SoapySDR. Its Windows build brings an MSVC `SoapySDR.dll`
from vcpkg (SoapySDR 0.9.0, ABI "0.9" at the time of writing), so it needs its
own build of the driver. FoxSDR shows no driver settings: use the
[settings file](#settings-file) for antenna power, RLA4 direction, preamp,
CH2 and the rest. The input (HF1, VHF, HF2) is FoxSDR's antenna choice, and ATT
is its gain.

### Build

Needs Visual Studio 2022 (or its Build Tools) with the C++ workload, CMake and Git,
as for SDRangel below. In PowerShell, in the `foxsdr` folder:

```powershell
powershell -ExecutionPolicy Bypass -File .\build-foxsdr-module.ps1 -FoxsdrInstall "C:\Program Files\FoxSDR" -FtdiDll "C:\RSR200\FTD3XXWU.dll"
```

It reads the ABI from FoxSDR's `SoapySDR.dll`, builds that SoapySDR version and
the driver, runs the tests, and then:

* copies `rsr200_foxsdr.dll` to `<Rsr200Root>\modules\<ABI>` (for example
  `C:\radio\RSR200\modules\0.9` with `-Rsr200Root C:\radio\RSR200`, as
  build-all does; without it to `%LOCALAPPDATA%\SoapyRSR200\modules<ABI>`),
* writes `start-foxsdr.cmd` (in `<Rsr200Root>\bin`, else next to that folder) and a desktop shortcut
  **FoxSDR (RSR200)** to it. The starter sets `SOAPY_SDR_PLUGIN_PATH` for FoxSDR
  alone and starts `foxsdr-slint.exe` (`-FoxsdrExe cascade.exe` for the older
  program). FoxSDR reads that variable to find extra modules. The starter also
  sets `RSR200_SECTION=cascade`, so the driver reads the `[cascade]` section of
  `rsr200.conf` whichever FoxSDR program loads it,
* creates `rsr200.conf` (in `-SettingsFolder`, else in `%APPDATA%\SoapyRSR200`)
  with a `[cascade]` section to fill in, if there is no settings file yet. `-FtdiDll` writes the path of the
  x64 `FTD3XXWU.dll` into it, since FoxSDR's own folder is write-protected.

The script does **not** set `SOAPY_SDR_PLUGIN_PATH` for your user: every SoapySDR
program would then load this driver, and a program with an `rsr200` driver of its
own (WavViewDX) could no longer open the receiver ("SoapySDR::Device::make() no
match"). Version 1.1.0 of the script did set it; the script now takes such entries
out of the user variable again. `-NoPluginPath` only builds.

### Use

1. Start FoxSDR with the desktop shortcut **FoxSDR (RSR200)** (or
   `start-foxsdr.cmd`). Started from its own shortcut, FoxSDR does not see the
   driver.
2. Close OnAir, SDR++, SDRangel, HDSDR or anything else using the RSR200.
3. Pick **Reuter RSR200 [serial]** in FoxSDR's source list. Choose the input
   with its antenna setting and ATT with its gain.
4. Edit `rsr200.conf` for everything else, then close and open the radio again.

## SDR++

Current SDR++ releases no longer include SoapySDR support, so the `sdrpp/`
folder has a native SDR++ source module, `rsr200_source`. It uses the same
RSR200 code as the SoapySDR driver (`src/Receiver.cpp`). It has the same
settings, in SDR++'s source menu: device, ADC clock, sample rate, sample width,
input (HF1/VHF/HF2), gain (ATT), antenna power +12 V, VHF preamp, ADC combining,
auto ATT, GPS clock control and I/Q swap, plus a status line (temperature, GPS,
overload, lost packets).

An SDR++ module must be built with Visual Studio, from the same SDR++ source as
the `sdrpp_core.dll` it loads into.

### Build

1. Install:
   * Visual Studio 2022 (Community or the free Build Tools) with **Desktop development with C++**.
     Visual Studio *Code* is a different program and does not include the C++ compiler. Quickest install:
     `winget install Microsoft.VisualStudio.2022.BuildTools --override "--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"`
   * [CMake](https://cmake.org) and [Git](https://git-scm.com)
   * [vcpkg](https://vcpkg.io): `git clone https://github.com/microsoft/vcpkg C:\vcpkg` then `C:\vcpkg\bootstrap-vcpkg.bat`
   * [PothosSDR](https://downloads.myriadrf.org/builds/PothosSDR/) into `C:\Program Files\PothosSDR` (SDR++ takes its volk library from there)
2. In PowerShell, in the `sdrpp` folder of this package:

   ```powershell
   Set-ExecutionPolicy -Scope Process Bypass
   .\build-sdrpp-module.ps1 -Vcpkg C:\vcpkg -SdrppInstall "C:\path\to\your\sdrpp"
   ```

   It installs fftw3, glfw3 and zstd with vcpkg, gets the SDR++ source, adds the
   module, builds only the SDR++ core and `rsr200_source`, and copies
   `rsr200_sdrpp.dll` into your SDR++ `modules` folder (and removes an old
   `rsr200_source.dll`). `-SdrppRef` picks the
   SDR++ version to build against (a tag or commit; default `master`, which
   matches a recent nightly).

### Use

1. Copy the 64-bit `FTD3XXWU.dll` (see "Install for OnAir", step 1) next to `sdrpp.exe`.
2. Close OnAir, HDSDR or anything else using the RSR200.
3. Start SDR++. In **Module Manager**, add an instance of type `rsr200_source`
   (name it e.g. "RSR200") and press **+**. Then pick **RSR200** as the source.
4. The menu has a CH1 block (input, VHF preamp, antenna, RLA4 direction, ATT),
   a CH2 block (input, ADC combining, antenna, RLA4 direction, ATT) and the
   receiver settings. In **Antenna diversity** the magnitude and phase controls
   appear, with buttons for fine steps (Ctrl+click on a slider to type a value).
5. For the control panel set **Control** to **External panel**. The module opens
   the control port (http://127.0.0.1:55590/) while the source runs, and the menu
   shows the address. With External panel the menu's CH1, CH2 and receiver
   controls are greyed out and follow what the panel sets; SDR++ keeps those
   values for the next start. ADC clock, sample rate and sample width stay in
   SDR++'s menu. `"controlPort": 0` in `rsr200_config.json` turns the port off.

If SDR++ crashes when it loads the module, the module was built from a different
SDR++ version than the one you run: build again with `-SdrppRef` set to your
version, or run the `sdrpp.exe` from `sdrpp\work\build\Release` together with it.

## SDRangel

SDRangel uses SoapySDR drivers, but its Windows build brings its own
`SoapySDR.dll`, built with Visual Studio. Current builds use SoapySDR commit
`1667b4e` (ABI "0.8-3"), so drivers go in `lib\SoapySDR\modules0.8-3`. The
`modules0.7` folder that the installer creates is a leftover and is not used.
The driver must be built the same way, so it is a different DLL from the OnAir one.

### Build

You need Visual Studio 2022 or its Build Tools with the C++ workload (see "SDR++"
above), CMake and Git. In PowerShell, in the `sdrangel` folder of this package:

```powershell
powershell -ExecutionPolicy Bypass -File .\build-sdrangel-module.ps1 -SdrangelInstall "C:\Program Files\SDRangel"
```

It reads the ABI from SDRangel's own `SoapySDR.dll`, builds the matching SoapySDR
with Visual Studio, then the driver and its tests, and copies `rsr200_sdrangel.dll`
into `lib\SoapySDR\modules<ABI>` (creating that folder). Writing to
`C:\Program Files` needs an administrator PowerShell; otherwise copy
`sdrangel\out\rsr200_sdrangel.dll` there yourself. To force a version, pass
`-SoapyRef` with a SoapySDR tag or commit.

### Use

1. Copy the 64-bit `FTD3XXWU.dll` (see "Install for OnAir", step 1) next to `sdrangel.exe`.
2. Close OnAir, SDR++, HDSDR or anything else using the RSR200.
3. Start SDRangel with the `--soapy` option, for example a shortcut to
   `sdrangel.exe --soapy`. Without it SDRangel does not scan SoapySDR devices at all.
4. In SDRangel, add an Rx device and pick **SoapySDR ... Reuter RSR200**. The input
   (antenna), ATT gain, sample rate and the settings (inputs, antennas, VHF preamp,
   ADC clock, ...) are in the SoapySDR device panel.

## rtl_tcp server (for e.g. welle.io)

[welle.io](https://www.welle.io) (a DAB/DAB+ receiver) has no SoapySDR in its
Windows build; it takes RTL-SDR, Airspy and **rtl_tcp**. `rsr200_server.exe` serves
the RSR200 as an rtl_tcp server, so welle.io (or any other rtl_tcp client) can use it
as it is.

**Range:** DAB Band III is 174 - 240 MHz, within the RSR200's range of about
250 MHz on the VHF input. With the ADC clock of 131.1 MHz for 2.048 MSps, these
frequencies lie in the 3rd and 4th Nyquist zone; the driver handles that.

**The RSR200's own parameters: through the control port.** The rtl_tcp
protocol only knows frequency, sample rate and the gain of an RTL-SDR dongle, so
the rtl_tcp program itself cannot set the antenna, antenna power, RLA4
direction, VHF preamp, ADC combining or diversity (its gain is only mapped onto
the ATT roughly, see below). `rsr200_server` is therefore a **hub**: it holds the
USB connection, serves the I/Q stream to the rtl_tcp program, and opens a
**control port** next to it (127.0.0.1:55590) where any number of control tools
connect at the same time and change these settings while the stream runs:

* the RSR200 control panel, or any browser: open <http://127.0.0.1:55590/>
  (without the panel installed, a small built-in page with antenna, RLA4
  direction and diversity controls);
* scripts, over a plain TCP text protocol (`ncat 127.0.0.1 55590`, then
  `set antenna=HF2`).

The protocol is in [docs/control-protocol.md](docs/control-protocol.md); the
driver's control port inside OnAir speaks the same one. The start values still
come from the [settings file](#settings-file) (a section per program) and the
command line.

What it does:

* It listens on 127.0.0.1:1234 (`-a 0.0.0.0` for other computers, `-p` for
  another port) and announces itself as an R820T dongle with 29 gains.
* The client's gain 0 - 49.6 dB sets the ATT, -28 .. +7 dB. On top of that,
  a slow digital gain keeps the 8-bit stream at a good level
  (`digital_gain=<dB>` fixes it instead).
* Frequencies from 66 MHz use the VHF input, lower ones HF1 (`input1=...` on the
  command line fixes the input). The bias tee command switches +12 V on the input
  in use.
* The ADC clock can only be set in 0.1 MHz steps, so 2.048 MSps comes out as
  2.04844 MSps (131.1 MHz / 64). `rsr200_server` resamples to the exact rate the
  client asks for.
* Further settings as `key=value` on the command line (as in the device string,
  e.g. `vhf_preamp=true`, `ftdi_dll=C:\RSR200\FTD3XXWU.dll`), or in the
  [settings file](#settings-file). Without `input1` the input follows the
  frequency (HF1 below 66 MHz, else VHF), until a control tool picks an input
  or diversity (`auto_input=true` on the control port switches it back on).
* `port2=<port>`: the second port for channel 2 of [two receivers](#two-receivers)
  (default: main port + 1, `off` = none). A client there switches the RSR200
  to `dsp_mode=dual`; the main port then carries channel 1. Both run at the
  main client's rate (the second one is resampled to its own rate if it asks
  for another).
* **IQ recording** of what the RSR200 delivers (before resampling and the 8-bit
  conversion) as 16-bit stereo WAV at the receiver's rate, named like HDSDR's
  files (`RSR200_20261218_064500Z_7074kHz_RF.wav`, channel 2
  `RSR200-CH2_...`), so HDSDR, SDR# and others read the frequency. Start and
  stop it in the panel (Receiver > Record) or schedule it: `record_start=HH:MM`
  or `YYYY-MM-DD HH:MM` (local time) and `record_minutes=<n>`. Files go to
  `record_dir` (default `C:\radio\RSR200\recordings`, next to `config`); a
  new file starts at 2 GiB and when the frequency or rate changes. With
  nothing connected, a scheduled recording starts the receiver itself.
  `record_channels=1|2|both`.
* Control port: `control_port=<port>` (default 55590, `off` = none),
  `control_address=<address>` (default 127.0.0.1; `0.0.0.0` lets other
  computers in, without a password), `panel_dir=<folder>` with the panel's web
  files.

### One section per rtl_tcp program

`rsr200_server.exe` reads the section named by `section=<name>`, or `[rsr200_server]`
without it. So every rtl_tcp program can have settings of its own, for example
welle.io always on VHF and a shortwave program on HF1 with the RLA4:

```ini
[welle-io]
input1 = vhf
vhf_preamp = true

[shortwave]
input1 = hf1
ant1 = rla4
rla4_dir1 = 90
```

```bat
rsr200_server.exe section=welle-io
rsr200_server.exe section=shortwave -p 1235
```

Only one program can use the RSR200 at a time, so run one server at a time. A
different port per section (`-p`) just makes it easy to see in each program which
one it is meant for. `start-welle-io.cmd` starts the server with
`section=welle-io`, and `build-all` puts a `[welle-io]` section with
`input1 = vhf` into `rsr200.conf`. A file from an earlier version that had these
lines under `[rsr200_server]` is changed to `[welle-io]`.

### Build

With Visual Studio 2022 (Build Tools) and CMake; it needs no SoapySDR or vcpkg.
In PowerShell, in `tools\rsr200_server`:

```powershell
powershell -ExecutionPolicy Bypass -File .\build-rsr200-server.ps1 -Install C:\radio\RSR200\bin -FtdiDll C:\radio\RSR200\bin\FTD3XXWU.dll -WelleIo C:\radio\welle.io
```

It builds `rsr200_server.exe` (no Visual C++ runtime needed) and copies it with
`FTD3XXWU.dll` into the `-Install` folder (build-all uses `C:\radio\RSR200\bin`,
where `FTD3XXWU.dll` already is). With `-WelleIo` it also writes
`start-welle-io.cmd` there, which starts the server in its own window and then
welle.io. `build-all.cmd` does the same (step `server`) with `WelleIo` set.

### Build on Linux and macOS

For native Linux x86_64, Linux ARM64 and Apple Silicon macOS builds of the SoapySDR module and rtl_tcp server, see [German installation guide](docs/INSTALL-DE.md) and [porting report](docs/PORTING-REPORT-DE.md).

#### Existing standalone Linux build

`rsr200_server` runs on Linux too, with FTDI's **D3XX for Linux** library
(`libftd3xx.so`, from ftdichip.com, *Drivers > D3XX*). It is loaded at run
time, so it is not needed for building. Needs a C++14 compiler and CMake:

```sh
tools/rsr200_server/build-linux.sh            # builds tools/rsr200_server/out/rsr200_server
sudo tools/rsr200_server/build-linux.sh --install   # also /usr/local/bin and the udev rule
```

Then, once:

1. Copy `libftd3xx.so` from FTDI's package to `/usr/local/lib` and run
   `sudo ldconfig` (or put it next to `rsr200_server`, or pass
   `ftdi_dll=/path/libftd3xx.so`).
2. The udev rule `60-rsr200.rules` (installed by `--install`) lets the logged-in
   user open the RSR200 without root. Replug the RSR200 afterwards. It covers
   FTDI's FT601 IDs (`0403:601e`, `0403:601f`); `lsusb` shows the RSR200's.
3. `rsr200_server -a 127.0.0.1 -p 1234` - the settings file is
   `~/.config/SoapyRSR200/rsr200.conf`.

### Use

1. Close the other programs that use the RSR200.
2. Run `start-welle-io.cmd` (or start `rsr200_server.exe` yourself).
3. In welle.io, once: **Settings > Hardware**, choose **rtl_tcp**, address
   `127.0.0.1`, port `1234`. Then scan or pick a channel.
4. For antenna, direction or diversity: open <http://127.0.0.1:55590/> or the
   control panel.

The server window logs the frequency, gain and sample rate the client sets, and
every change made through the control port.

## Test without OnAir

In the MSYS2 UCRT64 shell, with `FTD3XXWU.dll` in this folder or on the PATH.
Use the SoapySDRUtil that the script built (0.8.1): MSYS2's own one is 0.9 and
does not load a module built for OnAir.

```sh
export PATH="$PWD/deps/soapysdr-0.8.1/bin:$PATH" SOAPY_SDR_PLUGIN_PATH="$PWD/out"   # works for SoapySDRUtil
SoapySDRUtil --info          # must say "ABI Version: v0.8" and list rsr200
SoapySDRUtil --probe="driver=rsr200"
SoapySDRUtil --args="driver=rsr200" --rate=7.8125e6 --direction=RX
```

The last command streams and prints the rate it receives; stop it with Ctrl+C.
`--probe` lists the settings, sample rates and sensors and shows the serial
number and firmware the receiver reported.

## How it works

The RSR200 streams 4096-byte USB packets from power-on (endpoint 0x82): a
packet counter, 4080 bytes of IQ, then temperature, GPS correction, overload
flags and one embedded reply. Commands are short binary packets written to
endpoint 0x02, each with a 32-bit number, and the RSR200 answers inside the
stream. The module keeps the read queue full in a thread, matches each command
to its reply ("ping-pong", protocol 4.1), and never sends *Stream Stop* on USB,
because that would close the RSR200's transmit endpoint.

Files:

* `src/RSR200Protocol.hpp`: packet layout, commands, replies, sample layouts
* `src/Receiver.cpp`: the receiver control and IQ buffering, shared by SoapySDR and SDR++
* `src/UsbTransport.cpp`: FTDI D3XX, loaded at run time (`src/FTD3XXLoader.*`)
* `src/LanTransport.cpp`: the LAN port (TCP), its blocks handed on as USB-shaped packets
* `src/SoapyRSR200.cpp`: the SoapySDR device (a thin layer over `Receiver`)
* `sdrpp/rsr200_source/`: the SDR++ source module, `sdrpp/build-sdrpp-module.ps1` builds it
* `src/Registration.cpp`: device search and registration as `rsr200`
* `tests/test_rsr200.cpp`: tests against a simulated RSR200

## Assumptions to check on the real receiver

* The tuning frequency is sent as the RF frequency, also above half the ADC
  clock. The protocol says the generator wraps such values itself.
* HF2 is read in "Separate" mode as the second of two channels, which halves the
  highest usable rate on HF2.
* Every FT60x device whose name does not contain "Lime" is offered as an RSR200.
* The RLA4 direction is sent as the DIR slider position (0..232) in variable 3
  (HF1/VHF) or 4 (HF2), with switch bits "power on" and "control". The
  protocol manual leaves this format to the antenna's own manual; it is taken
  from Reuter's ExtIO DLL V2.25.
* Diversity magnitude and phase use channel 9 of the 0xB0 command as described
  in the protocol manual (1/8192 per step, phase 0x8000 = -180 degrees).

## License

GNU General Public License v3.0 or later, see [LICENSE](LICENSE). The SDR++
module links against SDR++, which is GPL-3.0, so GPL-3.0 is the license that
fits all parts. SoapySDR itself is under the Boost Software License, which is
compatible with it.

FTDI's D3XX library is not included and not covered by this license; the driver
loads it at run time. "Reuter", "RSR200" and "RLA4" are names of
K&M Burkhard Reuter; this project is not affiliated with them.
