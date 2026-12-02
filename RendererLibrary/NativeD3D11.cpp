#include "D3D11Renderer.h"

#include <lua.hpp>
#include <Windows.h>
#include <commdlg.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>
#include <utility>

namespace {

constexpr const char* WorldMetatable = "RendererLibrary.VoxelWorld";

struct LuaWorld {
	RendererLibrary::VoxelWorld value;
};

struct ViewportEntry {
	std::unique_ptr<RendererLibrary::D3D11Viewport> viewport;
	bool mouseLook{};
	bool navigationActive{};
};

std::unordered_map<lua_Integer, ViewportEntry> viewports;
lua_Integer nextViewportId = 1;

LuaWorld* checkWorld(lua_State* state, int index) {
	return static_cast<LuaWorld*>(luaL_checkudata(state, index, WorldMetatable));
}

std::wstring utf8ToWide(const char* value, std::size_t length) {
	if (length == 0) return {};
	const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value,
		static_cast<int>(length), nullptr, 0);
	if (size <= 0) throw std::runtime_error("Shader path is not valid UTF-8");
	std::wstring result(static_cast<std::size_t>(size), L'\0');
	MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value,
		static_cast<int>(length), result.data(), size);
	return result;
}

std::int64_t checkCoordinate(lua_State* state, int index) {
	return static_cast<std::int64_t>(luaL_checkinteger(state, index));
}

std::uint16_t checkMaterial(lua_State* state, int index) {
	const lua_Integer material = luaL_checkinteger(state, index);
	luaL_argcheck(state, material >= 0 && material <= 65535, index,
		"material id must be an integer from 0 to 65535");
	return static_cast<std::uint16_t>(material);
}

double checkVectorComponent(lua_State* state, int index, int component) {
	lua_rawgeti(state, index, component);
	const double value = luaL_checknumber(state, -1);
	lua_pop(state, 1);
	return value;
}

void readCameraVector(lua_State* state, int cameraIndex, const char* field,
	double defaults[3], double result[3]) {
	lua_getfield(state, cameraIndex, field);
	if (lua_istable(state, -1)) {
		for (int component = 0; component < 3; ++component) {
			const double value = checkVectorComponent(state, -1, component + 1);
			result[component] = std::isfinite(value) ? value : defaults[component];
		}
	} else {
		for (int component = 0; component < 3; ++component) {
			result[component] = defaults[component];
		}
	}
	lua_pop(state, 1);
}

RendererLibrary::CameraState readCamera(lua_State* state, int index) {
	RendererLibrary::CameraState camera;
	if (!lua_istable(state, index)) return camera;
	const int cameraIndex = lua_absindex(state, index);
	double positionDefaults[3] = {camera.position[0], camera.position[1], camera.position[2]};
	double position[3]{};
	readCameraVector(state, cameraIndex, "position", positionDefaults, position);
	for (int component = 0; component < 3; ++component) {
		camera.position[component] = static_cast<float>(position[component]);
	}

	double rotationDefaults[3]{};
	double rotation[3]{};
	readCameraVector(state, cameraIndex, "rotation", rotationDefaults, rotation);
	constexpr float degreesToRadians = 0.01745329251994329577f;
	camera.pitch = static_cast<float>(rotation[0]) * degreesToRadians;
	camera.yaw = static_cast<float>(rotation[1]) * degreesToRadians;

	lua_getfield(state, cameraIndex, "fieldOfView");
	if (!lua_isnil(state, -1)) {
		const lua_Number fieldOfView = luaL_checknumber(state, -1);
		if (std::isfinite(fieldOfView)) {
			camera.fieldOfView = static_cast<float>(fieldOfView);
		}
	}
	lua_pop(state, 1);
	return camera;
}

RendererLibrary::LightState readLight(lua_State* state, int index) {
	RendererLibrary::LightState light;
	if (!lua_istable(state, index)) return light;
	const int lightIndex = lua_absindex(state, index);
	double originDefaults[3] = {light.position[0], light.position[1], light.position[2]};
	double origin[3]{};
	readCameraVector(state, lightIndex, "origin", originDefaults, origin);
	double endpointDefaults[3] = {light.endpoint[0], light.endpoint[1], light.endpoint[2]};
	double endpoint[3]{};
	readCameraVector(state, lightIndex, "endpoint", endpointDefaults, endpoint);
	double colorDefaults[3] = {light.color[0], light.color[1], light.color[2]};
	double color[3]{};
	readCameraVector(state, lightIndex, "color", colorDefaults, color);
	for (int component = 0; component < 3; ++component) {
		light.position[component] = static_cast<float>(origin[component]);
		light.endpoint[component] = static_cast<float>(endpoint[component]);
		light.color[component] = static_cast<float>(color[component]);
	}
	lua_getfield(state, lightIndex, "radiantIntensity");
	if (!lua_isnil(state, -1)) {
		const lua_Number radiantIntensity = luaL_checknumber(state, -1);
		light.radiantIntensity = static_cast<float>(
			std::isfinite(radiantIntensity) ? radiantIntensity : light.radiantIntensity);
	}
	lua_pop(state, 1);
	return light;
}

