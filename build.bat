@echo off
setlocal
python gen_icon.py || exit /b 1
rc /nologo deskclock.rc || exit /b 1
cl /nologo /std:c++20 /O2 /W4 /permissive- /utf-8 /EHsc /MT /sdl /guard:cf ^
   deskclock.cpp deskclock.res ^
   /link /SUBSYSTEM:WINDOWS /GUARD:CF /CETCOMPAT /OUT:deskclock.exe ^
   user32.lib gdi32.lib shell32.lib advapi32.lib || exit /b 1
del /q deskclock.obj deskclock.res deskclock.ico 2>nul
echo Build OK: deskclock.exe
