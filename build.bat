@echo off
setlocal
cd /d "%~dp0"

where cl >nul 2>&1
if errorlevel 1 (
    echo [ERROR] cl.exe not found. Run this script from a Visual Studio Developer Command Prompt.
    exit /b 1
)

set "RES_FILE="
if exist deskclock.rc (
    where rc >nul 2>&1
    if errorlevel 1 (
        echo [ERROR] rc.exe not found. Ensure Windows SDK tools are in PATH.
        exit /b 1
    )
    rc /nologo /fo deskclock.res deskclock.rc || exit /b 1
    set "RES_FILE=deskclock.res"
)

cl /nologo /std:c++20 /O2 /W4 /permissive- /utf-8 /EHsc /MT /sdl /guard:cf ^
   deskclock.cpp %RES_FILE% ^
   /link /SUBSYSTEM:WINDOWS /GUARD:CF /CETCOMPAT /OPT:REF /OPT:ICF ^
   /OUT:deskclock.exe ^
   user32.lib gdi32.lib shell32.lib advapi32.lib || exit /b 1

del /q deskclock.obj deskclock.res 2>nul
echo [OK] Built deskclock.exe