RendererLibrary::LightingSettings readLightingSettings(lua_State* state, int index) {
	RendererLibrary::LightingSettings settings;
	if (!lua_istable(state, index)) return settings;
	const int tableIndex = lua_absindex(state, index);
	const auto number = [&](const char* name, float fallback) {
		lua_getfield(state, tableIndex, name);
		float value = fallback;
		if (lua_isnumber(state, -1)) {
			const double parsed = lua_tonumber(state, -1);
			if (std::isfinite(parsed)) value = static_cast<float>(parsed);
		}
		lua_pop(state, 1);
		return value;
	};
	const auto integer = [&](const char* name, int fallback) {
		lua_getfield(state, tableIndex, name);
		int value = fallback;
		if (lua_isnumber(state, -1)) {
			const double parsed = lua_tonumber(state, -1);
			if (std::isfinite(parsed)) value = static_cast<int>(parsed);
		}
		lua_pop(state, 1);
		return value;
	};
	const auto boolean = [&](const char* name, bool fallback) {
		lua_getfield(state, tableIndex, name);
		bool value = fallback;
		if (lua_isboolean(state, -1)) value = lua_toboolean(state, -1) != 0;
		lua_pop(state, 1);
		return value;
	};

	settings.enabled = boolean("enabled", settings.enabled);
	settings.dynamicResolution = boolean("dynamicResolution", settings.dynamicResolution);
	settings.allocationMode = integer("allocationMode", settings.allocationMode);
	settings.targetFrameRate = number("targetFrameRate", settings.targetFrameRate);
	settings.minimumSamplesPerPixel = integer("minimumSamplesPerPixel",
		settings.minimumSamplesPerPixel);
	settings.maximumSamplesPerPixel = integer("maximumSamplesPerPixel",
		settings.maximumSamplesPerPixel);
	settings.secondaryRayBudget = integer("secondaryRayBudget", settings.secondaryRayBudget);
	settings.baseSpacing = number("baseSpacing", settings.baseSpacing);
	settings.cameraDistanceInfluence = number("cameraDistanceInfluence",
		settings.cameraDistanceInfluence);
	settings.importanceInfluence = number("importanceInfluence",
		settings.importanceInfluence);
	settings.curvatureInfluence = number("curvatureInfluence",
		settings.curvatureInfluence);
	settings.adaptiveSamplingStrength = number("adaptiveSamplingStrength",
		settings.adaptiveSamplingStrength);
	settings.spectralSamples = integer("spectralSamples", settings.spectralSamples);
	settings.thinFilmThicknessNm = number("thinFilmThicknessNm",
		settings.thinFilmThicknessNm);
	settings.thinFilmIndex = number("thinFilmIndex", settings.thinFilmIndex);
	settings.volumetricStepSize = number("volumetricStepSize",
		settings.volumetricStepSize);
	settings.geodesicStepSize = number("geodesicStepSize", settings.geodesicStepSize);
	settings.numericalErrorTolerance = number("numericalErrorTolerance",
		settings.numericalErrorTolerance);
	settings.temporalAccumulation = number("temporalAccumulation",
		settings.temporalAccumulation);
	settings.opticalCacheMegabytes = number("opticalCacheMegabytes",
		settings.opticalCacheMegabytes);
	settings.gpuMemoryBudgetMegabytes = number("gpuMemoryBudgetMegabytes",
		settings.gpuMemoryBudgetMegabytes);
	settings.lodBias = number("lodBias", settings.lodBias);
	settings.spacetimeMassSolarMasses = number("spacetimeMassSolarMasses",
		settings.spacetimeMassSolarMasses);
	settings.exposure = number("exposure", settings.exposure);
	settings.debugMode = integer("debugMode", settings.debugMode);
	lua_getfield(state, tableIndex, "spacetimePosition");
	if (lua_istable(state, -1)) {
		for (int component = 0; component < 3; ++component) {
			lua_rawgeti(state, -1, component + 1);
			if (lua_isnumber(state, -1)) {
				const double parsed = lua_tonumber(state, -1);
				if (std::isfinite(parsed)) {
					settings.spacetimePosition[component] = static_cast<float>(parsed);
				}
			}
			lua_pop(state, 1);
		}
	}
	lua_pop(state, 1);
	return settings;
}

