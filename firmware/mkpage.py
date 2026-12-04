#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0 | Copyright 2026 Jens aus OWL
# Erzeugt httpd_page.h aus httpd_page.html (Weboberfläche als C-String)
import re, sys
src = open(sys.argv[1] if len(sys.argv) > 1 else "httpd_page.html", encoding="utf-8").read()
# Einrückungen am Zeilenanfang entfernen, spart Flash
src = "\n".join(l.strip() for l in src.splitlines() if l.strip())
out = ['// automatisch erzeugt aus httpd_page.html mit mkpage.py - nicht von Hand ändern',
       'static const char k_page[] =']
for line in src.split("\n"):
    b = (line + "\n").encode("utf-8")
    s = ""
    for c in b:
        if c == 0x22: s += '\\"'
        elif c == 0x5c: s += '\\\\'
        elif c == 0x0a: s += '\\n'
        elif 0x20 <= c < 0x7f: s += chr(c)
        else: s += "\\%03o" % c
    out.append('  "' + s + '"')
out[-1] += ";"
open("httpd_page.h", "w").write("\n".join(out) + "\n")
print("httpd_page.h:", len(src.encode()), "Bytes")
