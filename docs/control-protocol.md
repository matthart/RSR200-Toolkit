# RSR200 control port, protocol version 1

The control port lets external tools (the RSR200 control panel, a browser, a
script) read and change the receiver's settings while a program streams from
it. Two programs offer it, with the same protocol, so a tool works with both:

| Host | When | `host=` |
|---|---|---|
| `rsr200_tcp` (rtl_tcp server, Windows and Linux) | always on, unless `control_port=off` | `rsr200_tcp` |
| the SoapySDR driver inside OnAir, SDRangel, FoxSDR... | when the driver enables it | the program, e.g. `onair` |

Only one program can hold the RSR200 at a time, so both listen on the same
default address: **TCP 127.0.0.1:55590**. `control_port=<port>` and
`control_address=<address>` change it (`control_address=0.0.0.0` for other
computers in the network; there is no password, so only on a network you trust).

The code is `src/ControlServer.hpp/.cpp`, without SoapySDR, for both hosts.

## Two ways in, one protocol

* **Raw TCP** (telnet, netcat, Python): text lines in UTF-8, ending in `\n`
  (`\r\n` is accepted). The server waits 0.3 s for the client to speak first;
  then it sends its greeting.
* **HTTP on the same port**, for browsers and WebView windows:
  * `GET /` serves the panel page: `index.html` and its files from the folder
    given by `panel_dir=<folder>`, or a small built-in page without it.
  * `GET /ws` upgrades to a WebSocket (RFC 6455). Each text frame from the
    server holds one line, without `\n`. A frame from the client may hold one
    line or several separated by `\n`.
  * Only `Host:` names that cannot belong to another site are served:
    `localhost`, IPv4 or `[IPv6]` addresses (against DNS rebinding). A
    WebSocket with an `Origin:` header is accepted only from `http://` pages on
    such a host. Other requests get `403`.

## Lines from the server

```
RSR200 1 host=rsr200_tcp version=1.2.0     greeting, once, first line
state <key>=<value>                        a value; after the greeting all of them,
                                           later each change, to every client
ok                                         the last command worked
error <text>                               the last command failed, nothing more was done
pong                                       answer to ping
info <text>                                text for people (help)
```

After the greeting the server sends `state` for every key, without an `ok`.
From then on it polls 4 times a second (and at once after a `set`) and sends
`state` for each key whose value changed, whoever changed it: a panel, the
host program (OnAir's own dialog, an rtl_tcp client's frequency), or the
receiver itself (sensors). An empty value (`state temperature=`) means "no
valid value right now".

## Commands from the client

| Command | Answer |
|---|---|
| `get` | `state` for every key, then `ok` |
| `get <key> [<key> ...]` | `state` for each, then `ok`; `error unknown key <key>` |
| `set <key>=<value> [<key>=<value> ...]` | `ok`, or `error <key>: <reason>`. Applied in order; stops at the first error. The new values come back as `state` lines to every client. |
| `ping` | `pong` |
| `help` | `info ...`, then `ok` |
| `quit` | closes the connection |

Values contain no spaces. Unknown commands get `error unknown command ...`.

### Who is in control

`state control=external` means tools may `set`. `state control=host` means the
host program is in charge (OnAir's "Control" setting is "OnAir"): every `set`
is refused with `error control=host`, and a panel should grey out its controls
but keep showing the values. `control` itself is read-only for clients; only
the host program switches it. `rsr200_tcp` is always `external`: it has no
controls of its own.

## Keys

Writable (as in the driver's settings, see README):

| Key | Values |
|---|---|
| `antenna` | `HF1`, `VHF` (channel 1), `HF2` (channel 2 alone) |
| `input1` | `hf1`, `vhf` |
| `input2` | `ch1` (channel 1's input), `hf2` |
| `dsp_mode` | `parallel`, `serial_lower`, `serial_upper`, `diversity`, `separate` |
| `div_magnitude` | 0 .. 8, weight of channel 2 in the diversity sum |
| `div_phase` | -180 .. 180 degrees, phase of channel 2 in the sum |
| `ant1`, `ant2` | `off`, `12v`, `rla4` (antenna control of HF1/VHF, HF2) |
| `rla4_dir1`, `rla4_dir2` | 0 .. 180 degrees, RLA4 direction |
| `gain1`, `gain2` | -28 .. 7 dB, attenuator of each channel |
| `vhf_preamp` | `true`, `false` |
| `auto_att` | 0 .. 5, automatic attenuator threshold, 0 = off |

Read-only:

| Key | Meaning |
|---|---|
| `control` | `external` or `host`, see above |
| `serial`, `firmware` | e.g. `0023`, `2.25` |
| `link` | `usb` or `lan` |
| `address` | the RSR200's IP address with `link=lan`, else empty |
| `frequency`, `sample_rate` | Hz, as the host program set them |
| `level` | power of the delivered I/Q in dBFS (0 = full scale), averaged over about 64k samples; empty while nothing streams. For a noise bar and a "find the null" sweep of `div_phase`/`div_magnitude`. |
| `temperature` | °C |
| `gps_correction` | clock correction from the GPS |
| `overload`, `overload1`, `overload2` | `true` while an ADC overloads |
| `auto_att_active` | `true` while the automatic attenuator is active |

Host-specific keys, `rsr200_tcp`:

| Key | Meaning |
|---|---|
| `auto_input` | `true`: HF1 below 66 MHz, VHF above, by the client's frequency. Writable; setting `antenna`, `input1`, `input2` or `dsp_mode` sets it to `false`, so the frequency no longer moves the input away from what the panel chose. |
| `digital_gain` | `auto` or dB of the 8-bit output's digital gain. Writable. |
| `digital_gain_db` | the digital gain in use, dB |
| `client` | address of the connected rtl_tcp client, empty without one |

A tool should ignore keys it does not know: later versions add keys, and the
greeting's number goes up only for changes that break existing tools.

## Example

```
$ ncat 127.0.0.1 55590
RSR200 1 host=rsr200_tcp version=1.2.0
state address=
state ant1=off
state antenna=VHF
...
set antenna=HF1 ant1=rla4 rla4_dir1=45
ok
state ant1=rla4
state antenna=HF1
state auto_input=false
state input1=hf1
state rla4_dir1=45.0
set control=host
error control: read-only, set it in the program
```
