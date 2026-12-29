#!/bin/bash
# SPDX-License-Identifier: Apache-2.0 | Copyright 2026 JaOWL
# =====================================================================
#  TangFlash - Installer für Linux Mint
#  Kern-Umschalter für den Tang Nano 20K (Amiga, Atari, C64, VIC-20 ...)
#
#  Aufruf:   bash tangflash_install.sh
#
#  Version 1.5.0
#  Changelog:
#    1.5.0  Sucht selbst nach Updates (TangFlash und Pico-Firmware)
#    1.4.1  Pico wird nach dem Flashen schneller wiedergefunden
#    1.4.0  Pico per WLAN in den BOOTSEL-Modus schalten (ab Web-Oberfläche 1.3.0)
#    1.3.0  Neuer Reiter "Pico-Firmware": neueste .uf2 von GitHub laden und auf den Pico kopieren
#    1.2.0  Download funktioniert auch beim GitHub-Abfragelimit (Fehler 403)
#    1.1.1  "Code und Design by Jens aus OWL" im Programmfenster
#    1.1.0  TangFlash zeigt die IP des Pico im WLAN und öffnet die Web-Oberfläche
#    1.0.1  Defekte Fremd-Paketquellen (z. B. Spotify) brechen die Installation nicht mehr ab
#    1.0.0  Erste Version
# =====================================================================
set -e
APPDIR="$HOME/.local/share/tangflash"
BINDIR="$HOME/.local/bin"
mkdir -p "$APPDIR" "$BINDIR" "$HOME/.local/share/applications"

echo "== TangFlash wird installiert =="

# --- benötigte Pakete prüfen
NEED=""
/usr/bin/python3 -c "import tkinter" 2>/dev/null || NEED="$NEED python3-tk"
command -v openFPGALoader >/dev/null 2>&1 || [ -x "$HOME/.local/bin/openFPGALoader" ] || [ -x /usr/local/bin/openFPGALoader ] || NEED="$NEED openfpgaloader"
if [ -n "$NEED" ]; then
  echo "Fehlende Pakete:$NEED  (Passwort für sudo eingeben)"
  sudo apt-get update || echo "Hinweis: apt-get update meldete Fehler (Fremdquelle) - mache trotzdem weiter."
  sudo apt-get install -y $NEED
fi

# --- Programm schreiben
cat > "$APPDIR/tangflash.py" <<'PYEOF'
#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0 | Copyright 2026 JaOWL
# -*- coding: utf-8 -*-
"""
TangFlash - Kern-Umschalter für den Tang Nano 20K (Linux Mint)

Ein Klick auf einen Computer (Amiga, Atari, C64 ...) lädt den passenden
Kern von GitHub und flasht ihn mit openFPGALoader in den Tang Nano 20K.
Die ROMs (Kickstart, TOS, 1541-DOS) liegen an eigenen Adressen im Flash
und müssen nur einmal geschrieben werden (Reiter "ROMs").
Reiter "Pico-Firmware": lädt die neueste Pico-Firmware (PS/2 + Web) aus
dem Tastatur-Amiga-Release und kopiert sie auf den Pico im BOOTSEL-Modus.

Benötigt:  python3, python3-tk, openFPGALoader
Start:     python3 tangflash.py

Version 1.5.0

Changelog:
  1.5.0  Sucht beim Start nach Updates (höchstens alle 6 Stunden): neue
         TangFlash-Version per Klick installieren und neu starten; Hinweis,
         wenn es neuere Pico-Firmware gibt als auf dem Pico läuft
         Warnung vor älterer .uf2 als auf dem Pico (kein versehentliches Downgrade)
  1.4.1  Pico wird nach Flashen und Kernwechsel schneller wiedergefunden: die
         bekannte IP wird alle 2 s geprüft, erst nach 40 s das ganze Netz
  1.4.0  Reiter "Pico-Firmware": Knopf "Pico per WLAN in BOOTSEL" (ab Web-
         Oberfläche 1.3.0) - der Pico schaltet sich selbst in den BOOTSEL-Modus
         und die Firmware wird danach automatisch kopiert
  1.3.0  Neuer Reiter "Pico-Firmware": neueste .uf2 von GitHub laden
         (Jensausowl/tastatur-amiga), Pico im BOOTSEL-Modus automatisch
         erkennen (RP2350 / RPI-RP2) und die Firmware draufkopieren;
         Prüfung, ob die .uf2 zum Pico-Typ passt; Name jetzt "JaOWL"
  1.2.0  Download klappt auch ohne GitHub-API: bei Fehler 403/429 (Abfragelimit,
         z. B. bei geteilter IPv4 im Kabel-/Glasfasernetz) werden Version und
         Dateien direkt von der Release-Webseite gelesen; genauere Fehlermeldung
  1.1.1  "Code und Design by Jens aus OWL" in Titelzeile und Fenster
  1.1.0  Sucht den Pico (Web-Oberfläche) im WLAN, zeigt seine IP und öffnet die
         Web-Oberfläche per Knopf; erneute Suche nach dem Flashen eines Kerns
  1.0.1  "openFPGALoader installieren" bricht bei defekten Fremd-Paketquellen nicht mehr ab
  1.0.0  Erste Version: 7 Kerne, Download von GitHub (auch aus ZIP),
         eigene Datei, ROM-Slots mit Größen-/Kickstart-Prüfung und
         automatischem Byteswap, USB-Erkennung, udev-Regel per Knopfdruck
"""

import datetime
import json
import os
import queue
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
import urllib.parse
import zipfile
import socket
import webbrowser
from concurrent.futures import ThreadPoolExecutor

import tkinter as tk
from tkinter import ttk, filedialog, messagebox

VERSION = "1.5.0"

# ---------------------------------------------------------------- Pfade
HOME = os.path.expanduser("~")
CFG_DIR = os.path.join(HOME, ".config", "tangflash")
CFG_FILE = os.path.join(CFG_DIR, "config.json")
DL_DIR = os.path.join(HOME, "TangFlash")

# USB-Kennung des eingebauten Programmers (BL616, meldet sich als FT2232)
TANG_VID, TANG_PID = "0403", "6010"

UDEV_RULE = ('SUBSYSTEM=="usb", ATTRS{idVendor}=="0403", '
             'ATTRS{idProduct}=="6010", MODE="0666", GROUP="plugdev"\n')

# ---------------------------------------------------------------- Kerne
# include: Regex, das im Dateinamen vorkommen muss (klein geschrieben)
CORES = [
    dict(id="amiga500", name="Amiga 500", sub="NanoMig 500+ (OCS/ECS)",
         repo="MiSTle-Dev/NanoMig", include=r"500", color="#d33c3c",
         roms="Kickstart im Reiter ROMs (z. B. 3.1 an 0x400000)"),
    dict(id="amiga1200", name="Amiga 1200", sub="NanoMig 1200 (AGA)",
         repo="MiSTle-Dev/NanoMig", include=r"1200", color="#b02020",
         roms="A1200-Kickstart 3.1 an 0x400000 (Reiter ROMs)"),
    dict(id="atarist", name="Atari ST/STE", sub="MiSTeryNano",
         repo="MiSTle-Dev/MiSTeryNano", include=r"atarist", color="#2a6fd6",
         roms="TOS an 0x100000 / 0x140000 (Reiter ROMs)"),
    dict(id="c64", name="Commodore 64", sub="C64Nano",
         repo="MiSTle-Dev/C64Nano", include=r"c64", color="#6b5bd6",
         roms="1541-DOS an 0x200000 und 0x20C000 (Reiter ROMs)"),
    dict(id="vic20", name="VIC-20", sub="VIC20Nano",
         repo="MiSTle-Dev/VIC20Nano", include=r"vic20", color="#8a6d3b",
         roms="1541-DOS an 0x200000 und 0x20C000 (Reiter ROMs)"),
    dict(id="c16", name="C16 / Plus/4", sub="C16Nano",
         repo="MiSTle-Dev/C16Nano", include=r"c16|plus4|plus_4", color="#3b8a5a",
         roms="1541-DOS aus dem Flash (Reiter ROMs)"),
    dict(id="a2600", name="Atari 2600", sub="A2600Nano",
         repo="MiSTle-Dev/A2600Nano", include=r"2600", color="#c77a1c",
         roms="keine ROMs nötig"),
]

# Dateien anderer Boards bzw. keine Bitstreams -> nie anbieten
EXCLUDE = re.compile(r"(25k|60k|138k|128k|9k|tp20k|primer|mega|console|lcd|"
                     r"_tm\d|_tc\d|_tp\d|companion|bl616|\.uf2|rp2040|esp32|"
                     r"kick|tos\d|dos|firmware|src|source)")

