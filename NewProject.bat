@echo off
setlocal
set "ENGINE=%~dp0"
if "%ENGINE:~-1%"=="\" set "ENGINE=%ENGINE:~0,-1%"
powershell -ExecutionPolicy Bypass -WindowStyle Hidden -File "%ENGINE%\scripts\new_project_gui.ps1"