int createWorld(lua_State* state) {
	auto* world = static_cast<LuaWorld*>(lua_newuserdata(state, sizeof(LuaWorld)));
	new (world) LuaWorld{};
	luaL_getmetatable(state, WorldMetatable);
	lua_setmetatable(state, -2);
	return 1;
}

int collectWorld(lua_State* state) {
	checkWorld(state, 1)->~LuaWorld();
	return 0;
}

int setBlock(lua_State* state) {
	auto* world = checkWorld(state, 1);
	const auto x = checkCoordinate(state, 2);
	const auto y = checkCoordinate(state, 3);
	const auto z = checkCoordinate(state, 4);
	const auto material = checkMaterial(state, 5);
	lua_pushboolean(state, world->value.setBlock(x, y, z, material));
	return 1;
}

int getBlock(lua_State* state) {
	auto* world = checkWorld(state, 1);
	lua_pushinteger(state, world->value.getBlock(checkCoordinate(state, 2),
		checkCoordinate(state, 3), checkCoordinate(state, 4)));
	return 1;
}

int rebuildDirtyMeshes(lua_State* state) {
	auto* world = checkWorld(state, 1);
	const lua_Integer limit = luaL_optinteger(state, 2, 4);
	luaL_argcheck(state, limit >= 0, 2, "chunk limit must be non-negative");
	lua_pushinteger(state, static_cast<lua_Integer>(
		world->value.rebuildDirtyMeshes(static_cast<std::size_t>(limit))));
	lua_pushinteger(state, static_cast<lua_Integer>(world->value.pendingMeshCount()));
	return 2;
}

int getChunkCount(lua_State* state) {
	lua_pushinteger(state, static_cast<lua_Integer>(checkWorld(state, 1)->value.chunkCount()));
	return 1;
}

int getMeshStats(lua_State* state) {
	auto* world = checkWorld(state, 1);
	const RendererLibrary::ChunkKey key{checkCoordinate(state, 2),
		checkCoordinate(state, 3), checkCoordinate(state, 4)};
	const lua_Integer lod = luaL_checkinteger(state, 5);
	luaL_argcheck(state, lod >= 0 && lod < RendererLibrary::LodCount, 5,
		"LOD must be between 0 and 3");
	const auto* mesh = world->value.getMesh(key, static_cast<int>(lod));
	if (mesh == nullptr) {
		lua_pushnil(state);
		return 1;
	}
	lua_createtable(state, 0, 3);
	lua_pushinteger(state, static_cast<lua_Integer>(mesh->quadCount));
	lua_setfield(state, -2, "quads");
	lua_pushinteger(state, static_cast<lua_Integer>(mesh->vertexCount()));
	lua_setfield(state, -2, "vertices");
	lua_pushinteger(state, static_cast<lua_Integer>(mesh->indexCount()));
	lua_setfield(state, -2, "indices");
	return 1;
}

