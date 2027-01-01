#!/bin/bash
# pc_test.sh RYUJINX_FOLDER: a folder that Ryujinx itself has written, with the two saves of the emulator self test (they stay there after "send").
set -e; cd "$(dirname "$0")"; W=$(mktemp -d); mkdir $W/zips $W/work
make -s build/saves; mcs -langversion:5 -r:System.IO.Compression.dll -r:System.Core.dll $(for l in ../romfs/lang/*.json; do echo "-resource:$l,$(basename $l)"; done) -out:$W/t.exe pc_test.cs ../pc/Lang.cs ../pc/Log.cs ../pc/Saves.cs
cp -r "$1" $W/ryu; ./build/saves make x $W/zips; ls $W/zips
mono $W/t.exe $W/ryu $W/zips $W/work
# and what the helper made is taken by NXDrop
for f in $W/work/out/*.zip $W/work/out2/*.zip; do ./build/saves take "$f" $W/got; case "$f" in *10000*) diff -r $W/got $W/work/plain;; *) S=$(ls -d $W/ryu/bis/user/save/*c/0); diff -r $W/got $S;; esac; echo "    the console took: $(basename "$f")"; done
rm -r $W; echo "pc: all good"
