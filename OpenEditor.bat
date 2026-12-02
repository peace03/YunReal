@echo off
setlocal
set "ENGINE=%~dp0"
if "%ENGINE:~-1%"=="\" set "ENGINE=%ENGINE:~0,-1%"
set "PRESET=windows-msvc-release"
if not exist "%ENGINE%\build\windows-msvc-release\apps\yunreal_editor\yunreal_editor.exe" set "PRESET=windows-msvc-debug"
powershell -ExecutionPolicy Bypass -File "%ENGINE%\scripts\run.ps1" -App editor -Preset %PRESET%
if errorlevel 1 pause
