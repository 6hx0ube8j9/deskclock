@echo off
setlocal
cd /d "%~dp0"

where cl >nul 2>&1
if errorlevel 1 (
    echo [ERROR] cl.exe not found. Run this script from a Visual Studio Developer Command Prompt.
    exit /b 1
)

where rc >nul 2>&1
if errorlevel 1 (
    echo [ERROR] rc.exe not found. Ensure Windows SDK tools are in PATH.
    exit /b 1
)

set "CLEAN_ICO="
if exist gen_icon.py (
    python gen_icon.py || exit /b 1
    set "CLEAN_ICO=1"
)

rc /nologo /fo deskclock.res deskclock.rc || exit /b 1

cl /nologo /std:c++20 /O1 /GL /Gw /GR- /W4 /permissive- /utf-8 /EHsc /MT /sdl /guard:cf ^
   deskclock.cpp deskclock.res ^
   /link /SUBSYSTEM:WINDOWS /LTCG /GUARD:CF /CETCOMPAT /OPT:REF /OPT:ICF ^
   /DELAYLOAD:shell32.dll ^
   /OUT:deskclock.exe ^
   user32.lib gdi32.lib shell32.lib advapi32.lib delayimp.lib || exit /b 1

del /q deskclock.obj deskclock.res 2>nul
if defined CLEAN_ICO del /q deskclock.ico 2>nul
echo Build OK: deskclock.exe
