#include "D3D11Renderer.h"

#include <lua.hpp>
#include <Windows.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

namespace {

constexpr const char* WorldMetatable = "RendererLibrary.VoxelWorld";

struct LuaWorld {
	RendererLibrary::VoxelWorld value;
};

struct ViewportEntry {
	std::unique_ptr<RendererLibrary::D3D11Viewport> viewport;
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
			result[component] = checkVectorComponent(state, -1, component + 1);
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

int resizeViewport(lua_State* state) {
	auto& viewport = checkViewport(state, 1);
	std::string error;
	if (!viewport.viewport->resize(static_cast<int>(luaL_checkinteger(state, 2)),
		static_cast<int>(luaL_checkinteger(state, 3)), error)) {
		return luaL_error(state, "%s", error.c_str());
	}
	return 0;
}

int destroyViewport(lua_State* state) {
	const lua_Integer id = luaL_checkinteger(state, 1);
	viewports.erase(id);
	return 0;
}

int renderViewport(lua_State* state) {
	auto& viewport = checkViewport(state, 1);
	auto* world = checkWorld(state, 2);
	const auto camera = readCamera(state, 3);
	std::string error;
	if (!viewport.viewport->render(world->value, camera, error)) {
		return luaL_error(state, "%s", error.c_str());
	}
	return 0;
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
	{nullptr, nullptr}
};

const luaL_Reg moduleFunctions[] = {
	{"createWorld", createWorld},
	{"createViewport", createViewport},
	{"resizeViewport", resizeViewport},
	{"destroyViewport", destroyViewport},
	{"renderViewport", renderViewport},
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
