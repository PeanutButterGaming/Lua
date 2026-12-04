<div align="center">

![LuaRT][title] 

[![Lua VM 5.5](https://badgen.net/badge/Lua%20VM/5.5/yellow)](https://www.lua.org/)
![Windows](https://badgen.net/badge/Windows/Windows%208.1+/blue?icon=windows)
[![LuaRT license](https://badgen.net/badge/License/MIT/green)](#license)
[![Codacy Badge](https://app.codacy.com/project/badge/Grade/af54881b3d764f5ea210a5419fb96086)](https://www.codacy.com/gh/samyeyo/LuaRT/dashboard?utm_source=github.com&amp;utm_medium=referral&amp;utm_content=samyeyo/LuaRT&amp;utm_campaign=Badge_Grade)  
[![Twitter Follow](https://img.shields.io/twitter/follow/__LuaRT__?style=social)](https://www.twitter.com/__LuaRT__)

Lua multipurpose programming framework to develop Windows applications

![Banner][banner] 

[Features](#small_blue_diamondfeatures) |
[Installation](#small_blue_diamondinstallation) |
[Documentation](https://www.luart.org/doc/index.html) |
[Supporting](#small_blue_diamondsupporting) |
[Links](#small_blue_diamondlinks) |
[License](#small_blue_diamondlicense)

</div>
   
## :small_blue_diamond:Features

#### Lua for Windows, with batteries included
- Multipurpose programming framework with optimized Lua runtime library for x86 and x64 Windows.
- Build Windows desktop or console applications with Lua
- Lightweight with no other dependencies
- Develop in Lua, C programming knowledge is not needed
- Batteries included : UTF8 strings, sockets, GUI, compression, audio, graphics, C FFI...
- LuaRT runs on Windows 8.1, Windows 10 and Windows 11.

#### Complete development environment 
- rtc: a Lua script to executable compiler with static compilation and binary modules support
- QuickRT: a powerful Lua REPL
- LuaRT Studio: a Lua/LuaRT IDE for Windows to develop and debug desktop/console applications
  
## :small_blue_diamond:Installation

#### Method 1 : Release package :package:

The preferred way to install LuaRT is to download the latest release package available on GitHub, and run the setup executable.
It will install the LuaRT binaries, create the Windows Start menu shortcuts for the IDE and REPL, and update the PATH system variable. 
It's the easiest and fastest way to start developing with LuaRT.

> If you have already installed LuaRT and want to update to latest release version, you can run the `LuaRT Update` tool from the Windows Start menu.

#### Method 2 : Building from sources (Visual C++) :gear:

All you need to build LuaRT from sources is a valid installation of Visual C++ compiler.
Before proceeding, be sure to have a valid Visual Studio (Build Tools, Community, Professional or Enterprise) installation. Release packages are built using latest Visual Studio Enterprise version.

First open a console using `x86 Native Tools Command Prompt` (for LuaRT x86) or `x64 Native Tools Command Prompt` (for LuaRT x64) shortcuts in your Windows Start menu.
Then clone the LuaRT repository (or manualy download the repository) :
```
git clone https://github.com/samyeyo/LuaRT.git
```

Go to the ```\src``` directory and type ```nmake```:

- `nmake` : Build LuaRT library and executable 
- `nmake debug`: Build debug versions of LuaRT library and executables
- `nmake clean` : Clean all the generated binaries

If everything went right, the `\bin` folder will contain the LuaRT toolchain :
- ```lua54.dll``` : the LuaRT shared library, ABI compatible with the standard lua54.dll
- ```luart.exe``` : the LuaRT console interpreter
- ```wluart.exe```: the desktop LuaRT interpreter
- ```luart-static.exe```: the LuaRT console interpreter, without ```lua54.dll``` dependency
- ```wluart-static.exe```: the desktop LuaRT interpreter, without ```lua54.dll``` dependency
- ```rtc.exe``` : the Lua script to executable compiler
- ```wrtc.exe``` : the GUI front-end for rtc

You must now add the ```\bin\``` directory to the system PATH (set it accordingly to your LuaRT path), for example :

```
SET PATH=%PATH%;"C:\LuaRT\bin"
```

## :small_blue_diamond:Usage

```
luart.exe [-e "statement"] [filename] [arg1 arg2...]
wluart.exe [-e "statement"] [filename] [arg1 arg2...]

-e "statement"
Executes the Lua statement in double quotes and exits.

filename [arg1 arg2...]
Loads and executes the Lua script in "filename", with optional arguments (each will be available in the global table arg in Lua).
```
To get started with LuaRT and make your first steps, follow the [Getting started tutorial](https://www.luart.org/doc/install.html)

## Native 3D renderer

The engine's 3D viewport and voxel meshing backend are implemented in C++ and use Direct3D 11; the existing editor UI and 2D canvas continue to use LuaRT/Direct2D. Direct3D 11 headers and libraries come from the Windows SDK.

To build on 64-bit Windows, install Visual Studio C++ build tools and LuaRT's compiler/runtime files, then run `build.bat` from the repository root. You can pass an alternate executable path to avoid replacing `dist\main.exe`, for example `build.bat dist\main-test.exe`. The script builds `modules\RendererLibrary\NativeD3D11.dll` and packages the Lua sources, required `json` and C FFI modules, native renderer, and shader assets.

`Engine.ini` selects the renderer with `[Graphics] api=dx11`; `fallback=direct2d` keeps the 2D renderer available if native initialization fails. Space, while the pointer is over a viewport, compiles all `Shaders\**\*.hlsl` assets under the application root using `VSMain` and `PSMain` entry points, then reloads the bundled `RendererLibrary\VoxelRenderer.hlsl`. The optional `Shaders` directory is copied by `build.bat`. The startup scene imports `Assets\voxelmodel.glb` as static voxels at `globalVoxelGridScale = 0.4` metres per voxel, with scene camera and `Light` objects. **File > Load model...** accepts GLB 2.0 triangle-list meshes; the loader decodes their positions and optional indices, applies the node transforms, and marks surface voxels using triangle/AABB separating-axis intersection. Models are meshed in the native sparse voxel world before becoming the active render world. Unsupported GLB features (including sparse accessors and non-triangle primitives) fail with an explicit error. The loader currently supports `.glb` only. Edit `globalVoxelGridScale` under **File > Preferences > Project settings** to control the physical size of each geometry voxel. `Light:getRaySegment()` returns the light ray origin and finite endpoint for ray-tracing consumers; the D3D11 viewport supports forward raster rendering and optional compute ray-traced lighting. Startup shows a progress window and initializes the renderer, scene, voxel data, meshes and editor panels serially; the main window and docked panels are revealed only after successful initialization. Scene-owned voxel serialization and a full reflective properties/tree editor remain future work.

`ProjectSettings.ini` is loaded at startup and packaged alongside `Engine.ini`. Use **File > Preferences** to edit the **FPS cap** (`targetFrameRate`, 1-240), camera-look sensitivity, render limits, project name/model path/voxel scale, and supported quantum detector options; changes are saved back to that file. Frame pacing uses an absolute per-frame deadline and discards overdue deadlines instead of producing catch-up bursts. Objects may opt into sleeping via `object:sleep()` and resume updates with `object:wake()`; static voxel models and lights sleep by default, while attaching an updating component wakes its object and ancestors. Showing or re-docking a pane raises its panel and titlebar controls after the main window is visible. The viewport only captures right-mouse look while the pointer is over the viewport, so right-clicking a dock titlebar does not enter camera-look capture.
Its **RealTimeRender mode** submenu and viewport **Wireframe** button toggle a D3D11 edge-and-vertex view: triangle edges are drawn as lines and triangle vertices as circular markers. The **BakedRender mode** submenu persists its selected display mode for future offline-renderer configuration; BakedRender itself is not implemented yet. The viewport panel title reports smoothed FPS and frame time when enabled in Render settings. With the application focused, move the pointer over the viewport and use **W/A/S/D** to move, **Q/E** to descend/ascend, and **Shift** to move faster; hold the **right mouse button** and move the mouse to look around. Camera navigation is enabled in **Engine > Mode > Edit mode** and **Realtime mode**, and is inactive in any other mode. The current quantum options are configuration placeholders and do not yet alter the raster viewport's rendering physics.


The native voxel core includes signed 21-bit-per-axis Morton encode/decode and Morton-ordered chunk submission, sparse chunk allocation, and per-chunk occupancy masks.
`RendererLibrary\RenderingPhysics.h` is an initial header-only SI foundation using NIST CODATA 2022 constants. It currently provides photon/phase relations, vacuum plane-wave energy flow, far-field single-slit diffraction, normal-incidence dielectric reflectance, Beer-Lambert attenuation, blackbody spectral radiance, and coherent/partially coherent photodetection calculations. The quantum detection sampler is limited to ideal coherent-state Poisson counting; it is not a general quantum-optics solver. These helper APIs are independently tested; the hybrid lighting pipeline has its own GPU implementation. There is no BakedRender pipeline yet; neither a complete spectral material system nor a quantum-electrodynamics simulation is claimed.

Lighting shaders compile on a background worker. New viewports render with the forward pipeline until lighting is ready, and duplicate/floating views share the compiled bytecode. Closing a viewport does not wait for compilation. Wireframe uses the forward pipeline; switching back to solid restores ray-traced lighting. Shader reload retains the last working lighting pipeline while replacement bytecode compiles. Exposure is applied when compositing, not stored in temporal history.

Open `RendererLibrary.sln` in Visual Studio and build `VoxelWorldTests` to compile and run the voxel and rendering-physics checks, viewport creation/resize/close and world-replacement regressions, and WARP shader tests for geodesic step limits and temporal exposure. The viewport tests require a hardware D3D11 device; the shader tests use the Windows software device. Build `NativeD3D11` to produce `modules\RendererLibrary\NativeD3D11.dll`; it uses the repository's Lua 5.5 headers/library and the Windows SDK's Direct3D libraries. Both projects target x64 and the Visual Studio 2026 v145 toolset. This workspace has that MSVC toolset installed; on other machines, install the C++ workload (MSVC, Windows SDK, and C++ MSBuild tools) through Visual Studio Installer. The solution configures projects but does not bundle a compiler.

## :small_blue_diamond:Supporting

There have been many hours of hard work put into LuaRT. Your support will be greatly appreciated!

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/O5O2LKD6Q)

## :small_blue_diamond:Links
  
- :house_with_garden: [LuaRT Homepage](https://www.luart.org/index.html)
- :speech_balloon: [LuaRT Community](https://community.luart.org)
- :book: [LuaRT Documentation](https://www.luart.org/doc/index.html)
  
## :small_blue_diamond:License
  
LuaRT is copyright (c) 2026 Samir Tine.
LuaRT is open source, released under the MIT License.
See full copyright notice in the LICENSE.txt file.

[title]: examples/ui/LuaRT.png
[banner]: https://luart.org/img/features.png