# ---------------------------------------------------------------- ROM-Slots
# (id, Beschriftung, Adresse, erlaubte Größen, Prüfart)
ROMS = [
    ("tos_st",   "Atari ST: TOS 1.04",                   0x100000, [196608, 262144], "tos"),
    ("tos_ste",  "Atari STE: TOS 1.62",                  0x140000, [262144], "tos"),
    ("tos_st2",  "Atari ST: 2. TOS, z. B. 2.06 (optional)",  0x180000, [262144], "tos"),
    ("tos_ste2", "Atari STE: 2. TOS, z. B. 2.06 (optional)", 0x1C0000, [262144], "tos"),
    ("dos_dol",  "C64/VIC-20/C16: 1541 Dolphin DOS 2",   0x200000, [32768], "raw"),
    ("dos_cbm",  "C64/VIC-20/C16: 1541 CBM DOS 2.6",     0x20C000, [16384], "raw"),
    ("dos_spd",  "1541 SpeedDOS Plus (optional)",        0x214000, [16384], "raw"),
    ("dos_jif",  "1541 JiffyDOS (optional)",             0x21C000, [16384], "raw"),
    ("kick31",   "Amiga: Kickstart 3.1 (A500 oder A1200)", 0x400000, [524288], "kick"),
    ("kick13",   "Amiga: Kickstart 1.3 oder 1.3-HDD-Boot (512 KB)", 0x700000, [262144, 524288], "kick"),
    ("kick13b",  "Amiga: Kickstart 1.3, 2. Kopie (nur bei 256 KB)", 0x740000, [262144], "kick"),
    ("kick32",   "Amiga: Kickstart 3.2 (optional)",      0x780000, [524288], "kick"),
]


# Pico-Firmware aus dem Tastatur-Amiga-Release
PICO_REPO = "Jensausowl/tastatur-amiga"
# id, Anzeige, Muster für den Dateinamen, Laufwerksname im BOOTSEL-Modus, UF2-Familien
PICO_TYPES = [
    ("pico2w", "Pico 2 W  –  PS/2-Tastatur + Web-Oberfläche (empfohlen)",
     r"pico2w.*web.*\.uf2$", "RP2350", (0xe48bff59, 0xe48bff57, 0xe48bff5a)),
    ("picow",  "Pico W  –  PS/2-Tastatur, ohne Web-Oberfläche",
     r"picow_ps2.*\.uf2$", "RPI-RP2", (0xe48bff56,)),
]
UF2_MAGIC0, UF2_MAGIC1 = 0x0A324655, 0x9E5D5157


# ================================================================ Hilfen
def uf2_check(path, pt):
    """Prüft eine .uf2: Format und Prozessor-Familie passend zum Pico-Typ.
    Rückgabe: Fehlertext oder None."""
    try:
        size = os.path.getsize(path)
        with open(path, "rb") as f:
            blk = f.read(512)
    except OSError as e:
        return "Datei nicht lesbar: %s" % e
    if size < 512 or size % 512 or len(blk) < 512:
        return "Das ist keine gültige .uf2-Datei (falsche Größe)."
    m0, m1, flags = (int.from_bytes(blk[i:i + 4], "little") for i in (0, 4, 8))
    if m0 != UF2_MAGIC0 or m1 != UF2_MAGIC1:
        return "Das ist keine .uf2-Datei für den Pico."
    fam = int.from_bytes(blk[28:32], "little") if flags & 0x2000 else None
    if fam is not None and fam not in pt[4]:
        other = next((t for t in PICO_TYPES if fam in t[4]), None)
        return ("Die Datei ist für einen anderen Pico (%s) gebaut." % other[1].split("  ")[0]
                if other else "Die Datei passt nicht zum gewählten Pico.")
    return None


def find_bootsel_drives():
    """Sucht eingehängte Pico-Laufwerke im BOOTSEL-Modus.
    Rückgabe: Liste von (Laufwerksname, Pfad)."""
    user = os.environ.get("USER", "")
    bases = ["/media/%s" % user, "/run/media/%s" % user, "/media"]
    found, seen = [], set()
    for b in bases:
        try:
            names = os.listdir(b)
        except OSError:
            continue
        for n in names:
            d = os.path.join(b, n)
            if d in seen or not os.path.isfile(os.path.join(d, "INFO_UF2.TXT")):
                continue
            seen.add(d)
            found.append((n, d))
    return found


def load_cfg():
    try:
        with open(CFG_FILE) as f:
            return json.load(f)
    except Exception:
        return {}


def save_cfg(cfg):
    os.makedirs(CFG_DIR, exist_ok=True)
    tmp = CFG_FILE + ".tmp"
    with open(tmp, "w") as f:
        json.dump(cfg, f, indent=2)
    os.replace(tmp, CFG_FILE)


def find_loader():
    """openFPGALoader suchen (PATH, ~/.local/bin, /usr/local/bin)."""
    p = shutil.which("openFPGALoader")
    if p:
        return p
    for c in (os.path.join(HOME, ".local/bin/openFPGALoader"),
              "/usr/local/bin/openFPGALoader", "/usr/bin/openFPGALoader"):
        if os.access(c, os.X_OK):
            return c
    return None


def tang_usb():
    """Liefert (gefunden, beschreibbar) für den Tang-Programmer."""
    base = "/sys/bus/usb/devices"
    try:
        for d in os.listdir(base):
            p = os.path.join(base, d)
            try:
                with open(os.path.join(p, "idVendor")) as f:
                    vid = f.read().strip()
                with open(os.path.join(p, "idProduct")) as f:
                    pid = f.read().strip()
            except OSError:
                continue
            if vid == TANG_VID and pid == TANG_PID:
                with open(os.path.join(p, "busnum")) as f:
                    bus = int(f.read())
                with open(os.path.join(p, "devnum")) as f:
                    dev = int(f.read())
                node = "/dev/bus/usb/%03d/%03d" % (bus, dev)
                return True, os.access(node, os.W_OK)
    except OSError:
        pass
    return False, False


# ---------------------------------------------------------------- Pico im WLAN
def local_ip():
    """Eigene IP im Heimnetz (es wird nichts gesendet)."""
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("10.255.255.255", 1))
        ip = s.getsockname()[0]
        s.close()
        return ip
    except OSError:
        return None


def probe_pico(ip):
    """Prüft, ob unter ip die Web-Oberfläche des Pico läuft. Liefert Kernname oder None."""
    try:
        with socket.create_connection((ip, 80), timeout=0.35):
            pass
    except OSError:
        return None
    try:
        with urllib.request.urlopen("http://%s/api/status" % ip, timeout=2) as r:
            st = json.loads(r.read().decode("utf-8", "replace"))
        if isinstance(st.get("drives"), list) and "Web" in str(st.get("fw", "")):
            return st.get("core") or "FPGA-Companion"
    except Exception:
        pass
    return None


def pico_bootsel(ip):
    """Schaltet den Pico per Web-Oberfläche in den BOOTSEL-Modus.
    Liefert None bei Erfolg, sonst eine Fehlermeldung."""
    req = urllib.request.Request("http://%s/api/bootsel" % ip, data=b"", method="POST")
    try:
        with urllib.request.urlopen(req, timeout=4) as r:
            r.read()
        return None
    except urllib.error.HTTPError as e:
        if e.code == 404:
            return ("Die Firmware auf dem Pico kann das noch nicht (erst ab Web-Oberfläche 1.3.0).\n"
                    "Dieses eine Mal per Taster: BOOTSEL halten, RESET kurz drücken, loslassen.")
        return "Der Pico meldet Fehler %d." % e.code
    except (urllib.error.URLError, OSError) as e:
        return "Pico unter %s nicht erreichbar:\n%s" % (ip, getattr(e, "reason", e))


def pico_web_version(ip):
    """Version der Web-Oberfläche auf dem Pico, z. B. "1.3.0", oder None."""
    try:
        with urllib.request.urlopen("http://%s/api/status" % ip, timeout=3) as r:
            st = json.loads(r.read().decode("utf-8", "replace"))
        m = re.search(r"Web (\d+(?:\.\d+)+)", str(st.get("fw", "")))
        return m.group(1) if m else None
    except Exception:
        return None


def ver_tuple(v):
    try:
        return tuple(int(x) for x in str(v).split("."))
    except ValueError:
        return (0,)


UPDATE_EVERY = 6 * 3600          # höchstens alle 6 Stunden bei GitHub nachfragen


def check_updates(log):
    """Neuestes Release lesen: TangFlash-Version aus dem Installer und
    Version der Pico-Firmware (Web) aus dem Dateinamen der .uf2."""
    rel = get_latest_release(PICO_REPO, log)
    info = {"t": time.time(), "tag": rel.get("tag_name", "?")}
    for a in rel.get("assets", []):
        n = a["name"]
        if n == "tangflash_install.sh":
            req = urllib.request.Request(a["browser_download_url"],
                                         headers={"User-Agent": "TangFlash/" + VERSION})
            with urllib.request.urlopen(req, timeout=30) as r:
                txt = r.read(400000).decode("utf-8", "replace")
            m = re.search(r'^VERSION = "([0-9.]+)"', txt, re.M)
            if m:
                info["tf_ver"] = m.group(1)
                info["tf_url"] = a["browser_download_url"]
        m = re.search(r"pico2w.*web-(\d+(?:\.\d+)+)\.uf2$", n, re.I)
        if m:
            info["web_ver"] = m.group(1)
    return info


def find_pico(last_ip=None, wait=0):
    """Erst die zuletzt bekannte IP, dann das ganze /24-Netz parallel absuchen.
    wait > 0: die bekannte IP so lange alle 2 s prüfen (Pico startet gerade neu)."""
    if last_ip:
        end = time.time() + wait
        while True:
            core = probe_pico(last_ip)
            if core:
                return last_ip, core
            if time.time() >= end:
                break
            time.sleep(2)
    me = local_ip()
    if not me:
        return None, None
    base = me.rsplit(".", 1)[0]
    ips = ["%s.%d" % (base, i) for i in range(1, 255) if "%s.%d" % (base, i) != me]
    with ThreadPoolExecutor(max_workers=64) as ex:
        for ip, core in zip(ips, ex.map(probe_pico, ips)):
            if core:
                return ip, core
    return None, None