int selectScreenRect(lua_State* state) {
	auto* world = checkWorld(state, 1);
	const auto camera = readCamera(state, 2);
	const double width = luaL_checknumber(state, 3);
	const double height = luaL_checknumber(state, 4);
	const double voxelScale = luaL_checknumber(state, 5);
	const double left = std::min(luaL_checknumber(state, 6), luaL_checknumber(state, 8));
	const double top = std::min(luaL_checknumber(state, 7), luaL_checknumber(state, 9));
	const double rightEdge = std::max(luaL_checknumber(state, 6), luaL_checknumber(state, 8));
	const double bottom = std::max(luaL_checknumber(state, 7), luaL_checknumber(state, 9));
	luaL_argcheck(state, std::isfinite(width) && width > 0, 3, "viewport width must be positive and finite");
	luaL_argcheck(state, std::isfinite(height) && height > 0, 4, "viewport height must be positive and finite");
	luaL_argcheck(state, std::isfinite(voxelScale) && voxelScale > 0, 5, "voxel scale must be positive and finite");
	const double yaw = camera.yaw;
	const double pitch = camera.pitch;
	const double sy = std::sin(yaw), cy = std::cos(yaw);
	const double sp = std::sin(pitch), cp = std::cos(pitch);
	const double tangent = std::tan(camera.fieldOfView * 0.008726646259971648);
	const double aspect = width / height;
	const double cameraX = camera.position[0], cameraY = camera.position[1], cameraZ = camera.position[2];
	lua_newtable(state);
	int selected = 0;
	for (const auto& entry : world->value.chunks()) {
		const auto& key = entry.first;
		const auto& chunk = entry.second;
		for (int z = 0; z < RendererLibrary::ChunkSize; ++z) {
			for (int y = 0; y < RendererLibrary::ChunkSize; ++y) {
				for (int x = 0; x < RendererLibrary::ChunkSize; ++x) {
					const int local = x + RendererLibrary::ChunkSize * (y + RendererLibrary::ChunkSize * z);
					if ((chunk.occupancy[local / 64] & (std::uint64_t{1} << (local % 64))) == 0) continue;
					const double wx = (key.x * RendererLibrary::ChunkSize + x + 0.5) * voxelScale - cameraX;
					const double wy = (key.y * RendererLibrary::ChunkSize + y + 0.5) * voxelScale - cameraY;
					const double wz = (key.z * RendererLibrary::ChunkSize + z + 0.5) * voxelScale - cameraZ;
					const double depth = wx * sy * cp + wy * sp + wz * cy * cp;
					if (depth <= 1.0e-6) continue;
					const double viewX = wx * cy - wz * sy;
					const double viewY = -wx * sy * sp + wy * cp - wz * cy * sp;
					const double screenX = (viewX / (depth * tangent * aspect) + 1.0) * width * 0.5;
					const double screenY = (1.0 - viewY / (depth * tangent)) * height * 0.5;
					if (screenX < left || screenX > rightEdge || screenY < top || screenY > bottom) continue;
					lua_createtable(state, 0, 4);
					lua_pushinteger(state, key.x * RendererLibrary::ChunkSize + x); lua_setfield(state, -2, "x");
					lua_pushinteger(state, key.y * RendererLibrary::ChunkSize + y); lua_setfield(state, -2, "y");
					lua_pushinteger(state, key.z * RendererLibrary::ChunkSize + z); lua_setfield(state, -2, "z");
					lua_pushinteger(state, chunk.blocks[local]); lua_setfield(state, -2, "material");
					lua_rawseti(state, -2, ++selected);
				}
			}
		}
	}
	return 1;
}

int castRay(lua_State* state) {
	auto* world = checkWorld(state, 1);
	luaL_checktype(state, 2, LUA_TTABLE);
	luaL_checktype(state, 3, LUA_TTABLE);
	const std::array<double, 3> origin{{checkVectorComponent(state, 2, 1),
		checkVectorComponent(state, 2, 2), checkVectorComponent(state, 2, 3)}};
	const std::array<double, 3> direction{{checkVectorComponent(state, 3, 1),
		checkVectorComponent(state, 3, 2), checkVectorComponent(state, 3, 3)}};
	const double maxDistance = luaL_checknumber(state, 4);
	RendererLibrary::RayHit hit{};
	if (!world->value.castRay(origin, direction, maxDistance, hit)) {
		lua_pushnil(state);
		return 1;
	}
	lua_createtable(state, 0, 6);
	lua_pushinteger(state, hit.material);
	lua_setfield(state, -2, "blockId");
	lua_pushinteger(state, static_cast<lua_Integer>(hit.x));
	lua_setfield(state, -2, "x");
	lua_pushinteger(state, static_cast<lua_Integer>(hit.y));
	lua_setfield(state, -2, "y");
	lua_pushinteger(state, static_cast<lua_Integer>(hit.z));
	lua_setfield(state, -2, "z");
	lua_pushnumber(state, hit.distance);
	lua_setfield(state, -2, "distance");
	lua_createtable(state, 3, 0);
	for (int component = 0; component < 3; ++component) {
		lua_pushinteger(state, hit.normal[component]);
		lua_rawseti(state, -2, component + 1);
	}
	lua_setfield(state, -2, "normal");
	return 1;
}

HWND checkWindowHandle(lua_State* state, int index) {
	void* handle = nullptr;
	if (lua_islightuserdata(state, index)) {
		handle = lua_touserdata(state, index);
	} else if (lua_isinteger(state, index)) {
		handle = reinterpret_cast<void*>(static_cast<std::uintptr_t>(lua_tointeger(state, index)));
	}
	luaL_argcheck(state, handle != nullptr && IsWindow(static_cast<HWND>(handle)), index,
		"expected a valid native Windows handle");
	return static_cast<HWND>(handle);
}

