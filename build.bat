@echo off
rem Run build.sh on Windows. Arguments and environment variables (such as ISCC)
rem are passed through, so build.bat takes the same options as build.sh.
rem Any MinGW-w64 toolchain on PATH works if it has gcc, windres, make and sh
rem (MSYS2 UCRT64, w64devkit, ...). Otherwise MSYS2 is located through the
rem installer's registry entry (InstallLocation).
setlocal EnableDelayedExpansion

set "HAVE=1"
for %%T in (gcc.exe windres.exe make.exe sh.exe) do where %%T >nul 2>&1 || set "HAVE="

if not defined HAVE (
    set "ROOT="
    for /f "usebackq delims=" %%R in (`powershell -NoProfile -Command "foreach($k in 'HKCU','HKLM'){foreach($p in 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall','SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall'){Get-ItemProperty \"${k}:\$p\*\" -ErrorAction SilentlyContinue | Where-Object {$_.DisplayName -like 'MSYS2*' -and $_.InstallLocation} | ForEach-Object {$_.InstallLocation}}}"`) do (
        if not defined ROOT if exist "%%R\ucrt64\bin\gcc.exe" set "ROOT=%%R"
    )
    if not defined ROOT (
        echo build.bat: no toolchain found. Put gcc, windres, make and sh on PATH
        echo   ^(for example w64devkit^), or install MSYS2 and run:
        echo   pacman -S --needed mingw-w64-ucrt-x86_64-gcc make
        exit /b 1
    )
    echo Using MSYS2 at !ROOT!
    set "MSYSTEM=UCRT64"
    set "CHERE_INVOKING=1"
    set "PATH=!ROOT!\ucrt64\bin;!ROOT!\usr\bin;!PATH!"
) else (
    for /f "delims=" %%G in ('where gcc.exe') do if not defined GCC set "GCC=%%G"
    echo Using toolchain on PATH: !GCC!
)

cd /d "%~dp0"
sh ./build.sh %*
exit /b %errorlevel%
