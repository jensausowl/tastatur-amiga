/* SPDX-License-Identifier: Apache-2.0 | Copyright 2026 Jens aus OWL */
/*
 * ps2kbd.c - PS/2-Tastatur direkt am RP2040 (FPGA-Companion)
 *
 * Version 1.2.0
 *
 * Funktionsweise:
 *  - GPIO-IRQ auf fallende CLK-Flanke:
 *      Empfang: 11-Bit-Frames (Start, 8 Daten LSB first, ungerade Parität, Stop)
 *      Senden : Host-zu-Tastatur-Übertragung (für den LED-Befehl 0xED)
 *  - Bytes landen in einem lock-freien Ringpuffer (ISR -> Task)
 *  - ps2kbd_poll() (USB-Task-Kontext):
 *      * dekodiert Scancode-Set 2, pflegt die HID-Bitmap und ruft
 *        kbd_parse_usage_state() auf (Make/Break, OSD-Hotkey wie bei USB)
 *      * Sondertasten: Reset, OSD, Lautstärke, Disk-Wechsel
 *      * Tastatur-LEDs: Power und HDD vom Tang (GP8/GP9), Caps lokal
 *      * meldet unbekannte Tasten im Log (Telnet/UART)
 *
 * Kein PIO: Am Pico W belegen PIO-USB und der CYW43 bereits PIO-Ressourcen.
 *
 * Changelog:
 *   1.2.0  HP-Tasten: E0 4B = OSD (F12), E0 33/34/3B/2B = Disk 1-4,
 *          E0 1C = Festplatten-Auswahl (DH0) direkt im OSD
 *   1.1.3  HP-Taste E0 42 (runder Knopf) = Reset
 *   1.1.2  Power-LED leuchtet dauerhaft, solange das System läuft
 *          (PS2_POWER_MODE 1 = wie Amiga-Power-LED/Audiofilter)
 *   1.1.1  LED-Diagnose im Log, kein dauerhafter Abbruch mehr nach Fehlern
 *          (neuer Versuch alle 2 s), Pegel von GP8/GP9 werden gemeldet
 *   1.1.0  Senden an die Tastatur, LEDs, Sondertasten, Log unbekannter Tasten
 *   1.0.0  Erste Version
 */

#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <ctype.h>
#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/sync.h"

#include "FreeRTOS.h"
#include "task.h"

#include "ps2kbd.h"
#include "../hid.h"
#include "../debug.h"
#include "../menu.h"
#include "../sdc.h"
#include "../config.h"
#include "../sysctrl.h"

// ------------------------------------------------------------------
// Ringpuffer ISR -> Task (ein Erzeuger, ein Verbraucher)
// ------------------------------------------------------------------
#define RB_SIZE 64                      // Zweierpotenz
static volatile uint8_t rb_buf[RB_SIZE];
static volatile uint8_t rb_head = 0;    // nur ISR schreibt
static volatile uint8_t rb_tail = 0;    // nur Task schreibt

// Empfangszustand der ISR
static volatile uint16_t frame = 0;
static volatile uint8_t  bitcnt = 0;
static volatile uint32_t last_edge_us = 0;
static volatile uint32_t err_cnt = 0;
static volatile bool     seen = false;

// Sendezustand (Host -> Tastatur)
static volatile bool     tx_mode = false;
static volatile uint16_t tx_frame = 0;   // Bit 0-7 Daten, 8 Parität, 9 Stop
static volatile uint8_t  tx_bit = 0;
static volatile int8_t   tx_result = 0;  // 0 läuft/keins, 1 ok, -1 Fehler
static uint32_t          tx_t0 = 0;

// Max. Bitabstand ~100 us; längere Pause => Frame neu synchronisieren
#define PS2_BIT_TIMEOUT_US 500
#define PS2_TX_TIMEOUT_US  25000

// Open-Drain nachbilden: 0 = aktiv Low treiben, 1 = loslassen (Pull-up)
static inline void line_set(uint pin, bool level) {
  if(level) gpio_set_dir(pin, GPIO_IN);
  else { gpio_put(pin, 0); gpio_set_dir(pin, GPIO_OUT); }
}

