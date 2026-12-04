/* SPDX-License-Identifier: Apache-2.0 | Copyright 2026 Jens aus OWL */
/*
 * httpd.c - kleiner Webserver für den FPGA-Companion (Port 80)
 *
 * Version 1.0.8
 *
 * Funktionen:
 *   GET  /                 Weboberfläche (eingebettet)
 *   GET  /api/status       Status als JSON (IP, WLAN, Firmware, Laufwerke)
 *   GET  /api/ls?p=DIR     Verzeichnisliste der SD-Karte als JSON
 *   GET  /api/dl?p=DATEI   Datei herunterladen
 *   PUT  /api/up?p=DATEI   Datei hochladen (Body = Dateiinhalt)
 *   POST /api/rm?p=PFAD    Datei oder leeres Verzeichnis löschen
 *   POST /api/mkdir?p=DIR  Verzeichnis anlegen
 *   POST /api/ins?i=N&p=DATEI  Image in Laufwerk N einlegen
 *   POST /api/ej?i=N       Laufwerk N auswerfen
 *   POST /api/reset        Core-Reset (Aktion "reset" aus der Core-Konfiguration)
 *
 * Aufbau:
 *   - Ein FreeRTOS-Task, Verbindungen werden nacheinander bearbeitet
 *     (spart RAM; der RP2040 ist mit der Firmware schon gut gefüllt).
 *   - Jede Antwort schließt die Verbindung (Connection: close).
 *   - Pfade sind relativ zur SD-Karte, ".." wird abgelehnt.
 *   - Eingelegte Images sind gegen Überschreiben/Löschen geschützt,
 *     genau wie beim FTP-Server.
 *   - Kein Login: nur für das Heimnetz gedacht, Port 80 nicht nach
 *     außen freigeben.
 *
 * Changelog:
 *   1.0.8  Hinweistext über eigenen Puffer (war abgeschnitten -> JSON-Fehler)
 *   1.0.7  Nur aktive Laufwerke anzeigen/anbieten (NanoMig: Storage -> Drives / IDE),
 *          Hinweis, wie man weitere Floppys freischaltet
 *   1.0.6  WLAN-Feld aus der Statuszeile entfernt
 *   1.0.5  WLAN-Signalstärke wieder entfernt: Abfrage aus der Webserver-Task
 *          legte das WLAN lahm (keine Verbindung mehr)
 *   1.0.4  Firmware-Anzeige mit eigenen Versionen (Web/PS2) statt nur Git-Stand,
 *          UTF-8-Zeichen im JSON nicht mehr als \u00xx zerlegt,
 *          WLAN-Signalstärke wird angezeigt (falsche Kennung PICO_CYW43_SUPPORTED -> LIB_PICO_CYW43_ARCH)
 *   1.0.3  Titel und Reset-Knopf kernunabhängig (Name kommt vom Kern: NanoMig,
 *          MiSTeryNano, C64Nano ...)
 *   1.0.2  Kopfzeile: "Code und Design by Jens aus OWL" statt doppeltem Kernnamen
 *   1.0.1  Senden in 1-KB-Stücken mit Wiederholung (lwIP-Puffer zu klein für die
 *          ganze Seite -> Browser bekam nur den Header), sauberes Schließen
 *   1.0.0  Erste Version
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <ctype.h>
#include <stdarg.h>

/* ==================================================================
 * Teil 1: reine Hilfsfunktionen (auf dem PC testbar, HTTPD_HOST_TEST)
 * ================================================================== */

#define HTTPD_PATH_MAX   200     // relativer Pfad auf der SD-Karte
#define HTTPD_FULL_MAX   (HTTPD_PATH_MAX + 8)

// URL-Dekodierung (%XX und '+'), mit Rückfaltung von UTF-8 U+0080..U+00FF
// auf ein Byte. Gegenstück zur JSON-Ausgabe, die Bytes >= 0x80 als \u00XX
// schreibt. So kommen Dateinamen mit Sonderzeichen unverändert zurück.
static bool url_decode(const char *in, size_t inlen, char *out, size_t cap)
{
  size_t o = 0;
  uint8_t tmp[HTTPD_FULL_MAX * 2];
  size_t t = 0;

  // 1. Prozentkodierung auflösen
  for (size_t i = 0; i < inlen; i++) {
    uint8_t c = (uint8_t)in[i];
    if (c == '%' && i + 2 < inlen && isxdigit((unsigned char)in[i+1]) && isxdigit((unsigned char)in[i+2])) {
      char hx[3] = { in[i+1], in[i+2], 0 };
      c = (uint8_t)strtol(hx, NULL, 16);
      i += 2;
    } else if (c == '+') {
      c = ' ';
    }
    if (t >= sizeof(tmp)) return false;
    tmp[t++] = c;
  }

  // 2. UTF-8 C2/C3 xx -> ein Byte
  for (size_t i = 0; i < t; i++) {
    uint8_t c = tmp[i];
    if ((c == 0xC2 || c == 0xC3) && i + 1 < t && (tmp[i+1] & 0xC0) == 0x80) {
      c = (uint8_t)(((c & 0x03) << 6) | (tmp[i+1] & 0x3F));
      i++;
    }
    if (c == 0) return false;          // keine Nullbytes in Pfaden
    if (o + 1 >= cap) return false;
    out[o++] = (char)c;
  }
  out[o] = 0;
  return true;
}