int createViewport(lua_State* state) {
	try {
		HWND parent = checkWindowHandle(state, 1);
		const int width = static_cast<int>(luaL_checkinteger(state, 2));
		const int height = static_cast<int>(luaL_checkinteger(state, 3));
		std::size_t length = 0;
		const char* shaderPath = luaL_checklstring(state, 4, &length);
		const auto wideShaderPath = utf8ToWide(shaderPath, length);
		std::string error;
		auto viewport = RendererLibrary::D3D11Viewport::create(parent, width, height,
			wideShaderPath, error);
		if (!viewport) return luaL_error(state, "%s", error.c_str());
		const lua_Integer id = nextViewportId++;
		viewports.emplace(id, ViewportEntry{std::move(viewport)});
		lua_pushinteger(state, id);
		return 1;
	} catch (const std::exception& exception) {
		return luaL_error(state, "Could not create D3D11 viewport: %s", exception.what());
	}
}

ViewportEntry& checkViewport(lua_State* state, int index) {
	const lua_Integer id = luaL_checkinteger(state, index);
	const auto found = viewports.find(id);
	luaL_argcheck(state, found != viewports.end(), index, "unknown D3D11 viewport id");
	return found->second;
}

int raiseWindow(lua_State* state) {
	const auto rawHandle = static_cast<std::uintptr_t>(luaL_checkinteger(state, 1));
	const HWND window = reinterpret_cast<HWND>(rawHandle);
	luaL_argcheck(state, window != nullptr && IsWindow(window), 1,
		"expected a valid native Windows handle");
	const BOOL raised = SetWindowPos(window, HWND_TOP, 0, 0, 0, 0,
		SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
	lua_pushboolean(state, raised != FALSE);
	return 1;
}

int lowerViewport(lua_State* state) {
	auto& viewport = checkViewport(state, 1);
	const BOOL lowered = SetWindowPos(viewport.viewport->windowHandle(), HWND_BOTTOM,
		0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
	lua_pushboolean(state, lowered != FALSE);
	return 1;
}

int openModelFile(lua_State* state) {
	std::vector<wchar_t> path(32768, L'\0');
	OPENFILENAMEW dialog{};
	dialog.lStructSize = sizeof(dialog);
	dialog.hwndOwner = GetActiveWindow();
	dialog.lpstrFilter = L"GLB model (*.glb)\0*.glb\0All files (*.*)\0*.*\0\0";
	dialog.lpstrFile = path.data();
	dialog.nMaxFile = static_cast<DWORD>(path.size());
	dialog.lpstrTitle = L"Load voxel model";
	dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
	if (!GetOpenFileNameW(&dialog)) {
		const DWORD error = CommDlgExtendedError();
		if (error == 0) {
			lua_pushnil(state);
			return 1;
		}
		return luaL_error(state, "Model file dialog failed (common-dialog error 0x%08lx)",
			static_cast<unsigned long>(error));
	}
	const int utf8Length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
		path.data(), -1, nullptr, 0, nullptr, nullptr);
	if (utf8Length <= 1) return luaL_error(state, "Could not convert selected model path to UTF-8");
	std::string utf8(static_cast<std::size_t>(utf8Length), '\0');
	const int converted = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
		path.data(), -1, utf8.data(), utf8Length, nullptr, nullptr);
	if (converted != utf8Length) return luaL_error(state, "Could not convert selected model path to UTF-8");
	utf8.resize(static_cast<std::size_t>(utf8Length - 1));
	lua_pushlstring(state, utf8.data(), utf8.size());
	return 1;
}

int resizeViewport(lua_State* state) {
	auto& viewport = checkViewport(state, 1);
	std::string error;
	const bool resized = viewport.viewport->resize(
		static_cast<int>(luaL_checkinteger(state, 2)),
		static_cast<int>(luaL_checkinteger(state, 3)), error);
	// A resize failure is recoverable: the renderer keeps its previous targets
	// (or skips rendering until the next layout pass) instead of terminating the
	// host application.
	lua_pushboolean(state, resized);
	if (resized) {
		lua_pushnil(state);
	} else {
		lua_pushlstring(state, error.data(), error.size());
	}
	return 2;
}

bool isApplicationForeground(HWND window) {
	const HWND root = GetAncestor(window, GA_ROOT);
	return root != nullptr && GetForegroundWindow() == root;
}

bool isPointerOverViewport(HWND window, POINT& clientPointer) {
	POINT screenPointer{};
	if (!GetCursorPos(&screenPointer)) return false;
	clientPointer = screenPointer;
	if (!ScreenToClient(window, &clientPointer)) return false;
	RECT client{};
	if (!GetClientRect(window, &client)) return false;
	return PtInRect(&client, clientPointer) != FALSE;
}