static void __not_in_flash_func(ps2_irq_handler)(void) {
  if(!(gpio_get_irq_event_mask(PS2_CLK_PIN) & GPIO_IRQ_EDGE_FALL))
    return;
  gpio_acknowledge_irq(PS2_CLK_PIN, GPIO_IRQ_EDGE_FALL);

  // ---- Senden: bei jeder fallenden Flanke das nächste Bit anlegen ----
  if(tx_mode) {
    if(tx_bit < 10) {                    // 8 Daten, Parität, Stop
      line_set(PS2_DATA_PIN, (tx_frame >> tx_bit) & 1);
      tx_bit++;
    } else {                             // 11. Takt: ACK der Tastatur
      tx_result = gpio_get(PS2_DATA_PIN) ? -1 : 1;
      line_set(PS2_DATA_PIN, 1);
      tx_mode = false;
      bitcnt = 0;
      frame = 0;
      last_edge_us = time_us_32();
    }
    return;
  }

  // ---- Empfang ----
  uint32_t now = time_us_32();
  if(bitcnt && (now - last_edge_us) > PS2_BIT_TIMEOUT_US) {
    bitcnt = 0;   // abgebrochenen Frame verwerfen
    frame = 0;
  }
  last_edge_us = now;

  // DATA ist bei fallender CLK-Flanke gültig
  if(gpio_get(PS2_DATA_PIN))
    frame |= (1u << bitcnt);
  bitcnt++;

  if(bitcnt < 11) return;

  uint16_t f = frame;
  bitcnt = 0;
  frame = 0;

  uint8_t data = (f >> 1) & 0xFF;
  bool start  = f & 0x001;
  bool parity = (f >> 9) & 1;
  bool stop   = (f >> 10) & 1;
  bool odd = (__builtin_popcount(data) + parity) & 1;

  if(start || !stop || !odd) {
    err_cnt++;
    return;
  }

  uint8_t next = (rb_head + 1) & (RB_SIZE - 1);
  if(next != rb_tail) {
    rb_buf[rb_head] = data;
    rb_head = next;
  }
  seen = true;
}

static bool rb_pop(uint8_t *b) {
  if(rb_tail == rb_head) return false;
  *b = rb_buf[rb_tail];
  rb_tail = (rb_tail + 1) & (RB_SIZE - 1);
  return true;
}

// Byte an die Tastatur senden (nicht blockierend bis auf 120 us)
static void ps2_tx_start(uint8_t b) {
  uint8_t p = (__builtin_popcount(b) & 1) ? 0 : 1;   // ungerade Parität
  tx_frame = (uint16_t)b | ((uint16_t)p << 8) | (1u << 9);
  tx_bit = 0;
  tx_result = 0;

  gpio_set_irq_enabled(PS2_CLK_PIN, GPIO_IRQ_EDGE_FALL, false);
  line_set(PS2_CLK_PIN, 0);              // Sendewunsch: CLK >= 100 us Low
  busy_wait_us_32(120);
  line_set(PS2_DATA_PIN, 0);             // Startbit
  tx_mode = true;
  gpio_acknowledge_irq(PS2_CLK_PIN, GPIO_IRQ_EDGE_FALL);
  gpio_set_irq_enabled(PS2_CLK_PIN, GPIO_IRQ_EDGE_FALL, true);
  line_set(PS2_CLK_PIN, 1);              // CLK freigeben, Tastatur taktet
  tx_t0 = time_us_32();
}

static void ps2_tx_abort(void) {
  tx_mode = false;
  line_set(PS2_DATA_PIN, 1);
  line_set(PS2_CLK_PIN, 1);
  bitcnt = 0;
  frame = 0;
  tx_result = -1;
}

