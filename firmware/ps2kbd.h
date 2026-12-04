/* SPDX-License-Identifier: Apache-2.0 | Copyright 2026 Jens aus OWL */
/*
 * ps2kbd.h - PS/2-Tastatur direkt am RP2040 (FPGA-Companion)
 *
 * Version 1.2.0
 *
 * Changelog:
 *   1.2.0  E0 4B = OSD, E0 33/34/3B/2B = Disk 1-4, E0 1C = HDD-Auswahl
 *   1.1.3  HP-Taste E0 42 = Reset
 *   1.1.2  Power-LED dauerhaft an (PS2_POWER_MODE)
 *   1.1.1  LED-Diagnose, regelmäßige Neuversuche
 *   1.1.0  Senden an die Tastatur (LED-Befehl 0xED), Tastatur-LEDs für
 *          Power/HDD/Caps, Sondertasten (Reset, OSD, Lautstärke,
 *          Disk-Wechsel), Log unbekannter Tasten
 *   1.0.0  Erste Version: Empfang per GPIO-IRQ, Set-2 -> HID,
 *          Einspeisung über kbd_parse_usage_state()
 */

#ifndef PS2KBD_H
#define PS2KBD_H

#define PS2KBD_VERSION "1.2.0"     // für Statusanzeige (Webserver)

#include <stdbool.h>
#include <stdint.h>

/* ---- Pinbelegung Pico ------------------------------------------------ */
#ifndef PS2_CLK_PIN
#define PS2_CLK_PIN   10   // PS/2 CLK  (über BSS138 Kanal 1)
#endif
#ifndef PS2_DATA_PIN
#define PS2_DATA_PIN  11   // PS/2 DATA (über BSS138 Kanal 2)
#endif
// LED-Signale vom Tang (3,3 V, Low-aktiv, direkt verbinden)
#ifndef PS2_LED_PWR_PIN
#define PS2_LED_PWR_PIN  8 // Pico GP8 <- Tang Pin 15 (L6, Power-LED)
#endif
#ifndef PS2_LED_HDD_PIN
#define PS2_LED_HDD_PIN  9 // Pico GP9 <- Tang Pin 17 (L15, HDD-LED)
#endif

/* ---- Zuordnung der Tastatur-LEDs -------------------------------------- */
// PS/2-LED-Bits: 0 = Rollen, 1 = Num ("1"), 2 = Caps ("A")
#define PS2_LEDBIT_SCROLL 0x01
#define PS2_LEDBIT_NUM    0x02
#define PS2_LEDBIT_CAPS   0x04

#ifndef PS2_LED_FOR_POWER
#define PS2_LED_FOR_POWER PS2_LEDBIT_NUM     // LED "1"
#endif
#ifndef PS2_LED_FOR_HDD
#define PS2_LED_FOR_HDD   PS2_LEDBIT_SCROLL  // LED "Rollen"
#endif
#ifndef PS2_LED_FOR_CAPS
#define PS2_LED_FOR_CAPS  PS2_LEDBIT_CAPS    // LED "A"
#endif
#define PS2_HDD_HOLD_MS   120
// Power-LED: 0 = leuchtet immer, solange das System läuft
//            1 = folgt der Amiga-Power-LED (Tang Pin 15, geht bei
//                abgeschaltetem Audiofilter aus, z. B. unter WHDLoad)
#ifndef PS2_POWER_MODE
#define PS2_POWER_MODE    0
#endif   // HDD-LED nach Zugriff mindestens so lange an

/* ---- Tastaturlayout --------------------------------------------------- */
// 1 = deutsche/ISO-Tastatur (#-Taste -> HID 0x32), 0 = US (\ -> HID 0x31)
#ifndef PS2_ISO_LAYOUT
#define PS2_ISO_LAYOUT 1
#endif

void ps2kbd_init(void);   // einmalig aus mcu_hw_spi_init() aufrufen
void ps2kbd_poll(void);   // zyklisch aus dem USB-Task aufrufen
bool ps2kbd_present(void);// true, sobald Daten empfangen wurden

// Disk-Tasten (E0 33/34/3B/2B):
//   0 = in DF0 die Datei mit "Disk 1..4" im Namen einlegen (Diskwechsel)
//   1 = OSD-Auswahl für DF0..DF3 öffnen
#define PS2_DISK_KEY_MODE  0

// Laufwerksindex der Festplatte (NanoMig: "Harddisk DH0:" = 4)
#define PS2_HDD_DRIVE      4

#endif // PS2KBD_H
