#pragma once

#include "VoxelWorld.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <Windows.h>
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
	bool compileShaders(std::string& error);
	bool compileProjectShaders(std::string& error);
	void setShaderMessage(std::string message);
	std::string takeShaderMessage();
	void destroy() noexcept;

private:
	struct Impl;
	explicit D3D11Viewport(std::unique_ptr<Impl> impl);
	bool releaseTargets();
	bool createTargets(int width, int height, std::string& error);
	std::unique_ptr<Impl> impl_;
};

}