// ------------------------------------------------------------------
// Scancode-Set 2 -> HID-Usage
// 0xE0..0xE7 = HID-Modifier (LCtrl, LShift, LAlt, LGUI, RCtrl, RShift, RAlt, RGUI)
// ------------------------------------------------------------------
static const uint8_t set2_to_hid[0x84] = {
  [0x01]=0x42, [0x03]=0x3E, [0x04]=0x3C, [0x05]=0x3A, [0x06]=0x3B, [0x07]=0x45,
  [0x09]=0x43, [0x0A]=0x41, [0x0B]=0x3F, [0x0C]=0x3D, [0x0D]=0x2B, [0x0E]=0x35,
  [0x11]=0xE2, [0x12]=0xE1, [0x14]=0xE0, [0x15]=0x14, [0x16]=0x1E,
  [0x1A]=0x1D, [0x1B]=0x16, [0x1C]=0x04, [0x1D]=0x1A, [0x1E]=0x1F,
  [0x21]=0x06, [0x22]=0x1B, [0x23]=0x07, [0x24]=0x08, [0x25]=0x21, [0x26]=0x20,
  [0x29]=0x2C, [0x2A]=0x19, [0x2B]=0x09, [0x2C]=0x17, [0x2D]=0x15, [0x2E]=0x22,
  [0x31]=0x11, [0x32]=0x05, [0x33]=0x0B, [0x34]=0x0A, [0x35]=0x1C, [0x36]=0x23,
  [0x3A]=0x10, [0x3B]=0x0D, [0x3C]=0x18, [0x3D]=0x24, [0x3E]=0x25,
  [0x41]=0x36, [0x42]=0x0E, [0x43]=0x0C, [0x44]=0x12, [0x45]=0x27, [0x46]=0x26,
  [0x49]=0x37, [0x4A]=0x38, [0x4B]=0x0F, [0x4C]=0x33, [0x4D]=0x13, [0x4E]=0x2D,
  [0x52]=0x34, [0x54]=0x2F, [0x55]=0x2E,
  [0x58]=0x39, [0x59]=0xE5, [0x5A]=0x28, [0x5B]=0x30,
#if PS2_ISO_LAYOUT
  [0x5D]=0x32,   // ISO: # ' (Non-US #)
#else
  [0x5D]=0x31,   // US:  \ |
#endif
  [0x61]=0x64,   // ISO: < > |
  [0x66]=0x2A,
  [0x69]=0x59, [0x6B]=0x5C, [0x6C]=0x5F,
  [0x70]=0x62, [0x71]=0x63, [0x72]=0x5A, [0x73]=0x5D, [0x74]=0x5E, [0x75]=0x60,
  [0x76]=0x29, [0x77]=0x53, [0x78]=0x44, [0x79]=0x57, [0x7A]=0x5B, [0x7B]=0x56,
  [0x7C]=0x55, [0x7D]=0x61, [0x7E]=0x47,
  [0x83]=0x40,
};

static uint8_t set2_ext_to_hid(uint8_t sc) {
  switch(sc) {
    case 0x11: return 0xE6; // RAlt / AltGr
    case 0x14: return 0xE4; // RCtrl
    case 0x1F: return 0xE3; // LGUI
    case 0x27: return 0xE7; // RGUI
    case 0x2F: return 0x65; // Menu/Application
    case 0x4A: return 0x54; // KP /
    case 0x5A: return 0x58; // KP Enter
    case 0x69: return 0x4D; // End
    case 0x6B: return 0x50; // Left
    case 0x6C: return 0x4A; // Home
    case 0x70: return 0x49; // Insert
    case 0x71: return 0x4C; // Delete
    case 0x72: return 0x51; // Down
    case 0x74: return 0x4F; // Right
    case 0x75: return 0x52; // Up
    case 0x7A: return 0x4E; // Page Down
    case 0x7C: return 0x46; // Print Screen (E0 12 E0 7C, E0 12 wird ignoriert)
    case 0x7D: return 0x4B; // Page Up
    default:   return 0x00; // inkl. "Fake-Shifts" E0 12 / E0 59
  }
}

// ------------------------------------------------------------------
// Sondertasten
// Standard-Multimedia-Codes (Microsoft-Belegung). HP-Tasten können
// abweichen: unbekannte Tasten erscheinen im Log als
//   "PS2: Taste ohne Belegung: E0 xx"
// und werden hier eingetragen.
// ------------------------------------------------------------------
enum { SK_RESET = 1, SK_OSD, SK_VOL_UP, SK_VOL_DOWN, SK_MUTE, SK_DISK, SK_FSEL };

