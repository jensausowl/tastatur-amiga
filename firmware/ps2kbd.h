/* SPDX-License-Identifier: Apache-2.0 | Copyright 2026 Jens aus OWL */
/*
 * ps2kbd.h - PS/2 keyboard connected directly to the RP2040/RP2350
 *
 * Only built with ENABLE_PS2_KBD (cmake -DPS2_KBD=ON).
 *
 * Version 1.3.1
 *
 * Changelog:
 *   1.3.1  ps2kbd_led_pins() for the LED display in the web interface
 *   1.3.0  Ported to current FPGA-Companion (feeds kbd_parse() with boot
 *          reports), keyboard lights follow the core (HID command 5) unless
 *          PS2_LED_PINS is set, OSD key uses the configured menu hotkey,
 *          English messages
 *   1.2.0  Extra keys E0 4B = OSD, E0 33/34/3B/2B = disk 1-4, E0 1C = HDD selector
 *   1.1.3  Extra key E0 42 = reset
 *   1.1.2  Power LED permanently on (PS2_POWER_MODE)
 *   1.1.1  LED diagnostics, periodic retries
 *   1.1.0  Host-to-keyboard transfer (LED command 0xED), extra keys, log of
 *          unmapped keys
 *   1.0.0  First version: reception via GPIO IRQ, scancode set 2 -> HID
 */

#ifndef PS2KBD_H
#define PS2KBD_H

#define PS2KBD_VERSION "1.3.1"     // shown in the web interface status

#include <stdbool.h>
#include <stdint.h>

/* ---- Pins -------------------------------------------------------------- */
// CLK and DATA need a level shifter (e.g. BSS138) between the 5 V keyboard
// and the 3.3 V Pico. GP2/GP3 are taken by PIO-USB.
#ifndef PS2_CLK_PIN
#define PS2_CLK_PIN   10
#endif
#ifndef PS2_DATA_PIN
#define PS2_DATA_PIN  11
#endif

/* ---- Keyboard lights ---------------------------------------------------- */
// PS2_LED_PINS 0: the three lights follow the core (Num/Caps/Scroll as
//                 requested via HID command 5), like USB keyboards.
// PS2_LED_PINS 1: Num = power and Scroll = disk activity, read from two
//                 extra wires to the FPGA LED pins (3.3 V, active low);
//                 Caps follows the core (or the Caps Lock key if the core
//                 does not send lights).
#ifndef PS2_LED_PINS
#define PS2_LED_PINS 0
#endif

#if PS2_LED_PINS
#ifndef PS2_LED_PWR_PIN
#define PS2_LED_PWR_PIN  8   // e.g. Tang Nano 20K pin 15 (NanoMig power LED)
#endif
#ifndef PS2_LED_HDD_PIN
#define PS2_LED_HDD_PIN  9   // e.g. Tang Nano 20K pin 17 (NanoMig HDD LED)
#endif
#define PS2_HDD_HOLD_MS  120 // keep the disk light on at least this long
// Power light: 0 = always on while the system runs
//              1 = follows the FPGA power LED (on NanoMig this is the audio
//                  filter state and goes off e.g. under WHDLoad)
#ifndef PS2_POWER_MODE
#define PS2_POWER_MODE   0
#endif
#endif

/* ---- Layout ------------------------------------------------------------ */
// 1 = ISO keyboard (key next to Enter -> HID 0x32), 0 = US (\ -> HID 0x31)
#ifndef PS2_ISO_LAYOUT
#define PS2_ISO_LAYOUT 1
#endif

/* ---- Extra keys (multimedia keys, see special_keys[] in ps2kbd.c) ------ */
// Disk keys: 0 = insert the image with "Disk N" in its name into DF0
//            1 = open the file selector of drive N-1
#ifndef PS2_DISK_KEY_MODE
#define PS2_DISK_KEY_MODE  0
#endif
// drive index of the hard disk file selector (NanoMig: "Harddisk DH0:" = 4)
#ifndef PS2_HDD_DRIVE
#define PS2_HDD_DRIVE      4
#endif

void ps2kbd_init(void);              // once, from mcu_hw_spi_init()
void ps2kbd_poll(void);              // periodically, from the USB task
bool ps2kbd_present(void);           // true once data has been received
void ps2kbd_core_leds(uint8_t leds); // lights wanted by the core (HID order:
                                     // bit 0 Num, 1 Caps, 2 Scroll)
#if PS2_LED_PINS
uint8_t ps2kbd_led_pins(uint32_t hold_ms);   // bit 0 = GP8, bit 1 = GP9
#endif

#endif // PS2KBD_H
