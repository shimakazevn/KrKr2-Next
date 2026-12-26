"""Damaged files of every kind that a game or a patch can hold, all made here, given to the engine on Linux (libengine_api.so in KRKR_ENGINE_LIB).

    fuzz.py [--count N] [--seed S] [--only KIND,...] [--out FOLDER]

Two sorts: cases that are made for one fault each (known()), and small changes at random of whole files (seeds()), the same ones for the same seed. Whatever is in
a file, the engine has to refuse it or show something: no crash, no memory that is not its own, no gigabytes for a file of a few bytes, no endless loop. With a
library that was built with AddressSanitizer (job sanitize in .github/workflows/build_desktop.yml) reads and writes past the end are seen, too. A case that ends
the engine is told with the place, and the rest goes on in a new one."""
import argparse
import base64
import json
import lzma  # noqa: F401  python has to have it for some of the archives
import os
import random
import re
import shutil
import io
import struct
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import psbw  # noqa: E402
from made import archive, write  # noqa: E402
from play import LIB  # noqa: E402

U32, U64 = lambda x: struct.pack("<I", x & 0xFFFFFFFF), lambda x: struct.pack("<Q", x & 0xFFFFFFFFFFFFFFFF)
FILES = {"a.txt": b"text of a\r\n" * 40, "sub/b.txt": b"b" * 3000, "c.bin": bytes(range(256)) * 20}
KSD_ARRAY1 = b"\x91"       # an array with one thing in it, in saves
MARK = b"XP3\r\n \n\x1a\x8b\x67\x01"


# ---- whole files

def chunk(name, b, size=None):
    return name + U64(len(b) if size is None else size) + b