typedef struct {
  uint8_t ext;      // 1 = mit E0-Präfix
  uint8_t code;     // Scancode Set 2
  uint8_t action;
  uint8_t param;    // bei SK_DISK: Diskettennummer
  const char *name;
} special_key_t;

static const special_key_t special_keys[] = {
  { 1, 0x42, SK_RESET,    0, "HP-Rund" },   // HP-Tastatur, runder Knopf
  { 1, 0x37, SK_RESET,    0, "Power"  },
  { 1, 0x3F, SK_RESET,    0, "Sleep"  },
  { 1, 0x5E, SK_RESET,    0, "Wake"   },
  { 1, 0x23, SK_MUTE,     0, "Stumm"  },
  { 1, 0x21, SK_VOL_DOWN, 0, "Leiser" },
  { 1, 0x32, SK_VOL_UP,   0, "Lauter" },
  { 1, 0x3A, SK_OSD,      0, "WWW"    },
  { 1, 0x4B, SK_OSD,      0, "Menue"  },   // OSD wie F12
  { 1, 0x33, SK_DISK,     1, "Disk 1" },
  { 1, 0x34, SK_DISK,     2, "Disk 2" },
  { 1, 0x3B, SK_DISK,     3, "Disk 3" },
  { 1, 0x2B, SK_DISK,     4, "Disk 4" },
  { 1, 0x1C, SK_FSEL,     PS2_HDD_DRIVE, "HDD-Menue" },   // Auswahl DH0:
  // Platzhalter für die HP-Tasten 1-5 (Codes aus dem Log eintragen):
  // { 1, 0x??, SK_DISK, 1, "Disk 1" },
};
#define SPECIAL_COUNT (sizeof(special_keys) / sizeof(special_keys[0]))

#define PS2_VOL_VAR  'A'   // Lautstärke-Variable der Core-Konfiguration
#define PS2_VOL_MAX  4     // NanoMig: 0=Mute .. 4=100%

// ------------------------------------------------------------------
// Tastaturzustand
// ------------------------------------------------------------------
static struct hid_kbd_state_S kbd_state;
static uint8_t keys[32];
static uint8_t modifiers = 0;

static bool    pfx_e0 = false;
static bool    pfx_f0 = false;
static uint8_t skip   = 0;     // Restbytes der Pause-Sequenz
static uint32_t sk_down = 0;   // gedrückte Sondertasten (Bit je Tabelleneintrag)
static uint16_t unknown_last = 0xFFFF;
static bool    caps_on = false;
static bool    kbd_ready = false;

// LED-Zustand
enum { LS_IDLE, LS_WAIT_ACK_CMD, LS_WAIT_ACK_VAL };
static uint8_t  led_state = LS_IDLE;
static uint8_t  led_sent = 0xFF;      // 0xFF = unbekannt -> neu senden
static uint8_t  led_pending = 0;
static uint32_t led_deadline = 0;
static uint32_t led_last = 0;
static uint8_t  led_fail = 0;
static bool     got_ack = false, got_resend = false;
static uint32_t hdd_until = 0;

static inline uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

static void push_state(void) {
  kbd_parse_usage_state(&kbd_state, modifiers, keys);
}

static void set_key(uint8_t hid, bool pressed) {
  if(!hid) return;

  if(hid >= 0xE0 && hid <= 0xE7) {
    uint8_t bit = 1u << (hid - 0xE0);
    uint8_t m = pressed ? (modifiers | bit) : (modifiers & ~bit);
    if(m == modifiers) return;           // Typematic-Wiederholung ignorieren
    modifiers = m;
  } else {
    uint8_t mask = 1u << (hid & 7);
    bool was = keys[hid >> 3] & mask;
    if(was == pressed) return;           // Typematic-Wiederholung ignorieren
    if(pressed) keys[hid >> 3] |= mask;
    else        keys[hid >> 3] &= ~mask;
    if(hid == 0x39 && pressed) caps_on = !caps_on;   // Caps-Lock-LED
  }
  push_state();
}

/* ---- Aktionen der Sondertasten ---------------------------------------- */
static int volume_get(void) {
  for(menu_variable_t *v = menu_get_variables(); v; v = v->next)
    if(v->id == PS2_VOL_VAR) return v->value;
  return -1;
}