// Parameter "name" aus dem Query-String holen und dekodieren
static bool query_get(const char *query, const char *name, char *out, size_t cap)
{
  if (!query) return false;
  size_t nlen = strlen(name);
  const char *p = query;
  while (*p) {
    const char *amp = strchr(p, '&');
    size_t len = amp ? (size_t)(amp - p) : strlen(p);
    if (len > nlen && p[nlen] == '=' && !strncmp(p, name, nlen))
      return url_decode(p + nlen + 1, len - nlen - 1, out, cap);
    if (len == nlen && !strncmp(p, name, nlen)) {   // "name" ohne Wert
      if (cap) out[0] = 0;
      return true;
    }
    if (!amp) break;
    p = amp + 1;
  }
  return false;
}

// Pfad normalisieren: führende/doppelte '/' und "." entfernen,
// ".." und Steuerzeichen ablehnen. Ergebnis ohne führenden '/',
// "" = Wurzel der SD-Karte.
static bool norm_rel(const char *in, char *out, size_t cap)
{
  size_t o = 0;
  const char *p = in;
  out[0] = 0;
  while (*p) {
    while (*p == '/' || *p == '\\') p++;
    if (!*p) break;
    const char *s = p;
    while (*p && *p != '/' && *p != '\\') {
      if ((uint8_t)*p < 0x20) return false;
      p++;
    }
    size_t n = (size_t)(p - s);
    if (n == 1 && s[0] == '.') continue;
    if (n == 2 && s[0] == '.' && s[1] == '.') return false;
    if (o + n + 2 > cap) return false;
    if (o) out[o++] = '/';
    memcpy(out + o, s, n);
    o += n;
    out[o] = 0;
  }
  return true;
}

// Endung prüfen: passt "name" zu einer der Endungen in ext (NULL-terminiert)?
static bool ext_ok(const char *name, char **ext)
{
  if (!ext) return true;
  const char *dot = strrchr(name, '.');
  if (!dot) return false;
  for (int i = 0; ext[i]; i++)
    if (!strcasecmp(dot + 1, ext[i])) return true;
  return false;
}

// Content-Length aus den Headern lesen, -1 wenn nicht vorhanden
static long header_content_length(const char *hdr)
{
  const char *p = hdr;
  while ((p = strchr(p, '\n'))) {
    p++;
    if (!strncasecmp(p, "Content-Length:", 15)) {
      p += 15;
      while (*p == ' ' || *p == '\t') p++;
      if (!isdigit((unsigned char)*p)) return -1;
      return strtol(p, NULL, 10);
    }
  }
  return -1;
}

// Request-Zeile zerlegen: "GET /pfad?query HTTP/1.1"
// Schreibt Nullbytes in buf. Liefert false bei ungültiger Zeile.
static bool parse_request_line(char *buf, char **method, char **path, char **query)
{
  char *sp1 = strchr(buf, ' ');
  if (!sp1) return false;
  *sp1 = 0;
  char *target = sp1 + 1;
  char *sp2 = strchr(target, ' ');
  if (!sp2) return false;
  *sp2 = 0;
  char *q = strchr(target, '?');
  if (q) *q++ = 0;
  *method = buf;
  *path = target;
  *query = q;
  return (*target == '/');
}

/* ---- Ausgabepuffer mit JSON-Escaping -------------------------------- */
typedef struct {
  int fd;
  char *buf;
  size_t cap, len;
  bool err;
  size_t (*sink)(int fd, const char *d, size_t n);   // 0 = Fehler
} out_t;

static void out_flush(out_t *o)
{
  if (o->len && !o->err) {
    if (o->sink(o->fd, o->buf, o->len) != o->len) o->err = true;
  }
  o->len = 0;
}

