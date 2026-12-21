#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0 | Copyright 2026 Jens aus OWL
# generates httpd_page.h from httpd_page.html (web UI as a C string)
import re, sys
src = open(sys.argv[1] if len(sys.argv) > 1 else "httpd_page.html", encoding="utf-8").read()
# strip indentation, saves flash
src = "\n".join(l.strip() for l in src.splitlines() if l.strip())
out = ['// generated from httpd_page.html by mkpage.py - do not edit',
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
print("httpd_page.h:", len(src.encode()), "bytes")
