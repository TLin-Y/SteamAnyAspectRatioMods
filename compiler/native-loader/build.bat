@echo off
setlocal
cd /d "%~dp0"
if not exist out mkdir out
D:\code\tools\zig\zig.exe cc -target x86_64-linux-gnu -shared -fPIC -nostdlib -O2 -o out\aar_preload.so aar_preload.c || exit /b 1
D:\code\tools\zig\zig.exe cc -target x86_64-macos -shared -nostdlib -O2 -Wl,-undefined,dynamic_lookup -o out\aar_preload.dylib aar_preload.c || exit /b 1
"%~dp0..\..\Celeste\local\nuget\roslyn\tasks\net472\csc.exe" /nologo /target:library /platform:anycpu /optimize+ /out:out\AARLoader.dll /r:D:\Windows\Microsoft.NET\Framework\v4.0.30319\System.Core.dll AARLoader.cs || exit /b 1
echo BUILD OK