def xp3(files=FILES, packed=False, zindex=False, index=None, flag=None, more=b""):
    """index: other bytes in its place, or a function that changes it"""
    body, entries, at = b"", b"", 19
    for path, b in files.items():
        z = zlib.compress(b) if packed else b
        n = path.encode("utf-16-le")
        entries += chunk(b"File", chunk(b"info", struct.pack("<IQQH", 0, len(b), len(z), len(n) // 2) + n + b"\0\0") +
                         chunk(b"segm", struct.pack("<IQQQ", int(packed), at, len(b), len(z))) + chunk(b"adlr", bytes(4)))
        body, at = body + z, at + len(z)
    entries = index(entries) if callable(index) else entries if index is None else index
    if zindex:
        z = zlib.compress(entries)
        tail = bytes([1 if flag is None else flag]) + U64(len(z)) + U64(len(entries)) + z
    else:
        tail = bytes([0 if flag is None else flag]) + U64(len(entries)) + entries
    return MARK + U64(at) + body + tail + more


def one_entry(info=None, segm=None, name="a.txt", size=11, adlr=bytes(4)):
    n = name.encode("utf-16-le")
    info = struct.pack("<IQQH", 0, size, size, len(n) // 2) + n + b"\0\0" if info is None else info
    segm = struct.pack("<IQQQ", 0, 0, size, size) if segm is None else segm
    return chunk(b"File", chunk(b"info", info) + chunk(b"segm", segm) + chunk(b"adlr", adlr))


def zipped(method):
    b = io.BytesIO()
    with zipfile.ZipFile(b, "w", method) as z:
        for n, x in FILES.items():
            z.writestr(n, x)
    return b.getvalue()


def tarred():
    b = io.BytesIO()
    with tarfile.open(fileobj=b, mode="w", format=tarfile.GNU_FORMAT) as t:
        for n, x in {**FILES, "long/" + "n" * 150 + ".txt": b"long"}.items():
            i = tarfile.TarInfo(n)
            i.size = len(x)
            t.addfile(i, io.BytesIO(x))
    return b.getvalue()


def png(w=40, h=30, depth=8, kind=6):
    n = {0: 1, 2: 3, 3: 1, 6: 4}[kind] * depth // 8
    rows = b"".join(b"\0" + bytes((x * 7 + y * 3) & (15 if kind == 3 else 255) for x in range(w * n)) for y in range(h))
    part = lambda t, b: struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b))  # noqa: E731
    return b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", w, h, depth, kind, 0, 0, 0)) + (part(b"PLTE", bytes(48)) if kind == 3 else b"") + part(b"IDAT", zlib.compress(rows)) + part(b"IEND", b"")


def bmp(bits=24, w=33, h=20, compression=0, colours=0, body=None):
    row = (w * bits + 31) // 32 * 4
    table = b"".join(bytes([i & 255, 255 - (i & 255), 0, 0]) for i in range(1 << bits)) if bits <= 8 else b""
    body = bytes((i * 5) & 255 for i in range(row * abs(h))) if body is None else body
    at = 54 + len(table)
    return b"BM" + struct.pack("<IHHI", at + len(body), 0, 0, at) + struct.pack("<IiiHHIIiiII", 40, w, h, 1, bits, compression, len(body), 0, 0, colours, 0) + table + body


def pvr(form=0x0808080861626772, w=16, h=16, body=None, meta=b""):
    return struct.pack("<IIQIIIIIIIII", 0x03525650, 0, form, 0, 0, h, w, 1, 1, 1, 1, len(meta)) + meta + (bytes(range(256)) * 4 if body is None else body)


def mdf(b, size=None):
    return b"mdf\0" + U32(len(b) if size is None else size) + zlib.compress(b)


def psb_tree(version=3):
    return psbw.build({"layers": [{"name": "one", "left": 3, "width": 4, "data": psbw.Res(b"\1\2\3\4" * 16)}, {"name": "two", "list": [1, 2, [3, [4, "five"]], 2.5, None]}], "width": 640, "text": "words"}, version, 0)


def text2(b, compressed=None, plain=None):
    z = zlib.compress(b)
    return b"\xfe\xfe\x02\xff\xfe" + U64(len(z) if compressed is None else compressed) + U64(len(b) if plain is None else plain) + z


def tool(suffix, *command, source=None):
    """A file that a program of the system makes; None when there is no such program"""
    with tempfile.TemporaryDirectory() as d:
        out = os.path.join(d, "out" + suffix)
        for n, b in (source or {}).items():
            write(os.path.join(d, n), b)
        if not shutil.which(command[0]) or subprocess.run([x.replace("OUT", out) for x in command], cwd=d, capture_output=True).returncode or not os.path.exists(out):
            print("NOTE: no seed for", suffix, "with", command[0], file=sys.stderr)
            return []
        with open(out, "rb") as f:
            return [f.read()]


def seeds(kind):
    picture = ["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "testsrc=size=48x32:rate=1:duration=1", "-frames:v", "1"]
    sound = ["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "sine=duration=0.3:sample_rate=22050", "-ac", "2"]
    return {
        "xp3": lambda: [xp3(), xp3(packed=True), xp3(zindex=True), xp3(packed=True, zindex=True)],
        "zip": lambda: [zipped(zipfile.ZIP_STORED), zipped(zipfile.ZIP_DEFLATED)],
        "tar": lambda: [tarred()],
        "7z": lambda: tool(".7z", "7z", "a", "OUT", "a.txt", "sub", "c.bin", source=FILES) + tool(".7z", "7z", "a", "-mx0", "OUT", "a.txt", "sub", "c.bin", source=FILES),
        "png": lambda: [png(), png(kind=2), png(kind=3), png(depth=16)],
        "bmp": lambda: [bmp(), bmp(32), bmp(8), bmp(4), bmp(1), bmp(16), bmp(8, 8, 2, 1, 0, b"\x04\x01\x00\x03\1\2\3\0\0\0\x08\x02\0\1")],
        "jpg": lambda: tool(".jpg", *picture, "OUT"),
        "webp": lambda: tool(".webp", "cwebp", "-quiet", "in.png", "-o", "OUT", source={"in.png": png()}),
        "avif": lambda: tool(".avif", "avifenc", "-s", "10", "in.png", "OUT", source={"in.png": png()}),
        "pvr": lambda: [pvr(), pvr(6, 16, 16, bytes(range(128))), pvr(23, 16, 16, bytes(range(256))), pvr(meta=b"tags" + U32(2) + b"\1\0a\4" + U64(5) + b"\1\0b\2\2\0xy")],
        "amv": lambda: [b"AJPM" + bytes(60) + bytes(range(256)), b"AJPM" + struct.pack("<IIIIIIII", 400, 0, 72, 4, 30, 32 << 16 | 32, 1, 0) + bytes(300)],
        "tlg": lambda: SAVED.get("tlg5", []) + SAVED.get("tlg6", []),
        "psb": lambda: [psb_tree(), psb_tree(2), psb_tree(1), mdf(psb_tree()), psb_tree(4)],
        "txt": lambda: [text2("text\r\nof lines".encode("utf-16-le")), b"\xfe\xfe\x00\xff\xfe" + "ab\r\nc".encode("utf-16-le"), b"\xfe\xfe\x01\xff\xfe" + "ab\r\nc".encode("utf-16-le"), "\ufeffä\r\nö".encode()],
        "ksd": lambda: SAVED.get("ksd", []),
        "wav": lambda: tool(".wav", *sound, "OUT"),
        "ogg": lambda: tool(".ogg", *sound, "-c:a", "libvorbis", "OUT"),
        "opus": lambda: tool(".opus", *sound, "-c:a", "libopus", "-ar", "48000", "OUT"),
        "mp4": lambda: tool(".mp4", "ffmpeg", "-v", "error", "-f", "lavfi", "-i", "testsrc=size=64x48:rate=10:duration=1", "-c:v", "libx264", "-pix_fmt", "yuv420p", "OUT"),
    }[kind]()


KINDS = ["ksd", "xp3", "zip", "tar", "7z", "png", "bmp", "jpg", "webp", "avif", "pvr", "amv", "tlg", "psb", "txt", "wav", "ogg", "opus", "mp4"]
SAVED = {}      # pictures that the engine itself has written


# ---- made for one fault each

def known():
    """(name, kind, bytes)"""
    z = zlib.compress(b"x" * 100)
    huge = zlib.compress(bytes(1 << 20))
    seg = lambda flag, start, org, arc: struct.pack("<IQQQ", flag, start, org, arc)  # noqa: E731
    yield "xp3: an index that leads to itself", "xp3", MARK + U64(19) + b"\x80" + U64(0) + U64(19)
    yield "xp3: an index of four gigabytes", "xp3", MARK + U64(19) + b"\0" + U64(0xFFFFFFF0) + b"File"
    yield "xp3: a packed index that says four gigabytes", "xp3", MARK + U64(19) + b"\1" + U64(len(z)) + U64(0xFFFFFFF0) + z
    yield "xp3: a packed index of four gigabytes", "xp3", MARK + U64(19) + b"\1" + U64(0xFFFFFFF0) + U64(100) + z
    yield "xp3: a chunk longer than the index", "xp3", xp3(index=chunk(b"File", b"info", 0x7FFFFFFF))
    yield "xp3: a chunk that runs over", "xp3", xp3(index=chunk(b"Fake", b"", 0xFFFFFFF4) + one_entry())
    yield "xp3: half a chunk", "xp3", xp3(index=b"Fil")
    yield "xp3: an info that is too short", "xp3", xp3(index=one_entry(info=b"\0" * 5))
    yield "xp3: a name longer than its chunk", "xp3", xp3(index=one_entry(info=struct.pack("<IQQH", 0, 11, 11, 30000) + b"a\0"))
    yield "xp3: a name of less than nothing", "xp3", xp3(index=one_entry(info=struct.pack("<IQQH", 0, 11, 11, 0xFFFF) + b"a\0"))
    yield "xp3: no segments", "xp3", xp3(index=one_entry(segm=b""))
    yield "xp3: no segments and no size", "xp3", xp3(index=one_entry(segm=b"", size=0))
    yield "xp3: no sum", "xp3", xp3(index=one_entry(adlr=b""))
    yield "xp3: a file longer than its segments", "xp3", MARK + U64(19 + len(z)) + z + b"\0" + U64(len(one_entry(segm=seg(1, 19, 100, len(z)), size=5000))) + one_entry(segm=seg(1, 19, 100, len(z)), size=5000)
    e = one_entry(segm=seg(1, 19, (1 << 32) + 100, len(z)), size=(1 << 32) + 100)
    yield "xp3: a segment of four gigabytes and a little", "xp3", MARK + U64(19 + len(z)) + z + b"\0" + U64(len(e)) + e
    e = one_entry(segm=seg(1, 19, 0xF0000000, len(z)), size=0xF0000000)
    yield "xp3: a packed segment that says gigabytes", "xp3", MARK + U64(19 + len(z)) + z + b"\0" + U64(len(e)) + e
    e = one_entry(segm=seg(1, 19, 100, 0xF0000000), size=100)
    yield "xp3: a segment that takes gigabytes", "xp3", MARK + U64(19 + len(z)) + z + b"\0" + U64(len(e)) + e
    e = one_entry(segm=seg(0, 1 << 62, 100, 100) + seg(0, 0, (1 << 64) - 50, 5), size=200)
    yield "xp3: segments whose sizes run over", "xp3", MARK + U64(19) + b"\0" + U64(len(e)) + e
    t = bytearray(tarred())
    t[124:136] = b"77777777777\0"
    t[148:156] = b"        "
    t[148:156] = b"%06o\0 " % sum(t[:512])
    yield "tar: a file of eight gigabytes", "tar", bytes(t)
    head = bytearray(512)
    head[0:13] = b"././@LongLink"
    head[124:136] = b"37777777000\0"
    head[156:157] = b"L"
    head[257:263] = b"ustar "
    head[148:156] = b"        "
    head[148:156] = b"%06o\0 " % sum(head)
    yield "tar: a name of four gigabytes", "tar", bytes(head) + bytes(1024)
    c = bytearray(zipped(zipfile.ZIP_DEFLATED))
    at = c.index(b"PK\1\2")
    c[at + 24:at + 28] = U32(0xFFFFFFF0)
    yield "zip: a file that says four gigabytes", "zip", bytes(c)
    yield "png: a picture of 2^31 lines", "png", png(1, 1)[:16] + struct.pack(">II", 1, 0x7FFFFFFF) + png(1, 1)[24:]
    yield "png: a picture of 60000 x 60000", "png", png(1, 1)[:16] + struct.pack(">II", 60000, 60000) + png(1, 1)[24:]
    for n, b in (("60000 x 60000", bmp(24, 60000, 60000, 0, 0, b"")), ("2^31 - 1 wide", bmp(24, 0x7FFFFFFF, 1, 0, 0, b"")), ("less than nothing wide", bmp(24, -5, 4, 0, 0, bytes(64))), ("0x80000000 high", bmp(24, 4, -0x80000000, 0, 0, b"")),
                 ("a table of a billion colours", bmp(8, 4, 4, 0, 1000000000)), ("a table of -1 colours", bmp(8, 4, 4, 0, 0xFFFFFFFF)), ("runs past the line", bmp(8, 4, 2, 1, 0, b"\xff\1" * 20 + b"\0\2\xff\xff" * 9 + b"\5\1"))):
        yield "bmp: " + n, "bmp", b
    for w, h in ((0xFFFFFFFF, 1), (65536, 65536), (0x40000000, 4), (0, 0)):
        yield "pvr: %d x %d" % (w, h), "pvr", pvr(w=w, h=h)
        yield "pvr: %d x %d in blocks" % (w, h), "pvr", pvr(6, w, h, bytes(64))
    yield "pvr: words without end", "pvr", pvr(meta=b"tags" + U32(0xFFFFFFFF) + b"\1\0a\0" * 3)
    for m in (5, 6):
        for w, h, n in ((0xFFFFFFFF, 1, 4), (65535, 65535, 0xFFFFFFFF), (16, 16, 0), (0x10000, 0x10000, 1), (0, 5, 4)):
            if m == 5:
                yield "tlg5: %d x %d, blocks of %d" % (w, h, n), "tlg", b"TLG5.0\0raw\x1a\4" + U32(w) + U32(h) + U32(n) + bytes(200)
            else:
                yield "tlg6: %d x %d, blocks of %d" % (w, h, n), "tlg", b"TLG6.0\0raw\x1a\4\0\0\0" + U32(w) + U32(h) + U32(n) + U32(0xFFFFFFF0) + bytes(200)
    yield "tlg: tags of gigabytes", "tlg", b"TLG0.0\0sds\x1a" + U32(0) + b"tags" + U32(0xFFFFFFF0) + b"x"
    p = psb_tree()
    H = struct.unpack_from("<8I", p, 8)
    names, root = H[1], H[7]
    fix = lambda b: b[:40] + U32(zlib.adler32(b[8:40])) + b[44:]  # noqa: E731
    yield "psb: a count of eight bytes", "psb", fix(p[:root] + b"\x20\x14" + b"\xff" * 8 + b"\x0d" + p[root + 11:])
    yield "psb: a list of two billion", "psb", fix(p[:root] + b"\x20\x10\xff\xff\xff\x7f\x10" + p[root + 7:])
    yield "psb: numbers of 200 bytes", "psb", fix(p[:root] + b"\x20\x0d\x04\xd4" + p[root + 4:])
    yield "psb: names that lead in a circle", "psb", fix(p[:names] + psbw.arr([1] * 60) + psbw.arr([5] * 60) + psbw.arr([0, 1, 2]) + bytes(200) + p[names + 300:])
    yield "psb: names from nowhere", "psb", fix(p[:names] + psbw.arr([9000] * 60) + psbw.arr([60000] * 60) + psbw.arr([50000] * 9) + bytes(200) + p[names + 300:])
    deep = b"\x20\x0d\x01\x0d\x00" * 150000 + b"\x04"
    yield "psb: 150000 lists in each other", "psb", fix(p[:8] + struct.pack("<8I", H[0], H[1], H[2], H[3], H[4], H[5], len(p), len(p)) + p[40:] + deep)
    wide = b"\x20\x0d\x02\x0d\x00\x00" * 40 + b"\x04"
    yield "psb: 2^40 values that are the same", "psb", fix(p[:8] + struct.pack("<8I", H[0], H[1], H[2], H[3], H[4], H[5], len(p), len(p)) + p[40:] + wide)
    yield "psb: packed, and says four gigabytes", "psb", mdf(p, 0xFFFFFFF0)
    yield "psb: packed in very little", "psb", b"mdf\0" + U32(1 << 20) + huge
    yield "psb: a strip outside", "psb", b"KPSW" + U32(1) + U32(100) + U32(1) + U32(36) + U32(4) + struct.pack("<4I", 90, 4, 4, 4) + bytes(8)
    yield "psb: a pack of gigabytes", "psb", b"KPSW" + U32(1) + U32(0xFFFFFFF0) + U32(0) + U32(0xFFFFFFF0) + U32(4) + bytes(8)
    yield "txt: packed text longer than the file", "txt", text2(b"ab" * 9, compressed=100000)
    yield "txt: packed text of 2^63", "txt", text2(b"ab" * 9, compressed=(1 << 63) - 8)
    yield "txt: packed text that says 2^40", "txt", text2(b"ab" * 9, plain=1 << 40)
    yield "txt: packed text of an odd size", "txt", text2(b"abc")
    yield "txt: only the mark", "txt", b"\xfe\xfe"
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "opus_that_hung.txt")) as f:
        yield "opus: one that hung", "opus", base64.b85decode(f.read().replace("\n", ""))     # a tone, one byte of it changed
    k = b"KBAD100\0"
    yield "ksd: arrays in arrays", "ksd", k + KSD_ARRAY1 * 300000
    yield "ksd: nothing", "ksd", k
    for code in range(256):         # every kind of value, and then nothing or only ones
        yield "ksd: kind %d" % code, "ksd", k + bytes([code])
        yield "ksd: kind %d and ones" % code, "ksd", k + bytes([code]) + b"\xff" * 9
    w = b"RIFF" + U32(36) + b"WAVEfmt "
    yield "wav: no channels, no rate", "wav", w + U32(16) + struct.pack("<HHIIHH", 1, 0, 0, 0, 0, 0) + b"data" + U32(0)
    yield "wav: 65535 channels of 65535 bits", "wav", w + U32(16) + struct.pack("<HHIIHH", 1, 65535, 44100, 0xFFFFFFFF, 65535, 65535) + b"data" + U32(0xFFFFFFF0) + bytes(99)
    for rate in (302011938, 536892962, 0xFFFFFFFF):
        yield "wav: a rate of %d" % rate, "wav", w + U32(16) + struct.pack("<HHIIHH", 1, 2, rate, 88200, 4, 16) + b"data" + U32(4000) + bytes(4000)
    yield "wav: a tag of gigabytes", "wav", w + U32(16) + struct.pack("<HHIIHH", 1, 2, 22050, 88200, 4, 16) + b"LIST" + U32(0xCD00001A) + b"INFOISFT" + U32(0x6676614C) + b"x" * 40 + b"data" + U32(4000) + bytes(4000)
    yield "wav: chunks that lead back", "wav", w + U32(0xFFFFFFF8) + bytes(40)


def change(r, b):
    b = bytearray(b)
    for _ in range(r.choice((1, 1, 2, 4, 12))):
        if not b:
            break
        at, how = r.randrange(len(b)) if r.random() < 0.5 else r.randrange(min(len(b), 120)), r.randrange(8)
        if how < 2:
            b[at] = r.randrange(256)
        elif how == 2:
            b[at] ^= 1 << r.randrange(8)
        elif how == 3:
            b[at:at + 4] = U32(r.choice((0, 1, 0x7F, 0xFF, 0x7FFF, 0xFFFF, 0x10000, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFFFFFF0, len(b), len(b) + 1, r.getrandbits(32))))
        elif how == 4:
            b[at:at + 2] = struct.pack("<H", r.choice((0, 1, 0xFF, 0x7FFF, 0x8000, 0xFFFF)))
        elif how == 5:
            del b[at:at + r.choice((1, 4, 40, len(b)))]
        elif how == 6:
            b[at:at] = b[at:at + r.choice((1, 8, 64))]
        else:
            b[at:at + 8] = U64(r.choice((0, 1 << 32, (1 << 63) - 1, 1 << 63, (1 << 64) - 1, r.getrandbits(64))))
    return bytes(b)


SCRIPT = r"""
class W extends Window { function W() { super.Window(); } function finalize() { super.finalize(...); } }
var win = new W(); win.setInnerSize(320, 240); var base = new Layer(win, null); base.setImageSize(320, 240); win.add(base); win.visible = true;
var img = new Layer(win, base), names = ["a.txt", "sub/b.txt", "c.bin", "x"], list = [], from = %d, seen = 0;
list.load(System.exePath + "cases.txt");
function look(v, deep) { if (seen++ > 400 || deep > 12 || typeof v != "Object") return; var c = 0; try { c = v.count; } catch(e) {}
  if (c !== void) for (var i = 0; i < c && i < 30; i++) { try { look(v[i], deep + 1); } catch(e) {} }
  var k = ["layers", "width", "text", "name", "list", "left", "data"]; for (var i = 0; i < k.count; i++) { try { look(v[k[i]], deep + 1); } catch(e) {} } }
var good = 0; function one(n) { good = 0; var name = System.exePath + "cases/" + n, kind = n.substr(6);
  if (kind == "xp3" || kind == "zip" || kind == "tar" || kind == "7z") {
    for (var i = 0; i < names.count; i++) { var f = name + ">" + names[i]; try { Storages.isExistentStorage(f); } catch(e) {} try { var a = []; a.load(f); if (a.count > 0) good = 1; } catch(e) {} try { img.loadImages(f); } catch(e) {} } }
  else if (kind == "psb") { seen = 0; try { var p = new PSBFile(); if (p.load(name)) { good = 1; look(p.root, 0); } } catch(e) {} try { var q = new PSBFile(name); look(q.root, 0); } catch(e) {} }
  else if (kind == "ksd") { try { var x = Scripts.evalStorage(name); good = typeof x == "Object"; } catch(e) {} try { (Dictionary.loadStruct incontextof %%[])(name); } catch(e) {} try { [].loadStruct(name); } catch(e) {} }
  else if (kind == "txt") { try { var a = []; a.load(name); good = a.count > 0; } catch(e) {} }
  else if (kind == "wav" || kind == "ogg" || kind == "opus") { var s; try { s = new WaveSoundBuffer(win); s.open(name); good = 1; s.play(); s.stop(); } catch(e) {} if (s !== void) invalidate s; }
  else if (kind == "mp4") { var v; try { v = new VideoOverlay(win); v.mode = vomLayer; v.layer1 = img; v.open(name); good = 1; v.play(); v.stop(); v.close(); } catch(e) {} if (v !== void) invalidate v; }
  else { try { img.loadImages(name); good = 1; } catch(e) {} }
  if (good) Debug.message("GOOD " + n); }
var at = from; function tick(t) { var end = System.getTickCount() + 200; while (at < list.count && System.getTickCount() < end) { Debug.message("CASE " + at); one(list[at]); at++; } if (at >= list.count) { System.removeContinuousHandler(tick); Debug.message("CASES DONE"); } }
System.addContinuousHandler(tick);
"""


def child(folder, app):
    import ctypes
    from play import Desc
    lib = ctypes.CDLL(LIB, mode=os.RTLD_NOW)
    lib.engine_get_last_error.restype = ctypes.c_char_p
    out, version, handle = ctypes.create_string_buffer(1 << 20), ctypes.c_uint32(), ctypes.c_void_p()
    lib.engine_get_runtime_api_version(ctypes.byref(version))
    desc = Desc(ctypes.sizeof(Desc), version.value)
    assert lib.engine_create(ctypes.byref(desc), ctypes.byref(handle)) == 0
    assert lib.engine_patches(b"desktop", "\n".join([folder, app, "1", "0"]).encode(), out, ctypes.c_size_t(len(out))) == 0
    game = json.loads(out.value.decode())
    assert lib.engine_mount_patches(out, ctypes.c_size_t(len(out))) == 0, game
    r = lib.engine_open_game(handle, game["open"].encode(), None)
    assert r == 0, lib.engine_get_last_error(handle)
    while lib.engine_tick(handle, 16) == 0:
        time.sleep(0.002)
    print("TICK", lib.engine_get_last_error(handle), flush=True)
    os._exit(3)


def place(text):
    """Where it ended: the innermost functions of the engine"""
    text = re.split(r"^Thread T\d+ created by", text, flags=re.M)[0]       # not where its thread began
    frames = re.findall(r"^\s+#\d+ 0x[0-9a-f]+ in (.+?) (?:/\S*/(cpp|bridge)/(\S+)|\(\S+\))", text, re.M)
    own = [re.sub(r"\(.*", "", f) + (" " + p.split("/")[-1] if p else "") for f, _, p in frames if not f.startswith(("__interceptor", "__asan", "operator new", "malloc", "calloc", "realloc", "memcpy", "memmove"))]
    kind = re.search(r"ERROR: AddressSanitizer: (\S+)", text)
    signal = re.search(r"FATAL SIGNAL (\d+)", text)
    return (kind.group(1) if kind else "signal " + signal.group(1) if signal else "ended") + " in " + " < ".join(own[:4])


def run(cases, good, patience=25):
    """[(index, what)] of the cases that end the engine or keep it. good: gets the index of those that it could read"""
    bad, start = [], 0
    with tempfile.TemporaryDirectory(prefix="desktop_fuzz_") as d:
        for i, (_, kind, b) in enumerate(cases):
            write("%s/game/cases/%05d.%s" % (d, i, kind), b)
        write(d + "/game/cases.txt", "\r\n".join("%05d.%s" % (i, k) for i, (_, k, _) in enumerate(cases)).encode())
        env = {**os.environ, "HOME": d, "XDG_DATA_HOME": d + "/share", "KRKR2_log": "1"}
        if os.environ.get("KRKR_ASAN"):
            env.update(LD_PRELOAD=os.environ["KRKR_ASAN"], ASAN_OPTIONS="detect_leaks=0:detect_odr_violation=0:handle_segv=2:handle_abort=2:allocator_may_return_null=0:max_allocation_size_mb=1024:hard_rss_limit_mb=6000:symbolize=1:detect_stack_use_after_return=0")
        while start < len(cases) and len(bad) < 400:
            write(d + "/game/data.xp3", archive({"startup.tjs": (SCRIPT % start).encode()}))
            p = subprocess.Popen([sys.executable, os.path.abspath(__file__), "--child", d + "/game", d + "/app"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, cwd=d)
            last, tail, moved, done = [start - 1], [], [time.monotonic()], [False]

            def read():
                for raw in p.stdout:
                    x = raw.decode("utf-8", "replace").rstrip()
                    m = re.search(r"CASE (\d+)$", x)
                    if m:
                        last[0], moved[0] = int(m.group(1)), time.monotonic()
                        tail.clear()
                    m = re.search(r"GOOD (\d+)\.", x)
                    if m:
                        good.add(int(m.group(1)))
                    done[0] = done[0] or "CASES DONE" in x
                    tail.append(x)
            t = threading.Thread(target=read, daemon=True)
            t.start()
            kept = False
            while p.poll() is None and not done[0]:
                time.sleep(0.05)
                if time.monotonic() - moved[0] > (patience if last[0] >= start else 90):
                    kept = True
                    who = subprocess.run("%s gdb -p %d -batch -ex 'thread apply all bt 16'" % ("sudo -n" if shutil.which("sudo") else "", p.pid), shell=True, capture_output=True, text=True, errors="replace").stdout if shutil.which("gdb") else ""
                    tail += [x for x in who.splitlines() if x.startswith(("#", "Thread"))]
                    break
            p.kill()
            p.wait()
            t.join(10)
            if done[0]:
                break
            if last[0] < start:
                raise AssertionError("it never came to a case\n" + "\n".join(tail[-40:]))
            text = "\n".join(tail)
            if "xception in" in text and "AddressSanitizer" not in text:
                raise AssertionError("the script of this test is wrong\n" + text[-2500:])
            if kept:            # where it was
                bad.append((last[0], "does not come back in %d s: %s" % (patience, " < ".join(re.findall(r"in (\w+Decoder::\w+|TJS::\w+::\w+|av\w+|op_\w+|ov_\w+)", text)[:4])), text[-9000:]))
                start = last[0] + 1
                continue
            head = next((i for i, x in enumerate(tail) if "AddressSanitizer" in x or "terminate called" in x or "FATAL SIGNAL" in x), max(0, len(tail) - 60))
            bad.append((last[0], place(text), "\n".join(tail[max(0, head - 8):head + 70])))
            start = last[0] + 1
    return bad


def saved_pictures():
    """TLG files that the engine writes itself"""
    from play import play
    a = play('var m = %[]; base.fillRect(0, 0, 640, 720, 0x80FF2010); base.setImageSize(60, 44); base.saveLayerImage(System.dataPath + "x5.tlg", "tlg5"); base.saveLayerImage(System.dataPath + "x6.tlg", "tlg6");'
             '(Dictionary.saveStruct incontextof %[a: 1, b: "text", c: [1, 2, [3, 4.5, void, null], %[d: -70000, e: "x"]], f: 1 << 40])(System.dataPath + "x.ksd", "b"); done();', keep=["x5.tlg", "x6.tlg", "x.ksd"])
    return {"tlg5": [a["kept"][n] for n in ("x5.tlg",) if n in a["kept"]], "tlg6": [a["kept"][n] for n in ("x6.tlg",) if n in a["kept"]], "ksd": [a["kept"][n] for n in ("x.ksd",) if n in a["kept"]]}


def main():
    q = argparse.ArgumentParser()
    q.add_argument("--count", type=int, default=120, help="changed files of each kind")
    q.add_argument("--seed", type=int, default=1)
    q.add_argument("--only", default="")
    q.add_argument("--out", default="")
    q.add_argument("--part", default="0/1", help="which of how many parts, to run several at a time")
    o = q.parse_args()
    kinds = [k for k in KINDS if not o.only or k in o.only.split(",")]
    if "tlg" in kinds or "ksd" in kinds:
        try:
            SAVED.update(saved_pictures())
        except Exception as e:  # noqa: BLE001
            print("NOTE: no TLG seeds:", str(e)[:300], file=sys.stderr)
    cases = [c for c in known() if c[1] in kinds]
    made = len(cases)
    for k in kinds:
        whole = seeds(k)
        r = random.Random("%d %s" % (o.seed, k))
        cases += [("whole %s %d" % (k, i), k, b) for i, b in enumerate(whole)]
        n = o.count if k != "mp4" else o.count // 4
        cases += [("%s, change %d" % (k, i), k, change(r, whole[i % len(whole)])) for i in range(n if whole else 0)]
    a, b = map(int, o.part.split("/"))
    cases = cases[a::b]
    began = time.monotonic()
    from play import play
    a = play('var got = 0; try { throw new Exception("one"); } catch(e) { got++; } try { base.loadImages("none.png"); } catch(e) { got++; } lines.add("caught " + got); done();')
    assert "caught 2" in a["lines"], "an error that a script catches ends this build: nothing below would mean anything"
    good = set()
    bad = run(cases, good)
    whole = [i for i, c in enumerate(cases) if c[0].startswith("whole ")]
    unread = [cases[i][0] for i in whole if i not in good and i not in {x for x, _, _ in bad}]
    print("FUZZ part %s: %d cases (%d made for one fault each in all parts), %d bad, %.0f s" % (o.part, len(cases), made, len(bad), time.monotonic() - began), flush=True)
    print("WHOLE %d of %d files that are not damaged were read%s; and %d damaged ones" % (len(whole) - len(unread), len(whole), "" if not unread else ", not: " + ", ".join(unread), len(good - set(whole))), flush=True)
    places = {}
    for i, what, text in bad:
        places.setdefault(what, []).append((cases[i][0], i, text))
    for what, all_ in sorted(places.items(), key=lambda x: -len(x[1])):
        print("BAD %dx %s\n      %s" % (len(all_), what, "; ".join(n for n, _, _ in all_[:6])), flush=True)
    if o.out and bad:
        for k, (what, all_) in enumerate(places.items()):
            n, i, text = all_[0]
            write(os.path.join(o.out, "%02d_%s.%s" % (k, o.part.replace("/", "of"), cases[i][1])), cases[i][2])
            write(os.path.join(o.out, "%02d_%s.txt" % (k, o.part.replace("/", "of"))), (n + "\n" + what + "\n" + text).encode())
    # Files that nobody can read test nothing. Some kinds are not in every build (see NOTE), AMV has no whole file here.
    return 1 if bad or [n for n in unread if not n.startswith(("whole amv", "whole pvr", "whole psb 1", "whole psb 2", "whole bmp"))] else 0


if __name__ == "__main__":
    if sys.argv[1:2] == ["--child"]:
        child(sys.argv[2], sys.argv[3])
    sys.exit(main())
