@echo off
setlocal
cd /d "%~dp0"
"%~dp0bin\wluart.exe" "%~dp0main.lua"
exit /b %errorlevel%