static void volume_change(int action) {
  static int8_t before_mute = 2;
  int v = volume_get();
  if(v < 0) { debugf("PS2: Core hat keine Lautstärke-Einstellung"); return; }
  if(action == SK_VOL_UP   && v < PS2_VOL_MAX) v++;
  if(action == SK_VOL_DOWN && v > 0)           v--;
  if(action == SK_MUTE) {
    if(v > 0) { before_mute = (int8_t)v; v = 0; }
    else      v = before_mute;
  }
  menu_set_value(PS2_VOL_VAR, (int8_t)v);
  debugf("PS2: Lautstärke %d", v);
}

static void core_reset(void) {
  config_action_t *a = config_get_action("reset");
  if(a) sys_run_action(a);
  else {
    sys_set_val('R', 1);
    vTaskDelay(pdMS_TO_TICKS(20));
    sys_set_val('R', 0);
  }
  debugf("PS2: Reset");
}

// Im Dateinamen von DF0: "Disk N" (auch "Disk_N", "DiskN", "Disk-N")
// durch die gewünschte Nummer ersetzen und die Datei einlegen.
static void disk_swap(int n) {
  char *cur = sdc_get_image_name(0);
  if(!cur) { debugf("PS2: DF0 ist leer"); return; }

  char name[256];
  snprintf(name, sizeof(name), "%s", cur);
  char *p = NULL;
  for(char *s = name; *s; s++)
    if(!strncasecmp(s, "disk", 4)) p = s + 4;     // letztes Vorkommen
  if(!p) { debugf("PS2: kein 'Disk N' im Namen %s", cur); return; }
  while(*p == ' ' || *p == '_' || *p == '-') p++;
  if(!isdigit((unsigned char)*p)) { debugf("PS2: kein 'Disk N' im Namen %s", cur); return; }
  char *q = p;
  while(isdigit((unsigned char)*q)) q++;

  char newname[256];
  snprintf(newname, sizeof(newname), "%.*s%d%s", (int)(p - name), name, n, q);
  if(!strcmp(newname, cur)) return;

  char full[320];
  char *cwd = sdc_get_cwd(0);
  snprintf(full, sizeof(full), "%s/%s", cwd ? cwd : CARD_MOUNTPOINT, newname);
  FILINFO fno;
  sdc_lock();
  FRESULT r = f_stat(full, &fno);
  sdc_unlock();
  if(r != FR_OK) { debugf("PS2: %s nicht gefunden", newname); return; }

  if(sdc_image_open(0, newname) == 0) debugf("PS2: DF0 <- %s", newname);
  else                                 debugf("PS2: Einlegen von %s fehlgeschlagen", newname);
}

static void special_do(const special_key_t *k) {
  debugf("PS2: Sondertaste %s", k->name);
  switch(k->action) {
    case SK_RESET:    core_reset(); break;
    case SK_OSD:      set_key(0x45, true); set_key(0x45, false); break;   // wie F12
    case SK_VOL_UP:
    case SK_VOL_DOWN:
    case SK_MUTE:     volume_change(k->action); break;
#if PS2_DISK_KEY_MODE == 1
    case SK_DISK:     menu_open_fileselector(k->param - 1); break;   // DF0..DF3-Auswahl
#else
    case SK_DISK:     disk_swap(k->param); break;                    // "Disk N" in DF0
#endif
    case SK_FSEL:     menu_open_fileselector(k->param); break;
  }
}

static int special_find(bool ext, uint8_t code) {
  for(unsigned i = 0; i < SPECIAL_COUNT; i++)
    if(special_keys[i].ext == ext && special_keys[i].code == code) return (int)i;
  return -1;
}

