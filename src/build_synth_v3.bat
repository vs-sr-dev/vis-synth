@echo off
setlocal
if not defined WATCOM set WATCOM=%~dp0..\..\tools\OW
set PATH=%WATCOM%\binnt64;%WATCOM%\binnt;%PATH%
set INCLUDE=%WATCOM%\h;%WATCOM%\h\win

cd /d "%~dp0"
if not exist ..\build mkdir ..\build

echo === Compiling synth_v3.c ===
wcc -zq -bt=windows -ml -ox -s -fo=..\build\synth_v3.obj synth_v3.c
if errorlevel 1 goto :fail

echo === Linking SYNTHV3.EXE ===
wlink @link_synth_v3.lnk
if errorlevel 1 goto :fail

echo === Staging SYNTHV3.EXE into cd_root_v3 ===
if not exist ..\cd_root_v3 mkdir ..\cd_root_v3
copy /y ..\build\SYNTHV3.EXE ..\cd_root_v3\SYNTHV3.EXE >nul
if errorlevel 1 goto :fail

echo BUILD OK
dir ..\build\SYNTHV3.EXE
exit /b 0

:fail
echo BUILD FAILED
exit /b 1
