"""Archives and data files for the tests. Everything in them is made up here; no file of a game is ever read."""
import hashlib
import os
import struct


def archive(files):
    """An XP3 with these files, {path: bytes}, nothing packed. Without a sum: the engine takes files that have one for those of the game, which are sealed."""
    body, index, at = b"", b"", 19
    chunk = lambda name, b: name + struct.pack("<Q", len(b)) + b  # noqa: E731
    for path, b in files.items():
        name = path.encode("utf-16-le")
        info = struct.pack("<IQQH", 0, len(b), len(b), len(name) // 2) + name + b"\0\0"
        index += chunk(b"File", chunk(b"info", info) + chunk(b"segm", struct.pack("<IQQQ", 0, at, len(b), len(b))) + chunk(b"adlr", bytes(4)))
        body, at = body + b, at + len(b)
    return b"XP3\r\n \n\x1a\x8b\x67\x01" + struct.pack("<Q", at) + body + b"\0" + struct.pack("<Q", len(index)) + index


def data_file(archives):
    """Archives in one file, as the phones have it"""
    at, index = 12 + sum(18 + len(k.encode()) for k in archives), b""
    for k, b in archives.items():
        index += struct.pack("<H", len(k.encode())) + k.encode() + struct.pack("<QQ", at, len(b))
        at += len(b)
    return b"MTSUDAT1" + struct.pack("<I", len(index)) + index + b"".join(archives.values())


def sha(b):
    return hashlib.sha256(b).hexdigest()


def write(path, b):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(b)


def seen(folder):
    """Every file and folder below it: size, time and what is in it"""
    out = {}
    for d, folders, files in os.walk(folder):
        for n in folders + files:
            p = os.path.join(d, n)
            s = os.stat(p)
            b = b""
            if os.path.isfile(p):
                with open(p, "rb") as f:
                    b = f.read()
            out[os.path.relpath(p, folder)] = (s.st_size if b else 0, s.st_mtime_ns, sha(b))
    return out
