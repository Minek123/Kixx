@echo off
rem Build the 32-bit trial beside Kixx.exe so both games use the same images.
setlocal
set "BC45=C:\bin\CC\BC45"
set "MINGW=C:\bin\mingw64\bin"
set "PATH=%BC45%\BIN;%MINGW%;%PATH%"
pushd "%~dp0" || exit /b 1

bcc32 -P -O1 -c -w-ccc -w-rch -I"%BC45%\INCLUDE" -I..\.. -I.. kixx.c
if errorlevel 1 goto failed
windres -I ..\.. ..\..\kixx.rc -O res -o kixx.res
if errorlevel 1 goto failed
tlink32 -Tpe -aa -x -L"%BC45%\LIB" c0w32.obj kixx.obj,..\..\Kixx_trial.exe,,cw32.lib import32.lib ole2w32.lib,..\borland-win32.def,kixx.res
if errorlevel 1 goto failed
set "build_result=0"
goto cleanup

:failed
set "build_result=1"

:cleanup
if exist kixx.obj del /q kixx.obj
if exist kixx.res del /q kixx.res
popd
exit /b %build_result%
