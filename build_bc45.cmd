@echo off
rem Build a 32-bit Windows Kixx executable with Borland C++ 4.5.
setlocal
set "BC45=C:\bin\CC\BC45"
set "MINGW=C:\bin\mingw64\bin"
set "PATH=%BC45%\BIN;%MINGW%;%PATH%"
pushd "%~dp0" || exit /b 1

bcc32 -P -O2 -c -w-ccc -w-rch -nother -I"%BC45%\INCLUDE" -Iother kixx.c
if errorlevel 1 goto failed
rem BRCC32 cannot compile this multi-size ICO. TLINK32 accepts the Win32 .res.
windres kixx.rc -O res -o other\kixx_bc45.res
if errorlevel 1 goto failed
tlink32 -Tpe -aa -x -L"%BC45%\LIB" c0w32.obj other\kixx.obj,Kixx_bc45.exe,,cw32.lib import32.lib ole2w32.lib,other\borland-win32.def,other\kixx_bc45.res
if errorlevel 1 goto failed

set "build_result=0"
goto cleanup

:failed
set "build_result=1"

:cleanup
if exist other\kixx.obj del /q other\kixx.obj
if exist other\kixx_bc45.res del /q other\kixx_bc45.res
popd
exit /b %build_result%