void clipCursorToWindow(HWND window) {
	RECT client{};
	if (!GetClientRect(window, &client)) return;
	POINT topLeft{client.left, client.top};
	POINT bottomRight{client.right, client.bottom};
	if (ClientToScreen(window, &topLeft) && ClientToScreen(window, &bottomRight)) {
		const RECT screen{topLeft.x, topLeft.y, bottomRight.x, bottomRight.y};
		ClipCursor(&screen);
	}
}

void centerCursorInWindow(HWND window) {
	RECT client{};
	if (!GetClientRect(window, &client)) return;
	POINT center{(client.right - client.left) / 2, (client.bottom - client.top) / 2};
	if (ClientToScreen(window, &center)) SetCursorPos(center.x, center.y);
}

bool beginMouseLook(ViewportEntry& viewport, HWND window) {
	SetCapture(window);
	viewport.mouseLook = true;
	viewport.navigationActive = true;
	clipCursorToWindow(window);
	SetCursor(nullptr);
	centerCursorInWindow(window);
	return GetCapture() == window;
}

void releaseMouseLook(ViewportEntry& viewport) {
	const HWND window = viewport.viewport->windowHandle();
	const bool ownsCapture = GetCapture() == window;
	if (ownsCapture) ReleaseCapture();
	if (viewport.mouseLook || ownsCapture) {
		ClipCursor(nullptr);
		SetCursor(LoadCursorW(nullptr, IDC_ARROW));
	}
	viewport.mouseLook = false;
}

int destroyViewport(lua_State* state) {
	const lua_Integer id = luaL_checkinteger(state, 1);
	const auto found = viewports.find(id);
	if (found != viewports.end()) {
		releaseMouseLook(found->second);
		viewports.erase(found);
	}
	return 0;
}

int viewportInput(lua_State* state) {
	auto& viewport = checkViewport(state, 1);
	const bool navigationEnabled = lua_isnoneornil(state, 2)
		? true : lua_toboolean(state, 2) != 0;
	const HWND window = viewport.viewport->windowHandle();

	const bool rightButtonDown = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
	const bool leftButtonDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
	const bool keyForward = (GetAsyncKeyState('W') & 0x8000) != 0;
	const bool keyBackward = (GetAsyncKeyState('S') & 0x8000) != 0;
	const bool keyLeft = (GetAsyncKeyState('A') & 0x8000) != 0;
	const bool keyRight = (GetAsyncKeyState('D') & 0x8000) != 0;
	const bool keyUp = (GetAsyncKeyState('E') & 0x8000) != 0;
	const bool keyDown = (GetAsyncKeyState('Q') & 0x8000) != 0;
	const bool keyFast = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;

	const bool foreground = isApplicationForeground(window);
	POINT clientPointer{};
	const bool pointerOverViewport = isPointerOverViewport(window, clientPointer);
	bool startedMouseLook = false;

	if (!navigationEnabled) {
		releaseMouseLook(viewport);
		viewport.navigationActive = false;
	} else if (!viewport.mouseLook) {
		if (rightButtonDown && foreground && pointerOverViewport) {
			startedMouseLook = beginMouseLook(viewport, window);
		}
	} else if (!rightButtonDown || !foreground) {
		releaseMouseLook(viewport);
	} else {
		if (GetCapture() != window) SetCapture(window);
		clipCursorToWindow(window);
		SetCursor(nullptr);
	}

	RECT client{};
	GetClientRect(window, &client);
	long mouseX = 0;
	long mouseY = 0;
	if (viewport.mouseLook) {
		const POINT center{(client.right - client.left) / 2,
			(client.bottom - client.top) / 2};
		POINT screenCenter = center;
		POINT cursor{};
		if (ClientToScreen(window, &screenCenter)) {
			if (startedMouseLook) {
				SetCursorPos(screenCenter.x, screenCenter.y);
			} else if (GetCursorPos(&cursor) && ScreenToClient(window, &cursor)) {
				mouseX = cursor.x - center.x;
				mouseY = cursor.y - center.y;
				SetCursorPos(screenCenter.x, screenCenter.y);
			}
		}
	}

	const bool navigationKeyDown = keyForward || keyBackward || keyLeft || keyRight
		|| keyUp || keyDown || keyFast;
	if (!navigationEnabled) {
		viewport.navigationActive = false;
	} else if (foreground && (pointerOverViewport || viewport.mouseLook)) {
		for (auto& other : viewports) {
			if (&other.second != &viewport) other.second.navigationActive = false;
		}
		viewport.navigationActive = true;
	} else if (!navigationKeyDown) {
		viewport.navigationActive = false;
	}
	const bool keyboardActive = navigationEnabled && foreground
		&& IsWindowVisible(window) && viewport.navigationActive;

	const bool collectingSelection = leftButtonDown && !viewport.mouseLook
		&& GetCapture() != window && pointerOverViewport;

	lua_createtable(state, 0, 17);
	lua_pushboolean(state, keyboardActive); lua_setfield(state, -2, "active");
	lua_pushboolean(state, keyboardActive && keyForward); lua_setfield(state, -2, "forward");
	lua_pushboolean(state, keyboardActive && keyBackward); lua_setfield(state, -2, "backward");
	lua_pushboolean(state, keyboardActive && keyLeft); lua_setfield(state, -2, "left");
	lua_pushboolean(state, keyboardActive && keyRight); lua_setfield(state, -2, "right");
	lua_pushboolean(state, keyboardActive && keyUp); lua_setfield(state, -2, "up");
	lua_pushboolean(state, keyboardActive && keyDown); lua_setfield(state, -2, "down");
	lua_pushboolean(state, keyboardActive && keyFast); lua_setfield(state, -2, "fast");
	lua_pushboolean(state, viewport.mouseLook); lua_setfield(state, -2, "looking");
	lua_pushboolean(state, rightButtonDown); lua_setfield(state, -2, "rightDown");
	lua_pushinteger(state, mouseX); lua_setfield(state, -2, "mouseX");
	lua_pushinteger(state, mouseY); lua_setfield(state, -2, "mouseY");
	lua_pushboolean(state, collectingSelection); lua_setfield(state, -2, "leftDown");
	lua_pushinteger(state, clientPointer.x); lua_setfield(state, -2, "pointerX");
	lua_pushinteger(state, clientPointer.y); lua_setfield(state, -2, "pointerY");
	lua_pushinteger(state, client.right - client.left); lua_setfield(state, -2, "width");
	lua_pushinteger(state, client.bottom - client.top); lua_setfield(state, -2, "height");
	return 1;
}

