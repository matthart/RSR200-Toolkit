# Portierungs- und Prüfbericht – RSR200-Toolkit 1.2.0

## Ausgangspunkt und Umfang

Repository: https://github.com/r0tw4n9/RSR200-Toolkit
Basis: `caca1df99496f4457450ac40139ea5c88c72493b`; lokaler Branch
`portability`. Kein Push, kein Pull Request, keine Änderung des Upstreams.
Die GPL-3.0-Lizenz und vorhandenen Urheberhinweise bleiben erhalten.
Der Quellcode wird vollständig mitgeliefert; Änderungen betreffen den Core,
die beiden geforderten Zugangswege (SoapySDR und rtl_tcp), Tests und Builds.
Keine Herstellerbibliotheken, keine Binärdateien im ZIP.

## Architektur und Befund

| Bereich | Befund / Maßnahme |
|---|---|
| Receiver.cpp, RSR200Protocol.hpp | Protokoll und Empfängerlogik bereits portable C++14; Bytereihenfolge explizit verarbeitet. Keine Änderung der Gerätekommandos. |
| SoapyRSR200, Registration | Gemeinsames Modul, Discovery für USB und explizite LAN-Adresse. Keine Neukonzeption. |
| UsbTransport, FTD3XXLoader | Vorhandenen Windows-Overlapped-Zweig erhalten; Unix-FIFO-Zweig weiterverwendet. Native .dylib-Namen, Linux .so-Varianten und explizite Pfade; bessere Fehlerdiagnosen und Längenkontrollen. |
| ConfigFile | Gemeinsame Programmpfad-Ermittlung mit _NSGetExecutablePath auf macOS, /proc/self/exe auf Linux, GetModuleFileNameA unter Windows. XDG-Konfiguration auf Unix erhalten. |
| LanTransport, ControlServer | TCP-Socket-Fehlerbehandlung: MSG_NOSIGNAL bzw. SO_NOSIGPIPE. Kein globaler Signalhandler im Soapy-Plugin. |
| tools/rsr200_server | Vorhandener plattformübergreifender Server einschließlich Resampler und Aufnahmefunktion; optional im Root-Build. |
| Panel | Eingebettetes HTTP-/WebSocket-Panel weiterhin verfügbar; Shell-Aufruf verwendet unter macOS open. Native GTK-Control-App bleibt Linux-spezifisch; Windows unverändert. |
| SDR++ | Gemeinsame Quellen profitieren von den Änderungen; Threads/dlopen-Linking ergänzt. Native SDR++-Integration nicht kompiliert. |
| FoxSDR, SDRangel, OnAir, MSYS2 und weitere Windows-Skripte | Original erhalten, nur bestehende gemeinsam genutzte Quellen geändert. App-spezifische Builds und Windows-Binärkompatibilität nicht ausgeführt. |
| CMake, GitHub Actions | Native Unix-Matrix, optionaler SDK-Check, Mock-Tests, serverseitiger Kombinationsbuild, D3XX-Diagnoseprogramm; bestehender Windows-Workflow erhalten. |

## D3XX: API- und ABI-Abgleich

