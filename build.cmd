@echo off
setlocal
set "PATH=C:\bin\mingw64\bin;%PATH%"
pushd "%~dp0" || exit /b 1
windres kixx.rc -O coff -o kixx_icon.o || goto failed
gcc -std=c89 -pedantic-errors -O2 -Wall -Wextra -Werror -static -mwindows -o Kixx.exe kixx.c kixx_icon.o -lwinmm -lgdi32 -lwindowscodecs -lole32 -luuid
set "build_result=%errorlevel%"
del /q kixx_icon.o
popd
exit /b %build_result%

:failed
popd
exit /b 1
