@echo off
rem Fixed MCP entry point of external game projects (.mcp.json). The working directory is the project.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0run.ps1" -Launch mcp -Project "%CD%"
exit /b %ERRORLEVEL%
