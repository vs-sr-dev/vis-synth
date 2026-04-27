@echo off
setlocal
if not defined WATCOM set WATCOM=%~dp0..\..\tools\OW
set PATH=%WATCOM%\binnt64;%WATCOM%\binnt;%PATH%
set INCLUDE=%WATCOM%\h;%WATCOM%\h\win

cd /d "%~dp0"
if not exist ..\build mkdir ..\build

echo === Compiling synth_v0.c ===
wcc -zq -bt=windows -ml -ox -s -fo=..\build\synth_v0.obj synth_v0.c
if errorlevel 1 goto :fail

echo === Linking SYNTHV0.EXE ===
wlink @link_synth_v0.lnk
if errorlevel 1 goto :fail

echo === Staging SYNTHV0.EXE into cd_root_v0 ===
if not exist ..\cd_root_v0 mkdir ..\cd_root_v0
copy /y ..\build\SYNTHV0.EXE ..\cd_root_v0\SYNTHV0.EXE >nul
if errorlevel 1 goto :fail

echo BUILD OK
dir ..\build\SYNTHV0.EXE
exit /b 0

:fail
echo BUILD FAILED
exit /b 1
