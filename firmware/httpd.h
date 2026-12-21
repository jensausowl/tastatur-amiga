/* SPDX-License-Identifier: Apache-2.0 | Copyright 2026 Jens aus OWL */
/*
 * httpd.h - small web server for the FPGA-Companion (port 80)
 *
 * Only built with ENABLE_HTTPD (cmake -DHTTPD=ON).
 */
#ifndef HTTPD_H
#define HTTPD_H

void httpd_init(void);

#endif // HTTPD_H
