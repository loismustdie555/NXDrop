@echo off
rem Builds "NXDrop Saves.exe" with the compiler that is part of every Windows 10 and 11. Nothing to install.
cd /d "%~dp0"
set /p V=<..\VERSION
> "%TEMP%\nxdrop-info.cs" echo [assembly: System.Reflection.AssemblyTitle("NXDrop Saves")] [assembly: System.Reflection.AssemblyProduct("NXDrop Saves for PC")] [assembly: System.Reflection.AssemblyCopyright("Loismustdie555 (LMD555)")] [assembly: System.Reflection.AssemblyVersion("%V%.0")]
set R=
for %%f in (..\romfs\lang\*.json) do call set R=%%R%% /resource:%%f,%%~nxf
"%WINDIR%\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /optimize+ /target:winexe /win32icon:icon.ico /r:System.IO.Compression.dll /r:System.Core.dll /r:System.Windows.Forms.dll /r:System.Drawing.dll /r:Microsoft.CSharp.dll %R% /out:"NXDrop Saves.exe" Lang.cs Log.cs Saves.cs Switch.cs Window.cs "%TEMP%\nxdrop-info.cs"
if errorlevel 1 (echo The build failed.) else (echo Done: NXDrop Saves.exe)
pause
