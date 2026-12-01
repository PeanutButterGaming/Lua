# CORE Renderer Changelog

Tracks implementation work against the "Quantum-Optical Ray Tracing and Dynamic Physical
Lighting Resolution" plan. Only things that were actually done and verified are listed as
done. Nothing here is marked complete unless it exists in code.

## How changes were verified (and what that does NOT cover)

* `VoxelWorld`, `Morton`, `RenderingPhysics`, `Spacetime` tests: compiled and run on Linux
  (g++ 13, asserts enabled). Passed before and after the changes.
* `D3D11Renderer.cpp` / `NativeD3D11.cpp`: type-checked with `x86_64-w64-mingw32-g++
  -fsyntax-only -Wall -Wextra` against MinGW-w64 D3D11/DXGI headers (DirectXMath math
  functions stubbed as declarations only). 0 errors, 0 warnings. **Not compiled with MSVC,
  not linked, not run on a GPU.** `VoxelRenderer.hlsl` was not compiled (no fxc/dxc available).
* No performance numbers are claimed. Nothing has been benchmarked.

**Before relying on any of this, run `build.bat`, launch the editor, and check the items in
"Needs verification on a real machine" below.**

---

## Stage 1 - Audit (done)

Findings, from reading the code:

| Component | Used by the renderer? |
|---|---|
| `Morton.h` | Yes - chunk hashing and draw-order sorting in `VoxelWorld.cpp` |
| `RenderingPhysics.h` | **No.** Included only by `Spacetime.h` and the test suite |
| `Spacetime.h` (Minkowski, weak-field, Schwarzschild, Christoffel symbols) | **No.** Test suite only. No Kerr metric exists |
| `VoxelRenderer.hlsl` | Lambert shading from one point light, flat ambient 0.08, no shadows, no gamma handling (output is written linear into a non-sRGB `R8G8B8A8_UNORM` swap chain) |
| Geometry path | CPU greedy meshing of 16^3 chunks into 4 LODs, rasterized with `DrawIndexed`; no frustum culling; one draw call per (chunk, LOD, material) batch |

So every optical/relativistic function is currently a standalone utility. Nothing in the
frame is physically-based yet.

## Renderer bug fixes (done, see verification above)

1. **MSAA showed a frozen/stale image.** The switch to the multisample render target was
   nested inside the "sample count changed" branch, so it only took effect on the single frame
   after toggling. Every later frame drew into the plain back buffer, then
   `ResolveSubresource` overwrote it with the stale multisample texture. Fixed by selecting the
   targets every frame. (`D3D11Renderer.cpp`)
2. **Unsupported MSAA sample counts failed every frame.** Requested counts are now clamped to a
   power of two <= 8 and checked with `CheckMultisampleQualityLevels` for both color and depth
   formats. If creating the multisample targets fails, the renderer logs it and falls back to
   non-MSAA instead of raising an error each frame.
3. **Neighbor-only remeshes never reached the GPU.** When an edit made a *neighboring* chunk
   dirty, that chunk's `revision` did not change, so the rebuilt `meshRevision` equalled the
   cached GPU revision and the old buffers stayed in use (missing/stale faces at chunk
   borders after edits). Neighbor invalidation now advances `revision`. (`VoxelWorld.cpp`)
4. **Stale LOD meshes near chunk borders.** A coarse LOD cell samples up to 7 blocks into the
   adjacent chunk, but only edits exactly on the chunk face invalidated the neighbor. Reach is
   now `1 << (LodCount - 1)` blocks. **Trade-off:** an edit now re-meshes up to three
   neighbor chunks (all four LODs each), which costs more per interactive edit. Bulk loading is
   unaffected because dirty chunks are de-duplicated before rebuilding.
5. **Wireframe vertex markers were ellipses.** `float radius = ... / viewportParams.xy`
   silently truncated a `float2` to a scalar. Now `float2`. (`VoxelRenderer.hlsl`)
6. **DXGI info-queue messages were never read.** The `DXGI_DEBUG_ALL` GUID was wrong in its
   last 8 bytes, so `logDxgiInfoQueue` retrieved nothing. Corrected.
7. **GPU mesh cache never evicted unused LOD/material batches** until the whole chunk was
   deleted, and it scanned every entry every frame. It now sweeps once per 60 frames and drops
   batches idle for more than 300 frames, tracking resident bytes.

Regression tests for 3 and 4 were added to `RendererLibrary/Tests/VoxelWorldTests.cpp`. They
fail on the old `VoxelWorld.cpp` and pass on the new one.

### Known issues found but NOT fixed

* No device-lost / device-removed recovery: `Present` failure raises a Lua error every frame.
* `luaL_error` is called while C++ objects (`std::string`) are live in several binding
  functions; with a C-built Lua this longjmps past their destructors (small leak on error
  paths only).
* No frustum culling; draw cost scales with chunk count.
* LOD seams between neighboring chunks at different LODs are inherent to the current scheme
  (majority-sampled coarse cells) and are not addressed.
* Output is not gamma-correct (see audit).

## Stage 2 - Accurate GPU profiling (done, unverified on hardware)

* `D3D11Viewport::renderStats()` / `NativeD3D11.getRendererStats(id)` /
  `viewport:getStats()` (Lua).
* **GPU time** comes from `D3D11_QUERY_TIMESTAMP` + `TIMESTAMP_DISJOINT` queries in a ring of 4
  slots, read back on later frames with `D3D11_ASYNC_GETDATA_DONOTFLUSH` so the CPU never
  stalls. Disjoint results are discarded. If all slots are in flight, that frame is simply not
  timed. If queries cannot be created, `gpuTimingAvailable` is `false`.
* **CPU phases** (separate from GPU time): mesh rebuild, draw submission, `Present`
  (includes vsync wait), total.
* **Counters:** chunks iterated/drawn, batches and indices drawn, GPU buffer uploads,
  resident batch count and bytes, mesh rebuilds, effective MSAA samples.
* `getStats()` returns the table with these fields: `frame, cpuMeshRebuildMs, cpuSubmitMs,
  cpuPresentMs, cpuTotalMs, gpuMs, gpuMsSmoothed, gpuTimingAvailable, meshRebuilds,
  chunksIterated, chunksDrawn, batchesDrawn, indicesDrawn, bufferUploads, gpuBatchCount,
  gpuBufferBytes, msaaSamples`.
* **Not done:** feeding these into `Diagnostics/Profiler.lua` channels, and a UI readout.

## Needs verification on a real machine

1. `build.bat` compiles with MSVC `/W4` (not tested here).
2. Enable anti-aliasing in the editor, move the camera: the image must update every frame.
3. Edit voxels along a chunk border (including a few blocks in from the border) and confirm
   no missing/stale faces, near and far.
4. `print(viewport:getStats().gpuMs)` after a few seconds - expect a plausible non-zero value
   and `gpuTimingAvailable == true`.
5. Toggle wireframe: vertex markers should be round.
6. Run `VoxelWorldTests.exe` (the Windows build includes the viewport lifecycle test that
   could not be run here).

## Remaining work (NOT started)

Stage 3 compute-based voxel ray traversal (D3D11 compute, no DXR) ... Stage 11 validation, per
the plan. Stages 3-11 are entirely unimplemented; nothing in the current frame is ray traced,
spectral, wave-optical, or relativistic.