FTDI führt auf seiner [offiziellen D3XX-Downloadseite](https://ftdichip.com/drivers/d3xx-drivers/)
Linux x86_64/ARMv8 und macOS Apple Silicon auf (Treiber 1.1.8, Stand der
Downloadtabelle Juli 2026). Der Download des offiziellen SDK-Pakets selbst
war in der Umgebung mit HTTP 403 nicht möglich. Die [Windows-orientierte
AN_379](https://ftdichip.com/wp-content/uploads/2020/08/AN_379-D3xx-Programmers-Guide.pdf)
ist nicht hinreichend als Unix-Signaturreferenz; insbesondere unterscheiden
sich Positions- und Timeout-Argumente von der Windows-Overlapped-API.

Als zweite Referenz wurde das öffentliche [PyD3XX](https://pypi.org/project/PyD3XX/)
Wheel Version 1.2.0 separat geladen und technisch untersucht. Bibliotheken
werden **nicht** weitergegeben. Der Wrapper verwendet auf Linux und macOS
den FIFO-Index und Timeout in Millisekunden. Die DWARF-Informationen der
beiliegenden ELF-Bibliotheken x86_64 und AArch64 belegen:

- FT_STATUS, ULONG und DWORD: 32 Bit; UCHAR: 8 Bit.
- FT_ReadPipeEx: Handle, FIFO-ID, Datenpuffer, ULONG Länge,
  PULONG gelesene Bytes, DWORD Timeout. Der Unix-Pfad verwendet diese
  Signatur auch für FT_WritePipeEx.
- FT_DEVICE_LIST_INFO_NODE: 72 Bytes auf LP64; Flags/Type/ID/LocId
  bei Offset 0/4/8/12, SerialNumber 16, Description 32, Handle 64.
  Die Struktur wird durch statische Assertions abgesichert.
- Mach-O-Universalbibliothek im Wheel: x86_64 + arm64. Die ARM64-Symboltabelle
  enthält sämtliche sieben vom Unix-Code benötigten Exporte (FT_Create,
  FT_Close, FT_ReadPipeEx, FT_WritePipeEx, FT_AbortPipe,
  FT_CreateDeviceInfoList, FT_GetDeviceInfoList). Eine Symboltabelle beweist
  jedoch keine C-Funktionssignatur und keine Layoutkompatibilität.
- Auf Linux wurde die echte Bibliothek geladen, FT_GetLibraryVersion gab
  0x0100001b zurück; FT_CreateDeviceInfoList lieferte Status 5
  (FT_INSUFFICIENT_RESOURCES), Anzahl 0. Das ist **kein erfolgreich validierter
  Gerätezugriff**, sondern ein erfolgreicher Loader-/Versionsaufruf und ein
  gescheiterter Enumerationsversuch ohne angeschlossenen RSR200.

Die originalen Plattform-SDK-Header und das aktuelle 1.1.8-Paket konnten
nicht direkt verglichen werden. Daher ist der separate CMake-Prüfer
`check_d3xx_abi` enthalten, der beim Benutzer auf dem Zielsystem gegen
seinen Herstellerheader kompiliert und Layout, Konstanten und Funktions-
signaturen überprüft. Bei Fehler nicht mit USB fortfahren. Der Prüfer
wurde nicht gegen den echten 1.1.8-Header ausgeführt.

## Testumgebung

Linux x86_64, GCC 14.2.0, CMake 4.5.1. SoapySDR 0.8.1 und 0.9.0 aus den
offiziellen Tags separat lokal kompiliert. Keine Hardware und kein
macOS-/ARM64-/Windows-Executor verfügbar. Keine GitHub Actions ausgelöst.
Testskripte verwenden lokal simulierte Receiver und TCP-Loopback.

### Verifizierte Tests (Stand nach finalem Build)

| Test | Soapy 0.8.1 | Soapy 0.9.0 |
|---|---|---|
| CMake: Modul + rtl_tcp + D3XX-Probe | erfolgreich | erfolgreich |
| rsr200 (Protokoll, Gerätelogik, Soapy, LAN, HTTP/Steuerung, Profile) | bestanden | bestanden |
| rsr200_server (rtl_tcp, IQ-Stream, Steuerung, Resampler, Aufnahme) | bestanden | bestanden |
| d3xx_transport (fehlende Symbole, zwei Geräte, Serien-/Indexöffnung, Teilreads inkl. Timeout, Kurzschreibfehler, Stop) | bestanden | bestanden |
| d3xx_enumeration (Diagnoseprogramm mit Mock) | bestanden | bestanden |
| Gesamt | 4/4, 6,52 s | 4/4, 6,56 s |
| SoapySDRUtil --info, Registrierung, LAN-Eintrag, zwei USB-Mock-Geräte | bestanden | bestanden |

Installation in privates lokales Präfix erfolgreich: Modul im ABI-gerechten
Suchpfad und Test der Registrierung im echten SoapySDRUtil. Die Linux-Ausgaben
wurden als ELF x86-64 erkannt. YAML-Workflow syntaktisch geladen und native
Runner-Labels anhand der [GitHub-Dokumentation](https://docs.github.com/en/actions/reference/runners/github-hosted-runners)
überprüft. Shellsyntax der neuen Unix-Skripte geprüft. Die CI selbst,
die GUI-Builds und die ARM64-Zielsysteme waren nicht verfügbar.

## Abnahme auf echten Zielsystemen

Auf **jedem** der vier relevanten Ziele (Linux x64, Linux ARM64, macOS ARM64,
Windows x64) folgende Schritte durchführen und OS, Toolchain, Soapy-ABI,
Firmware, Bibliotheksversion, USB-Controller und Ergebnis notieren:

| Schritt | Erfolgskriterium |
|---|---|
| Nativer Build + CTest | Alle vorgesehenen Tests erfolgreich, korrekte Architektur. |
| SoapySDRUtil --info | rsr200 in den Factories, passender ABI-Ordner. |
| D3XX-Probe und SDK-Check (Unix) | Bibliothek lädt, ABI-Prüfer kompiliert, Seriennummer und genau die erwartete(n) Hardwareeinheit(en) erscheinen ohne root. |
| USB-Probe | Firmware, Seriennummer, Sensorwerte korrekt; keine USB-Fehler. |
| LAN-Probe | Verbindung TCP/55557, echte Version und Seriennummer; ohne D3XX. |
| RX-Stream | In CF32/CS16 zuerst niedrige Rate, dann alle vom Gerät angebotenen Raten. Frequenzvergleich mit Referenzsignal, I/Q-Polarität und Paketverluste prüfen. |
| USB-Last | 16/24 Bit, 1/2 Kanäle soweit vom Gerät unterstützt, maximal angebotene Raten; mindestens 30 min messen. Desynchronisation, Drops, CPU, Temperatur protokollieren. |
| LAN-Last | 16/24 Bit, verschiedene Blockgrößen, 1/2 Kanäle, 1-Gbit-Netz; reale Höchstleistung ermitteln. |
| Control Panel | Gain, Eingänge, Antennensteuerung, GPS, Profile; nur mit geeigneter angeschlossener Hardware Antennenversorgung aktivieren. |
| rtl_tcp | Client-Verbindung, Frequenz und Gain, 2.048 MSps, IQ-Qualität, zweiter Port und Aufnahme. |
| Fehlerfälle | Empfänger ausschalten, USB abziehen, Netzwerk trennen, Client schließen; nicht hängen oder abstürzen. Wieder öffnen. |
| Windows-Regression | Originale MSYS2-/MSVC-Builds und hardwaregestütztes Overlapped-I/O prüfen. |
| SDR-App | Laden und Streamen im Zielprogramm mit derselben ABI; bei macOS signierten Hosts ggf. Hersteller-Signieranforderungen beachten. |

## Restrisiken und Grenzen

- Der echte RSR200 ist nicht verfügbar; eine Simulator-Freigabe ersetzt keine
  Hardwareabnahme. Besonders USB-Performance, FIFO-Zuordnung, Stop-Verhalten,
  herstellerspezifische Geräteberechtigungen und tatsächlicher LAN-Durchsatz
  sind offen. Die ursprüngliche LAN-Implementierung war ebenfalls nur
  simuliert getestet.
- macOS-ARM64-Binary und Linux-ARM64-Binary wurden nicht gebaut. Die
  GitHub-Actions-Matrix dient zur ersten nativen Verifikation. Windows-Code
  und bestehender Workflow wurden erhalten, jedoch nicht auf einem Windows-
  Rechner getestet.
- Die native macOS-Control-App und App-spezifische SDR++-/SDRangel-/FoxSDR-
  Integrationen waren nicht Teil der Kernportierung. Das Browser-Panel
  und die generische Soapy-Schnittstelle sind vorgesehen.
- ABI-Check: 1.1.8-SDK-Header und macOS-ABI-Layout müssen auf dem Zielsystem
  bestätigt werden. Die Headerprüfung wird bewusst optional gehalten, damit
  LAN und Mock-Tests ohne proprietäre Abhängigkeiten möglich bleiben.
- Kein notarisiertes macOS-Installationspaket, keine Linux-DEB/RPM-Pakete.
  SoapySDR-ABI und Architektur müssen zur tatsächlich genutzten App passen.
