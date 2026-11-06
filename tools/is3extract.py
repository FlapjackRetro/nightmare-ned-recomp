#!/usr/bin/env python3
"""
InstallShield 3 ".Z" archive extractor (pure Python, no dependencies).

InstallShield 3 packs an install's files into one or more single-file
archives (DATA32.Z, RDXDATA.Z, ...). Each member is compressed with the
PKWARE Data Compression Library "implode" method (the same format zlib's
contrib/blast decodes), and a directory at the end of the archive lists the
members.

Archive layout, as observed on Disney's Nightmare Ned (1997) disc:

    0x00  u32  signature        13 5D 65 8C
    0x0C  u16  member count
    0x29  u32  directory offset
    ...        member data (each one an independent DCL implode stream)
    dir:       a short directory header, then one record per member:
                 u32 uncompressed size
                 u32 compressed size
                 u32 data offset
                 u32 DOS date/time
                 u32 attributes / flags
                 6 bytes (unknown)
                 u8  name length, then the name (no NUL)
                 16 bytes padding before the next record

Every member this tool writes is checked against its recorded size.

Usage:
    is3extract.py list    ARCHIVE.Z
    is3extract.py extract ARCHIVE.Z OUTDIR
"""
import os
import struct
import sys

SIGNATURE = b"\x13\x5d\x65\x8c"


# --------------------------------------------------------------------------
# PKWARE DCL "implode" decompressor -- a Python port of blast.c by Mark Adler
# (zlib contrib/blast), altered from the original. zlib license; see NOTICE.
# --------------------------------------------------------------------------

class BlastError(Exception):
    pass


def _huffman(rep):
    """Build (count, symbol) tables from blast.c's compact code-length form:
    each byte is (repeat-1) << 4 | code length."""
    lengths = []
    for b in rep:
        lengths += [b & 15] * ((b >> 4) + 1)
    count = [0] * 16
    for ln in lengths:
        count[ln] += 1
    offs = [0] * 16
    for i in range(1, 15):
        offs[i + 1] = offs[i] + count[i]
    sym = [0] * len(lengths)
    for s, ln in enumerate(lengths):
        if ln:
            sym[offs[ln]] = s
            offs[ln] += 1
    return count, sym


_LITCODE = _huffman(bytes([
    11, 124, 8, 7, 28, 7, 188, 13, 76, 4, 10, 8, 12, 10, 12, 10, 8, 23, 8,
    9, 7, 6, 7, 8, 7, 6, 55, 8, 23, 24, 12, 11, 7, 9, 11, 12, 6, 7, 22, 5,
    7, 24, 6, 11, 9, 6, 7, 22, 7, 11, 38, 7, 9, 8, 25, 11, 8, 11, 9, 12, 8,
    12, 5, 38, 5, 38, 5, 11, 7, 5, 6, 21, 6, 10, 53, 8, 7, 24, 10, 27, 44,
    253, 253, 253, 252, 252, 252, 13, 12, 45, 12, 45, 12, 61, 12, 45, 44, 173]))
_LENCODE = _huffman(bytes([2, 35, 36, 53, 38, 23]))
_DISTCODE = _huffman(bytes([2, 20, 53, 230, 247, 151, 248]))
_LEN_BASE = [3, 2, 4, 5, 6, 7, 8, 9, 10, 12, 16, 24, 40, 72, 136, 264]
_LEN_EXTRA = [0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8]


def blast(data, start=0):
    """Decompress one DCL implode stream beginning at data[start]."""
    pos = start
    bitbuf = bitcnt = 0
    lit, dictbits = data[pos], data[pos + 1]
    pos += 2
    if lit > 1 or not 4 <= dictbits <= 6:
        raise BlastError("bad stream header (%d, %d)" % (lit, dictbits))

    def bits(n):
        nonlocal bitbuf, bitcnt, pos
        val = bitbuf
        while bitcnt < n:
            if pos >= len(data):
                raise BlastError("unexpected end of input")
            val |= data[pos] << bitcnt
            pos += 1
            bitcnt += 8
        bitbuf = val >> n
        bitcnt -= n
        return val & ((1 << n) - 1)

    def decode(table):
        count, sym = table
        code = first = index = 0
        for ln in range(1, 16):
            code |= bits(1) ^ 1          # codes are stored bit-inverted
            c = count[ln]
            if code < first + c:
                return sym[index + (code - first)]
            index += c
            first = (first + c) << 1
            code <<= 1
        raise BlastError("invalid Huffman code")

    out = bytearray()
    while True:
        if bits(1):
            s = decode(_LENCODE)
            length = _LEN_BASE[s] + bits(_LEN_EXTRA[s])
            if length == 519:            # end-of-stream marker
                break
            shift = 2 if length == 2 else dictbits
            dist = (decode(_DISTCODE) << shift) + bits(shift) + 1
            if dist > len(out):
                raise BlastError("distance too far back")
            for _ in range(length):
                out.append(out[-dist])
        else:
            out.append(decode(_LITCODE) if lit else bits(8))
    return bytes(out)


# --------------------------------------------------------------------------
# Archive directory
# --------------------------------------------------------------------------

def read_directory(data):
    if data[:4] != SIGNATURE:
        raise ValueError("not an InstallShield 3 .Z archive")
    count = struct.unpack_from("<H", data, 0x0C)[0]
    dir_off = struct.unpack_from("<I", data, 0x29)[0]

    # The directory header before the first record varies in length between
    # archives, so find the first record that is self-consistent.
    rec = None
    for p in range(dir_off + 26, min(dir_off + 200, len(data))):
        n = data[p]
        name = data[p + 1:p + 1 + n]
        if 3 < n <= 40 and all(32 <= c < 127 for c in name):
            size, comp, off = struct.unpack_from("<III", data, p - 26)
            if size and comp and off + comp <= dir_off:
                rec = p
                break
    if rec is None:
        raise ValueError("could not locate the first directory record")

    members = []
    while len(members) < count:
        n = data[rec]
        size, comp, off, dostime, attrs = struct.unpack_from("<IIIII", data, rec - 26)
        name = data[rec + 1:rec + 1 + n].decode("latin-1")
        members.append({"name": name, "size": size, "comp": comp,
                        "offset": off, "dostime": dostime, "attrs": attrs})
        rec += 1 + n + 16 + 26
    return members


def extract(archive, outdir, only=None):
    """Extract every member (or those whose name `only` accepts) into outdir.
    Returns a list of (name, ok, message)."""
    data = open(archive, "rb").read()
    os.makedirs(outdir, exist_ok=True)
    results = []
    for m in read_directory(data):
        if only and not only(m["name"]):
            continue
        try:
            body = blast(data, m["offset"])
        except BlastError as e:
            results.append((m["name"], False, str(e)))
            continue
        if len(body) != m["size"]:
            results.append((m["name"], False,
                            "size %d, directory says %d" % (len(body), m["size"])))
            continue
        with open(os.path.join(outdir, m["name"]), "wb") as f:
            f.write(body)
        results.append((m["name"], True, "%d bytes" % m["size"]))
    return results


def main(argv):
    if len(argv) == 3 and argv[1] == "list":
        for m in read_directory(open(argv[2], "rb").read()):
            print("%-16s %10d %10d" % (m["name"], m["size"], m["comp"]))
        return 0
    if len(argv) == 4 and argv[1] == "extract":
        bad = 0
        for name, ok, msg in extract(argv[2], argv[3]):
            print("%-4s %-16s %s" % ("ok" if ok else "FAIL", name, msg))
            bad += not ok
        return 1 if bad else 0
    print(__doc__.strip().split("Usage:")[1])
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