int setLightingSettings(lua_State* state) {
	auto& viewport = checkViewport(state, 1);
	if (!lua_istable(state, 2)) {
		return luaL_error(state, "Lighting settings must be a table");
	}
	viewport.viewport->setLightingSettings(readLightingSettings(state, 2));
	lua_pushboolean(state, 1);
	return 1;
}

int renderViewport(lua_State* state) {
	auto& viewport = checkViewport(state, 1);
	auto* world = checkWorld(state, 2);
	const auto camera = readCamera(state, 3);
	const auto light = readLight(state, 4);
	const float voxelScale = static_cast<float>(luaL_optnumber(state, 5, 0.4));
	const lua_Integer rebuildBudget = luaL_optinteger(state, 6, 2);
	luaL_argcheck(state, rebuildBudget >= 0, 6, "mesh rebuild budget must be non-negative");
	const bool wireframe = lua_toboolean(state, 7) != 0;
	const lua_Integer antiAliasingSamples = luaL_optinteger(state, 8, 1);
	luaL_argcheck(state, antiAliasingSamples >= 1, 8, "anti-aliasing sample count must be at least 1");
	double framesPerSecond = 0.0;
	double frameTimeMilliseconds = 0.0;
	std::string error;
	if (!viewport.viewport->render(world->value, camera, light, voxelScale,
		static_cast<std::size_t>(rebuildBudget), wireframe, static_cast<int>(antiAliasingSamples),
		framesPerSecond, frameTimeMilliseconds, error)) {
		return luaL_error(state, "%s", error.c_str());
	}
	lua_pushnumber(state, framesPerSecond);
	lua_pushnumber(state, frameTimeMilliseconds);
	return 2;
}

