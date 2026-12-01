@echo off
setlocal
cd /d "%~dp0"
if not exist dist mkdir dist
"%~dp0bin\rtc.exe" -w -lui -o dist\main.exe main.wlua
exit /b %errorlevel%
