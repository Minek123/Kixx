# Kixx

https://www.minek.com/kixx/

Kixx is a Qix-style game for Windows. Claim parts of the board while avoiding the moving hazard.

## Build

From the repository root in PowerShell, run `& .\build.cmd` to build `Kixx.exe` with MinGW-w64 GCC in `C:\bin\mingw64`. Run `& .\build_bc45.cmd` to build `Kixx_bc45.exe` with Borland C++ 4.5 in `C:\bin\CC\BC45`. The Borland build also uses MinGW-w64 to compile the icon resource.

The separate optimized Borland trial is in `other\bc45_trial`. Run `& .\other\bc45_trial\build_bc45.cmd` to build `Kixx_trial.exe`.

Create an `images` folder next to the executables to use your own PNG, JPG, JPEG, or BMP backgrounds. The game uses stage colors when it finds no readable images.
