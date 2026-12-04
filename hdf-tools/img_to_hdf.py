#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0 | Copyright 2026 Jens aus OWL
"""
img_to_hdf.py - macht aus einem Amiga-Karten-Image (MBR + RDB ab Block 1..15)
ein HDF mit RDB in Block 0, wie NanoMig es verlangt.

Version 1.0.0

Aufruf:
    python3 img_to_hdf.py AGS_Classic_AGA_v30.img [AGS_Classic_AGA_v30.hdf]

Ablauf:
  1. RDSK in Block 0..15 suchen, Prüfsumme kontrollieren
  2. alle Partitionen (PART-Kette) anzeigen und prüfen
  3. Kopie bis zum Ende der Amiga-Platte schreiben (PC-Partitionen dahinter
     entfallen), dabei den RDSK-Block nach Block 0 kopieren
Die Quelldatei wird nicht verändert.

Changelog:
  1.0.0  Erste Version
"""
import os, struct, sys, time

BS = 512

def longs(b): return struct.unpack(">128I", b)

def chk_ok(b):
    L = longs(b)
    n = L[1]
    return n <= 128 and (sum(L[:n]) & 0xFFFFFFFF) == 0

def bstr(b, off, maxlen):
    n = b[off]
    return b[off + 1: off + 1 + min(n, maxlen)].decode("latin-1")

def main():
    if len(sys.argv) < 2:
        print(__doc__); sys.exit(1)
    src = sys.argv[1]
    dst = sys.argv[2] if len(sys.argv) > 2 else os.path.splitext(src)[0] + ".hdf"
    if os.path.abspath(src) == os.path.abspath(dst):
        sys.exit("Ziel darf nicht gleich Quelle sein")
    size = os.path.getsize(src)

    with open(src, "rb") as f:
        # 1. RDSK suchen
        rdsk_blk = None
        for blk in range(16):
            f.seek(blk * BS); d = f.read(BS)
            if d[:4] == b"RDSK":
                rdsk_blk, rdsk = blk, d
                break
        if rdsk_blk is None:
            sys.exit("Kein RDSK in Block 0-15 gefunden")
        if not chk_ok(rdsk):
            sys.exit("RDSK-Prüfsumme falsch - Image beschädigt?")
        R = longs(rdsk)
        cyls, secs, heads = R[16], R[17], R[18]
        cylblocks = R[36] or secs * heads
        print("RDSK          : Block %d, %d Zylinder, %d Köpfe, %d Sektoren (%d Blöcke/Zyl.)"
              % (rdsk_blk, cyls, heads, secs, cylblocks))
        if rdsk_blk == 0:
            sys.exit("RDSK liegt schon in Block 0 - einfach in .hdf umbenennen")

        # 2. Partitionen
        nxt, end_blk, n = R[7], cyls * cylblocks, 0
        while nxt != 0xFFFFFFFF and n < 32:
            f.seek(nxt * BS); p = f.read(BS)
            if p[:4] != b"PART" or not chk_ok(p):
                sys.exit("Defekter PART-Block in Block %d" % nxt)
            P = longs(p)
            env = P[32:32 + 20]
            lo, hi, dostype = env[9], env[10], env[16]
            pcb = env[3] * env[5]                      # Köpfe * Sektoren der Partition
            last = (hi + 1) * pcb
            end_blk = max(end_blk, last)
            dt = struct.pack(">I", dostype)
            dts = dt[:3].decode("latin-1", "replace") + "\\%d" % dt[3]
            print("Partition     : %-6s Zyl. %6d-%6d  %7.1f MB  %s%s" % (
                bstr(p, 36, 31), lo, hi, (hi - lo + 1) * pcb * BS / 1048576, dts,
                "  bootfähig" if P[5] & 1 else ""))
            nxt, n = P[4], n + 1

        end_bytes = end_blk * BS
        if end_bytes > size:
            sys.exit("Image ist kürzer als die Amiga-Platte (%d < %d) - Download unvollständig?"
                     % (size, end_bytes))
        print("Neue Größe    : %.2f GB (statt %.2f GB)" % (end_bytes / 1e9, size / 1e9))

        # freien Platz prüfen
        st = os.statvfs(os.path.dirname(os.path.abspath(dst)))
        if st.f_bavail * st.f_frsize < end_bytes:
            sys.exit("Zu wenig freier Platz für %s" % dst)

        # 3. Kopieren
        f.seek(0)
        t0, done, chunk = time.time(), 0, 8 << 20
        with open(dst, "wb") as o:
            while done < end_bytes:
                d = f.read(min(chunk, end_bytes - done))
                if not d:
                    sys.exit("Lesefehler bei %d Bytes" % done)
                if done == 0:
                    d = rdsk + d[BS:]              # RDSK nach Block 0, MBR entfällt
                o.write(d)
                done += len(d)
                if done % (512 << 20) < chunk or done == end_bytes:
                    rate = done / max(time.time() - t0, 0.1) / 1e6
                    print("\rKopiere       : %5.1f %%  (%.0f MB/s)" % (done * 100 / end_bytes, rate),
                          end="", flush=True)
        print()

    with open(dst, "rb") as o:
        if o.read(4) != b"RDSK":
            sys.exit("Prüfung fehlgeschlagen")
    print("Fertig        : %s (%d Bytes), RDSK in Block 0" % (dst, end_bytes))

if __name__ == "__main__":
    main()
