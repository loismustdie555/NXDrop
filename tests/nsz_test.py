#!/usr/bin/env python3
"""Compares NXDrop's unpacking with nsz, the tool that made the formats NSZ and XCZ (pip install nsz).
Everything is invented: the "keys" are random numbers and the parts hold noise, so no real title or key is needed.
nsz_test.py UNPACK_PROGRAM [FOLDER]    FOLDER: also writes samples for the self test in the emulator build"""
import hashlib, os, random, shutil, struct, subprocess, sys, tempfile
from pathlib import Path
from nsz.nut import Keys, Print, aes128
from nsz.BlockCompressor import blockCompress
from nsz.SolidCompressor import solidCompress
Print.info = lambda *a, **k: None
Print.progress = lambda *a, **k: None
R = random.Random(5)
rnd = lambda n: R.randbytes(n)

Keys.crc32_checksum.clear()
tmp = Path(tempfile.mkdtemp())
names = ["aes_kek_generation_source", "aes_key_generation_source", "titlekek_source", "key_area_key_application_source", "key_area_key_ocean_source", "key_area_key_system_source", "master_key_00"]
header_key = rnd(32)
(tmp / "k").write_text("".join(f"{n} = {rnd(16).hex()}\n" for n in names) + f"header_key = {header_key.hex()}\n")
assert Keys.load(str(tmp / "k"))

def nca(kind, sizes, first=0x4000, card=0):
    """A part with one or two encrypted ranges. first: where the first one begins."""
    total = first + sum(sizes)
    key = rnd(16)
    h = bytearray(0xC00)
    h[0x200:0x204] = b"NCA3"; h[0x204] = card; h[0x205] = kind
    struct.pack_into("<Q", h, 0x208, total)
    body = b""
    at = first
    for i, n in enumerate(sizes):
        struct.pack_into("<II", h, 0x240 + i * 16, at // 0x200, (at + n) // 0x200)
        s = 0x400 + i * 0x200
        h[s + 2] = i; h[s + 3] = 3; h[s + 4] = 3                           # RomFS, counter mode
        nonce = rnd(8); h[s + 0x140:s + 0x148] = nonce
        text = b"".join(R.choice((rnd(4096), bytes([R.randrange(256)]) * 4096)) for _ in range(n // 4096 + 1))[:n]
        ctr = nonce[::-1] + bytes(8)
        body += aes128.AESCTR(key, ctr, at).encrypt(text)
        at += n
    kek = Keys.generateKek(Keys.getKey("key_area_key_application_source"), Keys.getMasterKey(0), Keys.getKey("aes_kek_generation_source"), Keys.getKey("aes_key_generation_source"))
    h[0x300:0x340] = aes128.AESECB(kek).encrypt(rnd(32) + key + rnd(16))
    x = aes128.AESXTS(header_key)
    return x.encrypt(bytes(h)) + bytes(first - 0xC00) + body

def lists(files, magic, entry):
    text, e, off = b"", b"", 0
    for n, d in files:
        e += struct.pack("<QQI", off, len(d), len(text)) + (bytes(4) if entry == 24 else struct.pack("<IQ", 0x200, 0) + hashlib.sha256(d[:0x200]).digest())
        text += n.encode() + b"\0"; off += len(d)
    text += bytes(-(16 + len(e) + len(text)) % 0x200)
    return magic + struct.pack("<III", len(files), len(text), 0) + e + text + b"".join(d for _, d in files)

def card(files):
    head = bytearray(0xF000); head[0x100:0x104] = b"HEAD"
    root = lists([("update", lists([], b"HFS0", 64)), ("normal", lists([], b"HFS0", 64)), ("secure", lists(files, b"HFS0", 64))], b"HFS0", 64)
    struct.pack_into("<QQ", head, 0x130, 0xF000, 0x200)
    return bytes(head) + root

count = 0
for round_ in range(6):
    for xci in (False, True):
        parts = [nca(0, [0x4000 * R.randrange(200, 900), 0x200 * R.randrange(2000, 30000)], card=xci), nca(0, [0x200 * R.randrange(3000, 9000)], first=(0xC00, 0x4000, 0x8000)[round_ % 3], card=xci), nca(2, [0x8000], card=xci)]
        meta = nca(1, [0x4000], card=xci)
        files = [(hashlib.sha256(d).hexdigest()[:32] + ".nca", d) for d in parts] + [(hashlib.sha256(meta).hexdigest()[:32] + ".cnmt.nca", meta)]
        src = tmp / ("t.xci" if xci else "t.nsp")
        src.write_bytes(card(files) if xci else lists(files, b"PFS0", 24))
        for how in ("solid", "solid, long", "14", "16", "20"):
            out = tmp / "packed"; out.mkdir()
            if how.startswith("solid"): made = solidCompress(src, 22 if "long" in how else 18, True, False, "long" in how, out, 1, {0: [0, 0, 0, ""]}, 0, True)
            else: made = blockCompress(src, 18, True, False, False, int(how), out, 2)
            made = next(out.iterdir())
            packed = made.read_bytes()
            assert b"NCZSECTN" in packed and (b"NCZBLOCK" in packed) == (not how.startswith("solid"))
            dump = tmp / "dump"; dump.mkdir()
            subprocess.run([sys.argv[1], str(made), str(dump)], check=True, stdout=subprocess.DEVNULL)
            got = {f.name: f.read_bytes() for f in dump.iterdir()}
            want = {n[:32] + ".nca": d for n, d in files}
            assert got == want, (made.name, how, {n: (len(d), len(got.get(n, b""))) for n, d in want.items()})
            count += len(want)
            if len(sys.argv) > 2 and round_ == 0 and not xci:                    # one compressed part, its name = its check sum
                at = packed.index(b"NCZSECTN") - 0x4000
                Path(sys.argv[2], f"{'solid' if 'solid' in how else 'blocks'}{len(how)}{how[:2]}.ncz").write_bytes(hashlib.sha256(files[0][1]).digest() + struct.pack("<Q", len(files[0][1])) + packed[at:packed.index(b"NCZSECTN", at + 0x5000) - 0x4000])
            shutil.rmtree(out); shutil.rmtree(dump)
if len(sys.argv) > 2:                                                            # start of a part with the mark, and without
    a = bytearray(rnd(0x400))
    a[0x200:0x205] = b"NCA3\x01"; b = bytearray(a); b[0x204] = 0
    x = lambda d: aes128.AESXTS(header_key).encrypt(bytes(d))
    Path(sys.argv[2], "card.bin").write_bytes(header_key + x(a) + x(b))
shutil.rmtree(tmp)
print(f"nsz: {count} parts are the same after unpacking")
