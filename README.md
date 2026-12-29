# Tastatur-Amiga

**NanoMig auf dem Tang Nano 20K, eingebaut in eine HP-PS/2-Tastatur, im Stil des Amiga 500.**

![Der Tastatur-Amiga](fotos/01_tastatur_aussen.jpg)

> *English summary:* A NanoMig (FPGA Amiga) on a Sipeed Tang Nano 20K plus a Raspberry Pi Pico 2 W (FPGA-Companion firmware)
> built into an old HP PS/2 keyboard. This repository adds a **PS/2 keyboard driver** (with LEDs and HP multimedia keys) and a
> **web interface** (upload/insert/eject disk images from the browser, English/German UI) to the FPGA-Companion, plus
> **TangFlash**, a Linux GUI to switch cores (Amiga, Atari ST, C64, VIC-20, C16/Plus4, Atari 2600). The PS/2 driver is part of
> the official FPGA-Companion since December 2026 ([PR #258](https://github.com/MiSTle-Dev/FPGA-Companion/pull/258),
> `-DPS2_KBD=ON`). Since 1.3.0 the Pico can be switched to BOOTSEL mode over WiFi (no button needed), TangFlash
> checks for updates itself, and an optional internal USB hub lets one cable flash both boards. Documentation is in German.

---

## Was ist das?

Ein FPGA-Amiga ([NanoMig](https://github.com/MiSTle-Dev/NanoMig)) und sein Begleit-Controller sitzen unsichtbar in einer alten HP-Tastatur.
Hinten raus gehen nur HDMI, zwei Joystickports, die USB-Maus, microSD und Strom.

Eigene Erweiterungen der [FPGA-Companion](https://github.com/MiSTle-Dev/FPGA-Companion)-Firmware:

- **PS/2-Tastatur direkt am Pico**, mit Tastatur-LEDs (Power, Festplatte, Caps) und HP-Sondertasten (Reset, OSD, Diskwechsel, Lautstärke)
- **Web-Oberfläche:** Disks im Browser hochladen, einlegen, auswerfen, Reset, mit LED-Anzeige. Pico-Update ohne BOOTSEL-Taste. Deutsch oder Englisch, je nach Browsersprache. Funktioniert mit allen Kernen.
- **TangFlash:** Kernwechsel per Klick unter Linux, ROMs bleiben dabei im Flash erhalten, Pico-Firmware per Klick aktualisieren (auch per WLAN, ohne Taster)
- **Optional:** ein USB-Hub im Gehäuse, damit Tang und Pico über **eine** Buchse geflasht werden

Der PS/2-Treiber ist seit Dezember 2026 **offiziell Teil des FPGA-Companion**
([Pull Request #258](https://github.com/MiSTle-Dev/FPGA-Companion/pull/258), Build-Option `-DPS2_KBD=ON`).

| Innenleben | Web-Oberfläche |
|---|---|
| ![Innenleben](fotos/02_innenleben.jpg) | ![Web-Oberfläche](fotos/06_weboberflaeche.png) |

---

## Download

Fertige Firmware, TangFlash-Installer und die PDF-Doku gibt es unter **[Releases](../../releases)**.

| Datei | Für |
|---|---|
| `fpga_companion_pico2w_ps2-1.3.1_web-1.3.0.uf2` | **Pico 2 W:** PS/2-Tastatur + Web-Oberfläche (empfohlen) |
| `fpga_companion_picow_ps2-1.2.0.uf2` | **Pico W:** PS/2-Tastatur, ohne Web-Oberfläche (zu wenig RAM) |
| `tangflash_install.sh` | TangFlash für Linux Mint / Ubuntu (flasht Kerne, ROMs und die Pico-Firmware) |
| `Tastatur-Amiga_Projektdokumentation.pdf` | komplette Doku mit Verdrahtungsplan |

**Windows:** Für Windows gibt es **EasyTang Flash** von FrankyByte ([franky-net.de](https://www.franky-net.de)).
Es flasht Kerne und ROMs und spielt auch diese Pico-Firmware auf.

**Pico flashen:** BOOTSEL gedrückt halten, Pico per USB anstecken und die `.uf2`-Datei auf das Laufwerk `RP2350` (Pico 2 W) bzw. `RPI-RP2` (Pico W) ziehen.
Ein Datenkabel nehmen, kein reines Ladekabel.
Ab Web-Oberfläche 1.3.0 geht es auch ohne Taste: Knopf **„Pico-Update“** in der Web-Oberfläche oder
**„Pico per WLAN in BOOTSEL“** in TangFlash (siehe unten).

### Neu in 1.3

| Version | Neu |
|---|---|
| **1.3.1** | TangFlash 1.5.0 sucht beim Start selbst nach Updates, installiert neue Versionen per Klick, meldet neuere Pico-Firmware und warnt vor einer älteren `.uf2` |
| **1.3.0** | Web-Oberfläche 1.3.0 mit Knopf „Pico-Update“ (BOOTSEL ohne Taster), TangFlash „Pico per WLAN in BOOTSEL“, optionaler USB-Hub, PDF mit Nachtrag |

**Wer schon eine ältere Version hat:**
1. TangFlash aktualisieren: `bash tangflash_install.sh` aus dem neuesten Release. Ab 1.5.0 geht das künftig von selbst.
2. Pico-Firmware **einmal per BOOTSEL-Taster** auf 1.3.0 bringen (TangFlash Reiter 3). Die alte Firmware kennt den WLAN-Befehl noch nicht.
   Ab dann geht jedes weitere Pico-Update per WLAN.
3. Der USB-Hub ist freiwillig. An der bisherigen Verdrahtung muss nichts geändert werden.

---

## Inhalt des Repositorys

| Ordner | Inhalt |
|---|---|
| [`doku/`](doku) | Projektdokumentation (PDF), interaktiver Verdrahtungsplan und Anschlussplan für den optionalen USB-Hub (HTML, im Browser öffnen, mit Abhakliste) |
| [`fotos/`](fotos) | Aufbau und Screenshots |
| [`firmware/`](firmware) | Quellcode (PS/2-Treiber, Webserver) und Gesamt-Patch für das FPGA-Companion |
| [`tangflash/`](tangflash) | TangFlash: Programm und Installer |
| [`hdf-tools/`](hdf-tools) | Python-Skripte, die HDF-Images für NanoMig vorbereiten |

---

## Hardware

- Sipeed **Tang Nano 20K** mit NanoMig 500+ bzw. NanoMig 1200 (AGA)
- Raspberry Pi **Pico 2 W** (oder Pico W, dann ohne Web-Oberfläche). Beide sind pin-kompatibel.
- 4-Kanal Pegelwandler 3,3 V ↔ 5 V für PS/2 (bidirektional, „Logic Level Converter“,
  z. B. SparkFun BOB-12009 oder Nachbau; Pins LV1–LV4 / HV1–HV4, arbeitet mit BSS138-Transistoren)
- HP-PS/2-Tastatur, der Original-Controller bleibt drin
- 2× DB9-Buchse, USB-A-Buchse, microSD-Verlängerung, HDMI
- Schottky-Diode **1N5819** zwischen 5 V und Pico-VSYS, damit der Pico auch per USB am PC hängen darf, während das System läuft

Alle Drähte (W1–W25, J1–J14) mit Pinpositionen stehen im [interaktiven Verdrahtungsplan](doku/Verdrahtungsplan_interaktiv.html) und in der PDF.

| Signal | Pico-Pin |
|---|---|
| SPI zum Tang | GP16 / GP17 / GP18 / GP19 / GP22 |
| PS/2 CLK / DATA (über Pegelwandler) | GP10 / GP11 |
| LED Power / HDD (von Tang Pin 15 / 17) | GP8 / GP9 |
| USB-Maus (PIO-USB) | GP2 / GP3 |

### Optional: eine USB-Buchse für alles

Ein kleines USB-2.0-Hub-Modul (FE1.1s, ca. 3 × 1,8 cm) im Gehäuse verbindet eine USB-C-Buchse außen mit der
USB-C-Buchse des Tang und der Micro-USB-Buchse des Pico. Mit **einem** Kabel zum PC lassen sich dann Kern, ROMs
und Pico-Firmware flashen. Im Alltag kommt an dieselbe Buchse das Netzteil.

- Die USB-C-Buchse speist auch den 5V- und GND-Stern direkt (H13, H14), W7 entfällt.
- USB-C-Breakout **mit 5,1 kΩ an CC1/CC2**, sonst liefern USB-C-Netzteile keinen Strom.
- Zwei Taster in der Gehäusewand für BOOTSEL und RESET des Pico, als Reserve. Normalerweise geht es per WLAN.
- Die USB-A-Buchse für die Maus bleibt unverändert am Pico (GP2/GP3).

Alle Drähte stehen im [USB-Hub-Anschlussplan](doku/USB-Hub_Anschlussplan.html).

---

## PS/2-Tastatur

Die Scancodes (Set 2) werden in USB-HID umgesetzt. Deshalb funktioniert die Tastatur mit allen Kernen.

| Tastatur-LED | Zeigt |
|---|---|
| Num | Power (dauerhaft an) |
| Rollen | Festplattenzugriff |
| Caps | Feststelltaste |

| HP-Sondertaste (Scancode) | Funktion |
|---|---|
| E0 42 (runder Knopf), E0 37 / 3F / 5E | Reset |
| E0 4B, E0 3A (WWW) | OSD-Menü (wie F12) |
| E0 33 / 34 / 3B / 2B | Disk 1–4 in DF0 einlegen (sucht „Disk N“ im Dateinamen, TOSEC-Stil) |
| E0 1C | OSD direkt in der Festplatten-Auswahl DH0: |
| E0 23 / 21 / 32 | Stumm / Leiser / Lauter |

Andere Tastaturen haben andere Sondertasten. Unbelegte Tasten meldet die Firmware im Telnet-Log („PS2: unmapped key: E0 xx“).
Die Tabelle `special_keys[]` in [`firmware/ps2kbd.c`](firmware/ps2kbd.c) lässt sich leicht anpassen.

---
## WLAN einrichten

Der Pico verbindet sich selbst mit dem WLAN. Dazu eine Datei **`config.ini`**
im Hauptverzeichnis der SD-Karte anlegen:

```ini
[NETWORK]
MODE=dhcp

[WIFI]
SSID=MeinWLAN
PASS=MeinPasswort
```

- `MeinWLAN` und `MeinPasswort` durch die eigenen Daten ersetzen (nur 2,4 GHz)
- SD-Karte einstecken, Tang einschalten. Nach dem Verbinden zeigt das OSD
  15 Sekunden lang die IP-Adresse an.
- Die IP findet man auch im Router (Gerät „PicoW“) oder mit TangFlash
  („Pico im WLAN“).
- Feste IP statt DHCP: `MODE=manual` und `IP=`, `MASK=`, `GW=`, `DNS=`
  eintragen (siehe [NETWORKING.md](https://github.com/MiSTle-Dev/FPGA-Companion/blob/main/NETWORKING.md)
  im FPGA-Companion).

**Hinweis:** Die Web-Oberfläche hat kein Passwort. Nur im Heimnetz nutzen und
Port 80 nicht im Router freigeben.

---



## Web-Oberfläche (Pico 2 W)

Im Browser **`http://<IP des Pico>/`** öffnen. Mit `http://` eingeben, sonst machen manche Browser `https://` daraus.

- SD-Karte durchsuchen, Ordner anlegen, löschen, herunterladen
- Hochladen per Drag & Drop, auch mehrere Dateien auf einmal
- „Einlegen in …“ bietet nur Laufwerke an, die zur Dateiendung passen
- Titel, Laufwerke und Endungen kommen vom geflashten Kern. Getestet mit NanoMig, MiSTeryNano (Atari ST), C64Nano und C16Nano.
- Beim NanoMig erscheinen nur die im OSD aktiven Laufwerke, und die Liste passt sich in Echtzeit an
- Sprache: Deutsch oder Englisch, automatisch nach Browsersprache
- **„Pico-Update“** (ab 1.3.0): schaltet den Pico in den BOOTSEL-Modus. Er erscheint dann als Laufwerk `RP2350`,
  die neue `.uf2` einfach draufkopieren. Ohne Taster und ohne Gehäuse aufzuschrauben.
- **LED-Anzeige** oben rechts (liest GP8/GP9, also die LED-Pins des Tang):
  - NanoMig: rot **Festplatte** bei Zugriff auf DH0/DH1
  - C64, C16/Plus4, VIC-20: rot **Floppy** bei 1541-Zugriff. Das hängt vom Kern ab: Er muss die
    1541-LED auf Tang-Pin 15 ausgeben. Mit C64Nano v2.9.13 bleibt sie dunkel.

**Alle vier Floppys beim NanoMig:** OSD (F12) → *Storage → Drives* auf 4 stellen → *Settings → Save settings* → Reset.

Nach einem Kernwechsel ein paar Sekunden warten, bis der Pico wieder im WLAN ist.

---

## TangFlash: Kernwechsel per Klick

```bash
bash tangflash_install.sh
```
Der Installer richtet Python/Tk, openFPGALoader, Startmenü, Schreibtisch-Symbol und die USB-Rechte für den Tang ein.

| Hauptfenster | ROMs | Pico-Firmware |
|---|---|---|
| ![TangFlash](fotos/04_tangflash_hauptfenster.png) | ![TangFlash ROMs](fotos/05_tangflash_roms.png) | ![TangFlash Pico](fotos/07_tangflash_pico.png) |

- **Reiter 1:** Computer wählen → „Neueste Version herunterladen“ (von GitHub) → „In den Tang flashen“
- **Pico im WLAN:** TangFlash sucht den Pico im Heimnetz, zeigt seine IP an und öffnet die Web-Oberfläche per Knopf (nur Pico 2 W).
- **Reiter 2:** ROMs einmalig an feste Adressen schreiben. Beim Kernwechsel bleiben sie erhalten.
- **Reiter 3 – Pico-Firmware:** Pico-Typ wählen → „Neueste Version herunterladen“ (aus diesem Repo) →
  **„Pico per WLAN in BOOTSEL“** (ab Web-Oberfläche 1.3.0). Der Pico schaltet sich selbst in den BOOTSEL-Modus,
  TangFlash wartet auf das Laufwerk und kopiert die Firmware automatisch. Nach dem Neustart findet TangFlash
  den Pico wieder im WLAN.
  Ohne WLAN oder mit älterer Firmware: Pico mit gedrückter BOOTSEL-Taste anstecken → „Auf den Pico kopieren“.
  TangFlash erkennt das Laufwerk `RP2350` bzw. `RPI-RP2` selbst und prüft, ob die Firmware zum Pico passt.
- **Updates (ab 1.5.0):** TangFlash schaut beim Start selbst nach, ob es eine neue Version gibt, und installiert sie
  auf Knopfdruck. Es meldet auch, wenn im Release eine neuere Pico-Firmware liegt als auf dem Pico läuft, und warnt
  vor dem Aufspielen einer älteren `.uf2`.

| Adresse | Inhalt |
|---|---|
| 0x000000 | Kern (max. 1 MB) |
| 0x100000 / 0x140000 | Atari ST TOS / STE TOS |
| 0x200000 / 0x20C000 | 1541 Dolphin DOS / CBM DOS (C64, VIC-20) |
| 0x400000 | Kickstart 3.1 |
| 0x700000 / 0x740000 / 0x780000 | Kickstart 1.3 bzw. 1.3-HDD-Boot / 1.3 / 3.2 |

**Schutz vor Fehlbedienung:**
- Kerne über 1 MB werden abgelehnt.
- Byte-vertauschte Kickstarts werden automatisch korrigiert.
- Falsche ROM-Größen und verschlüsselte Cloanto-ROMs werden gemeldet.

**ROMs (Kickstart, TOS, 1541-DOS) sind nicht enthalten.**

---

## Firmware selbst bauen

```bash
git clone https://github.com/MiSTle-Dev/FPGA-Companion
cd FPGA-Companion
git checkout 47ca358
git submodule update --init
git apply /pfad/zu/fpga-companion_ps2kbd_web.patch
cd src/rp2040 && mkdir build && cd build
cmake -G Ninja -DBOARD=PICO2 -DPS2_KBD=ON -DPS2_LED_PINS=ON -DHTTPD=ON ..   # Pico 2 W: PS/2 + Web
# Pico W: cmake -G Ninja -DBOARD=PICO -DPS2_KBD=ON -DPS2_LED_PINS=ON ..    (ohne Web)
ninja                                                                        # -> fpga_companion.uf2
```
Alle Erweiterungen sind Build-Optionen und standardmäßig aus (`#ifdef ENABLE_PS2_KBD` / `ENABLE_HTTPD`).
Für Pico-SDK, TinyUSB (ab 0.20) und PIO-USB gelten die Hinweise des FPGA-Companion.
Wer die Web-Oberfläche anpassen will: `httpd_page.html` ändern, `python3 mkpage.py httpd_page.html` ausführen und neu bauen.

---

## HDF-Tools

NanoMig erkennt Festplatten-Images nur mit **RDB in Block 0**. Die Skripte brauchen nur Python 3, die Quelldatei bleibt unverändert.

```bash
python3 hdf_add_rdb.py System.hdf System_rdb.hdf      # Image ohne RDB (WinUAE-Hardfile) -> RDB davor setzen
python3 img_to_hdf.py  AGS.img AGS.hdf                # RDB liegt in Block 1..15 -> nach Block 0 schieben
```
---


## Fragen und Probleme

Fragen, Fehlerberichte und Ideen bitte über **[Issues](../../issues)** stellen
(oben auf „Issues“ → „New issue“). Ich bekomme dann eine Benachrichtigung
und antworte dort, so finden auch andere die Antwort.

---

## Rechtliche Hinweise

- **Keine ROMs, keine Disk-Images:** Dieses Projekt enthält weder Kickstart, TOS oder 1541-DOS noch Spiele- oder Workbench-Images.
  Diese Dateien sind urheberrechtlich geschützt. Wer sie nutzt, muss sie selbst rechtmäßig besitzen.
- **Markennamen:** „Amiga“, „Commodore“, „Atari“, „HP“ und weitere Namen sind Marken ihrer jeweiligen Inhaber.
  Sie werden hier nur beschreibend verwendet. Dies ist ein privates, nicht-kommerzielles Hobbyprojekt ohne Verbindung zu diesen Firmen.
- **Ohne Gewähr:** Nachbau und Nutzung auf eigene Gefahr. Für Schäden an Hardware, Daten oder sonstige Folgen wird keine Haftung übernommen.
  Für die Software gilt zusätzlich der Gewährleistungsausschluss der Apache-Lizenz.
- **Änderungen am FPGA-Companion:** Welche Originaldateien geändert wurden, zeigt der Patch in `firmware/`.
  Jede Änderung darin steht in einem `#ifdef ENABLE_PS2_KBD` bzw. `#ifdef ENABLE_HTTPD`. Neue Dateien tragen einen SPDX-Lizenzkopf.

## Dank

- [NanoMig](https://github.com/MiSTle-Dev/NanoMig), [FPGA-Companion](https://github.com/MiSTle-Dev/FPGA-Companion)
  und die weiteren Kerne von [MiSTle-Dev](https://github.com/MiSTle-Dev). Ohne deren Arbeit gäbe es dieses Projekt nicht.
- Sipeed (Tang Nano 20K), [amitools](https://github.com/cnvogelg/amitools), HST Imager, [openFPGALoader](https://github.com/trabucayre/openFPGALoader)
- **FrankyByte** (YouTube) für die Idee und EasyTang Flash für Windows


## Lizenz

Apache License 2.0, wie das FPGA-Companion (siehe `LICENSE`). Das gilt für Firmware-Erweiterung, TangFlash, HDF-Tools und Doku.

*JaOWL*
