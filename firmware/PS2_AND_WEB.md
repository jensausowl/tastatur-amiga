# Optional: PS/2 keyboard and web interface

Two optional, community maintained extensions. Both are **off by default**
and not part of the official builds; enable them with CMake options:

```
cd src/rp2040 && mkdir build && cd build
cmake -DBOARD=PICO2 -DPS2_KBD=ON -DHTTPD=ON ..      # Pico 2 W
cmake -DBOARD=PICO  -DPS2_KBD=ON ..                 # Pico W (no web UI)
```

| Option          | Boards       | Effect |
|-----------------|--------------|--------|
| `PS2_KBD`       | PICO, PICO2  | PS/2 keyboard directly on the Pico |
| `PS2_LED_PINS`  | with PS2_KBD | Num/Scroll lights show the power/disk LED of the core (GP8/GP9) |
| `HTTPD`         | PICO2        | Web interface on port 80 |

## PS/2 keyboard (`src/rp2040/ps2kbd.c`)

Wiring (a level shifter such as a BSS138 module is required, the keyboard
runs on 5 V):

| Keyboard | Pico     |
|----------|----------|
| CLK      | GP10     |
| DATA     | GP11     |
| +5 V     | VBUS     |
| GND      | GND      |

The keyboard is fed into the regular HID path (`kbd_parse()`), so key
mapping, the OSD hotkey (`[menu] hotkey` in the ini file) and the core
keyboard lights (HID command 5) work like with a USB keyboard. Pins and
layout can be changed with the defines in `ps2kbd.h`.

Extra keys of multimedia keyboards (E0 codes, see `special_keys[]`):

| Key                  | Function |
|----------------------|----------|
| Power / Sleep / Wake | core reset |
| Mute, Volume -/+     | core volume |
| WWW, Menu            | open the OSD |
| Disk 1-4 keys        | insert disk image N into DF0 (or open the file selector of drive N) |
| HDD key              | open the hard disk file selector |

Unknown keys are logged on the debug UART as `PS2: unmapped key: E0 xx`.

`PS2_LED_PINS=ON`: wire the power LED and disk LED outputs of the FPGA
(e.g. Tang Nano 20K pins 15/17 with NanoMig) to GP8/GP9; Num Lock then shows
power and Scroll Lock disk activity.

## Web interface (`src/httpd.c`)

Open `http://<ip of the companion>/` in a browser. The page is English or
German depending on the browser language.

- shows IP, firmware, uptime and all drives of the current core
- insert and eject disk images, core reset
- "Pico update" button: reboots the Pico into BOOTSEL mode (USB drive for
  a new .uf2), no need to press the BOOTSEL button (`POST /api/bootsel`)
- browse the SD card, upload (drag & drop), download, delete, create folders
- inserted images are protected against overwriting/deleting

JSON API: see the header of `src/httpd.c`. The page itself is
`src/httpd_page.html`; after changing it run `python3 mkpage.py` in `src/`
to regenerate `httpd_page.h`.

**There is no login.** Use it in your home network only and never forward
port 80 to the internet.

Needs the RAM of a Pico 2 W; with the Pico W the firmware does not fit.

Code and design by JaOWL - Apache License 2.0
