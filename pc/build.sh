#!/bin/bash
# build.sh VERSION OUT.exe [-d:DEMO]: the PC helper with Mono's compiler. On Windows: build.cmd
set -e; cd "$(dirname "$0")"; T=$(mktemp -d)
printf '[assembly: System.Reflection.AssemblyTitle("NXDrop Saves")]\n[assembly: System.Reflection.AssemblyProduct("NXDrop Saves for PC")]\n[assembly: System.Reflection.AssemblyCopyright("Loismustdie555 (LMD555)")]\n[assembly: System.Reflection.AssemblyVersion("%s.0")]\n' "$1" > $T/Info.cs
mcs -langversion:5 -warnaserror -optimize+ -target:winexe ${3:-} -win32icon:icon.ico -r:System.IO.Compression.dll -r:System.Core.dll -r:System.Windows.Forms.dll -r:System.Drawing.dll -r:Microsoft.CSharp.dll $(for f in ../romfs/lang/*.json; do echo "-resource:$f,$(basename $f)"; done) -out:"$2" Lang.cs Log.cs Saves.cs Switch.cs Window.cs $T/Info.cs
rm -r $T