/* ---- Byte-Auswertung -------------------------------------------------- */
static void handle_byte(uint8_t b) {
  if(skip) { skip--; return; }

  switch(b) {
    case 0xAA:                 // BAT ok (Tastatur eingeschaltet/Reset)
      debugf("PS2: Tastatur erkannt (BAT 0xAA)");
      memset(keys, 0, sizeof(keys));
      modifiers = 0;
      push_state();
      pfx_e0 = pfx_f0 = false;
      kbd_ready = true;
      led_sent = 0xFF;         // LEDs neu setzen
      led_fail = 0;
      led_state = LS_IDLE;
      return;
    case 0xFA: got_ack = true;    pfx_e0 = pfx_f0 = false; return;   // ACK
    case 0xFE: got_resend = true; pfx_e0 = pfx_f0 = false; return;   // Resend
    case 0x00: case 0xFF:      // Puffer-Überlauf / Fehler
    case 0xEE: case 0xFC:      // Echo / BAT-Fehler
      pfx_e0 = pfx_f0 = false;
      return;
    case 0xE0: pfx_e0 = true; return;
    case 0xF0: pfx_f0 = true; return;
    case 0xE1:                 // Pause: E1 14 77 E1 F0 14 F0 77 (kein Break)
      skip = 7;
      set_key(0x48, true);
      set_key(0x48, false);
      pfx_e0 = pfx_f0 = false;
      return;
  }

  bool ext = pfx_e0, brk = pfx_f0;
  pfx_e0 = pfx_f0 = false;
  kbd_ready = true;

  // Sondertasten zuerst
  int sk = special_find(ext, b);
  if(sk >= 0) {
    uint32_t bit = 1u << sk;
    if(!brk && !(sk_down & bit)) { sk_down |= bit; special_do(&special_keys[sk]); }
    if(brk) sk_down &= ~bit;
    return;
  }

  uint8_t hid = ext ? set2_ext_to_hid(b) : (b < sizeof(set2_to_hid) ? set2_to_hid[b] : 0);
  if(!hid) {
    bool fake_shift = ext && (b == 0x12 || b == 0x59);
    uint16_t id = (uint16_t)(ext ? 0xE000 : 0) | b;
    if(!fake_shift && !brk && unknown_last != id) {
      debugf("PS2: Taste ohne Belegung: %s%02X", ext ? "E0 " : "", b);
      unknown_last = id;
    }
    if(brk && unknown_last == id) unknown_last = 0xFFFF;
    return;
  }
  set_key(hid, !brk);
}

/* ---- LEDs ------------------------------------------------------------- */
static void led_fail_step(uint32_t now, const char *why) {
  led_state = LS_IDLE;
  led_last = now;
  led_fail++;
  debugf("PS2: LED-Befehl fehlgeschlagen (%s), Versuch %u", why, led_fail);
}

static const char *fail_reason(void) {
  if(got_resend)    return "Tastatur verlangt Wiederholung";
  if(tx_result < 0) return "Senden gescheitert, kein ACK-Bit";
  return "keine Antwort 0xFA";
}

