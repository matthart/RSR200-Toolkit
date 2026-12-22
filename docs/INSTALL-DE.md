# RSR200-Toolkit – Installation unter Linux und macOS (ARM64)

**Entwicklungsstand:** Portierungskandidat auf Basis des Upstream-Commits
`caca1df99496f4457450ac40139ea5c88c72493b` (Version 1.2.0).
Linux x86_64 wurde lokal mit Simulatoren geprüft. ARM64, macOS und Windows
müssen noch auf ihren Zielsystemen gebaut und getestet werden. Details stehen
im [Prüfbericht](PORTING-REPORT-DE.md).

## 1. Voraussetzungen

- Reuter RSR200/RSR200(B), USB 3.0 oder LAN (TCP).
- Native Architektur: Linux x86_64 oder aarch64; macOS arm64 (Apple Silicon).
- C++14-Compiler, CMake >= 3.15 (für den kombinierten Build), SoapySDR.
- D3XX von FTDI nur für USB. LAN benötigt keine Herstellerbibliothek.
- SDR-Anwendung mit der **gleichen SoapySDR-ABI und Architektur** wie das
  Modul. Ein Modul für ABI 0.8 funktioniert nicht mit einer Runtime 0.9.
  Ein ARM64-Modul funktioniert nicht in einer x86_64-App unter Rosetta.

Alle Kommandos ab dem entpackten Projektordner ausführen. Die ZIP-Datei enthält
den kompletten Quellcode, aber keine proprietären FTDI-Bibliotheken.

### Linux (Ubuntu 24.04/Debian, x86_64 oder ARM64)

```sh
sudo apt update
sudo apt install build-essential cmake pkg-config libsoapysdr-dev soapysdr-tools
uname -m
./scripts/build-unix.sh
```

Der native Build-Ordner ist `build-Linux-x86_64` bzw. `build-Linux-aarch64`.
Die Tests laufen automatisch. Für optionale native Linux-Control-App:

```sh
sudo apt install libgtk-3-dev libwebkit2gtk-4.1-dev
cmake -S tools/rsr200_control -B build-panel
cmake --build build-panel --parallel
```

### macOS (Apple Silicon)

