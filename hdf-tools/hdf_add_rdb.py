#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0 | Copyright 2026 Jens aus OWL
"""
hdf_add_rdb.py - setzt einen RDB-Kopf (Rigid Disk Block) vor ein
Partitions-Hardfile ohne RDB (z. B. WinUAE-Hardfile mit DOS\\0..DOS\\7),
damit NanoMig/Minimig es als IDE-Festplatte erkennt.

Version 1.0.0

Aufruf:
    python3 hdf_add_rdb.py System.hdf [System_rdb.hdf]

Ablauf:
  1. prüft das Quell-Image (DOS-Kennung, Größe, Lage des Root-Blocks)
  2. schreibt RDSK + PART (Geometrie: 1 Kopf, 32 Sektoren/Spur,
     2 Zylinder für den RDB, Partition ab Zylinder 2, bootfähig, DH0)
  3. hängt die Partition unverändert dahinter an
Die Quelldatei wird nicht verändert.

Changelog:
  1.0.0  Erste Version
"""
import os
import struct
import sys

BS = 512                 # Blockgröße
SECTORS = 32             # Blöcke pro Spur
HEADS = 1
CYLBLOCKS = SECTORS * HEADS
RDB_CYLS = 2             # Zylinder für den RDB-Bereich
RESERVED = 2             # reservierte Blöcke am Partitionsanfang (WinUAE-Standard)


def be32(v):
    return struct.pack(">I", v & 0xFFFFFFFF)


def checksum_block(longs):
    """Setzt longs[2] so, dass die Summe der ersten longs[1] Langwörter 0 ist."""
    longs[2] = 0
    s = sum(longs[: longs[1]]) & 0xFFFFFFFF
    longs[2] = (-s) & 0xFFFFFFFF
    return b"".join(be32(x) for x in longs)


def ascii_longs(text, nlongs):
    raw = text.encode("ascii")[: nlongs * 4].ljust(nlongs * 4, b" ")
    return list(struct.unpack(">%dI" % nlongs, raw))


def make_rdsk(cylinders):
    L = [0] * 128
    L[0] = 0x5244534B                    # 'RDSK'
    L[1] = 64                            # SummedLongs
    L[3] = 7                             # HostID
    L[4] = BS                            # BlockBytes
    L[5] = 0x07                          # Flags: letzte Platte/LUN/TID
    L[6] = 0xFFFFFFFF                    # BadBlockList
    L[7] = 1                             # PartitionList -> Block 1
    L[8] = 0xFFFFFFFF                    # FileSysHeaderList (FFS ist im ROM)
    L[9] = 0xFFFFFFFF                    # DriveInit
    for i in range(10, 16):
        L[i] = 0xFFFFFFFF                # Reserved1
    L[16] = cylinders
    L[17] = SECTORS
    L[18] = HEADS
    L[19] = 1                            # Interleave
    L[20] = cylinders                    # Park
    L[24] = cylinders                    # WritePreComp
    L[25] = cylinders                    # ReducedWrite
    L[26] = 3                            # StepRate
    L[32] = 0                            # RDBBlocksLo
    L[33] = RDB_CYLS * CYLBLOCKS - 1     # RDBBlocksHi
    L[34] = RDB_CYLS                     # LoCylinder
    L[35] = cylinders - 1                # HiCylinder
    L[36] = CYLBLOCKS                    # CylBlocks
    L[38] = 1                            # HighRDSKBlock
    L[40:42] = ascii_longs("NANOMIG", 2)        # DiskVendor
    L[42:46] = ascii_longs("HDF+RDB", 4)        # DiskProduct
    L[46:47] = ascii_longs("1.0", 1)            # DiskRevision
    return checksum_block(L)


