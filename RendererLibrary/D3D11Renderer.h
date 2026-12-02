#pragma once

#include "LightingFramework.h"
#include "VoxelWorld.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <Windows.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace RendererLibrary {

struct CameraState {
	float position[3]{0.0f, 0.0f, -12.0f};
	float yaw{};
	float pitch{};
	float fieldOfView{60.0f};
};

struct LightState {
	float position[3]{3.0f, 4.0f, -3.0f};
	float endpoint[3]{};
	float color[3]{1.0f, 1.0f, 1.0f};
	float radiantIntensity{35.0f};
};

// Per-frame measurements. GPU time comes from D3D11 timestamp queries that are read
// back a few frames later without stalling, so it reflects work the GPU actually
// completed; the cpu* fields only time command submission on the calling thread.
struct RenderStats {
	std::uint64_t frame{};
	double cpuMeshRebuildMs{};
	double cpuSubmitMs{};      // building constants + issuing draw calls
	double cpuPresentMs{};     // Present(), includes any vsync wait
	double cpuTotalMs{};
	double gpuMs{};            // most recent completed GPU frame time (0 until available)
	double gpuMsSmoothed{};
	bool gpuTimingAvailable{};
	std::size_t meshRebuilds{};
	std::size_t chunksIterated{};
	std::size_t chunksDrawn{};
	std::size_t batchesDrawn{};
	std::size_t indicesDrawn{};
	std::size_t bufferUploads{};
	std::size_t gpuBatchCount{};
	std::uint64_t gpuBufferBytes{};
	int msaaSamples{1};
	// Hybrid ray-traced lighting state. When lightingActive is false the
	// forward raster path is used and the remaining fields are zero.
	bool lightingActive{};
	bool raySceneReady{};
	std::size_t raySceneBytes{};
	std::size_t raySceneVoxels{};
	int opticalLod{};
	int averageSamplesPerPixel{};
	float lightingBudgetScale{1.0f};
	int lightingDebugMode{};
};

class D3D11Viewport {
public:
	static std::unique_ptr<D3D11Viewport> create(HWND parent, int width, int height,
		std::wstring shaderPath, std::string& error);
	~D3D11Viewport();

	D3D11Viewport(const D3D11Viewport&) = delete;
	D3D11Viewport& operator=(const D3D11Viewport&) = delete;

	bool resize(int width, int height, std::string& error);
	bool handleResize(int width, int height, std::string& error);
	HWND windowHandle() const noexcept;
	bool render(VoxelWorld& world, const CameraState& camera, const LightState& light,
		float globalVoxelGridScale, std::size_t meshRebuildBudget, bool wireframe,
		int antiAliasingSamples, double& framesPerSecond, double& frameTimeMilliseconds,
		std::string& error);
	RenderStats renderStats() const;
	bool compileShaders(std::string& error);
	bool compileProjectShaders(std::string& error);
	// Applies DPLR / ray-tracing settings. Values are clamped; the change resets
	// temporal history so stale samples are never blended with a new configuration.
	void setLightingSettings(const LightingSettings& settings);
	LightingSettings lightingSettings() const;
	void setShaderMessage(std::string message);
	std::string takeShaderMessage();
	void destroy() noexcept;

private:
	struct Impl;
	explicit D3D11Viewport(std::unique_ptr<Impl> impl);
	bool releaseTargets();
	bool createTargets(int width, int height, std::string& error);
	bool compileLightingShaders(std::string& error);
	bool ensureLightingTargets(int width, int height, std::string& error);
	bool ensureRayScene(const VoxelWorld& world, float gridScale, std::string& error);
	std::unique_ptr<Impl> impl_;
};

}
