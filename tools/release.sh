#!/bin/bash
# Builds NXDrop from nothing, runs all tests and checks the finished file. Stops at the first fault.
# release.sh          -> out/NXDrop.nro, out/NXDrop Saves.exe, out/NXDrop-VERSION-source.tar.gz, out/NXDrop.elf.xz
set -euo pipefail
cd "$(dirname "$0")/.."; V=$(cat VERSION); START=$(date +%s)
python3 - <<'P' || { echo "STOPPED: a form for GitHub"; exit 1; }
# GitHub rejects a whole form without a word if one text in it is empty.
import glob, json
def texts(x): return [x] if isinstance(x, str) else [t for y in (x.values() if isinstance(x, dict) else x if isinstance(x, list) else []) for t in texts(y)]
for f in glob.glob('.github/ISSUE_TEMPLATE/*.yml'):
    for l in open(f, encoding='utf-8'):
        if l.startswith('  - '): assert all(t.strip() for t in texts(json.loads(l[4:]))), f + ': an empty text'
        elif ': "' in l: assert len(l.split(': "', 1)[1].strip().strip('"')) > 2, f + ': too short: ' + l
P
python3 tools/languages.py check || { echo "STOPPED: languages"; exit 1; }
make clean >/dev/null; make -j"$(nproc)" > build.log 2>&1 || { grep -E "error|Error|undefined" build.log | tail; echo "STOPPED: the program doesn't compile"; exit 1; }
if grep -q "warning:" build.log; then grep -A3 "warning:" build.log; echo "STOPPED: compiler warnings"; exit 1; fi
[ "$(stat -c %Y out/NXDrop.nro)" -ge "$START" ] || { echo "STOPPED: NXDrop.nro is older than this run"; exit 1; }
python3 - "$V" <<'P'
import struct, sys
d = open('out/NXDrop.nro', 'rb').read(); n, = struct.unpack_from('<I', d, 0x18); v = sys.argv[1].encode()
assert d[0x10:0x14] == b'NRO0' and d[n:n+4] == b'ASET', 'not a complete .nro'
_, icon, at, size, _, romfs = struct.unpack_from('<6Q', d, n + 8); nacp = d[n+at:n+at+size]
assert nacp[0x3060:0x3070].rstrip(b'\0') == v, 'wrong version number'
assert b'Loismustdie555' in nacp[:0x300], 'the maker is missing'
assert icon > 1000 and romfs > 100000, 'icon or pictures are missing'
assert d.count(b'"Same as the Console"') >= 12, 'languages are missing'
assert b'LNY2' in d, 'the mark for firmware 21 and later is missing'
assert b'selftest' not in d and b'usb: connected, speed' in d and b'ncm: %x' in d, 'this is the build for the emulator, not for the console'
P
if grep -rnE "LaunchApplication|RequestToLaunch|pmshellLaunch|nsLaunch" source; then echo "STOPPED: NXDrop must never start a title by itself"; exit 1; fi
SEEN=$(mktemp); export NXD_SEEN=$SEEN
make -C tests check > tests.log 2>&1 || { grep -E "WRONG|FAULTS|error" tests.log | cut -c1-300 || tail -n 5 tests.log | cut -c1-300; echo "STOPPED: tests"; exit 1; }
grep -E "[1-9][0-9]+ checks, 0 wrong" tests.log
timeout 400 make -C tests web > web.log 2>&1 || { tail web.log; echo "STOPPED: files over Wi-Fi"; exit 1; }
grep "^web:" web.log
unset NXD_SEEN; python3 tools/languages.py seen "$SEEN" || { echo "STOPPED: a sentence without a translation"; exit 1; }; rm -f "$SEEN"
timeout 900 make -C tests langs > langs.log 2>&1 || { tail -30 langs.log; echo "STOPPED: languages on the screen"; exit 1; }
grep "^languages on" langs.log
if python3 -c 'import playwright' 2>/dev/null; then timeout 500 python3 tests/web_page.py tests/build/web_server build/page > page.log 2>&1 || { tail page.log; echo "STOPPED: the page in a browser"; exit 1; }; grep "^page:" page.log; else echo "NOT RUN: the page in a browser (playwright)"; fi
timeout 300 make -C tests monkey > monkey.log 2>&1 || { tail monkey.log; echo "STOPPED: random buttons"; exit 1; }
grep "^monkey:" monkey.log
if command -v mcs >/dev/null; then
    pc/build.sh "$V" "$PWD/out/NXDrop Saves.exe" || { echo "STOPPED: the PC window doesn't compile"; exit 1; }
    rm -rf build/sample; mkdir -p build/sample; tar xJf tests/emulator-sample.tar.xz -C build/sample
    tests/pc_test.sh "$PWD/build/sample/emulator-sample" > pc.log 2>&1 || { tail pc.log; echo "STOPPED: tests of the PC window"; exit 1; }; grep "^pc:" pc.log
else echo "NOT RUN: the PC window (mono-mcs)"; fi
if [ -x tests/build/mtp_server ]; then rm -f tests/build/mtp_server; fi
make -C tests foreign > foreign.log 2>&1 || { cat foreign.log | tail; echo "STOPPED: test with libmtp"; exit 1; }
echo "libmtp: $(grep -c '^good' foreign.log) steps good"
if python3 -c 'import nsz' 2>/dev/null; then make -C tests nsz > nsz.log 2>&1 || { tail nsz.log; echo "STOPPED: comparison with nsz"; exit 1; }; grep '^nsz:' nsz.log; else echo "NOT RUN: comparison with nsz (pip install nsz)"; fi
xz -9 -k -c build/NXDrop.elf > out/NXDrop.elf.xz
tar czf "out/NXDrop-$V-source.tar.gz" --exclude=build --exclude=build-emulator --exclude=out --exclude='*.log' --exclude='__pycache__' --transform "s,^\.,NXDrop-$V," .
echo "NXDrop $V is ready: $(sha256sum out/NXDrop.nro | cut -c1-16)  $(stat -c %s out/NXDrop.nro) bytes"