def human(n):
    return "%d KB" % (n // 1024) if n < 1048576 else "%.1f MB" % (n / 1048576)


def http_json(url):
    req = urllib.request.Request(url, headers={
        "User-Agent": "TangFlash/" + VERSION,
        "Accept": "application/vnd.github+json"})
    with urllib.request.urlopen(req, timeout=20) as r:
        return json.load(r)


def http_download(url, dst, progress):
    req = urllib.request.Request(url, headers={"User-Agent": "TangFlash/" + VERSION})
    with urllib.request.urlopen(req, timeout=60) as r:
        total = int(r.headers.get("Content-Length") or 0)
        done = 0
        tmp = dst + ".part"
        with open(tmp, "wb") as o:
            while True:
                b = r.read(65536)
                if not b:
                    break
                o.write(b)
                done += len(b)
                if total:
                    progress(done * 100.0 / total)
    os.replace(tmp, dst)


def release_from_web(repo):
    """Ersatzweg ohne API-Limit: neueste Version über die Release-Webseite.
    /releases/latest leitet auf /releases/tag/<tag> weiter, die Dateiliste
    steht in /releases/expanded_assets/<tag>."""
    hdr = {"User-Agent": "Mozilla/5.0 TangFlash/" + VERSION}
    req = urllib.request.Request("https://github.com/%s/releases/latest" % repo, headers=hdr)
    with urllib.request.urlopen(req, timeout=20) as r:
        final = r.geturl()
        page = r.read().decode("utf-8", "replace")
    m = re.search(r"/releases/tag/([^/?#\"]+)", final) or re.search(r"/releases/tag/([^/?#\"]+)", page)
    if not m:
        raise RuntimeError("Keine Version auf der Release-Seite gefunden (%s)." % repo)
    tag = urllib.parse.unquote(m.group(1))
    req = urllib.request.Request("https://github.com/%s/releases/expanded_assets/%s"
                                 % (repo, urllib.parse.quote(tag)), headers=hdr)
    with urllib.request.urlopen(req, timeout=20) as r:
        html = r.read().decode("utf-8", "replace")
    hrefs = re.findall(r'href="(/[^"]+/releases/download/[^"]+)"', html, re.I)
    assets, seen = [], set()
    for h in hrefs:
        h = h.replace("&amp;", "&")
        name = urllib.parse.unquote(h.rsplit("/", 1)[1])
        if name in seen:
            continue
        seen.add(name)
        assets.append({"name": name, "browser_download_url": "https://github.com" + h})
    return {"tag_name": tag, "assets": assets}


def get_latest_release(repo, log):
    """Erst die GitHub-API, bei Abfragelimit (403/429) die Release-Webseite."""
    try:
        return http_json("https://api.github.com/repos/%s/releases/latest" % repo)
    except urllib.error.HTTPError as e:
        if e.code not in (403, 429):
            raise
        reset = e.headers.get("X-RateLimit-Reset") if e.headers else None
        when = ""
        if reset and reset.isdigit():
            when = " (wieder frei ab %s Uhr)" % time.strftime("%H:%M", time.localtime(int(reset)))
        log("GitHub-API: Abfragelimit erreicht%s - nehme die Release-Webseite." % when)
        return release_from_web(repo)


def is_bitstream_name(name, core):
    n = name.lower()
    if not (n.endswith(".fs") or n.endswith(".bin")):
        return False
    if EXCLUDE.search(n):
        return False
    return re.search(core["include"], n) is not None


def check_core_file(path):
    """Prüft, ob die Datei als Kern taugt. Liefert Fehlertext oder None."""
    if not os.path.isfile(path):
        return "Datei nicht gefunden."
    size = os.path.getsize(path)
    low = path.lower()
    if low.endswith(".fs"):
        # .fs = Text mit langen Zeilen aus 0 und 1
        with open(path, "rb") as f:
            data = f.read(300000)
        for line in data.split(b"\n"):
            line = line.strip()
            if len(line) > 100 and not line.strip(b"01"):
                return None
        return "Das ist keine gültige .fs-Datei (Gowin-Bitstream)."
    if low.endswith(".bin"):
        # Ein Kern darf nicht über 0x100000 hinausreichen, sonst wären
        # TOS/DOS/Kickstart dahinter weg
        if size < 200 * 1024:
            return "Datei zu klein für einen Kern (%s) - ist das ein ROM?" % human(size)
        if size > 0x100000:
            return ("Datei zu groß (%s). Ein Kern ist höchstens 1 MB groß, sonst "
                    "würden die ROMs im Flash überschrieben." % human(size))
        return None
    return "Nur .fs oder .bin werden als Kern akzeptiert."


def check_rom(path, sizes, kind):
    """Prüft ein ROM. Liefert (Fehler, Hinweis, Pfad-zum-Flashen)."""
    if not os.path.isfile(path):
        return "Datei nicht gefunden.", None, None
    size = os.path.getsize(path)
    if size not in sizes:
        hint = ""
        if kind == "kick" and size == 1048576:
            hint = ("\n\nEin 1-MB-Kickstart ist meist ein A1200-ROM mit doppelten "
                    "Hälften oder ein falsch zusammengesetztes Paar (Hi/Lo).")
        return ("Falsche Größe: %s.\nErlaubt: %s.%s" %
                (human(size), " oder ".join(human(s) for s in sizes), hint)), None, None
    if kind != "kick":
        return None, None, path
    with open(path, "rb") as f:
        data = f.read()
    if data[:11] == b"AMIROMTYPE1":
        return ("Das ist ein verschlüsseltes Cloanto-ROM (AMIROMTYPE1). Bitte die "
                "unverschlüsselte Fassung verwenden."), None, None
    ok = data[0:2] in (b"\x11\x11", b"\x11\x14") and data[2:4] == b"\x4e\xf9"
    swapped = data[0:2] in (b"\x11\x11", b"\x14\x11") and data[2:4] == b"\xf9\x4e"
    if ok:
        return None, None, path
    if swapped:
        # Byte-Paare tauschen (wie dd conv=swab) und Kopie flashen
        sw = bytearray(len(data))
        sw[0::2] = data[1::2]
        sw[1::2] = data[0::2]
        tmp = os.path.join(tempfile.gettempdir(), "tangflash_swab.rom")
        with open(tmp, "wb") as o:
            o.write(sw)
        return None, "Das ROM war byte-vertauscht und wird automatisch korrigiert.", tmp
    return ("Kein gültiger Kickstart (Kennung fehlt am Anfang: %s)." % data[:4].hex()), None, None


# ================================================================ Oberfläche
class App(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title("TangFlash %s - Tang Nano 20K Kern-Umschalter - Code und Design by JaOWL" % VERSION)
        self.geometry("980x760")
        self.minsize(900, 640)
        self.cfg = load_cfg()
        self.cfg.setdefault("cores", {})
        self.cfg.setdefault("roms", {})
        self.q = queue.Queue()          # Meldungen aus den Arbeits-Threads
        self.busy = False
        self.sel = CORES[0]["id"]
        self.tiles = {}
        self.rom_vars = {}

        st = ttk.Style(self)
        try:
            st.theme_use("clam")
        except tk.TclError:
            pass
        st.configure("Big.TButton", font=("Sans", 13, "bold"), padding=10)
        st.configure("Flash.TButton", font=("Sans", 15, "bold"), padding=14,
                     foreground="white", background="#2e8b3a")
        st.map("Flash.TButton", background=[("disabled", "#b5b5b5"), ("active", "#38a845")],
               foreground=[("disabled", "#f2f2f2")])
        st.configure("Head.TLabel", font=("Sans", 15, "bold"))

        self._build()
        self.after(100, self._poll_queue)
        self.after(200, self._poll_status)

    # ------------------------------------------------------------ Aufbau
    def _build(self):
        # Statuszeile oben
        top = ttk.Frame(self, padding=(10, 8))
        top.pack(fill="x")
        self.lbl_usb = tk.Label(top, text="", font=("Sans", 11, "bold"), padx=10, pady=4)
        self.lbl_usb.pack(side="left")
        self.lbl_loader = tk.Label(top, text="", font=("Sans", 10), padx=10)
        self.lbl_loader.pack(side="left")
        self.btn_fix = ttk.Button(top, text="Problem beheben", command=self._fix_dialog)
        self.btn_fix.pack(side="right")
        tk.Label(top, text="Code und Design by JaOWL", font=("Sans", 9, "italic"),
                 fg="#6b7570").pack(side="right", padx=12)
        self.lbl_current = ttk.Label(self, text="", padding=(12, 0), font=("Sans", 10, "italic"))
        self.lbl_current.pack(fill="x")

        # Update-Hinweise (unsichtbar, bis es etwas Neues gibt)
        self.upd_bar = tk.Frame(self, bg="#fff3cd", padx=10, pady=4)
        self.lbl_upd = tk.Label(self.upd_bar, text="", bg="#fff3cd", fg="#5c4400",
                                font=("Sans", 10, "bold"), justify="left")
        self.lbl_upd.pack(side="left")
        ttk.Button(self.upd_bar, text="Später", command=self.upd_bar.pack_forget).pack(side="right")
        self.btn_upd = ttk.Button(self.upd_bar, text="Jetzt aktualisieren", command=self._self_update)
        self.btn_upd.pack(side="right", padx=6)
        self.btn_pupd = ttk.Button(self.upd_bar, text="Zur Pico-Firmware", command=lambda: self.nb.select(2))
        self.upd_info = {}
        self.upd_pico = None
        self.after(1500, self._check_updates)

        # Pico im WLAN
        wl = ttk.Frame(self, padding=(10, 4))
        wl.pack(fill="x")
        self.lbl_pico = tk.Label(wl, text="Pico im WLAN: suche …", font=("Sans", 10, "bold"), padx=10, pady=3,
                                 bg="#e3e7ea")
        self.lbl_pico.pack(side="left")
        self.btn_web = ttk.Button(wl, text="Web-Oberfläche öffnen", state="disabled",
                                  command=lambda: webbrowser.open("http://%s/" % self.pico_ip))
        self.btn_web.pack(side="left", padx=6)
        self.btn_search = ttk.Button(wl, text="Neu suchen", command=self._search_pico)
        self.btn_search.pack(side="left")
        self.pico_ip = None
        self.after(500, self._search_pico)

        nb = ttk.Notebook(self)
        nb.pack(fill="both", expand=True, padx=8, pady=6)
        self.nb = nb

        # --- Reiter 1: Kerne
        f1 = ttk.Frame(nb, padding=8)
        nb.add(f1, text="  1. Computer wählen und flashen  ")
        grid = ttk.Frame(f1)
        grid.pack(side="left", fill="y")
        for i, c in enumerate(CORES):
            t = tk.Frame(grid, bg=c["color"], cursor="hand2", width=210, height=74)
            t.grid(row=i // 2, column=i % 2, padx=5, pady=5)
            t.grid_propagate(False)
            l1 = tk.Label(t, text=c["name"], bg=c["color"], fg="white",
                          font=("Sans", 14, "bold"), anchor="w")
            l1.place(x=10, y=8)
            l2 = tk.Label(t, text=c["sub"], bg=c["color"], fg="#f0f0f0",
                          font=("Sans", 9), anchor="w")
            l2.place(x=10, y=40)
            for w in (t, l1, l2):
                w.bind("<Button-1>", lambda e, cid=c["id"]: self._select(cid))
            self.tiles[c["id"]] = t

        right = ttk.Frame(f1, padding=(16, 4))
        right.pack(side="left", fill="both", expand=True)
        self.lbl_name = ttk.Label(right, text="", style="Head.TLabel")
        self.lbl_name.pack(anchor="w")
        self.lbl_file = ttk.Label(right, text="", wraplength=430, justify="left")
        self.lbl_file.pack(anchor="w", pady=(6, 2))
        self.lbl_roms = ttk.Label(right, text="", wraplength=430, justify="left",
                                  foreground="#555")
        self.lbl_roms.pack(anchor="w", pady=(0, 10))

        ttk.Label(right, text="Schritt A - Kern besorgen:").pack(anchor="w")
        rowa = ttk.Frame(right)
        rowa.pack(anchor="w", pady=4, fill="x")
        self.btn_dl = ttk.Button(rowa, text="Neueste Version herunterladen",
                                 style="Big.TButton", command=self._download)
        self.btn_dl.pack(side="left")
        self.btn_own = ttk.Button(rowa, text="Eigene Datei …", command=self._own_file)
        self.btn_own.pack(side="left", padx=8)

        ttk.Label(right, text="Schritt B - in den Tang schreiben:").pack(anchor="w", pady=(14, 0))
        self.btn_flash = ttk.Button(right, text="▶  IN DEN TANG FLASHEN",
                                    style="Flash.TButton", command=self._flash_core)
        self.btn_flash.pack(anchor="w", pady=4, fill="x")

        ttk.Label(right, text="Die Pico-Firmware bleibt immer gleich, sie wird nicht angefasst.\n"
                  "ROMs (Kickstart, TOS, DOS) bleiben beim Wechsel erhalten.",
                  foreground="#555").pack(anchor="w", pady=(10, 0))

        # --- Reiter 2: ROMs
        f2 = ttk.Frame(nb, padding=8)
        nb.add(f2, text="  2. ROMs (nur einmal nötig)  ")
        ttk.Label(f2, text="Jedes ROM hat einen festen Platz im Flash. Einmal schreiben genügt - "
                  "das Umschalten der Kerne lässt die ROMs in Ruhe.",
                  wraplength=900).grid(row=0, column=0, columnspan=4, sticky="w", pady=(0, 8))
        for i, (rid, label, addr, sizes, kind) in enumerate(ROMS, start=1):
            v = tk.StringVar(value=self.cfg["roms"].get(rid, ""))
            self.rom_vars[rid] = v
            ttk.Label(f2, text=label, width=44).grid(row=i, column=0, sticky="w", pady=2)
            ttk.Label(f2, text="0x%06X" % addr, font=("Monospace", 10)).grid(row=i, column=1, padx=6)
            ent = ttk.Entry(f2, textvariable=v, width=42)
            ent.grid(row=i, column=2, padx=4, sticky="we")
            b = ttk.Frame(f2)
            b.grid(row=i, column=3, sticky="w")
            ttk.Button(b, text="Wählen …", width=9,
                       command=lambda r=rid: self._pick_rom(r)).pack(side="left")
            ttk.Button(b, text="Flashen", width=8,
                       command=lambda r=rid: self._flash_rom(r)).pack(side="left", padx=4)
        f2.columnconfigure(2, weight=1)

        # --- Reiter 3: Pico-Firmware
        f3 = ttk.Frame(nb, padding=(12, 6))
        nb.add(f3, text="  3. Pico-Firmware  ")
        self.pico_type = tk.StringVar(value=self.cfg.get("pico_type", "pico2w"))
        ttk.Label(f3, text="Welcher Pico steckt im Gerät?", font=("Sans", 12, "bold")).pack(anchor="w")
        for pid, label, *_ in PICO_TYPES:
            ttk.Radiobutton(f3, text=label, value=pid, variable=self.pico_type,
                            command=self._pico_changed).pack(anchor="w", pady=1)
        self.lbl_pfile = ttk.Label(f3, text="", wraplength=860, justify="left")
        self.lbl_pfile.pack(anchor="w", pady=(6, 2))

        ttk.Label(f3, text="Schritt A - Firmware besorgen (von github.com/%s):" % PICO_REPO).pack(anchor="w")
        rp = ttk.Frame(f3)
        rp.pack(anchor="w", pady=4)
        self.btn_pdl = ttk.Button(rp, text="Neueste Version herunterladen", style="Big.TButton",
                                  command=self._pico_download)
        self.btn_pdl.pack(side="left")
        self.btn_pown = ttk.Button(rp, text="Eigene .uf2 …", command=self._pico_own)
        self.btn_pown.pack(side="left", padx=8)

        ttk.Label(f3, text="Schritt B - Pico in den BOOTSEL-Modus bringen:").pack(anchor="w", pady=(8, 0))
        rb = ttk.Frame(f3)
        rb.pack(anchor="w", pady=3)
        self.btn_pboot = ttk.Button(rb, text="Pico per WLAN in BOOTSEL", command=self._pico_bootsel)
        self.btn_pboot.pack(side="left")
        ttk.Label(rb, text="  ab Web-Oberfläche 1.3.0, kopiert die Firmware danach automatisch",
                  foreground="#555").pack(side="left")
        ttk.Label(f3, text="Oder per Taster: BOOTSEL am Pico gedrückt halten, RESET kurz drücken "
                  "(oder USB anstecken), dann loslassen.\nDer Pico meldet sich als "
                  "Laufwerk „RP2350“ (Pico 2 W) bzw. „RPI-RP2“ (Pico W).",
                  foreground="#555", wraplength=860, justify="left").pack(anchor="w")
        self.lbl_boot = tk.Label(f3, text="", font=("Sans", 11, "bold"), padx=10, pady=4)
        self.lbl_boot.pack(anchor="w", pady=4)

        ttk.Label(f3, text="Schritt C - Firmware aufspielen:").pack(anchor="w", pady=(4, 0))
        self.btn_pflash = ttk.Button(f3, text="▶  AUF DEN PICO KOPIEREN", style="Flash.TButton",
                                     command=self._pico_flash)
        self.btn_pflash.pack(anchor="w", pady=2, fill="x")
        ttk.Label(f3, text="Danach startet der Pico von selbst neu. Einstellungen und SD-Karte "
                  "bleiben erhalten.", foreground="#555").pack(anchor="w")
        self.boot_drive = None
        self.auto_flash_until = 0
        self._pico_refresh()
        self.after(700, self._poll_bootsel)

        # --- Protokoll unten
        bot = ttk.Frame(self, padding=(8, 0, 8, 8))
        bot.pack(fill="both")
        self.prog = ttk.Progressbar(bot, mode="determinate", maximum=100)
        self.prog.pack(fill="x")
        self.lbl_step = ttk.Label(bot, text="Bereit.", font=("Sans", 10, "bold"))
        self.lbl_step.pack(anchor="w", pady=2)
        self.log = tk.Text(bot, height=9, bg="#111", fg="#cfc", font=("Monospace", 9),
                           state="disabled", wrap="word")
        self.log.pack(fill="both", expand=True)

        self._select(self.sel)

    # ------------------------------------------------------------ Status
    def _poll_status(self):
        found, writable = tang_usb()
        if found and writable:
            self.lbl_usb.config(text="● Tang verbunden", bg="#2e8b3a", fg="white")
        elif found:
            self.lbl_usb.config(text="● Tang gefunden, aber keine USB-Rechte", bg="#d98c00", fg="white")
        else:
            self.lbl_usb.config(text="● Kein Tang am USB", bg="#c0392b", fg="white")
        self.usb_ok = found
        loader = find_loader()
        self.loader = loader
        self.lbl_loader.config(text=("openFPGALoader: " + loader) if loader
                               else "openFPGALoader fehlt!", fg="#333" if loader else "#c0392b")
        cur = self.cfg.get("current")
        if cur:
            self.lbl_current.config(text="Zuletzt mit TangFlash geflasht: %s (%s)" %
                                    (cur.get("name"), cur.get("when")))
        self.after(1500, self._poll_status)

    def _select(self, cid):
        self.sel = cid
        for k, t in self.tiles.items():
            t.config(highlightthickness=4 if k == cid else 0,
                     highlightbackground="#000", highlightcolor="#000")
        c = self._core()
        self.lbl_name.config(text="%s  -  %s" % (c["name"], c["sub"]))
        self.lbl_roms.config(text="ROMs: " + c["roms"])
        self._refresh_file()

    def _core(self):
        return next(c for c in CORES if c["id"] == self.sel)

    def _refresh_file(self):
        info = self.cfg["cores"].get(self.sel)
        if info and os.path.isfile(info.get("path", "")):
            self.lbl_file.config(text="Bereit: %s\nVersion: %s" %
                                 (os.path.basename(info["path"]), info.get("tag", "eigene Datei")),
                                 foreground="#1d6b28")
        else:
            self.lbl_file.config(text="Noch keine Kern-Datei. Erst Schritt A ausführen.",
                                 foreground="#b03a2e")
        self._update_buttons()

    def _update_buttons(self):
        st = "disabled" if self.busy else "normal"
        for b in (self.btn_dl, self.btn_own, self.btn_fix):
            b.config(state=st)
        if hasattr(self, "btn_pdl"):
            for b in (self.btn_pdl, self.btn_pown):
                b.config(state=st)
            self._pico_buttons()
        info = self.cfg["cores"].get(self.sel)
        ready = info and os.path.isfile(info.get("path", ""))
        self.btn_flash.config(state="normal" if (ready and not self.busy) else "disabled")

    # ------------------------------------------------------------ Log
    def _log(self, text):
        self.log.config(state="normal")
        self.log.insert("end", text + "\n")
        self.log.see("end")
        self.log.config(state="disabled")

    def _poll_queue(self):
        try:
            while True:
                kind, val = self.q.get_nowait()
                if kind == "log":
                    self._log(val)
                elif kind == "prog":
                    self.prog["value"] = val
                elif kind == "step":
                    self.lbl_step.config(text=val)
                elif kind == "done":
                    self.busy = False
                    self._update_buttons()
                    self._refresh_file()
                    self._pico_refresh()
                    ok, msg = val
                    (messagebox.showinfo if ok else messagebox.showerror)(
                        "Fertig" if ok else "Fehler", msg)
                elif kind == "pboot":
                    if val:
                        self.lbl_step.config(text="BOOTSEL per WLAN fehlgeschlagen.")
                        self._pico_buttons()
                        messagebox.showerror("Fehler", val)
                    else:
                        self._log("Pico startet im BOOTSEL-Modus, warte auf das Laufwerk …")
                        self.lbl_step.config(text="Warte auf das Pico-Laufwerk …")
                        self.lbl_pico.config(text="Pico im WLAN: im BOOTSEL-Modus", bg="#e3e7ea", fg="#333")
                        self.btn_web.config(state="disabled")
                        self.auto_flash_until = time.time() + 25
                        self._pico_buttons()
                elif kind == "upd":
                    self.upd_info = val or {}
                    if val:
                        self.cfg["upd"] = val
                        save_cfg(self.cfg)
                    self._show_updates()
                elif kind == "pupd":
                    self.upd_pico = val
                    self._show_updates()
                elif kind == "selfupd":
                    ok, msg, path = val
                    self.busy = False
                    self._update_buttons()
                    if ok:
                        messagebox.showinfo("Aktualisiert", msg)
                        os.execv(sys.executable, [sys.executable, path])
                    else:
                        self.btn_upd.config(state="normal")
                        messagebox.showerror("Fehler", msg)
                elif kind == "research":
                    self._search_pico(delay=val)
                elif kind == "pico":
                    ip, core = val
                    self.btn_search.config(state="normal")
                    if ip:
                        self.pico_ip = ip
                        self.cfg["pico_ip"] = ip
                        save_cfg(self.cfg)
                        self.lbl_pico.config(text="Pico im WLAN: %s  (%s)" % (ip, core),
                                             bg="#2e8b3a", fg="white")
                        self.btn_web.config(state="normal")
                        threading.Thread(target=lambda i=ip: self.q.put(("pupd", pico_web_version(i))),
                                         daemon=True).start()
                    else:
                        self.pico_ip = None
                        self.lbl_pico.config(text="Pico im WLAN: nicht gefunden (Web-Oberfläche nur mit Pico 2 W)",
                                             bg="#e3e7ea", fg="#333")
                        self.btn_web.config(state="disabled")
                elif kind == "choose":
                    names, holder, ev = val
                    holder.append(self._choose_dialog(names))
                    ev.set()
        except queue.Empty:
            pass
        self.after(80, self._poll_queue)

    def _start(self, target, *args):
        self.busy = True
        self._update_buttons()
        self.prog["value"] = 0
        threading.Thread(target=target, args=args, daemon=True).start()

    def _ask_choice(self, names):
        """Aus dem Arbeits-Thread: Auswahldialog im GUI-Thread öffnen."""
        holder, ev = [], threading.Event()
        self.q.put(("choose", (names, holder, ev)))
        ev.wait()
        return holder[0]

    def _choose_dialog(self, names):
        d = tk.Toplevel(self)
        d.title("Datei auswählen")
        d.transient(self)
        d.grab_set()
        ttk.Label(d, text="Es gibt mehrere passende Dateien.\nBitte die richtige für den "
                  "Tang Nano 20K wählen:", padding=10).pack()
        lb = tk.Listbox(d, width=70, height=min(12, len(names)), font=("Monospace", 10))
        for n in names:
            lb.insert("end", n)
        lb.selection_set(0)
        lb.pack(padx=10)
        res = [None]

        def ok():
            s = lb.curselection()
            res[0] = names[s[0]] if s else None
            d.destroy()
        ttk.Button(d, text="Übernehmen", command=ok).pack(pady=8)
        lb.bind("<Double-Button-1>", lambda e: ok())
        d.wait_window()
        return res[0]

    # ------------------------------------------------------------ Download
    def _download(self):
        self._start(self._download_worker, self._core())

    def _download_worker(self, core):
        q = self.q
        try:
            q.put(("step", "Frage GitHub nach der neuesten Version …"))
            rel = get_latest_release(core["repo"], lambda t: q.put(("log", t)))
            tag = rel.get("tag_name", "?")
            assets = rel.get("assets", [])
            q.put(("log", "%s: Release %s mit %d Dateien" % (core["repo"], tag, len(assets))))
            cands = [a for a in assets if is_bitstream_name(a["name"], core)]
            zips = [a for a in assets if a["name"].lower().endswith(".zip")
                    and not EXCLUDE.search(a["name"].lower())]
            target_dir = os.path.join(DL_DIR, core["id"], tag)
            os.makedirs(target_dir, exist_ok=True)

            if not cands and zips:
                # Kern steckt in einem ZIP
                if len(zips) == 1:
                    z = zips[0]
                else:
                    zname = self._ask_choice([x["name"] for x in zips])
                    z = next((a for a in zips if a["name"] == zname), None)
                if not z:
                    raise RuntimeError("Abgebrochen.")
                zp = os.path.join(target_dir, z["name"])
                q.put(("step", "Lade %s …" % z["name"]))
                http_download(z["browser_download_url"], zp, lambda p: q.put(("prog", p)))
                with zipfile.ZipFile(zp) as zf:
                    inner = [n for n in zf.namelist() if is_bitstream_name(os.path.basename(n), core)]
                    if not inner:
                        inner = [n for n in zf.namelist() if n.lower().endswith(".fs")
                                 and not EXCLUDE.search(n.lower())]
                    if not inner:
                        raise RuntimeError("Im ZIP ist keine passende .fs/.bin-Datei.")
                    pick = inner[0] if len(inner) == 1 else self._ask_choice(inner)
                    if not pick:
                        raise RuntimeError("Abgebrochen.")
                    dst = os.path.join(target_dir, os.path.basename(pick))
                    with zf.open(pick) as src, open(dst, "wb") as o:
                        shutil.copyfileobj(src, o)
            else:
                if not cands:
                    # nichts erkannt: alle .fs/.bin zur Auswahl stellen
                    cands = [a for a in assets if a["name"].lower().endswith((".fs", ".bin"))]
                    if not cands:
                        raise RuntimeError("Im neuesten Release ist keine .fs/.bin-Datei.\n"
                                           "Bitte die Datei selbst laden und 'Eigene Datei' nutzen.")
                names = [a["name"] for a in cands]
                pick = names[0] if len(names) == 1 else self._ask_choice(names)
                if not pick:
                    raise RuntimeError("Abgebrochen.")
                a = next(x for x in cands if x["name"] == pick)
                dst = os.path.join(target_dir, a["name"])
                q.put(("step", "Lade %s …" % a["name"]))
                http_download(a["browser_download_url"], dst, lambda p: q.put(("prog", p)))

            err = check_core_file(dst)
            if err:
                raise RuntimeError(err)
            self.cfg["cores"][core["id"]] = {"path": dst, "tag": tag}
            save_cfg(self.cfg)
            q.put(("log", "Gespeichert: " + dst))
            q.put(("step", "Download fertig."))
            q.put(("prog", 100))
            q.put(("done", (True, "%s %s ist heruntergeladen.\nJetzt Schritt B: "
                            "IN DEN TANG FLASHEN." % (core["name"], tag))))
        except urllib.error.HTTPError as e:
            msg = "GitHub-Fehler %d." % e.code
            if e.code in (403, 429):
                msg += ("\nGitHub lässt gerade keine Abfragen zu (Limit pro Internetanschluss)."
                        "\nBitte später erneut versuchen oder die Datei selbst laden und"
                        "\n'Eigene Datei …' nutzen.")
            elif e.code == 404:
                msg += "\nRepository oder Release nicht gefunden (%s)." % core["repo"]
            q.put(("step", "Download fehlgeschlagen."))
            q.put(("done", (False, msg)))
        except urllib.error.URLError as e:
            q.put(("step", "Download fehlgeschlagen."))
            q.put(("done", (False, "Keine Internetverbindung?\n%s" % e.reason)))
        except Exception as e:
            q.put(("step", "Download fehlgeschlagen."))
            q.put(("done", (False, str(e))))

    def _own_file(self):
        c = self._core()
        p = filedialog.askopenfilename(
            title="Kern-Datei für %s wählen" % c["name"], initialdir=os.path.join(HOME, "Downloads"),
            filetypes=[("Tang-Bitstream", "*.fs *.bin"), ("Alle Dateien", "*")])
        if not p:
            return
        err = check_core_file(p)
        if err:
            messagebox.showerror("Ungeeignete Datei", err)
            return
        self.cfg["cores"][c["id"]] = {"path": p, "tag": "eigene Datei"}
        save_cfg(self.cfg)
        self._refresh_file()

    # ------------------------------------------------------------ Flashen
    def _preflight(self):
        if not self.loader:
            messagebox.showerror("openFPGALoader fehlt",
                                 "openFPGALoader ist nicht installiert.\n"
                                 "Oben rechts auf 'Problem beheben' klicken.")
            return False
        found, writable = tang_usb()
        if not found:
            messagebox.showerror("Kein Tang gefunden",
                                 "Der Tang Nano 20K ist nicht am USB.\n\n"
                                 "• USB-C-Kabel am Tang einstecken (Datenkabel, kein Ladekabel!)\n"
                                 "• Die Status-Anzeige oben muss grün werden.")
            return False
        if not writable:
            messagebox.showerror("Keine USB-Rechte",
                                 "Der Tang ist da, aber Linux erlaubt den Zugriff nicht.\n"
                                 "Oben rechts auf 'Problem beheben' → 'USB-Rechte einrichten'.")
            return False
        return True

    def _flash_core(self):
        c = self._core()
        info = self.cfg["cores"].get(c["id"])
        if not info or not self._preflight():
            return
        path = info["path"]
        err = check_core_file(path)
        if err:
            messagebox.showerror("Ungeeignete Datei", err)
            return
        if not messagebox.askyesno(
                "Flashen bestätigen",
                "Jetzt %s in den Tang schreiben?\n\nDatei: %s\n\n"
                "Dauert ca. 1 Minute. Währenddessen das USB-Kabel NICHT abziehen."
                % (c["name"], os.path.basename(path))):
            return
        if path.lower().endswith(".fs"):
            cmd = [self.loader, "-b", "tangnano20k", "-f", path]
        else:
            cmd = [self.loader, "-b", "tangnano20k", "--external-flash", "-o", "0x000000", path]
        self._start(self._run_worker, cmd, "Kern %s" % c["name"], c)

    def _pick_rom(self, rid):
        p = filedialog.askopenfilename(title="ROM-Datei wählen",
                                       initialdir=os.path.join(HOME, "Downloads"))
        if p:
            self.rom_vars[rid].set(p)
            self.cfg["roms"][rid] = p
            save_cfg(self.cfg)

    def _flash_rom(self, rid):
        if self.busy:
            return
        slot = next(r for r in ROMS if r[0] == rid)
        _, label, addr, sizes, kind = slot
        path = self.rom_vars[rid].get().strip()
        if not path:
            messagebox.showinfo("Keine Datei", "Bitte zuerst mit 'Wählen …' die ROM-Datei aussuchen.")
            return
        err, hint, fpath = check_rom(path, sizes, kind)
        if err:
            messagebox.showerror("ROM ungeeignet", err)
            return
        if not self._preflight():
            return
        txt = "%s\nan Adresse 0x%06X schreiben?\n\nDatei: %s" % (label, addr, os.path.basename(path))
        if hint:
            txt += "\n\nHinweis: " + hint
        if rid == "kick13" and os.path.getsize(path) == 524288:
            txt += "\n\n512-KB-HDD-Boot-ROM: belegt auch 0x740000 - dort dann nichts anderes flashen."
        if not messagebox.askyesno("ROM flashen", txt):
            return
        self.cfg["roms"][rid] = path
        save_cfg(self.cfg)
        cmd = [self.loader, "-b", "tangnano20k", "--external-flash", "-o", "0x%06X" % addr, fpath]
        self._start(self._run_worker, cmd, label, None)

    def _run_worker(self, cmd, what, core):
        q = self.q
        q.put(("log", "$ " + " ".join(cmd)))
        q.put(("step", "Schreibe %s … bitte warten, USB nicht abziehen!" % what))
        try:
            p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        except OSError as e:
            q.put(("done", (False, "openFPGALoader ließ sich nicht starten:\n%s" % e)))
            return
        buf = b""
        last_line = ""
        lines = []
        while True:
            ch = p.stdout.read(1)
            if not ch:
                break
            if ch in (b"\r", b"\n"):
                line = buf.decode("utf-8", "replace").strip()
                buf = b""
                if not line:
                    continue
                m = re.search(r"(\d{1,3}(?:\.\d+)?)\s*%", line)
                if m:
                    q.put(("prog", float(m.group(1))))
                    if ch == b"\r":
                        continue          # Fortschrittszeile nicht ins Protokoll
                if line != last_line:
                    q.put(("log", line))
                    lines.append(line)
                    last_line = line
            else:
                buf += ch
        rc = p.wait()
        out = "\n".join(lines).lower()
        if rc == 0:
            q.put(("prog", 100))
            q.put(("step", "Fertig: %s" % what))
            if core:
                self.cfg["current"] = {"id": core["id"], "name": core["name"],
                                       "when": datetime.datetime.now().strftime("%d.%m.%Y %H:%M")}
                save_cfg(self.cfg)
                q.put(("research", 20))   # Pico verbindet sich nach dem Kernwechsel neu
                q.put(("done", (True, "%s ist im Tang!\n\nDer Tang startet von selbst neu. "
                                "Kommt kein Bild: USB-Kabel des Tang kurz ab- und "
                                "wieder anstecken." % core["name"])))
            else:
                q.put(("done", (True, "%s wurde geschrieben." % what)))
        else:
            hint = ""
            if "unable to open ftdi" in out or "libusb" in out or "permission" in out:
                hint = "\n\nUSB-Rechte fehlen → 'Problem beheben' → 'USB-Rechte einrichten'."
            elif "not supported" in out or "unknown board" in out:
                hint = "\n\nopenFPGALoader ist zu alt. → 'Problem beheben' → 'openFPGALoader installieren'."
            q.put(("step", "Fehler beim Schreiben."))
            q.put(("done", (False, "Schreiben fehlgeschlagen (Code %d).%s\n\nDetails im "
                            "Protokoll unten." % (rc, hint))))

    # ------------------------------------------------------------ Pico-Firmware
    def _pt(self):
        return next(t for t in PICO_TYPES if t[0] == self.pico_type.get())

    def _pico_changed(self):
        self.cfg["pico_type"] = self.pico_type.get()
        save_cfg(self.cfg)
        self._pico_refresh()

    def _pico_info(self):
        info = self.cfg.get("pico_fw", {}).get(self.pico_type.get())
        return info if info and os.path.isfile(info.get("path", "")) else None

    def _pico_refresh(self):
        if not hasattr(self, "lbl_pfile"):
            return
        info = self._pico_info()
        if info:
            self.lbl_pfile.config(text="Bereit: %s\nVersion: %s" %
                                  (os.path.basename(info["path"]), info.get("tag", "eigene Datei")),
                                  foreground="#1d6b28")
        else:
            self.lbl_pfile.config(text="Noch keine Firmware-Datei. Erst Schritt A ausführen.",
                                  foreground="#b03a2e")
        self._pico_buttons()

    def _pico_buttons(self):
        if not hasattr(self, "btn_pflash"):
            return
        ok = self._pico_info() and self.boot_drive and not self.busy
        self.btn_pflash.config(state="normal" if ok else "disabled")
        if hasattr(self, "btn_pboot"):
            okb = self.pico_ip and not self.boot_drive and not self.busy and not self.auto_flash_until
            self.btn_pboot.config(state="normal" if okb else "disabled")

    def _poll_bootsel(self):
        drives = find_bootsel_drives()
        want = self._pt()[3]
        match = next((d for d in drives if d[0] == want), None)
        if match:
            self.boot_drive = match[1]
            self.lbl_boot.config(text="● Pico im BOOTSEL-Modus gefunden: %s" % match[1],
                                 bg="#2e8b3a", fg="white")
        elif drives:
            self.boot_drive = None
            self.lbl_boot.config(text="● Gefunden: %s – das passt nicht zum gewählten Pico (erwartet %s)"
                                 % (drives[0][0], want), bg="#d98c00", fg="white")
        else:
            self.boot_drive = None
            self.lbl_boot.config(text="● Kein Pico im BOOTSEL-Modus", bg="#e3e7ea", fg="#333")
        # nach "Pico per WLAN in BOOTSEL": sobald das Laufwerk da ist, automatisch kopieren
        if self.auto_flash_until:
            if self.boot_drive and not self.busy:
                self.auto_flash_until = 0
                self._log("Pico-Laufwerk erschienen: " + self.boot_drive)
                self._pico_flash()
            elif time.time() > self.auto_flash_until:
                self.auto_flash_until = 0
                self.lbl_step.config(text="Pico-Laufwerk nicht erschienen.")
                messagebox.showerror("Fehler", "Der Pico ist nicht als Laufwerk erschienen.\n\n"
                                     "Ist er per USB an diesem Rechner (über den Hub bzw. ein Datenkabel)?\n"
                                     "Wird das Laufwerk vielleicht nicht automatisch eingebunden?")
        self._pico_buttons()
        self.after(1000, self._poll_bootsel)

    def _pico_bootsel(self):
        ip = self.pico_ip
        if not ip:
            return
        if not self._pico_info():
            messagebox.showinfo("Erst Firmware besorgen", "Bitte zuerst Schritt A ausführen.")
            return
        if not self._pico_downgrade_ok():
            return
        if not messagebox.askyesno("Pico in BOOTSEL", "Den Pico (%s) jetzt in den BOOTSEL-Modus schalten?\n\n"
                                   "Die Firmware wird danach automatisch kopiert. Der Pico muss per "
                                   "USB an diesem Rechner hängen." % ip):
            return
        self.btn_pboot.config(state="disabled")
        self.lbl_step.config(text="Schalte den Pico in den BOOTSEL-Modus …")
        self._log("Sende BOOTSEL-Befehl an %s" % ip)

        def worker():
            err = pico_bootsel(ip)
            self.q.put(("pboot", err))
        threading.Thread(target=worker, daemon=True).start()

    def _pico_download(self):
        self._start(self._pico_download_worker, self._pt())

    def _pico_download_worker(self, pt):
        q = self.q
        try:
            q.put(("step", "Frage GitHub nach der neuesten Pico-Firmware …"))
            rel = get_latest_release(PICO_REPO, lambda t: q.put(("log", t)))
            tag = rel.get("tag_name", "?")
            assets = rel.get("assets", [])
            q.put(("log", "%s: Release %s mit %d Dateien" % (PICO_REPO, tag, len(assets))))
            cands = [a for a in assets if re.search(pt[2], a["name"], re.I)]
            if not cands:
                raise RuntimeError("Im neuesten Release ist keine passende .uf2 für den %s."
                                   % pt[1].split("  ")[0])
            a = cands[0]
            target_dir = os.path.join(DL_DIR, "pico", tag)
            os.makedirs(target_dir, exist_ok=True)
            dst = os.path.join(target_dir, a["name"])
            q.put(("step", "Lade %s …" % a["name"]))
            http_download(a["browser_download_url"], dst, lambda p: q.put(("prog", p)))
            err = uf2_check(dst, pt)
            if err:
                raise RuntimeError(err)
            self.cfg.setdefault("pico_fw", {})[pt[0]] = {"path": dst, "tag": tag}
            save_cfg(self.cfg)
            q.put(("log", "Gespeichert: " + dst))
            q.put(("step", "Download fertig."))
            q.put(("prog", 100))
            q.put(("done", (True, "Firmware %s ist heruntergeladen.\nJetzt Pico in den "
                            "BOOTSEL-Modus bringen (Schritt B)." % tag)))
        except urllib.error.HTTPError as e:
            q.put(("step", "Download fehlgeschlagen."))
            q.put(("done", (False, "GitHub-Fehler %d.\nBitte später erneut versuchen oder die "
                            ".uf2 selbst laden und 'Eigene .uf2 …' nutzen." % e.code)))
        except urllib.error.URLError as e:
            q.put(("step", "Download fehlgeschlagen."))
            q.put(("done", (False, "Keine Internetverbindung?\n%s" % e.reason)))
        except Exception as e:
            q.put(("step", "Download fehlgeschlagen."))
            q.put(("done", (False, str(e))))

    def _pico_own(self):
        pt = self._pt()
        p = filedialog.askopenfilename(
            title="Firmware für %s wählen" % pt[1].split("  ")[0],
            initialdir=os.path.join(HOME, "Downloads"),
            filetypes=[("Pico-Firmware", "*.uf2"), ("Alle Dateien", "*")])
        if not p:
            return
        err = uf2_check(p, pt)
        if err:
            messagebox.showerror("Ungeeignete Datei", err)
            return
        self.cfg.setdefault("pico_fw", {})[pt[0]] = {"path": p, "tag": "eigene Datei"}
        save_cfg(self.cfg)
        self._pico_refresh()

    def _pico_flash(self):
        info, drive = self._pico_info(), self.boot_drive
        if not info or not drive:
            return
        err = uf2_check(info["path"], self._pt())
        if err:
            messagebox.showerror("Ungeeignete Datei", err)
            return
        self._start(self._pico_flash_worker, info["path"], drive)

    def _pico_flash_worker(self, src, drive):
        q = self.q
        total = os.path.getsize(src)
        done = 0
        name = os.path.basename(src)
        q.put(("step", "Kopiere %s auf den Pico …" % name))
        q.put(("log", "Kopiere %s -> %s" % (name, drive)))
        try:
            with open(src, "rb") as i, open(os.path.join(drive, name), "wb") as o:
                while True:
                    b = i.read(65536)
                    if not b:
                        break
                    o.write(b)
                    done += len(b)
                    q.put(("prog", done * 100.0 / total))
                o.flush()
                os.fsync(o.fileno())
        except OSError as e:
            # der Pico startet nach dem letzten Block sofort neu und das Laufwerk
            # verschwindet - ein Fehler ganz am Ende ist deshalb normal
            if done < total:
                q.put(("step", "Kopieren fehlgeschlagen."))
                q.put(("done", (False, "Kopieren auf den Pico fehlgeschlagen:\n%s" % e)))
                return
        q.put(("prog", 100))
        q.put(("log", "Firmware übertragen, der Pico startet neu."))
        q.put(("step", "Fertig - der Pico startet neu."))
        q.put(("research", 25))
        q.put(("done", (True, "Die Firmware ist auf dem Pico.\nEr startet jetzt neu.\n\n"
                        "Den Pico wieder ins Gerät stecken bzw. den Tang einschalten.")))

    # ------------------------------------------------------------ Reparatur
    # ------------------------------------------------------------ Updates
    def _check_updates(self):
        cached = self.cfg.get("upd") or {}
        if cached and time.time() - cached.get("t", 0) < UPDATE_EVERY:
            self.q.put(("upd", cached))
            return

        def work():
            try:
                self.q.put(("upd", check_updates(lambda t: None)))
            except Exception:
                self.q.put(("upd", cached))      # offline: alten Stand behalten
        threading.Thread(target=work, daemon=True).start()

    def _show_updates(self):
        lines = []
        tf = self.upd_info.get("tf_ver")
        new_tf = tf and ver_tuple(tf) > ver_tuple(VERSION)
        if new_tf:
            lines.append("TangFlash %s ist da (installiert: %s)." % (tf, VERSION))
        wv = self.upd_info.get("web_ver")
        new_fw = wv and self.upd_pico and ver_tuple(wv) > ver_tuple(self.upd_pico)
        if new_fw:
            lines.append("Neue Pico-Firmware %s (auf dem Pico: %s) - Reiter 3." % (wv, self.upd_pico))
        if not lines:
            self.upd_bar.pack_forget()
            return
        self.lbl_upd.config(text="\n".join(lines))
        if new_tf:
            self.btn_upd.pack(side="right", padx=6)
        else:
            self.btn_upd.pack_forget()
        if new_fw:
            self.btn_pupd.pack(side="right", padx=6)
        else:
            self.btn_pupd.pack_forget()
        if not self.upd_bar.winfo_ismapped():
            self.upd_bar.pack(fill="x", padx=8, pady=(4, 0), after=self.lbl_current)

    def _pico_downgrade_ok(self):
        """Warnt, wenn die gewählte .uf2 älter ist als die Firmware auf dem Pico."""
        info = self._pico_info()
        m = re.search(r"web-(\d+(?:\.\d+)+)\.uf2$", os.path.basename(info["path"]), re.I) if info else None
        if not m or not self.upd_pico or ver_tuple(m.group(1)) >= ver_tuple(self.upd_pico):
            return True
        return messagebox.askyesno(
            "Ältere Firmware", "Die gewählte Datei hat Web %s, auf dem Pico läuft schon %s.\n"
            "Mit Versionen vor 1.3.0 geht \"Pico per WLAN in BOOTSEL\" danach nicht mehr.\n\n"
            "Besser erst \"Neueste Version herunterladen\". Trotzdem aufspielen?" % (m.group(1), self.upd_pico),
            icon="warning", default="no")

    def _self_update(self):
        url = self.upd_info.get("tf_url")
        if not url or self.busy:
            return
        if not messagebox.askyesno("TangFlash aktualisieren",
                                   "TangFlash %s jetzt installieren?\nDanach startet TangFlash neu."
                                   % self.upd_info.get("tf_ver")):
            return
        self.btn_upd.config(state="disabled")
        self._start(self._self_update_worker, url)

    def _self_update_worker(self, url):
        q = self.q
        try:
            q.put(("step", "Lade den neuen TangFlash-Installer …"))
            dst = os.path.join(DL_DIR, "tangflash_install.sh")
            os.makedirs(DL_DIR, exist_ok=True)
            http_download(url, dst, lambda p: q.put(("prog", p)))
            with open(dst, encoding="utf-8", errors="replace") as f:
                txt = f.read()
            if not txt.startswith("#!/bin/bash") or "PYEOF" not in txt or "TangFlash" not in txt:
                raise RuntimeError("Die heruntergeladene Datei ist kein TangFlash-Installer.")
            q.put(("step", "Installiere …"))
            p = subprocess.run(["bash", dst], stdin=subprocess.DEVNULL,
                               capture_output=True, text=True, timeout=300)
            for l in (p.stdout + p.stderr).splitlines()[-15:]:
                q.put(("log", l))
            if p.returncode != 0:
                raise RuntimeError("Der Installer meldet Fehler (Code %d).\nBitte im Terminal "
                                   "ausführen:\n\nbash %s" % (p.returncode, dst))
            path = os.path.join(HOME, ".local", "share", "tangflash", "tangflash.py")
            if not os.path.isfile(path):
                path = os.path.abspath(__file__)
            q.put(("step", "TangFlash ist aktualisiert."))
            q.put(("selfupd", (True, "TangFlash ist aktualisiert und startet jetzt neu.", path)))
        except Exception as e:
            q.put(("step", "Aktualisieren fehlgeschlagen."))
            q.put(("selfupd", (False, str(e), None)))

    def _search_pico(self, delay=0):
        """Sucht den Pico im Hintergrund (optional verzögert, z. B. nach Kernwechsel)."""
        self.btn_search.config(state="disabled")
        self.btn_web.config(state="disabled")
        self.lbl_pico.config(text="Pico im WLAN: suche …", bg="#e3e7ea", fg="#333")
        last = self.cfg.get("pico_ip")

        def work():
            if delay:
                time.sleep(4)            # Pico ist noch nicht im WLAN
                self.q.put(("pico", find_pico(last, wait=40)))
            else:
                self.q.put(("pico", find_pico(last)))
        threading.Thread(target=work, daemon=True).start()

    def _fix_dialog(self):
        d = tk.Toplevel(self)
        d.title("Problem beheben")
        d.transient(self)
        fr = ttk.Frame(d, padding=14)
        fr.pack()
        ttk.Label(fr, text="Was klappt nicht?", style="Head.TLabel").pack(anchor="w", pady=(0, 8))
        ttk.Button(fr, text="USB-Rechte einrichten (Status orange)", style="Big.TButton",
                   command=lambda: (d.destroy(), self._fix_udev())).pack(fill="x", pady=3)
        ttk.Button(fr, text="openFPGALoader installieren / aktualisieren", style="Big.TButton",
                   command=lambda: (d.destroy(), self._fix_loader())).pack(fill="x", pady=3)
        ttk.Button(fr, text="Verbindung testen (FPGA erkennen)", style="Big.TButton",
                   command=lambda: (d.destroy(), self._detect())).pack(fill="x", pady=3)
        ttk.Label(fr, text="Status rot = Kabel prüfen. Viele USB-C-Kabel sind reine Ladekabel.",
                  foreground="#555").pack(anchor="w", pady=(10, 0))

    def _pkexec(self, script, what):
        if not shutil.which("pkexec"):
            messagebox.showerror("pkexec fehlt", "Bitte im Terminal ausführen:\n\nsudo sh -c '%s'" % script)
            return
        self._start(self._pk_worker, script, what)

    def _pk_worker(self, script, what):
        q = self.q
        q.put(("step", "%s … (Passwort-Abfrage beachten)" % what))
        q.put(("log", "$ pkexec sh -c '%s'" % script))
        p = subprocess.run(["pkexec", "sh", "-c", script], capture_output=True, text=True)
        for l in (p.stdout + p.stderr).splitlines()[-25:]:
            q.put(("log", l))
        ok = p.returncode == 0
        q.put(("step", "Fertig." if ok else "Fehlgeschlagen."))
        q.put(("done", (ok, "%s erledigt.%s" % (what, "\nJetzt den Tang einmal ab- und wieder "
                                                 "anstecken." if "USB" in what else "")
                        if ok else "%s fehlgeschlagen (Code %d)." % (what, p.returncode))))

    def _fix_udev(self):
        rule = UDEV_RULE.strip().replace('"', '\\"')
        script = ('echo "%s" > /etc/udev/rules.d/99-tangnano20k.rules && '
                  'udevadm control --reload-rules && udevadm trigger && '
                  'usermod -aG plugdev %s') % (rule, os.environ.get("USER", "root"))
        self._pkexec(script, "USB-Rechte einrichten")

    def _fix_loader(self):
        self._pkexec("(apt-get update || true) && apt-get install -y openfpgaloader",
                     "openFPGALoader installieren")

    def _detect(self):
        if not self.loader:
            messagebox.showerror("openFPGALoader fehlt", "Zuerst openFPGALoader installieren.")
            return
        self._start(self._run_worker, [self.loader, "-b", "tangnano20k", "--detect"],
                    "Verbindungstest", None)


def main():
    if sys.version_info < (3, 6):
        print("Python 3.6 oder neuer nötig.")
        sys.exit(1)
    App().mainloop()


if __name__ == "__main__":
    main()
PYEOF

# --- Symbol (SVG)
cat > "$APPDIR/tangflash.svg" <<'SVGEOF'
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64">
 <rect x="4" y="12" width="56" height="40" rx="5" fill="#2e3440"/>
 <rect x="10" y="18" width="20" height="28" rx="2" fill="#d33c3c"/>
 <rect x="34" y="18" width="20" height="13" rx="2" fill="#2a6fd6"/>
 <rect x="34" y="33" width="20" height="13" rx="2" fill="#6b5bd6"/>
 <path d="M22 4 L14 22 H22 L18 34 L30 14 H22 Z" fill="#ffd23f" stroke="#2e3440" stroke-width="1.5"/>
 <g fill="#9aa"><rect x="8" y="52" width="3" height="8"/><rect x="16" y="52" width="3" height="8"/>
 <rect x="24" y="52" width="3" height="8"/><rect x="32" y="52" width="3" height="8"/>
 <rect x="40" y="52" width="3" height="8"/><rect x="48" y="52" width="3" height="8"/></g>
</svg>
SVGEOF

# --- Startbefehl
cat > "$BINDIR/tangflash" <<EOF
#!/bin/sh
exec /usr/bin/python3 "$APPDIR/tangflash.py" "\$@"
EOF
chmod +x "$BINDIR/tangflash" "$APPDIR/tangflash.py"

# --- Menüeintrag
DESK="$HOME/.local/share/applications/tangflash.desktop"
cat > "$DESK" <<EOF
[Desktop Entry]
Type=Application
Name=TangFlash
Comment=Kern-Umschalter für den Tang Nano 20K - Code und Design by JaOWL
Exec=$BINDIR/tangflash
Icon=$APPDIR/tangflash.svg
Terminal=false
Categories=Development;Electronics;
EOF
chmod +x "$DESK"

# --- Verknüpfung auf den Schreibtisch
DT="$(xdg-user-dir DESKTOP 2>/dev/null || echo "$HOME/Schreibtisch")"
if [ -d "$DT" ]; then
  cp "$DESK" "$DT/TangFlash.desktop"
  chmod +x "$DT/TangFlash.desktop"
  gio set "$DT/TangFlash.desktop" metadata::trusted true 2>/dev/null || true
fi

# --- USB-Rechte für den Tang (einmalig)
RULE=/etc/udev/rules.d/99-tangnano20k.rules
if [ ! -f "$RULE" ]; then
  echo "USB-Rechte für den Tang einrichten (sudo):"
  echo 'SUBSYSTEM=="usb", ATTRS{idVendor}=="0403", ATTRS{idProduct}=="6010", MODE="0666", GROUP="plugdev"' | sudo tee "$RULE" >/dev/null
  sudo udevadm control --reload-rules && sudo udevadm trigger || true
fi

update-desktop-database "$HOME/.local/share/applications" 2>/dev/null || true

echo
echo "== Fertig =="
echo "Start: Symbol 'TangFlash' auf dem Schreibtisch, im Startmenü - oder im Terminal: tangflash"
echo "Tang jetzt einmal ab- und wieder anstecken (damit die USB-Rechte greifen)."