static void out_raw(out_t *o, const char *s, size_t n)
{
  while (n && !o->err) {
    size_t room = o->cap - o->len;
    if (!room) { out_flush(o); continue; }
    size_t c = n < room ? n : room;
    memcpy(o->buf + o->len, s, c);
    o->len += c; s += c; n -= c;
  }
}

static void out_str(out_t *o, const char *s) { out_raw(o, s, strlen(s)); }

static void out_fmt(out_t *o, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void out_fmt(out_t *o, const char *fmt, ...)
{
  char b[96];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  if (n > 0) out_raw(o, b, (size_t)n < sizeof(b) ? (size_t)n : sizeof(b) - 1);
}

// JSON-String inkl. Anführungszeichen; Bytes >= 0x80 als \u00XX
static void out_json_str(out_t *o, const char *s)
{
  out_raw(o, "\"", 1);
  for (; s && *s; s++) {
    uint8_t c = (uint8_t)*s;
    if (c == '"' || c == '\\') { char e[2] = { '\\', (char)c }; out_raw(o, e, 2); }
    else if (c < 0x20) out_fmt(o, "\\u%04x", c);   // UTF-8 (>= 0x80) unverändert durchreichen
    else out_raw(o, (const char *)&c, 1);
  }
  out_raw(o, "\"", 1);
}

#ifndef HTTPD_HOST_TEST
/* ==================================================================
 * Teil 2: Server auf dem Companion
 * ================================================================== */

// WLAN-Signalstärke: abgeschaltet. Der direkte CYW43-Aufruf aus der
// Webserver-Task blockiert das WLAN (getestet mit 1.0.4).
// #define HTTPD_HAVE_RSSI 1
#include "lwip/sockets.h"
#include "lwip/netif.h"
#include "lwip/ip4_addr.h"
#include "FreeRTOS.h"
#include "task.h"

#include "debug.h"
#include "sdc.h"
#include "config.h"
#include "sysctrl.h"
#include "menu.h"
#include "version.h"
#include "httpd.h"


#define HTTPD_VERSION "1.0.8"
#ifdef ENABLE_PS2_KBD
#include "rp2040/ps2kbd.h"
#endif

#ifndef FW_VERSION
#define FW_VERSION "<unbekannt>"
#endif

#define HTTP_PORT          80
#define HTTPD_STACK_WORDS  1536
#define REQ_MAX            1024     // Request-Zeile + Header
#define XFER_CHUNK         2048
#define HDR_TIMEOUT_MS     1500     // leere Vorab-Verbindungen der Browser schnell schließen
#define BODY_TIMEOUT_MS    10000

// Puffer nur während einer Anfrage aus dem FreeRTOS-Heap (spart festen RAM)
static char    *s_req;
static uint8_t *s_xbuf;

#include "httpd_page.h"            // Weboberfläche (k_page), erzeugt aus httpd_page.html

/* ---- Senden ----------------------------------------------------------- */
static void set_timeout(int fd, int ms);

// sendet in kleinen Stücken; ist der lwIP-Speicher gerade voll (ENOMEM),
// kurz warten und erneut versuchen statt die Verbindung abzubrechen
#define SEND_CHUNK   1024
#define SEND_RETRIES 300          // x 10 ms = max. 3 s ohne Fortschritt
static size_t sock_sink(int fd, const char *d, size_t n)
{
  size_t done = 0;
  int tries = 0;
  while (done < n) {
    size_t part = n - done;
    if (part > SEND_CHUNK) part = SEND_CHUNK;
    int r = lwip_send(fd, d + done, (int)part, 0);
    if (r > 0) {
      done += (size_t)r;
      tries = 0;
      continue;
    }
    if (++tries > SEND_RETRIES) {
      debugf("HTTP: Senden abgebrochen nach %u von %u Bytes", (unsigned)done, (unsigned)n);
      return 0;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  return done;
}

// Verbindung sauber beenden: erst Senderichtung schließen, Rest lesen,
// damit lwIP noch ausstehende Daten zustellt statt RST zu schicken
static void sock_close(int fd)
{
  char tmp[64];
  lwip_shutdown(fd, SHUT_WR);
  set_timeout(fd, 500);
  for (int i = 0; i < 20; i++)
    if (lwip_recv(fd, tmp, sizeof(tmp), 0) <= 0) break;
  lwip_close(fd);
}

static void set_timeout(int fd, int ms)
{
  struct timeval tv = { .tv_sec = ms / 1000, .tv_usec = (ms % 1000) * 1000 };
  lwip_setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  lwip_setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

static void send_head(int fd, int code, const char *type, long len, const char *extra)
{
  const char *txt = code == 200 ? "OK" : code == 400 ? "Bad Request" :
                    code == 403 ? "Forbidden" : code == 404 ? "Not Found" :
                    code == 405 ? "Method Not Allowed" : code == 409 ? "Conflict" :
                    "Internal Server Error";
  char h[320];
  int n = snprintf(h, sizeof(h),
                   "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nCache-Control: no-store\r\n"
                   "Connection: close\r\n", code, txt, type);
  if (len >= 0) n += snprintf(h + n, sizeof(h) - n, "Content-Length: %ld\r\n", len);
  if (extra) n += snprintf(h + n, sizeof(h) - n, "%s", extra);
  n += snprintf(h + n, sizeof(h) - n, "\r\n");
  sock_sink(fd, h, (size_t)n);
}

static void send_text(int fd, int code, const char *msg)
{
  send_head(fd, code, "text/plain; charset=utf-8", (long)strlen(msg), NULL);
  sock_sink(fd, msg, strlen(msg));
}

static void send_ok_json(int fd)
{
  static const char ok[] = "{\"ok\":true}";
  send_head(fd, 200, "application/json", (long)(sizeof(ok) - 1), NULL);
  sock_sink(fd, ok, sizeof(ok) - 1);
}

static void full_path(const char *rel, char *out, size_t cap)
{
  if (rel[0]) snprintf(out, cap, "%s/%s", CARD_MOUNTPOINT, rel);
  else        snprintf(out, cap, "%s", CARD_MOUNTPOINT);
}

/* ---- Laufwerke aus der Core-Konfiguration ---------------------------- */
// Sucht rekursiv alle Dateiauswahlen (fileselector) im Menü des Cores.
// Doppelte Einträge mit gleichem Index (z. B. DF0 im Haupt- und Untermenü)
// werden nur einmal geliefert.
static config_fsel_t *s_fsel[MAX_DRIVES];

static void collect_fsel(config_menu_t *menu, int depth)
{
  if (!menu || depth > 6) return;
  for (config_menu_entry_t *e = menu->entries; e; e = e->next) {
    if (e->type == CONFIG_MENU_ENTRY_MENU)
      collect_fsel(e->menu, depth + 1);
    else if (e->type == CONFIG_MENU_ENTRY_FILESELECTOR && e->fsel) {
      int i = e->fsel->index;
      if (i >= 0 && i < MAX_DRIVES && !s_fsel[i]) s_fsel[i] = e->fsel;
    }
  }
}

/* ---- Laufwerke, die der Kern gerade wirklich nutzt ------------------
 * NanoMig: "Storage -> Drives" (Variable 'D', 0..3 = 1..4 Laufwerke)
 * schaltet DF1-DF3 frei, "IDE" (Variable 'I') die Festplatten DH0/DH1.
 * Andere Kerne: alle Laufwerke aus dem Menü gelten als aktiv. */
static int menu_var(char id, int def)
{
  for (menu_variable_t *v = menu_get_variables(); v; v = v->next)
    if (v->id == id) return v->value;
  return def;
}

static bool core_is_nanomig(void)
{
  return cfg && cfg->name && !strncmp(cfg->name, "NanoMig", 7);
}

static bool drive_active(int d)
{
  if (!core_is_nanomig()) return true;
  if (d >= 0 && d <= 3) return d <= menu_var('D', 0);
  if (d == 4 || d == 5) return menu_var('I', 1) != 0;
  return true;
}

static void drives_refresh(void)
{
  memset(s_fsel, 0, sizeof(s_fsel));
  if (cfg) collect_fsel(cfg->menu, 0);
}

// relativer Pfad des eingelegten Images (für Anzeige und Schutz)
static bool drive_image_rel(int d, char *out, size_t cap)
{
  char *name = sdc_get_image_name(d);
  if (!name) return false;
  char *cwd = sdc_get_cwd(d);
  char full[HTTPD_FULL_MAX + 64];
  snprintf(full, sizeof(full), "%s/%s", cwd ? cwd : CARD_MOUNTPOINT, name);
  const char *rel = full;
  size_t ml = strlen(CARD_MOUNTPOINT);
  if (!strncmp(rel, CARD_MOUNTPOINT, ml)) rel += ml;
  while (*rel == '/') rel++;
  snprintf(out, cap, "%s", rel);
  return true;
}

// ist rel gerade als Disk/ROM-Image eingelegt?
static bool path_mounted(const char *rel)
{
  char r[HTTPD_FULL_MAX + 64];
  for (int d = 0; d < MAX_DRIVES + MAX_IMAGES; d++)
    if (drive_image_rel(d, r, sizeof(r)) && !strcasecmp(r, rel)) return true;
  return false;
}

/* ---- Handler ---------------------------------------------------------- */
static void h_status(int fd)
{
  drives_refresh();
  out_t o = { .fd = fd, .buf = (char *)s_xbuf, .cap = XFER_CHUNK, .sink = sock_sink };
  send_head(fd, 200, "application/json", -1, NULL);

  char ip[20] = "-";
  if (netif_default) ip4addr_ntoa_r(netif_ip4_addr(netif_default), ip, sizeof(ip));
  int rssi = 0;
#ifdef HTTPD_HAVE_RSSI
  int32_t r32 = 0;
  if (cyw43_wifi_get_rssi(&cyw43_state, &r32) == 0) rssi = (int)r32;
#endif
  // Versionsanzeige: eigene Module + Git-Stand des FPGA-Companion ohne "-dirty"
  char fw[64];
  {
    char base[24];
    snprintf(base, sizeof(base), "%s", FW_VERSION);
    char *d = strstr(base, "-dirty");
    if (d) *d = 0;
#ifdef ENABLE_PS2_KBD
    snprintf(fw, sizeof(fw), "Web %s · PS/2 %s · Basis %s", HTTPD_VERSION, PS2KBD_VERSION, base);
#else
    snprintf(fw, sizeof(fw), "Web %s · Basis %s", HTTPD_VERSION, base);
#endif
  }
  out_str(&o, "{\"fw\":");      out_json_str(&o, fw);
  out_str(&o, ",\"core\":");    out_json_str(&o, (cfg && cfg->name) ? cfg->name : "");
  out_str(&o, ",\"ip\":");      out_json_str(&o, ip);
  out_fmt(&o, ",\"rssi\":%d,\"up\":%lu,\"heap\":%lu,\"drives\":[", rssi,
          (unsigned long)(xTaskGetTickCount() / configTICK_RATE_HZ),
          (unsigned long)xPortGetFreeHeapSize());

  bool first = true;
  char rel[HTTPD_FULL_MAX + 64];
  for (int d = 0; d < MAX_DRIVES; d++) {
    config_fsel_t *f = s_fsel[d];
    if (!f) continue;
    bool have_img = drive_image_rel(d, rel, sizeof(rel));
    if (!drive_active(d) && !have_img) continue;   // inaktiv und leer: nicht anzeigen
    if (!first) out_raw(&o, ",", 1);
    first = false;
    out_fmt(&o, "{\"i\":%d,\"label\":", d);
    out_json_str(&o, f->label ? f->label : "");
    out_str(&o, ",\"ext\":[");
    for (int k = 0; f->ext && f->ext[k]; k++) {
      if (k) out_raw(&o, ",", 1);
      out_json_str(&o, f->ext[k]);
    }
    out_str(&o, "],\"img\":");
    if (have_img) out_json_str(&o, rel);
    else out_str(&o, "null");
    out_fmt(&o, ",\"on\":%s}", drive_active(d) ? "true" : "false");
  }
  out_str(&o, "]");
  // Hinweis, wenn beim NanoMig noch nicht alle Floppys aktiv sind
  if (core_is_nanomig() && menu_var('D', 0) < 3) {
    // eigener Puffer: out_fmt() hat nur 96 Byte (1.0.7 schnitt den Text ab -> kaputtes JSON)
    char hint[160];
    snprintf(hint, sizeof(hint), "%d von 4 Floppy-Laufwerken aktiv. Mehr: OSD \u2192 Storage \u2192 Drives, "
             "dann Settings \u2192 Save settings.", menu_var('D', 0) + 1);
    out_str(&o, ",\"hint\":");
    out_json_str(&o, hint);
  }
  out_str(&o, "}");
  out_flush(&o);
}

static void h_ls(int fd, const char *rel)
{
  char full[HTTPD_FULL_MAX];
  full_path(rel, full, sizeof(full));

  DIR dir;
  FILINFO fno;
  sdc_lock();
  FRESULT res = f_opendir(&dir, full);
  sdc_unlock();
  if (res != FR_OK) { send_text(fd, 404, "Verzeichnis nicht gefunden"); return; }

  out_t o = { .fd = fd, .buf = (char *)s_xbuf, .cap = XFER_CHUNK, .sink = sock_sink };
  send_head(fd, 200, "application/json", -1, NULL);
  out_str(&o, "{\"p\":");
  out_json_str(&o, rel);
  out_str(&o, ",\"e\":[");
  bool first = true;
  for (;;) {
    sdc_lock();
    res = f_readdir(&dir, &fno);
    sdc_unlock();
    if (res != FR_OK || !fno.fname[0]) break;
    if (fno.fattrib & (AM_HID | AM_SYS)) continue;
    if (fno.fname[0] == '.') continue;
    if (!first) out_raw(&o, ",", 1);
    first = false;
    out_str(&o, "{\"n\":");
    out_json_str(&o, fno.fname);
    out_fmt(&o, ",\"s\":%lu,\"d\":%d}", (unsigned long)fno.fsize, (fno.fattrib & AM_DIR) ? 1 : 0);
    if (o.err) break;
  }
  sdc_lock();
  f_closedir(&dir);
  sdc_unlock();
  out_str(&o, "]}");
  out_flush(&o);
}

static void h_dl(int fd, const char *rel)
{
  char full[HTTPD_FULL_MAX];
  full_path(rel, full, sizeof(full));
  FIL f;
  sdc_lock();
  FRESULT r = f_open(&f, full, FA_OPEN_EXISTING | FA_READ);
  sdc_unlock();
  if (r != FR_OK) { send_text(fd, 404, "Datei nicht gefunden"); return; }

  // Dateiname für den Browser, Anführungszeichen ersetzen
  const char *base = strrchr(rel, '/');
  base = base ? base + 1 : rel;
  char extra[HTTPD_PATH_MAX + 64];
  int n = snprintf(extra, sizeof(extra), "Content-Disposition: attachment; filename=\"");
  for (const char *s = base; *s && n < (int)sizeof(extra) - 8; s++)
    extra[n++] = (*s == '"' || (uint8_t)*s < 0x20) ? '_' : *s;
  n += snprintf(extra + n, sizeof(extra) - n, "\"\r\n");

  send_head(fd, 200, "application/octet-stream", (long)f_size(&f), extra);
  for (;;) {
    UINT br = 0;
    sdc_lock();
    r = f_read(&f, s_xbuf, XFER_CHUNK, &br);
    sdc_unlock();
    if (r != FR_OK || !br) break;
    if (sock_sink(fd, (const char *)s_xbuf, br) != br) break;
    if (br < XFER_CHUNK) break;
  }
  sdc_lock();
  f_close(&f);
  sdc_unlock();
}

// Upload: body_have Bytes liegen schon in body (aus dem Header-Puffer)
static void h_up(int fd, const char *rel, long clen, const char *body, size_t body_have)
{
  if (!rel[0] || clen < 0) { send_text(fd, 400, "Pfad oder Länge fehlt"); return; }
  sdc_lock();
  bool mounted = path_mounted(rel);
  sdc_unlock();
  if (mounted) { send_text(fd, 409, "Datei ist eingelegt, erst auswerfen"); return; }

  char full[HTTPD_FULL_MAX];
  full_path(rel, full, sizeof(full));
  FIL f;
  sdc_lock();
  FRESULT r = f_open(&f, full, FA_CREATE_ALWAYS | FA_WRITE);
  sdc_unlock();
  if (r != FR_OK) { send_text(fd, 500, "Datei kann nicht angelegt werden"); return; }

  set_timeout(fd, BODY_TIMEOUT_MS);
  long left = clen;
  bool ok = true;
  const uint8_t *src = (const uint8_t *)body;
  size_t have = body_have > (size_t)left ? (size_t)left : body_have;
  while (left > 0 && ok) {
    if (!have) {
      size_t want = (size_t)left < XFER_CHUNK ? (size_t)left : XFER_CHUNK;
      int got = lwip_recv(fd, s_xbuf, (int)want, 0);
      if (got <= 0) { ok = false; break; }
      src = s_xbuf;
      have = (size_t)got;
    }
    UINT bw = 0;
    sdc_lock();
    r = f_write(&f, src, (UINT)have, &bw);
    sdc_unlock();
    if (r != FR_OK || bw != have) { ok = false; break; }
    left -= (long)have;
    have = 0;
  }
  sdc_lock();
  f_close(&f);
  if (!ok) f_unlink(full);          // halbe Datei nicht liegen lassen
  sdc_unlock();
  if (ok) send_ok_json(fd);
  else    send_text(fd, 500, "Upload abgebrochen (Karte voll oder Verbindung weg)");
  debugf("HTTP: upload %s %s (%ld Bytes)", rel, ok ? "ok" : "fehlgeschlagen", clen);
}

static void h_rm(int fd, const char *rel)
{
  if (!rel[0]) { send_text(fd, 400, "Wurzelverzeichnis kann nicht gelöscht werden"); return; }
  char full[HTTPD_FULL_MAX];
  full_path(rel, full, sizeof(full));
  sdc_lock();
  bool mounted = path_mounted(rel);
  FRESULT r = mounted ? FR_DENIED : f_unlink(full);
  sdc_unlock();
  if (mounted)       send_text(fd, 409, "Datei ist eingelegt, erst auswerfen");
  else if (r != FR_OK) send_text(fd, 500, "Löschen fehlgeschlagen (Verzeichnis nicht leer?)");
  else               send_ok_json(fd);
}

static void h_mkdir(int fd, const char *rel)
{
  if (!rel[0]) { send_text(fd, 400, "Name fehlt"); return; }
  char full[HTTPD_FULL_MAX];
  full_path(rel, full, sizeof(full));
  sdc_lock();
  FRESULT r = f_mkdir(full);
  sdc_unlock();
  if (r != FR_OK) send_text(fd, 500, "Verzeichnis kann nicht angelegt werden");
  else            send_ok_json(fd);
}

static int drive_param(const char *query)
{
  char v[8];
  if (!query_get(query, "i", v, sizeof(v)) || !isdigit((unsigned char)v[0])) return -1;
  int d = atoi(v);
  drives_refresh();
  return (d >= 0 && d < MAX_DRIVES && s_fsel[d]) ? d : -1;
}

static void h_ins(int fd, const char *query, const char *rel)
{
  int d = drive_param(query);
  if (d < 0) { send_text(fd, 400, "Unbekanntes Laufwerk"); return; }
  config_fsel_t *fs = s_fsel[d];
  if (!drive_active(d)) {
    send_text(fd, 409, d <= 3 ? "Laufwerk ist nicht aktiv. Im OSD unter Storage -> Drives mehr Laufwerke "
                                "einstellen und mit Settings -> Save settings speichern."
                              : "Festplatten sind aus. Im OSD unter Storage -> IDE einschalten.");
    return;
  }

  const char *slash = strrchr(rel, '/');
  const char *base = slash ? slash + 1 : rel;
  if (!base[0]) { send_text(fd, 400, "Dateiname fehlt"); return; }
  if (!ext_ok(base, fs->ext)) { send_text(fd, 400, "Falsche Dateiendung für dieses Laufwerk"); return; }

  char full[HTTPD_FULL_MAX];
  full_path(rel, full, sizeof(full));
  FILINFO fno;
  sdc_lock();
  FRESULT r = f_stat(full, &fno);
  sdc_unlock();
  if (r != FR_OK || (fno.fattrib & AM_DIR)) { send_text(fd, 404, "Datei nicht gefunden"); return; }

  // Arbeitsverzeichnis des Laufwerks auf den Ordner der Datei setzen,
  // dann einlegen wie im OSD-Menü
  char dirpath[HTTPD_FULL_MAX];
  if (slash) snprintf(dirpath, sizeof(dirpath), "%s/%.*s", CARD_MOUNTPOINT, (int)(slash - rel), rel);
  else       snprintf(dirpath, sizeof(dirpath), "%s", CARD_MOUNTPOINT);
  sdc_set_cwd(d, dirpath);

  char name[HTTPD_PATH_MAX];
  snprintf(name, sizeof(name), "%s", base);
  if (sdc_image_open(d, name) != 0) { send_text(fd, 500, "Einlegen fehlgeschlagen"); return; }
  if (fs->action) sys_run_action(fs->action);   // z. B. Reset nach HDF-Wechsel
  debugf("HTTP: Laufwerk %d <- %s", d, rel);
  send_ok_json(fd);
}

static void h_ej(int fd, const char *query)
{
  int d = drive_param(query);
  if (d < 0) { send_text(fd, 400, "Unbekanntes Laufwerk"); return; }
  sdc_image_open(d, NULL);
  debugf("HTTP: Laufwerk %d ausgeworfen", d);
  send_ok_json(fd);
}

static void h_reset(int fd)
{
  config_action_t *a = config_get_action("reset");
  if (a) {
    sys_run_action(a);
  } else {
    sys_set_val('R', 1);
    vTaskDelay(pdMS_TO_TICKS(50));
    sys_set_val('R', 0);
  }
  debugf("HTTP: Reset");
  send_ok_json(fd);
}

/* ---- eine Verbindung bearbeiten ------------------------------------- */
static void handle(int fd)
{
  set_timeout(fd, HDR_TIMEOUT_MS);

  // Header lesen bis Leerzeile
  size_t len = 0;
  char *eoh = NULL;
  while (len < REQ_MAX) {
    int r = lwip_recv(fd, s_req + len, (int)(REQ_MAX - len), 0);
    if (r <= 0) return;                     // leere Vorab-Verbindung oder Abbruch
    len += (size_t)r;
    s_req[len] = 0;
    if ((eoh = strstr(s_req, "\r\n\r\n"))) break;
  }
  if (!eoh) { send_text(fd, 400, "Header zu lang"); return; }

  char *body = eoh + 4;
  size_t body_have = len - (size_t)(body - s_req);
  long clen = header_content_length(s_req);

  char *eol = strstr(s_req, "\r\n");
  *eol = 0;
  char *method, *path, *query;
  if (!parse_request_line(s_req, &method, &path, &query)) { send_text(fd, 400, "Ungültige Anfrage"); return; }

  bool get = !strcmp(method, "GET"), post = !strcmp(method, "POST"), put = !strcmp(method, "PUT");

  if (get && (!strcmp(path, "/") || !strcmp(path, "/index.html"))) {
    send_head(fd, 200, "text/html; charset=utf-8", (long)strlen(k_page), NULL);
    sock_sink(fd, k_page, strlen(k_page));
    return;
  }
  if (strncmp(path, "/api/", 5)) { send_text(fd, 404, "Nicht gefunden"); return; }
  const char *api = path + 5;

  // Pfadparameter, falls vorhanden
  char raw[HTTPD_PATH_MAX], rel[HTTPD_PATH_MAX];
  raw[0] = 0;
  bool has_p = query_get(query, "p", raw, sizeof(raw));
  if (has_p && !norm_rel(raw, rel, sizeof(rel))) { send_text(fd, 403, "Ungültiger Pfad"); return; }
  if (!has_p) rel[0] = 0;

  if (get && !strcmp(api, "status"))         h_status(fd);
  else if (get && !strcmp(api, "ls"))        h_ls(fd, rel);
  else if (get && !strcmp(api, "dl"))        h_dl(fd, rel);
  else if (put && !strcmp(api, "up"))        h_up(fd, rel, clen, body, body_have);
  else if (post && !strcmp(api, "rm"))       h_rm(fd, rel);
  else if (post && !strcmp(api, "mkdir"))    h_mkdir(fd, rel);
  else if (post && !strcmp(api, "ins"))      h_ins(fd, query, rel);
  else if (post && !strcmp(api, "ej"))       h_ej(fd, query);
  else if (post && !strcmp(api, "reset"))    h_reset(fd);
  else send_text(fd, 404, "Unbekannte Funktion");
}

static void httpd_thread(void *arg)
{
  (void)arg;
  while (netif_default == NULL)            // warten bis lwIP und Netz bereit
    vTaskDelay(pdMS_TO_TICKS(200));

  int lfd = lwip_socket(AF_INET, SOCK_STREAM, 0);
  if (lfd < 0) { debugf("HTTP: kein Socket"); vTaskDelete(NULL); return; }
  struct sockaddr_in sa;
  memset(&sa, 0, sizeof(sa));
  sa.sin_family = AF_INET;
  sa.sin_port = PP_HTONS(HTTP_PORT);
  sa.sin_addr.s_addr = PP_HTONL(INADDR_ANY);
  int one = 1;
  lwip_setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  if (lwip_bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) < 0 || lwip_listen(lfd, 4) < 0) {
    debugf("HTTP: Port %d nicht verfügbar", HTTP_PORT);
    lwip_close(lfd);
    vTaskDelete(NULL);
    return;
  }
  debugf("HTTP: Webserver auf Port %d", HTTP_PORT);

  for (;;) {
    int fd = lwip_accept(lfd, NULL, NULL);
    if (fd < 0) { vTaskDelay(pdMS_TO_TICKS(200)); continue; }
    s_req  = pvPortMalloc(REQ_MAX + 1);
    s_xbuf = pvPortMalloc(XFER_CHUNK);
    if (s_req && s_xbuf) {
      handle(fd);
    } else {
      static const char busy[] = "HTTP/1.1 503 Service Unavailable\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
      lwip_send(fd, busy, sizeof(busy) - 1, 0);
      debugf("HTTP: kein Speicher frei");
    }
    if (s_req)  vPortFree(s_req);
    if (s_xbuf) vPortFree(s_xbuf);
    s_req = NULL; s_xbuf = NULL;
    sock_close(fd);
  }
}

void httpd_init(void)
{
  if (xTaskCreate(httpd_thread, "httpd", HTTPD_STACK_WORDS, NULL,
                  configMAX_PRIORITIES - 3, NULL) != pdPASS)
    debugf("HTTP: Task konnte nicht gestartet werden");
}

#endif // HTTPD_HOST_TEST
