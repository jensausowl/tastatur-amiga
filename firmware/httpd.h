/* SPDX-License-Identifier: Apache-2.0 | Copyright 2026 Jens aus OWL */
/*
 * httpd.h - kleiner Webserver für den FPGA-Companion (Port 80)
 *
 * Version 1.0.0
 *
 * Changelog:
 *   1.0.0  Erste Version: Statusseite, Disks einlegen/auswerfen,
 *          Dateien hoch-/runterladen/löschen, Core-Reset
 */
#ifndef HTTPD_H
#define HTTPD_H

void httpd_init(void);

#endif // HTTPD_H