int getRendererStats(lua_State* state) {
	auto& viewport = checkViewport(state, 1);
	const RendererLibrary::RenderStats stats = viewport.viewport->renderStats();
	lua_createtable(state, 0, 19);
	const auto setNumber = [&](const char* name, double value) {
		lua_pushnumber(state, value);
		lua_setfield(state, -2, name);
	};
	const auto setInteger = [&](const char* name, std::uint64_t value) {
		lua_pushinteger(state, static_cast<lua_Integer>(value));
		lua_setfield(state, -2, name);
	};
	setInteger("frame", stats.frame);
	setNumber("cpuMeshRebuildMs", stats.cpuMeshRebuildMs);
	setNumber("cpuSubmitMs", stats.cpuSubmitMs);
	setNumber("cpuPresentMs", stats.cpuPresentMs);
	setNumber("cpuTotalMs", stats.cpuTotalMs);
	setNumber("gpuMs", stats.gpuMs);
	setNumber("gpuMsSmoothed", stats.gpuMsSmoothed);
	lua_pushboolean(state, stats.gpuTimingAvailable);
	lua_setfield(state, -2, "gpuTimingAvailable");
	setInteger("meshRebuilds", stats.meshRebuilds);
	setInteger("chunksIterated", stats.chunksIterated);
	setInteger("chunksDrawn", stats.chunksDrawn);
	setInteger("batchesDrawn", stats.batchesDrawn);
	setInteger("indicesDrawn", stats.indicesDrawn);
	setInteger("bufferUploads", stats.bufferUploads);
	setInteger("gpuBatchCount", stats.gpuBatchCount);
	setInteger("gpuBufferBytes", stats.gpuBufferBytes);
	setInteger("msaaSamples", static_cast<std::uint64_t>(stats.msaaSamples));
	lua_pushboolean(state, stats.lightingActive);
	lua_setfield(state, -2, "lightingActive");
	lua_pushboolean(state, stats.raySceneReady);
	lua_setfield(state, -2, "raySceneReady");
	setInteger("raySceneBytes", stats.raySceneBytes);
	setInteger("raySceneVoxels", stats.raySceneVoxels);
	setInteger("opticalLod", static_cast<std::uint64_t>(stats.opticalLod));
	setInteger("averageSamplesPerPixel",
		static_cast<std::uint64_t>(stats.averageSamplesPerPixel));
	setNumber("lightingBudgetScale", stats.lightingBudgetScale);
	setInteger("lightingDebugMode", static_cast<std::uint64_t>(stats.lightingDebugMode));
	return 1;
}

int compileShaders(lua_State* state) {
	auto& viewport = checkViewport(state, 1);
	std::string error;
	if (!viewport.viewport->compileProjectShaders(error)) {
		return luaL_error(state, "D3D11 shader compilation failed: %s", error.c_str());
	}
	viewport.viewport->setShaderMessage(
		"D3D11 project shaders and viewport renderer compiled successfully.");
	lua_pushboolean(state, true);
	return 1;
}

int takeShaderMessage(lua_State* state) {
	auto& viewport = checkViewport(state, 1);
	const std::string message = viewport.viewport->takeShaderMessage();
	if (message.empty()) {
		lua_pushnil(state);
	} else {
		lua_pushlstring(state, message.data(), message.size());
	}
	return 1;
}

const luaL_Reg worldMethods[] = {
	{"setBlock", setBlock},
	{"getBlock", getBlock},
	{"rebuildDirtyMeshes", rebuildDirtyMeshes},
	{"getChunkCount", getChunkCount},
	{"getMeshStats", getMeshStats},
	{"castRay", castRay},
	{"selectScreenRect", selectScreenRect},
	{nullptr, nullptr}
};

const luaL_Reg moduleFunctions[] = {
	{"createWorld", createWorld},
	{"raiseWindow", raiseWindow},
	{"lowerViewport", lowerViewport},
	{"openModelFile", openModelFile},
	{"createViewport", createViewport},
	{"resizeViewport", resizeViewport},
	{"destroyViewport", destroyViewport},
	{"viewportInput", viewportInput},
	{"setLightingSettings", setLightingSettings},
	{"renderViewport", renderViewport},
	{"getRendererStats", getRendererStats},
	{"compileShaders", compileShaders},
	{"takeShaderMessage", takeShaderMessage},
	{nullptr, nullptr}
};

}

extern "C" __declspec(dllexport) int luaopen_NativeD3D11(lua_State* state) {
	luaL_newmetatable(state, WorldMetatable);
	lua_pushcfunction(state, collectWorld);
	lua_setfield(state, -2, "__gc");
	lua_pushvalue(state, -1);
	lua_setfield(state, -2, "__index");
	luaL_setfuncs(state, worldMethods, 0);
	lua_pop(state, 1);
	luaL_newlib(state, moduleFunctions);
	return 1;
}

extern "C" __declspec(dllexport) int luaopen_RendererLibrary_NativeD3D11(lua_State* state) {
	return luaopen_NativeD3D11(state);
}

extern "C" __declspec(dllexport) long long RendererLibrary_WindowHandleValue(HWND window) {
	return static_cast<long long>(reinterpret_cast<std::uintptr_t>(window));
}