Xcode Command Line Tools und nativen [Homebrew](https://brew.sh/) installieren.
Kein Rosetta-Terminal verwenden.

```sh
xcode-select --install
uname -m                           # arm64
brew --prefix                      # üblicherweise /opt/homebrew
brew install cmake soapysdr
./scripts/build-unix.sh
```

Der Build-Ordner ist `build-Darwin-arm64`. Der Browser dient als Control Panel
(siehe Abschnitt 4); die native GTK-Control-App ist nicht für macOS portiert.

### Manuell / abweichende SoapySDR-Installation

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DRSR200_BUILD_TESTS=ON -DRSR200_BUILD_SERVER=ON \
  -DCMAKE_PREFIX_PATH=/pfad/zur/soapysdr-installation
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Auf Apple Silicon zusätzlich `-DCMAKE_OSX_ARCHITECTURES=arm64` setzen.
Für den reinen Server ohne SoapySDR genügt:
```sh
cmake -S tools/rsr200_server -B build-tcp
cmake --build build-tcp --parallel
```

## 2. Modul installieren und prüfen

Bevorzugt zunächst ohne Systeminstallation testen. Ersetze den Build-Ordner:

```sh
B=build-Darwin-arm64   # oder build-Linux-x86_64 / build-Linux-aarch64
mkdir -p "$B/plugin"
cp "$B"/librsr200Support.so "$B/plugin/"
export SOAPY_SDR_PLUGIN_PATH="$PWD/$B/plugin"
SoapySDRUtil --info
```

`Available factories` muss `rsr200` enthalten. Mit `file "$B"/librsr200Support.so`
und `file "$B"/tools/rsr200_server/rsr200_server` die Architektur prüfen.
Unter macOS zusätzlich `otool -L "$B"/librsr200Support.so` verwenden. Das
Soapy-Modul trägt durch CMake auch unter macOS üblicherweise die Endung .so.

Für eine dauerhafte Installation unter Linux bei entsprechendem Systempräfix:
```sh
sudo cmake --install "$B"
```
Unter macOS ohne sudo, da das Skript Homebrew als Installationspräfix setzt:
```sh
cmake --install "$B"
```

Danach `unset SOAPY_SDR_PLUGIN_PATH` und erneut `SoapySDRUtil --info`.
Falls das Modul nicht in einem Suchpfad angezeigt wird, den tatsächlichen
Installationsordner `.../SoapySDR/modules0.8` bzw. `modules0.9` mit
`SOAPY_SDR_PLUGIN_PATH` für die jeweilige App setzen. Nicht eine globale Variable
für inkompatible SDR-Anwendungen einrichten. Die Server-Binary liegt im
Installationspräfix unter `bin/rsr200_server`.

## 3. LAN – zuerst ausprobieren

RSR200 und Computer in dasselbe lokale Netz bringen. Die Empfänger-IP
überprüfen (DHCP oder die im Gerät konfigurierte Adresse; Beispiel 192.168.1.10).
Nur eine Anwendung darf gleichzeitig den RSR200 verwenden. Andere
SDR-Anwendungen vorher schließen.

```sh
SoapySDRUtil --find="driver=rsr200,lan=192.168.1.10,config=none"
SoapySDRUtil --probe="driver=rsr200,lan=192.168.1.10,config=none"
SoapySDRUtil --args="driver=rsr200,lan=192.168.1.10,config=none" --rate=1.953125e6 --direction=RX
```

`--find` gibt den konfigurierten LAN-Eintrag lediglich zurück, ohne eine
Verbindung aufzubauen. Erst `--probe` und Streaming prüfen die echte Verbindung.
Der Standardport ist 55557; abweichend: `lan=192.168.1.10:55557`.
Die ursprüngliche Implementierung unterstützt TCP, nicht UDP.

## 4. rtl_tcp und Control Panel

```sh
"$B"/tools/rsr200_server/rsr200_server -a 127.0.0.1 -p 1234 lan=192.168.1.10 config=none
```

Im Client (z. B. welle.io) rtl_tcp wählen, Host 127.0.0.1, Port 1234.
Für den zweiten Empfänger ist standardmäßig Port 1235 vorgesehen (siehe
Upstream-README zum Zwei-Kanal-Betrieb). Control Panel:
[http://127.0.0.1:55590/](http://127.0.0.1:55590/), alternativ
`sh panel/rsr200-control.sh`. Der Server hat kein Authentifizierungs- oder
TLS-System; daher nicht ins Internet exponieren. Standardmäßig bleibt der
Steuerport lokal. Bei USB das Argument `lan=...` weglassen.

## 5. USB: FTDI D3XX installieren

1. Von [FTDI D3XX Drivers](https://ftdichip.com/drivers/d3xx-drivers/) das
   D3XX-Paket für das **jeweilige Betriebssystem und die native Architektur**
   herunterladen (FT600/FT601, nicht D2XX/VCP). Das aktuelle Herstellerpaket
   ist separat zu installieren; keine FTDI-Bibliotheken sind Bestandteil
   dieser Portierung.
2. Herstelleranleitung befolgen. Unter Linux kann nach Installation in
   `/usr/local/lib` ein `sudo ldconfig` nötig sein. Unter Linux
   die vorhandenen udev-Regeln installieren, sofern die von FTDI gelieferten
   Regeln nicht schon greifen:
   ```sh
   sudo install -m 644 tools/rsr200_server/60-rsr200.rules /etc/udev/rules.d/
   sudo udevadm control --reload-rules
   lsusb
   ```
   Empfänger danach neu anschließen. Für einen Headless-Rechner ohne aktive
   logind-Sitzung ggf. eine geeignete Gruppenregel einrichten; nicht als root
   betreiben. Unter macOS USB-Zubehör ggf. in den Systemeinstellungen zulassen,
   falls das System danach fragt. Keine Schutzmechanismen deaktivieren.
3. Datei prüfen: unter Linux `file /pfad/libftd3xx.so`, unter macOS
   `file /pfad/libftd3xx.dylib` und `otool -L /pfad/libftd3xx.dylib`.
   Die Datei muss ELF x86-64/AArch64 bzw. Mach-O arm64 oder universal sein.
4. Über einen absoluten Pfad testen (Beispiel macOS, unter Linux .so einsetzen):
   ```sh
   LIB=/absoluter/pfad/libftd3xx.dylib
   "$B"/rsr200_d3xx_probe "$LIB"  # lädt und enumeriert ohne Streaming
   SOAPY_SDR_LOG_LEVEL=DEBUG SoapySDRUtil --find="driver=rsr200,ftdi_dll=$LIB,config=none"
   SoapySDRUtil --probe="driver=rsr200,ftdi_dll=$LIB,config=none"
   "$B"/tools/rsr200_server/rsr200_server -a 127.0.0.1 -p 1234 "ftdi_dll=$LIB" config=none
   ```
   Die historische Argumentbezeichnung `ftdi_dll` gilt auch für .so/.dylib.
   Ohne expliziten Pfad versucht der Loader native Bibliotheksnamen, den
   Programmordner und übliche Bibliothekspfade. Ein signierter, gehärteter
   Host kann eine fremde dylib ablehnen; dann das autorisierte Installations-
   oder Signierverfahren des Anwendungsherstellers nutzen.

### Optional: SDK-ABI-Prüfung vor USB-Nutzung

Den unveränderten offiziellen Unix-Header des **konkreten FTDI-Pakets**
(zusammen mit seinen weiteren Headern) lokal entpacken und bauen:

```sh
cmake -S . -B "$B" -DRSR200_D3XX_HEADER=/absoluter/pfad/ftd3xx.h
cmake --build "$B" --target check_d3xx_abi
```

Kein Hersteller-Header wird eingebettet oder verlinkt; der Prüfer vergleicht
in C++ Größen, Feldpositionen und Funktionssignaturen. Bei einer Abweichung
USB nicht verwenden, sondern zunächst die Definitionen prüfen. Ein
erfolgreicher Headercheck ersetzt keinen Hardwaretest.

## 6. Einstellungen dauerhaft speichern

```sh
mkdir -p "${XDG_CONFIG_HOME:-$HOME/.config}/SoapyRSR200"
cp -n rsr200.conf.example "${XDG_CONFIG_HOME:-$HOME/.config}/SoapyRSR200/rsr200.conf"
```

Die Datei ist sowohl unter Linux als auch macOS bewusst XDG-kompatibel.
Alternativ `RSR200_CONFIG=/absoluter/pfad/rsr200.conf` setzen.
`lan=192.168.1.10` bzw. `ftdi_dll=/absoluter/pfad/...` in den passenden
Abschnitt eintragen. `config=none` ignoriert die Datei für isolierte Tests.

## 7. Git-Patch und CI

Patch in einem frischen Klon auf dem angegebenen Basiscommit anwenden:
```sh
git clone https://github.com/r0tw4n9/RSR200-Toolkit.git
cd RSR200-Toolkit
git checkout caca1df99496f4457450ac40139ea5c88c72493b
git switch -c portability
git apply --check /pfad/RSR200-Toolkit-portability.patch
git apply /pfad/RSR200-Toolkit-portability.patch
```

Die CI-Matrix ist für einen eigenen Fork oder ein eigenes Repository vorgesehen.
Sie baut nativ, führt CTest aus, prüft die Soapy-Registrierung und lädt
plattformbezogene tar.gz-Artefakte hoch. Keine proprietären Dateien enthalten.
Die CI wurde hier nicht ausgelöst. Artefakte sind an Runner-OS, Architektur,
Soapy-ABI und ggf. libc gekoppelt; für andere Distributionen lokal bauen.