static void led_poll(void) {
  uint32_t now = now_ms();

  if(tx_mode && (time_us_32() - tx_t0) > PS2_TX_TIMEOUT_US) {
    ps2_tx_abort();
    debugf("PS2: Senden abgebrochen (Timeout)");
  }

  // Pegel der LED-Eingänge melden (Diagnose)
  static int8_t pwr_last = -1;
  static uint32_t hdd_logged = 0;
  int8_t pwr_now = gpio_get(PS2_LED_PWR_PIN) ? 0 : 1;
  if(pwr_now != pwr_last) {
    debugf("PS2: Power-Signal (GP%d) %s", PS2_LED_PWR_PIN, pwr_now ? "AN" : "aus");
    pwr_last = pwr_now;
  }
  if(!gpio_get(PS2_LED_HDD_PIN) && (now - hdd_logged) > 5000) {
    debugf("PS2: HDD-Zugriff erkannt (GP%d)", PS2_LED_HDD_PIN);
    hdd_logged = now;
  }

  // alle 15 s eine Statuszeile (Diagnose, auch nach späterem Telnet-Verbinden)
  static uint32_t status_last = 0;
  if(now - status_last > 15000) {
    status_last = now;
    debugf("PS2: Status: Tastatur %s, Power-Signal %s, LEDs gesendet 0x%02X, Fehler %u",
           kbd_ready ? "bereit" : "nicht gemeldet", pwr_now ? "AN" : "aus",
           led_sent, led_fail);
  }

  // gewünschten LED-Zustand bestimmen
  if(!gpio_get(PS2_LED_HDD_PIN)) hdd_until = now + PS2_HDD_HOLD_MS;
  uint8_t want = 0;
#if PS2_POWER_MODE
  if(pwr_now)                            want |= PS2_LED_FOR_POWER;   // wie Amiga (Audiofilter)
#else
  want |= PS2_LED_FOR_POWER;                                         // System läuft
#endif
  if((int32_t)(hdd_until - now) > 0)     want |= PS2_LED_FOR_HDD;
  if(caps_on)                            want |= PS2_LED_FOR_CAPS;

  switch(led_state) {
    case LS_IDLE:
      // nach 5 Fehlern nur noch alle 2 s ein neuer Versuch
      if(kbd_ready && !tx_mode && want != led_sent &&
         (now - led_last) >= (led_fail >= 5 ? 2000u : 30u)) {
        led_pending = want;
        got_ack = got_resend = false;
        ps2_tx_start(0xED);
        led_state = LS_WAIT_ACK_CMD;
        led_deadline = now + 40;
      }
      break;

    case LS_WAIT_ACK_CMD:
      if(got_ack && !tx_mode) {
        got_ack = false;
        ps2_tx_start(led_pending);
        led_state = LS_WAIT_ACK_VAL;
        led_deadline = now + 40;
      } else if(got_resend || tx_result < 0 || (int32_t)(now - led_deadline) > 0) {
        led_fail_step(now, fail_reason());
      }
      break;

    case LS_WAIT_ACK_VAL:
      if(got_ack) {
        got_ack = false;
        if(led_fail || led_sent == 0xFF)
          debugf("PS2: LEDs gesetzt (0x%02X)", led_pending);
        led_sent = led_pending;
        led_state = LS_IDLE;
        led_last = now;
        led_fail = 0;
      } else if(got_resend || tx_result < 0 || (int32_t)(now - led_deadline) > 0) {
        led_fail_step(now, fail_reason());
      }
      break;
  }
}

// ------------------------------------------------------------------
// Öffentliche Funktionen
// ------------------------------------------------------------------
void ps2kbd_init(void) {
  debugf("PS2: v1.2.0 CLK=GP%d DATA=GP%d LED-Eingänge Power=GP%d HDD=GP%d",
         PS2_CLK_PIN, PS2_DATA_PIN, PS2_LED_PWR_PIN, PS2_LED_HDD_PIN);

  memset(&kbd_state, 0, sizeof(kbd_state));
  memset(keys, 0, sizeof(keys));

  // CLK/DATA: Open-Drain, Pull-ups sitzen auf dem BSS138-Modul
  gpio_init(PS2_CLK_PIN);
  gpio_set_dir(PS2_CLK_PIN, GPIO_IN);
  gpio_pull_up(PS2_CLK_PIN);
  gpio_init(PS2_DATA_PIN);
  gpio_set_dir(PS2_DATA_PIN, GPIO_IN);
  gpio_pull_up(PS2_DATA_PIN);

  // LED-Eingänge vom Tang (Low-aktiv); offen = Pull-up = LED aus
  gpio_init(PS2_LED_PWR_PIN);
  gpio_set_dir(PS2_LED_PWR_PIN, GPIO_IN);
  gpio_pull_up(PS2_LED_PWR_PIN);
  gpio_init(PS2_LED_HDD_PIN);
  gpio_set_dir(PS2_LED_HDD_PIN, GPIO_IN);
  gpio_pull_up(PS2_LED_HDD_PIN);

  gpio_add_raw_irq_handler(PS2_CLK_PIN, ps2_irq_handler);
  gpio_set_irq_enabled(PS2_CLK_PIN, GPIO_IRQ_EDGE_FALL, true);
  irq_set_enabled(IO_IRQ_BANK0, true);
}

void ps2kbd_poll(void) {
  uint8_t b;
  while(rb_pop(&b))
    handle_byte(b);

  led_poll();

  static uint32_t last_err = 0;
  if(err_cnt != last_err) {
    debugf("PS2: Frame-Fehler gesamt: %lu", (unsigned long)err_cnt);
    last_err = err_cnt;
  }
}

bool ps2kbd_present(void) {
  return seen;
}
