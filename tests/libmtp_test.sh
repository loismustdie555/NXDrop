#!/bin/bash
# Plays through everything with libmtp's own programs, an MTP implementation that has nothing to do with ours.
cd "$(dirname "$0")"; W=$(mktemp -d); mkdir -p "$W/sd/switch"; echo hi > "$W/sd/readme.txt"
export NXD_SOCKET=$W/usb LD_LIBRARY_PATH=$PWD/build/shim
./build/mtp_server "$W/sd" "$W/usb" > "$W/log" & S=$!; sleep 0.5; bad=0
ok() { if eval "$2"; then echo "good   $1"; else echo "WRONG  $1"; bad=1; fi; }
mtp-detect > "$W/detect" 2>&1; ok "detect" 'grep -q "Nintendo Switch" "$W/detect" && grep -q "SD Card" "$W/detect" && grep -q "Test Switch" "$W/detect"'
mtp-files > "$W/files" 2>&1; ok "list" 'grep -q "readme.txt" "$W/files"'
for n in 0 1 500 512 1048564 1048576 5000000 30000000; do head -c $n /dev/urandom > "$W/f$n"
 mtp-sendfile "$W/f$n" "f$n" > "$W/send$n" 2>&1; ok "send $n bytes" 'cmp -s "$W/f$n" "$W/sd/f$n"'
 id=$(mtp-files 2>/dev/null | grep -B1 "Filename: f$n\$" | grep -oP "File ID: \K\d+"); mtp-getfile "$id" "$W/back$n" > "$W/get" 2>&1; ok "get $n bytes" 'cmp -s "$W/f$n" "$W/back$n"'; done
cp "$W/f500" "$W/Patinée Café ガラス.bin"; mtp-sendfile "$W/Patinée Café ガラス.bin" "Patinée Café ガラス.bin" >/dev/null 2>&1; ok "accents and Japanese" 'test -f "$W/sd/Patinée Café ガラス.bin"'
mtp-newfolder "New Folder" 0 65537 > "$W/nf" 2>&1; ok "new folder" 'test -d "$W/sd/New Folder"'
mtp-folders > "$W/fo" 2>&1; ok "folders" 'grep -q "New Folder" "$W/fo"'
mtp-delfile -f f512 > "$W/del" 2>&1; id=$(mtp-files 2>/dev/null | grep -B1 "Filename: f1\$" | grep -oP "File ID: \K\d+"); mtp-delfile -n "$id" > "$W/del" 2>&1; ok "delete" '! test -e "$W/sd/f1"'
kill $S; ok "cable used correctly" 'test $(grep -c "misuse 0 hangs 0" "$W/log") -gt 10 && ! grep "misuse" "$W/log" | grep -qv "misuse 0 hangs 0"'
[ $bad = 1 ] && { echo "--- $W"; tail -5 "$W/log"; } ; exit $bad