def make_part(low_cyl, high_cyl, dostype, name="DH0"):
    L = [0] * 128
    L[0] = 0x50415254                    # 'PART'
    L[1] = 64
    L[3] = 7
    L[4] = 0xFFFFFFFF                    # Next: keine weitere Partition
    L[5] = 1                             # Flags: bootfähig
    # DriveName als BCPL-String (Längenbyte + Text), 32 Bytes
    dn = bytes([len(name)]) + name.encode("ascii")
    dn = dn.ljust(32, b"\0")
    L[9:17] = list(struct.unpack(">8I", dn))
    env = [
        16,            # TableSize
        128,           # SizeBlock (Langwörter = 512 Bytes)
        0,             # SecOrg
        HEADS,         # Surfaces
        1,             # SectorPerBlock
        SECTORS,       # BlocksPerTrack
        RESERVED,      # Reserved
        0,             # PreAlloc
        0,             # Interleave
        low_cyl,       # LowCyl
        high_cyl,      # HighCyl
        30,            # NumBuffers
        0,             # BufMemType
        0x0001FE00,    # MaxTransfer
        0x7FFFFFFE,    # Mask
        0,             # BootPri
        dostype,       # DosType
    ]
    L[32:32 + len(env)] = env
    return checksum_block(L)


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        sys.exit(1)
    src = sys.argv[1]
    dst = sys.argv[2] if len(sys.argv) > 2 else os.path.splitext(src)[0] + "_rdb.hdf"
    if os.path.abspath(src) == os.path.abspath(dst):
        sys.exit("Ziel darf nicht gleich Quelle sein")

    size = os.path.getsize(src)
    with open(src, "rb") as f:
        head = f.read(4)
        if head == b"RDSK":
            sys.exit("Das Image hat bereits einen RDB - nichts zu tun.")
        if head[:3] not in (b"DOS", b"PFS"):
            sys.exit("Unbekanntes Format, Anfang: " + head.hex())
        dostype = struct.unpack(">I", head)[0]
        if size % BS:
            sys.exit("Größe ist kein Vielfaches von 512 Bytes")
        blocks = size // BS
        if blocks % CYLBLOCKS:
            sys.exit("Größe ist kein Vielfaches von %d Blöcken" % CYLBLOCKS)

        # Root-Block prüfen (nur bei FFS/OFS, DOS\x)
        if head[:3] == b"DOS":
            root = (blocks - 1 + RESERVED) // 2
            f.seek(root * BS)
            rb = f.read(BS)
            t, = struct.unpack(">I", rb[0:4])
            st, = struct.unpack(">i", rb[508:512])
            if t != 2 or st != 1:
                sys.exit("Root-Block nicht an erwarteter Stelle (Block %d). "
                         "Abweichende Geometrie - bitte melden." % root)
            nlen = rb[432]
            vol = rb[433:433 + min(nlen, 30)].decode("latin-1")
            print("Volume-Name   : %s" % vol)
        print("Dateisystem   : %s\\%d" % (head[:3].decode(), head[3]))
        print("Partition     : %d Blöcke (%.1f MB)" % (blocks, size / 1048576))

        part_cyls = blocks // CYLBLOCKS
        low = RDB_CYLS
        high = RDB_CYLS + part_cyls - 1
        cyls = high + 1

        rdb_area = bytearray(RDB_CYLS * CYLBLOCKS * BS)
        rdb_area[0:BS] = make_rdsk(cyls)
        rdb_area[BS:2 * BS] = make_part(low, high, dostype)

        f.seek(0)
        with open(dst, "wb") as o:
            o.write(rdb_area)
            copied = 0
            while True:
                chunk = f.read(4 * 1024 * 1024)
                if not chunk:
                    break
                o.write(chunk)
                copied += len(chunk)
        print("Geometrie     : %d Zylinder, %d Kopf, %d Sektoren" % (cyls, HEADS, SECTORS))
        print("Partition DH0 : Zylinder %d-%d, bootfähig" % (low, high))
        print("Geschrieben   : %s (%d Bytes)" % (dst, len(rdb_area) + copied))


if __name__ == "__main__":
    main()
