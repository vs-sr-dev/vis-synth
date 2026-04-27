@echo off
setlocal
if not defined WATCOM set WATCOM=%~dp0..\..\tools\OW
set PATH=%WATCOM%\binnt64;%WATCOM%\binnt;%PATH%
set INCLUDE=%WATCOM%\h;%WATCOM%\h\win

cd /d "%~dp0"
if not exist ..\build mkdir ..\build

echo === Compiling synth_v2.c ===
wcc -zq -bt=windows -ml -ox -s -fo=..\build\synth_v2.obj synth_v2.c
if errorlevel 1 goto :fail

echo === Linking SYNTHV2.EXE ===
wlink @link_synth_v2.lnk
if errorlevel 1 goto :fail

echo === Staging SYNTHV2.EXE into cd_root_v2 ===
if not exist ..\cd_root_v2 mkdir ..\cd_root_v2
copy /y ..\build\SYNTHV2.EXE ..\cd_root_v2\SYNTHV2.EXE >nul
if errorlevel 1 goto :fail

echo BUILD OK
dir ..\build\SYNTHV2.EXE
exit /b 0

:fail
echo BUILD FAILED
exit /b 1
