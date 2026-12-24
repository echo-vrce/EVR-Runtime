@echo off
REM Builds evr_ovrplatform.dll, the PC Oculus Platform SDK stand-in (see ovrplatform_standin.c).
REM Needs TDM-GCC-64 (or any MinGW-w64 x86_64 gcc) on PATH. Static-linked: depends only on KERNEL32, ole32 + msvcrt.
REM Output: evr_ovrplatform.dll next to this script. Deploy it into the game's bin\win10 (beside pnsovr.dll).
setlocal
set HERE=%~dp0
gcc -O2 -shared -static -o "%HERE%evr_ovrplatform.dll" "%HERE%ovrplatform_standin.c" -lkernel32 -lole32
if errorlevel 1 (echo build failed & exit /b 1)
echo built %HERE%evr_ovrplatform.dll
