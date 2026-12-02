@echo off
setlocal
cd /d "%~dp0"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
	echo Visual Studio Installer vswhere.exe was not found.
	exit /b 1
)
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -property installationPath`) do set "VSROOT=%%I"
if not defined VSROOT (
	echo A Visual Studio installation was not found.
	exit /b 1
)
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b %errorlevel%

if not exist modules\RendererLibrary mkdir modules\RendererLibrary
cl /nologo /std:c++17 /EHsc /W4 /O2 /MD /DUNICODE /D_UNICODE /LD /Iinclude /Iinclude\lua RendererLibrary\VoxelWorld.cpp RendererLibrary\LightingFramework.cpp RendererLibrary\D3D11Renderer.cpp RendererLibrary\NativeD3D11.cpp /Fo:modules\RendererLibrary\ /Fe:modules\RendererLibrary\NativeD3D11.dll /link /LIBPATH:lib lua55.lib d3d11.lib dxgi.lib d3dcompiler.lib user32.lib comdlg32.lib

if errorlevel 1 exit /b %errorlevel%

set "OUTPUT=%~1"
if not defined OUTPUT set "OUTPUT=dist\main.exe"
for %%I in ("%OUTPUT%") do set "OUTDIR=%%~dpI"
if not exist "%OUTDIR%" mkdir "%OUTDIR%"
"%~dp0bin\rtc.exe" -w -lui -lcanvas -o "%OUTPUT%" main.lua
if errorlevel 1 exit /b %errorlevel%
for %%D in (Console Diagnostics Editor Engine WindowConfigs Assets) do xcopy "%~dp0%%D" "%OUTDIR%%%D" /E /I /Y >nul
if errorlevel 1 exit /b %errorlevel%
xcopy "%~dp0modules\C" "%OUTDIR%modules\C" /E /I /Y >nul
if errorlevel 1 exit /b %errorlevel%
xcopy "%~dp0modules\json" "%OUTDIR%modules\json" /E /I /Y >nul
if errorlevel 1 exit /b %errorlevel%
if not exist "%OUTDIR%modules\RendererLibrary" mkdir "%OUTDIR%modules\RendererLibrary"
copy /Y "%~dp0modules\RendererLibrary\NativeD3D11.dll" "%OUTDIR%modules\RendererLibrary\NativeD3D11.dll" >nul
if errorlevel 1 exit /b %errorlevel%
if not exist "%OUTDIR%RendererLibrary" mkdir "%OUTDIR%RendererLibrary"
copy /Y "%~dp0RendererLibrary\VoxelRenderer.hlsl" "%OUTDIR%RendererLibrary\VoxelRenderer.hlsl" >nul
if errorlevel 1 exit /b %errorlevel%
copy /Y "%~dp0RendererLibrary\RayTraceLighting.hlsl" "%OUTDIR%RendererLibrary\RayTraceLighting.hlsl" >nul
if errorlevel 1 exit /b %errorlevel%
if exist "%~dp0Shaders\" (
	if not exist "%OUTDIR%Shaders" mkdir "%OUTDIR%Shaders"
	xcopy "%~dp0Shaders" "%OUTDIR%Shaders" /E /I /Y >nul
	if errorlevel 1 exit /b %errorlevel%
)
copy /Y "%~dp0bin\lua55.dll" "%OUTDIR%lua55.dll" >nul
if errorlevel 1 exit /b %errorlevel%
copy /Y "%~dp0Engine.ini" "%OUTDIR%Engine.ini" >nul
if errorlevel 1 exit /b %errorlevel%
copy /Y "%~dp0ProjectSettings.ini" "%OUTDIR%ProjectSettings.ini" >nul
if errorlevel 1 exit /b %errorlevel%
exit /b 0
