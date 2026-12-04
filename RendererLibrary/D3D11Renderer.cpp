#include "D3D11Renderer.h"

#include <DirectXMath.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <dxgi1_3.h>
#include <dxgidebug.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <mutex>
#include <sstream>
#include <string>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace RendererLibrary {
namespace {

using Microsoft::WRL::ComPtr;
using namespace DirectX;

struct GpuKey {
	ChunkKey chunk;
	int lod{};
	std::uint16_t material{};

	bool operator==(const GpuKey& other) const noexcept {
		return chunk == other.chunk && lod == other.lod && material == other.material;
	}
};

struct GpuKeyHash {
	std::size_t operator()(const GpuKey& key) const noexcept {
		const auto base = ChunkKeyHash{}(key.chunk);
		return base ^ (static_cast<std::size_t>(key.lod) << 5)
			^ (static_cast<std::size_t>(key.material) << 11);
	}
};

struct GpuBatch {
	ComPtr<ID3D11Buffer> vertices;
	ComPtr<ID3D11Buffer> indices;
	std::uint64_t revision{};
	std::uint64_t lastUsedFrame{};
	std::uint64_t bytes{};
	UINT indexCount{};
};

// One in-flight GPU timing measurement. Results are polled on later frames so the
// CPU never waits for the GPU.
struct GpuTimerSlot {
	ComPtr<ID3D11Query> disjoint;
	ComPtr<ID3D11Query> begin;
	ComPtr<ID3D11Query> end;
	bool pending{};
};
constexpr std::size_t GpuTimerSlotCount = 4;

bool createGpuTimerSlots(ID3D11Device* device, std::array<GpuTimerSlot, GpuTimerSlotCount>& slots) {
	D3D11_QUERY_DESC disjointDesc{};
	disjointDesc.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
	D3D11_QUERY_DESC timestampDesc{};
	timestampDesc.Query = D3D11_QUERY_TIMESTAMP;
	for (auto& slot : slots) {
		if (FAILED(device->CreateQuery(&disjointDesc, &slot.disjoint))
			|| FAILED(device->CreateQuery(&timestampDesc, &slot.begin))
			|| FAILED(device->CreateQuery(&timestampDesc, &slot.end))) {
			return false;
		}
	}
	return true;
}

struct alignas(16) ViewConstants {
	XMFLOAT4X4 worldViewProjection;
	XMFLOAT4X4 world;
	XMFLOAT4 materialColor;
	XMFLOAT4 lightPositionIntensity;
	XMFLOAT4 lightColor;
	XMFLOAT4 viewportParams;
};

// Mirrors the LightingConstants cbuffer in RayTraceLighting.hlsl (register b1).
struct alignas(16) LightingConstants {
	XMFLOAT4X4 inverseViewProjection;
	XMFLOAT4 cameraPosition;
	XMFLOAT4 cameraForward;
	XMFLOAT4 cameraRight;
	XMFLOAT4 cameraUp;
	XMFLOAT4 sceneLightPosition;
	XMFLOAT4 sceneLightColor;
	XMFLOAT4 sceneOrigin;
	XMFLOAT4 sceneSize;
	XMFLOAT4 dplrWeights;
	XMFLOAT4 dplrParams;
	XMFLOAT4 spacetimeParams;
	XMFLOAT4 temporalParams;
	XMFLOAT4 opticalParams;
	XMFLOAT4 targetParams;
	XMFLOAT4 spectralScale;
	XMFLOAT4 lodParams;
	XMFLOAT4 integrationParams;
};

constexpr int LightingTileSize = 16;
constexpr int RaySceneMaxDimension = 192;

// D3D11 guarantees support up to 16384 texels per dimension.
constexpr int MaxViewportDimension = 16384;

std::string hresultText(HRESULT result) {
	char* buffer = nullptr;
	const DWORD length = FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER
		| FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
		static_cast<DWORD>(result), 0, reinterpret_cast<char*>(&buffer), 0, nullptr);
	std::string text;
	if (length != 0 && buffer != nullptr) {
		text.assign(buffer, length);
		while (!text.empty() && (text.back() == '\r' || text.back() == '\n'
			|| text.back() == ' ' || text.back() == '\t')) {
			text.pop_back();
		}
	}
	if (buffer != nullptr) LocalFree(buffer);
	return text;
}

std::string hresultMessage(const char* operation, HRESULT result) {
	std::ostringstream stream;
	stream << operation << " failed (HRESULT 0x" << std::hex
		<< static_cast<unsigned long>(result) << ")";
	const std::string text = hresultText(result);
	if (!text.empty()) stream << ": " << text;
	return stream.str();
}

void debugLog(const std::string& message) {
	const std::string line = "[D3D11] " + message + "\n";
	OutputDebugStringA(line.c_str());
}

// Workers only produce bytecode. Device resources and viewport state stay on
// the UI thread, and destroying a viewport never waits for a compiler worker.
struct LightingCompileJob {
	std::filesystem::path path;
	std::filesystem::file_time_type modified;
	std::array<ComPtr<ID3DBlob>, 6> bytecode;
	std::string error;
	std::atomic<bool> ready{false};
};

struct LightingCompileWork {
	std::shared_ptr<LightingCompileJob> job;
	HMODULE module{};
};

DWORD WINAPI compileLightingWorker(void* argument) {
	HMODULE module = nullptr;
	{
		std::unique_ptr<LightingCompileWork> work(static_cast<LightingCompileWork*>(argument));
		module = work->module;
		auto& job = *work->job;
		try {
			constexpr const char* entries[] = {"GBufferVS", "GBufferPS", "FullscreenVS",
				"CompositePS", "BuildImportance", "TraceLighting"};
			constexpr const char* targets[] = {"vs_5_0", "ps_5_0", "vs_5_0",
				"ps_5_0", "cs_5_0", "cs_5_0"};
			UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#ifdef _DEBUG
			flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#else
			flags |= D3DCOMPILE_OPTIMIZATION_LEVEL3;
#endif
			for (std::size_t index = 0; index < job.bytecode.size(); ++index) {
				ComPtr<ID3DBlob> diagnostics;
				const HRESULT result = D3DCompileFromFile(job.path.c_str(), nullptr,
					D3D_COMPILE_STANDARD_FILE_INCLUDE, entries[index], targets[index],
					flags, 0, &job.bytecode[index], &diagnostics);
				if (FAILED(result)) {
					job.error = diagnostics
						? static_cast<const char*>(diagnostics->GetBufferPointer())
						: hresultMessage("Compile ray-tracing shader", result);
					break;
				}
			}
		} catch (const std::exception& exception) {
			job.error = exception.what();
		} catch (...) {
			job.error = "Unexpected lighting shader compiler failure";
		}
		job.ready.store(true, std::memory_order_release);
	} // Release all C++ objects before potentially unloading this DLL.
	FreeLibraryAndExitThread(module, 0);
}

std::shared_ptr<LightingCompileJob> requestLightingCompilation(
	const std::filesystem::path& path) {
	static std::mutex cacheMutex;
	static std::unordered_map<std::wstring, std::shared_ptr<LightingCompileJob>> cache;
	std::lock_guard<std::mutex> lock(cacheMutex);
	const auto normalized = std::filesystem::absolute(path).lexically_normal();
	std::error_code fileError;
	const auto modified = std::filesystem::last_write_time(normalized, fileError);
	auto& cached = cache[normalized.wstring()];
	if (!fileError && cached && cached->modified == modified) return cached;
	auto job = std::make_shared<LightingCompileJob>();
	job->path = normalized;
	job->modified = modified;
	if (fileError) {
		job->error = "Could not read RayTraceLighting.hlsl: " + fileError.message();
		job->ready.store(true, std::memory_order_release);
		return job;
	}
	auto work = std::make_unique<LightingCompileWork>();
	work->job = job;
	// Hold a real module reference until the worker has exited, including when
	// Lua unloads the renderer while compilation is still in progress.
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
		reinterpret_cast<LPCWSTR>(&compileLightingWorker), &work->module)) {
		job->error = "Could not retain the shader compiler module";
		job->ready.store(true, std::memory_order_release);
		return job;
	}
	HANDLE thread = CreateThread(nullptr, 0, compileLightingWorker, work.get(), 0, nullptr);
	if (!thread) {
		FreeLibrary(work->module);
		job->error = "Could not start the lighting shader compiler";
		job->ready.store(true, std::memory_order_release);
		return job;
	}
	work.release();
	CloseHandle(thread);
	cached = job;
	return job;
}

bool isViewportMinimized(HWND window) {
	const HWND root = GetAncestor(window, GA_ROOT);
	return root != nullptr && IsIconic(root) != FALSE;
}

void logDxgiInfoQueue(const char* context) {
	ComPtr<IDXGIInfoQueue> infoQueue;
	if (FAILED(DXGIGetDebugInterface1(0, IID_PPV_ARGS(&infoQueue)))) return;
	// DXGI_DEBUG_ALL without pulling in dxguid.lib.
	static const GUID allMessages = {0xe48ae283, 0xda80, 0x490b,
		{0x87, 0xe6, 0x43, 0xe9, 0xa9, 0xcf, 0xda, 0x08}};
	const UINT64 count = infoQueue->GetNumStoredMessages(allMessages);
	for (UINT64 index = 0; index < count; ++index) {
		SIZE_T length = 0;
		if (FAILED(infoQueue->GetMessage(allMessages, index, nullptr, &length))) continue;
		std::vector<char> storage(length);
		auto* message = reinterpret_cast<DXGI_INFO_QUEUE_MESSAGE*>(storage.data());
		if (FAILED(infoQueue->GetMessage(allMessages, index, message, &length))) continue;
		std::string text(context);
		text += ": ";
		if (message->pDescription != nullptr && message->DescriptionByteLength > 0) {
			std::size_t descriptionLength = static_cast<std::size_t>(
				message->DescriptionByteLength);
			if (descriptionLength > 0 && message->pDescription[descriptionLength - 1] == '\0') {
				--descriptionLength;
			}
			text.append(message->pDescription, descriptionLength);
		}
		debugLog(text);
	}
	infoQueue->ClearStoredMessages(allMessages);
}

LRESULT CALLBACK viewportWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);

HMODULE viewportModule() {
	HMODULE module = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
		| GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		reinterpret_cast<LPCWSTR>(&viewportWindowProc), &module);
	return module;
}

LRESULT CALLBACK viewportWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
	auto* viewport = reinterpret_cast<D3D11Viewport*>(GetWindowLongPtrW(window, GWLP_USERDATA));
	if (message == WM_ERASEBKGND) {
		return 1;
	} else if (message == WM_PAINT) {
		PAINTSTRUCT paint{};
		BeginPaint(window, &paint);
		EndPaint(window, &paint);
		return 0;
	} else if (message == WM_NCCREATE) {
		const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
		SetWindowLongPtrW(window, GWLP_USERDATA,
			reinterpret_cast<LONG_PTR>(create->lpCreateParams));
	} else if (message == WM_RBUTTONUP && GetCapture() == window) {
		ClipCursor(nullptr);
		ReleaseCapture();
		SetCursor(LoadCursorW(nullptr, IDC_ARROW));
	} else if (message == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT) {
		// Always own the cursor over the viewport. If this is left to DefWindowProc the
		// cursor is resolved through the parent chain, and a parent class without a
		// cursor keeps whatever was set last (for example the startup "busy" cursor)
		// until mouse-look happens to reset it. Hidden only while mouse-looking.
		const bool mouseLooking = GetCapture() == window
			&& (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
		SetCursor(mouseLooking ? nullptr : LoadCursorW(nullptr, IDC_ARROW));
		return TRUE;
	} else if (message == WM_CAPTURECHANGED && (GetAsyncKeyState(VK_RBUTTON) & 0x8000) == 0) {
		ClipCursor(nullptr);
		SetCursor(LoadCursorW(nullptr, IDC_ARROW));
	} else if (message == WM_SIZE && viewport != nullptr) {
		std::string error;
		viewport->handleResize(LOWORD(lParam), HIWORD(lParam), error);
		if (!error.empty()) {
			const std::string messageText = "[D3D11] " + error + "\n";
			OutputDebugStringA(messageText.c_str());
		}
	} else if (message == WM_NCDESTROY) {
		SetWindowLongPtrW(window, GWLP_USERDATA, 0);
	}
	return DefWindowProcW(window, message, wParam, lParam);
}

bool registerViewportClass(std::string& error) {
	static std::once_flag once;
	static bool registered = false;
	static std::string registrationError;
	std::call_once(once, [] {
		WNDCLASSEXW windowClass{};
		windowClass.cbSize = sizeof(windowClass);
		windowClass.lpfnWndProc = viewportWindowProc;
		windowClass.hInstance = viewportModule();
		windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
		windowClass.lpszClassName = L"LuaRendererLibraryD3D11Viewport";
		registered = RegisterClassExW(&windowClass) != 0;
		if (!registered) {
			const DWORD code = GetLastError();
			if (code == ERROR_CLASS_ALREADY_EXISTS) {
				registered = true;
			} else {
				registrationError = "Could not register the D3D11 viewport window class";
			}
		}
	});
	if (!registered) {
		error = registrationError;
	}
	return registered;
}

std::array<float, 4> materialColor(std::uint16_t) {
	return {0.8f, 0.8f, 0.8f, 1.0f};
}

// Largest power-of-two sample count <= requested that the device supports for both
// the color and depth formats used by the viewport. 1 means no multisampling.
int supportedSampleCount(ID3D11Device* device, int requested) {
	int count = std::clamp(requested, 1, 8);
	while ((count & (count - 1)) != 0) count &= count - 1;
	for (; count > 1; count >>= 1) {
		UINT colorLevels = 0;
		UINT depthLevels = 0;
		if (SUCCEEDED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM,
				static_cast<UINT>(count), &colorLevels)) && colorLevels > 0
			&& SUCCEEDED(device->CheckMultisampleQualityLevels(DXGI_FORMAT_D24_UNORM_S8_UINT,
				static_cast<UINT>(count), &depthLevels)) && depthLevels > 0) {
			break;
		}
	}
	return count;
}

int selectLod(const ChunkKey& key, const CameraState& camera, float voxelScale) {
	const float centerX = static_cast<float>(key.x * ChunkSize + ChunkSize / 2) * voxelScale;
	const float centerY = static_cast<float>(key.y * ChunkSize + ChunkSize / 2) * voxelScale;
	const float centerZ = static_cast<float>(key.z * ChunkSize + ChunkSize / 2) * voxelScale;
	const float dx = centerX - camera.position[0];
	const float dy = centerY - camera.position[1];
	const float dz = centerZ - camera.position[2];
	const float distanceSquared = dx * dx + dy * dy + dz * dz;
	if (distanceSquared > 76.8f * 76.8f) return 3;
	if (distanceSquared > 38.4f * 38.4f) return 2;
	if (distanceSquared > 19.2f * 19.2f) return 1;
	return 0;
}

}

struct D3D11Viewport::Impl {
	HWND parent{};
	HWND window{};
	int width{};
	int height{};
	std::wstring shaderPath;
	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> context;
	ComPtr<IDXGISwapChain> swapChain;
	ComPtr<ID3D11RenderTargetView> renderTarget;
	ComPtr<ID3D11Texture2D> depthTexture;
	ComPtr<ID3D11DepthStencilView> depthView;
	ComPtr<ID3D11Texture2D> backBuffer;
	ComPtr<ID3D11Texture2D> msaaColorTexture;
	ComPtr<ID3D11Texture2D> msaaDepthTexture;
	ComPtr<ID3D11RenderTargetView> msaaRenderTarget;
	ComPtr<ID3D11DepthStencilView> msaaDepthView;
	int msaaSampleCount = 1;   // effective sample count; 0 = targets must be rebuilt
	int msaaRequested = 1;     // last count requested by the caller
	std::uint64_t frameCounter{};
	std::array<GpuTimerSlot, GpuTimerSlotCount> gpuTimers;
	std::size_t gpuTimerNext{};
	bool gpuTimersAvailable{};
	std::uint64_t gpuBufferBytes{};
	RenderStats stats;
	ComPtr<ID3D11VertexShader> vertexShader;
	ComPtr<ID3D11PixelShader> pixelShader;
	ComPtr<ID3D11InputLayout> inputLayout;
	ComPtr<ID3D11Buffer> constants;
	ComPtr<ID3D11RasterizerState> rasterizer;
	ComPtr<ID3D11DepthStencilState> depthStencil;
	std::unordered_map<GpuKey, GpuBatch, GpuKeyHash> gpuMeshes;
	std::string shaderMessage;
	double smoothedFrameTimeMilliseconds{};
	bool spaceDown{};
	ComPtr<ID3D11RasterizerState> wireframeRasterizer;
	ComPtr<ID3D11GeometryShader> geometryShader;

	// --- Hybrid ray-traced lighting ---------------------------------------
	LightingSettings lighting;
	bool lightingShadersReady{};
	std::shared_ptr<LightingCompileJob> lightingCompilation;
	bool lightingHistoryValid{};
	float lightingBudgetScale{1.0f};
	std::uint64_t lightingFrameIndex{};
	int lightingTargetWidth{};
	int lightingTargetHeight{};

	ComPtr<ID3D11Texture2D> gbufferAlbedoTexture;
	ComPtr<ID3D11Texture2D> gbufferNormalDepthTexture;
	ComPtr<ID3D11Texture2D> gbufferDepthTexture;
	ComPtr<ID3D11RenderTargetView> gbufferAlbedoView;
	ComPtr<ID3D11RenderTargetView> gbufferNormalDepthView;
	ComPtr<ID3D11ShaderResourceView> gbufferAlbedoSrv;
	ComPtr<ID3D11ShaderResourceView> gbufferNormalDepthSrv;
	ComPtr<ID3D11DepthStencilView> gbufferDepthView;

	ComPtr<ID3D11Texture2D> lightingTextures[2];
	ComPtr<ID3D11ShaderResourceView> lightingSrvs[2];
	ComPtr<ID3D11UnorderedAccessView> lightingUavs[2];
	int lightingHistoryIndex{};

	ComPtr<ID3D11Texture2D> importanceTexture;
	ComPtr<ID3D11ShaderResourceView> importanceSrv;
	ComPtr<ID3D11UnorderedAccessView> importanceUav;
	int importanceWidth{};
	int importanceHeight{};

	ComPtr<ID3D11Texture3D> sceneTexture;
	ComPtr<ID3D11ShaderResourceView> sceneSrv;
	RayScene rayScene;
	std::uint64_t sceneRevision{std::numeric_limits<std::uint64_t>::max()};
	std::uint64_t worldIdentity{};
	float sceneGridScale{};

	ComPtr<ID3D11VertexShader> gbufferVertexShader;
	ComPtr<ID3D11PixelShader> gbufferPixelShader;
	ComPtr<ID3D11VertexShader> fullscreenVertexShader;
	ComPtr<ID3D11PixelShader> compositePixelShader;
	ComPtr<ID3D11ComputeShader> importanceComputeShader;
	ComPtr<ID3D11ComputeShader> traceComputeShader;
	ComPtr<ID3D11Buffer> lightingConstants;
	ComPtr<ID3D11SamplerState> linearSampler;

	std::array<float, 3> lastCameraPosition{};
	float lastCameraYaw{};
	float lastCameraPitch{};
	float lastCameraFov{};

	// Serializes rendering with swap-chain resizing. All calls originate on the
	// Lua/UI thread, but WM_SIZE is delivered synchronously from MoveWindow, so
	// the two paths can otherwise overlap.
	std::mutex mutex;
	bool initialized{};
	bool ignoreWmSize{};
	bool needsResize{};
	bool debugLayer{};
	int pendingWidth{};
	int pendingHeight{};
	std::chrono::steady_clock::time_point lastResizeAttempt{};
	UINT bufferCount{2};
	DXGI_FORMAT format{DXGI_FORMAT_R8G8B8A8_UNORM};
	UINT swapChainFlags{};

	~Impl() {
		if (window != nullptr && IsWindow(window)) {
			DestroyWindow(window);
		}
	}
};

D3D11Viewport::D3D11Viewport(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

std::unique_ptr<D3D11Viewport> D3D11Viewport::create(HWND parent, int width, int height,
	std::wstring shaderPath, std::string& error) {
	if (parent == nullptr || !IsWindow(parent)) {
		error = "The viewport parent is not a valid Windows control";
		return nullptr;
	}
	if (!registerViewportClass(error)) return nullptr;

	auto impl = std::make_unique<Impl>();
	impl->parent = parent;
	impl->width = std::max(width, 1);
	impl->height = std::max(height, 1);
	impl->shaderPath = std::move(shaderPath);
	impl->window = CreateWindowExW(0, L"LuaRendererLibraryD3D11Viewport", L"",
		WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
		0, 0, impl->width, impl->height, parent, nullptr, viewportModule(), nullptr);
	if (impl->window == nullptr) {
		error = "Could not create the child D3D11 viewport window";
		return nullptr;
	}

	DXGI_SWAP_CHAIN_DESC swapDesc{};
	swapDesc.BufferCount = 2;
	swapDesc.BufferDesc.Width = static_cast<UINT>(impl->width);
	swapDesc.BufferDesc.Height = static_cast<UINT>(impl->height);
	swapDesc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	swapDesc.BufferDesc.RefreshRate.Numerator = 0;
	swapDesc.BufferDesc.RefreshRate.Denominator = 0;
	swapDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	swapDesc.OutputWindow = impl->window;
	swapDesc.SampleDesc.Count = 1;
	swapDesc.Windowed = TRUE;
	swapDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;

	D3D_FEATURE_LEVEL featureLevel{};
	constexpr D3D_FEATURE_LEVEL featureLevels[] = {D3D_FEATURE_LEVEL_11_1,
		D3D_FEATURE_LEVEL_11_0};
	const auto createDeviceAndSwapChain = [&](DXGI_SWAP_CHAIN_DESC& description,
		UINT createFlags) {
		impl->swapChain.Reset();
		impl->device.Reset();
		impl->context.Reset();
		HRESULT result = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE,
			nullptr, createFlags, featureLevels,
			static_cast<UINT>(std::size(featureLevels)), D3D11_SDK_VERSION, &description,
			&impl->swapChain, &impl->device, &featureLevel, &impl->context);
		if (result == E_INVALIDARG) {
			impl->swapChain.Reset();
			impl->device.Reset();
			impl->context.Reset();
			result = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE,
				nullptr, createFlags, &featureLevels[1], 1,
				D3D11_SDK_VERSION, &description, &impl->swapChain, &impl->device,
				&featureLevel, &impl->context);
		}
		return result;
	};

	const UINT baseFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
	HRESULT result = createDeviceAndSwapChain(swapDesc,
		baseFlags | D3D11_CREATE_DEVICE_DEBUG);
	impl->debugLayer = SUCCEEDED(result);
	if (FAILED(result)) {
		// The debug layer is optional; retry without it when it is unavailable
		// or incompatible with the installed runtime.
		result = createDeviceAndSwapChain(swapDesc, baseFlags);
	}
	if (FAILED(result) && (result == E_INVALIDARG || result == DXGI_ERROR_UNSUPPORTED
		|| result == DXGI_ERROR_INVALID_CALL)) {
		// Flip-model swap chains require Windows 8+/WDDM 1.2; fall back to the
		// legacy blt model on older configurations.
		swapDesc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
		swapDesc.BufferDesc.RefreshRate.Numerator = 60;
		swapDesc.BufferDesc.RefreshRate.Denominator = 1;
		result = createDeviceAndSwapChain(swapDesc,
			impl->debugLayer ? baseFlags | D3D11_CREATE_DEVICE_DEBUG : baseFlags);
	}
	if (FAILED(result)) {
		error = hresultMessage("D3D11CreateDeviceAndSwapChain", result);
		debugLog(error);
		logDxgiInfoQueue("D3D11CreateDeviceAndSwapChain");
		return nullptr;
	}
	impl->bufferCount = swapDesc.BufferCount;
	impl->format = swapDesc.BufferDesc.Format;
	impl->swapChainFlags = swapDesc.Flags;
	{
		std::ostringstream message;
		message << "Created viewport window=0x" << std::hex
			<< reinterpret_cast<std::uintptr_t>(impl->window) << std::dec
			<< " size=" << impl->width << "x" << impl->height
			<< " buffers=" << impl->bufferCount
			<< " swapEffect=" << static_cast<int>(swapDesc.SwapEffect)
			<< " debugLayer=" << (impl->debugLayer ? "on" : "off");
		debugLog(message.str());
	}

	// Timestamp queries are optional: if they cannot be created the viewport still
	// renders and simply reports gpuTimingAvailable = false.
	impl->gpuTimersAvailable = createGpuTimerSlots(impl->device.Get(), impl->gpuTimers);
	if (!impl->gpuTimersAvailable) debugLog("GPU timestamp queries unavailable");

	auto viewport = std::unique_ptr<D3D11Viewport>(
		new D3D11Viewport(std::move(impl)));
	SetWindowLongPtrW(viewport->impl_->window, GWLP_USERDATA,
		reinterpret_cast<LONG_PTR>(viewport.get()));
	if (!viewport->compileShaders(error)
		|| !viewport->createTargets(viewport->impl_->width,
			viewport->impl_->height, error)) {
		return nullptr;
	}
	viewport->impl_->initialized = true;
	ShowWindow(viewport->impl_->window, SW_SHOW);
	return viewport;
}

D3D11Viewport::~D3D11Viewport() { destroy(); }

HWND D3D11Viewport::windowHandle() const noexcept {
	return impl_ ? impl_->window : nullptr;
}

bool D3D11Viewport::resize(int width, int height, std::string& error) {
	if (!impl_ || impl_->window == nullptr) {
		error = "The D3D11 viewport is not initialized";
		return false;
	}
	if (!IsWindow(impl_->window)) {
		error = "The D3D11 viewport window is no longer valid";
		debugLog(error);
		return false;
	}
	if (width <= 0 || height <= 0) {
		// Layout passes can briefly report zero-sized parents while a dock is
		// hidden or minimized. Keep the existing swap chain instead of asking
		// DXGI to resize to an invalid size.
		impl_->needsResize = true;
		debugLog("Deferred resize with invalid viewport dimensions");
		return true;
	}
	const int safeWidth = std::clamp(width, 1, MaxViewportDimension);
	const int safeHeight = std::clamp(height, 1, MaxViewportDimension);
	if (isViewportMinimized(impl_->window)
		|| !IsWindowVisible(impl_->window)) {
		impl_->pendingWidth = safeWidth;
		impl_->pendingHeight = safeHeight;
		impl_->needsResize = true;
		debugLog("Deferred resize while viewport is minimized or hidden");
		return true;
	}
	if (!impl_->needsResize && impl_->width == safeWidth
		&& impl_->height == safeHeight && impl_->renderTarget) {
		return true;
	}

	// MoveWindow delivers WM_SIZE synchronously. Ignore that nested notification
	// and perform exactly one buffer resize below; this coalesces the duplicate
	// resize events produced by the layout code and the window procedure.
	impl_->ignoreWmSize = true;
	const BOOL moved = MoveWindow(impl_->window, 0, 0, safeWidth, safeHeight, TRUE);
	impl_->ignoreWmSize = false;
	if (!moved) {
		error = "Could not resize the D3D11 viewport window";
		debugLog(error);
		return false;
	}
	return handleResize(safeWidth, safeHeight, error);
}

bool D3D11Viewport::releaseTargets() {
	if (!impl_) return false;
	// ResizeBuffers fails with DXGI_ERROR_INVALID_CALL (0x887A0001) while any
	// reference to a swap-chain back buffer is alive. The immediate context can
	// hold an indirect reference through a bound render target or shader
	// resource, and Impl::backBuffer is a direct cached reference.
	if (impl_->context) {
		impl_->context->OMSetRenderTargets(0, nullptr, nullptr);
		impl_->context->ClearState();
		impl_->context->Flush();
	}
	impl_->renderTarget.Reset();
	impl_->depthView.Reset();
	impl_->depthTexture.Reset();
	impl_->backBuffer.Reset();
	impl_->msaaRenderTarget.Reset();
	impl_->msaaDepthView.Reset();
	impl_->msaaColorTexture.Reset();
	impl_->msaaDepthTexture.Reset();
	// Hybrid lighting targets are size-dependent and must also be recreated.
	impl_->gbufferAlbedoTexture.Reset();
	impl_->gbufferNormalDepthTexture.Reset();
	impl_->gbufferDepthTexture.Reset();
	impl_->gbufferAlbedoView.Reset();
	impl_->gbufferNormalDepthView.Reset();
	impl_->gbufferAlbedoSrv.Reset();
	impl_->gbufferNormalDepthSrv.Reset();
	impl_->gbufferDepthView.Reset();
	for (int index = 0; index < 2; ++index) {
		impl_->lightingTextures[index].Reset();
		impl_->lightingSrvs[index].Reset();
		impl_->lightingUavs[index].Reset();
	}
	impl_->importanceTexture.Reset();
	impl_->importanceSrv.Reset();
	impl_->importanceUav.Reset();
	impl_->importanceWidth = 0;
	impl_->importanceHeight = 0;
	impl_->lightingTargetWidth = 0;
	impl_->lightingTargetHeight = 0;
	impl_->lightingHistoryValid = false;
	// Force the render path to recreate its multisample targets at the new size.
	impl_->msaaSampleCount = 0;
	debugLog("Released swap-chain render targets");
	return true;
}

bool D3D11Viewport::createTargets(int width, int height, std::string& error) {
	if (!impl_ || !impl_->swapChain || !impl_->device || !impl_->context) {
		error = "The D3D11 viewport is not initialized";
		return false;
	}
	ComPtr<ID3D11Texture2D> backBuffer;
	HRESULT result = impl_->swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
	if (FAILED(result)) {
		error = hresultMessage("IDXGISwapChain::GetBuffer", result);
		debugLog(error);
		logDxgiInfoQueue("GetBuffer");
		return false;
	}

	ComPtr<ID3D11RenderTargetView> renderTarget;
	result = impl_->device->CreateRenderTargetView(backBuffer.Get(), nullptr,
		&renderTarget);
	if (FAILED(result)) {
		error = hresultMessage("CreateRenderTargetView", result);
		debugLog(error);
		return false;
	}

	D3D11_TEXTURE2D_DESC depthDesc{};
	depthDesc.Width = static_cast<UINT>(width);
	depthDesc.Height = static_cast<UINT>(height);
	depthDesc.MipLevels = 1;
	depthDesc.ArraySize = 1;
	depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
	depthDesc.SampleDesc.Count = 1;
	depthDesc.Usage = D3D11_USAGE_DEFAULT;
	depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
	ComPtr<ID3D11Texture2D> depthTexture;
	result = impl_->device->CreateTexture2D(&depthDesc, nullptr, &depthTexture);
	if (FAILED(result)) {
		error = hresultMessage("CreateTexture2D(depth)", result);
		debugLog(error);
		return false;
	}
	ComPtr<ID3D11DepthStencilView> depthView;
	result = impl_->device->CreateDepthStencilView(depthTexture.Get(), nullptr,
		&depthView);
	if (FAILED(result)) {
		error = hresultMessage("CreateDepthStencilView", result);
		debugLog(error);
		return false;
	}

	impl_->backBuffer = backBuffer;
	impl_->renderTarget = renderTarget;
	impl_->depthTexture = depthTexture;
	impl_->depthView = depthView;

	D3D11_VIEWPORT viewport{};
	viewport.Width = static_cast<float>(width);
	viewport.Height = static_cast<float>(height);
	viewport.MinDepth = 0.0f;
	viewport.MaxDepth = 1.0f;
	impl_->context->RSSetViewports(1, &viewport);
	impl_->context->OMSetRenderTargets(1, impl_->renderTarget.GetAddressOf(),
		impl_->depthView.Get());
	return true;
}

bool D3D11Viewport::handleResize(int width, int height, std::string& error) {
	if (!impl_) return true;
	std::lock_guard<std::mutex> lock(impl_->mutex);
	if (impl_->ignoreWmSize) return true;
	if (!impl_->swapChain || !impl_->device || !impl_->context) {
		// Renderer initialization has not finished yet.
		return true;
	}
	if (width <= 0 || height <= 0) {
		impl_->needsResize = true;
		debugLog("Deferred resize with invalid viewport dimensions");
		return true;
	}
	if (impl_->window == nullptr || !IsWindow(impl_->window)) {
		error = "The D3D11 viewport window is no longer valid";
		debugLog(error);
		return false;
	}
	if (isViewportMinimized(impl_->window) || !IsWindowVisible(impl_->window)) {
		// Keep the target size and retry once the viewport is shown again.
		impl_->pendingWidth = width;
		impl_->pendingHeight = height;
		impl_->needsResize = true;
		debugLog("Deferred resize while viewport is minimized or hidden");
		return true;
	}

	const int maxDimension = MaxViewportDimension;
	const int safeWidth = std::clamp(width, 1, maxDimension);
	const int safeHeight = std::clamp(height, 1, maxDimension);
	if (impl_->width == safeWidth && impl_->height == safeHeight
		&& impl_->renderTarget) {
		// The deferred target matches the live swap chain; nothing to recreate.
		impl_->needsResize = false;
		impl_->pendingWidth = 0;
		impl_->pendingHeight = 0;
		return true;
	}

	const int previousWidth = impl_->width;
	const int previousHeight = impl_->height;
	{
		std::ostringstream message;
		message << "Resizing viewport " << previousWidth << "x" << previousHeight
			<< " -> " << safeWidth << "x" << safeHeight;
		debugLog(message.str());
	}

	// ResizeBuffers requires that every reference to the swap-chain buffers has
	// been released, including the cached back-buffer texture.
	releaseTargets();

	const UINT bufferCount = impl_->bufferCount > 0 ? impl_->bufferCount : 2;
	HRESULT result = impl_->swapChain->ResizeBuffers(bufferCount,
		static_cast<UINT>(safeWidth), static_cast<UINT>(safeHeight),
		impl_->format, impl_->swapChainFlags);
	if (FAILED(result)) {
		error = hresultMessage("IDXGISwapChain::ResizeBuffers", result);
		debugLog(error);
		logDxgiInfoQueue("ResizeBuffers");
		impl_->pendingWidth = safeWidth;
		impl_->pendingHeight = safeHeight;
		impl_->needsResize = true;

		// Try to restore the previous back buffer so a transient failure does
		// not leave the viewport permanently blank.
		if (previousWidth > 0 && previousHeight > 0) {
			std::string restoreError;
			if (createTargets(previousWidth, previousHeight, restoreError)) {
				debugLog("Restored previous render targets after resize failure");
			} else {
				debugLog("Could not restore render targets after resize failure: "
					+ restoreError);
			}
		}
		return false;
	}

	impl_->width = safeWidth;
	impl_->height = safeHeight;
	impl_->pendingWidth = 0;
	impl_->pendingHeight = 0;
	impl_->needsResize = false;
	if (!createTargets(safeWidth, safeHeight, error)) {
		impl_->needsResize = true;
		impl_->pendingWidth = safeWidth;
		impl_->pendingHeight = safeHeight;
		return false;
	}
	debugLog("Viewport resize complete");
	return true;
}

bool D3D11Viewport::compileLightingShaders(std::string& error) {
	const auto job = impl_->lightingCompilation;
	if (!job || !job->ready.load(std::memory_order_acquire)) return true;
	// Consume the result once, including failures; keep the last working shaders.
	impl_->lightingCompilation.reset();
	if (!job->error.empty()) {
		error = job->error;
		return false;
	}
	const auto& gbufferVsCode = job->bytecode[0];
	const auto& gbufferPsCode = job->bytecode[1];
	const auto& fullscreenVsCode = job->bytecode[2];
	const auto& compositePsCode = job->bytecode[3];
	const auto& importanceCsCode = job->bytecode[4];
	const auto& traceCsCode = job->bytecode[5];

	ComPtr<ID3D11VertexShader> gbufferVertexShader;
	ComPtr<ID3D11PixelShader> gbufferPixelShader;
	ComPtr<ID3D11VertexShader> fullscreenVertexShader;
	ComPtr<ID3D11PixelShader> compositePixelShader;
	ComPtr<ID3D11ComputeShader> importanceComputeShader;
	ComPtr<ID3D11ComputeShader> traceComputeShader;
	const auto createShader = [&](const ComPtr<ID3DBlob>& code,
		ComPtr<ID3D11VertexShader>& shader) {
		const HRESULT result = impl_->device->CreateVertexShader(code->GetBufferPointer(),
			code->GetBufferSize(), nullptr, &shader);
		if (FAILED(result)) error = hresultMessage("CreateVertexShader(lighting)", result);
		return SUCCEEDED(result);
	};
	const auto createShaderPs = [&](const ComPtr<ID3DBlob>& code,
		ComPtr<ID3D11PixelShader>& shader) {
		const HRESULT result = impl_->device->CreatePixelShader(code->GetBufferPointer(),
			code->GetBufferSize(), nullptr, &shader);
		if (FAILED(result)) error = hresultMessage("CreatePixelShader(lighting)", result);
		return SUCCEEDED(result);
	};
	const auto createShaderCs = [&](const ComPtr<ID3DBlob>& code,
		ComPtr<ID3D11ComputeShader>& shader) {
		const HRESULT result = impl_->device->CreateComputeShader(code->GetBufferPointer(),
			code->GetBufferSize(), nullptr, &shader);
		if (FAILED(result)) error = hresultMessage("CreateComputeShader(lighting)", result);
		return SUCCEEDED(result);
	};
	if (!createShader(gbufferVsCode, gbufferVertexShader)
		|| !createShaderPs(gbufferPsCode, gbufferPixelShader)
		|| !createShader(fullscreenVsCode, fullscreenVertexShader)
		|| !createShaderPs(compositePsCode, compositePixelShader)
		|| !createShaderCs(importanceCsCode, importanceComputeShader)
		|| !createShaderCs(traceCsCode, traceComputeShader)) {
		return false;
	}

	if (!impl_->lightingConstants) {
		D3D11_BUFFER_DESC bufferDesc{};
		bufferDesc.ByteWidth = sizeof(LightingConstants);
		bufferDesc.Usage = D3D11_USAGE_DEFAULT;
		bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		const HRESULT result = impl_->device->CreateBuffer(&bufferDesc, nullptr,
			&impl_->lightingConstants);
		if (FAILED(result)) {
			error = hresultMessage("CreateBuffer(lighting constants)", result);
			return false;
		}
	}
	if (!impl_->linearSampler) {
		D3D11_SAMPLER_DESC samplerDesc{};
		samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
		samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
		samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
		samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
		const HRESULT result = impl_->device->CreateSamplerState(&samplerDesc,
			&impl_->linearSampler);
		if (FAILED(result)) {
			error = hresultMessage("CreateSamplerState(lighting)", result);
			return false;
		}
	}

	impl_->gbufferVertexShader = std::move(gbufferVertexShader);
	impl_->gbufferPixelShader = std::move(gbufferPixelShader);
	impl_->fullscreenVertexShader = std::move(fullscreenVertexShader);
	impl_->compositePixelShader = std::move(compositePixelShader);
	impl_->importanceComputeShader = std::move(importanceComputeShader);
	impl_->traceComputeShader = std::move(traceComputeShader);
	impl_->lightingShadersReady = true;
	impl_->lightingHistoryValid = false;
	impl_->shaderMessage = "Ray-traced lighting shaders ready.";
	return true;
}

bool D3D11Viewport::ensureLightingTargets(int width, int height, std::string& error) {
	if (!impl_ || !impl_->lightingShadersReady) {
		error = "Ray-traced lighting shaders are not available";
		return false;
	}
	if (width <= 0 || height <= 0) {
		error = "Invalid ray-traced lighting target size";
		return false;
	}
	if (impl_->lightingTargetWidth == width && impl_->lightingTargetHeight == height
		&& impl_->gbufferAlbedoView && impl_->gbufferNormalDepthView
		&& impl_->gbufferDepthView && impl_->lightingUavs[0] && impl_->lightingUavs[1]
		&& impl_->importanceUav) {
		return true;
	}

	impl_->gbufferAlbedoTexture.Reset();
	impl_->gbufferNormalDepthTexture.Reset();
	impl_->gbufferDepthTexture.Reset();
	impl_->gbufferAlbedoView.Reset();
	impl_->gbufferNormalDepthView.Reset();
	impl_->gbufferAlbedoSrv.Reset();
	impl_->gbufferNormalDepthSrv.Reset();
	impl_->gbufferDepthView.Reset();
	for (int index = 0; index < 2; ++index) {
		impl_->lightingTextures[index].Reset();
		impl_->lightingSrvs[index].Reset();
		impl_->lightingUavs[index].Reset();
	}
	impl_->importanceTexture.Reset();
	impl_->importanceSrv.Reset();
	impl_->importanceUav.Reset();
	impl_->lightingHistoryValid = false;

	const auto createColorTarget = [&](DXGI_FORMAT format, ComPtr<ID3D11Texture2D>& texture,
		ComPtr<ID3D11RenderTargetView>& view, ComPtr<ID3D11ShaderResourceView>& srv) {
		D3D11_TEXTURE2D_DESC desc{};
		desc.Width = static_cast<UINT>(width);
		desc.Height = static_cast<UINT>(height);
		desc.MipLevels = 1;
		desc.ArraySize = 1;
		desc.Format = format;
		desc.SampleDesc.Count = 1;
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		HRESULT result = impl_->device->CreateTexture2D(&desc, nullptr, &texture);
		if (FAILED(result)) {
			error = hresultMessage("CreateTexture2D(G-buffer)", result);
			return false;
		}
		result = impl_->device->CreateRenderTargetView(texture.Get(), nullptr, &view);
		if (FAILED(result)) {
			error = hresultMessage("CreateRenderTargetView(G-buffer)", result);
			return false;
		}
		result = impl_->device->CreateShaderResourceView(texture.Get(), nullptr, &srv);
		if (FAILED(result)) {
			error = hresultMessage("CreateShaderResourceView(G-buffer)", result);
			return false;
		}
		return true;
	};
	if (!createColorTarget(DXGI_FORMAT_R8G8B8A8_UNORM, impl_->gbufferAlbedoTexture,
			impl_->gbufferAlbedoView, impl_->gbufferAlbedoSrv)
		|| !createColorTarget(DXGI_FORMAT_R32G32B32A32_FLOAT,
			impl_->gbufferNormalDepthTexture, impl_->gbufferNormalDepthView,
			impl_->gbufferNormalDepthSrv)) {
		return false;
	}

	D3D11_TEXTURE2D_DESC depthDesc{};
	depthDesc.Width = static_cast<UINT>(width);
	depthDesc.Height = static_cast<UINT>(height);
	depthDesc.MipLevels = 1;
	depthDesc.ArraySize = 1;
	depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
	depthDesc.SampleDesc.Count = 1;
	depthDesc.Usage = D3D11_USAGE_DEFAULT;
	depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
	HRESULT result = impl_->device->CreateTexture2D(&depthDesc, nullptr,
		&impl_->gbufferDepthTexture);
	if (FAILED(result)) {
		error = hresultMessage("CreateTexture2D(G-buffer depth)", result);
		return false;
	}
	result = impl_->device->CreateDepthStencilView(impl_->gbufferDepthTexture.Get(),
		nullptr, &impl_->gbufferDepthView);
	if (FAILED(result)) {
		error = hresultMessage("CreateDepthStencilView(G-buffer)", result);
		return false;
	}

	for (int index = 0; index < 2; ++index) {
		D3D11_TEXTURE2D_DESC desc{};
		desc.Width = static_cast<UINT>(width);
		desc.Height = static_cast<UINT>(height);
		desc.MipLevels = 1;
		desc.ArraySize = 1;
		desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
		desc.SampleDesc.Count = 1;
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		result = impl_->device->CreateTexture2D(&desc, nullptr,
			&impl_->lightingTextures[index]);
		if (FAILED(result)) {
			error = hresultMessage("CreateTexture2D(lighting)", result);
			return false;
		}
		result = impl_->device->CreateShaderResourceView(impl_->lightingTextures[index].Get(),
			nullptr, &impl_->lightingSrvs[index]);
		if (FAILED(result)) {
			error = hresultMessage("CreateShaderResourceView(lighting)", result);
			return false;
		}
		result = impl_->device->CreateUnorderedAccessView(impl_->lightingTextures[index].Get(),
			nullptr, &impl_->lightingUavs[index]);
		if (FAILED(result)) {
			error = hresultMessage("CreateUnorderedAccessView(lighting)", result);
			return false;
		}
	}

	impl_->importanceWidth = (width + LightingTileSize - 1) / LightingTileSize;
	impl_->importanceHeight = (height + LightingTileSize - 1) / LightingTileSize;
	D3D11_TEXTURE2D_DESC importanceDesc{};
	importanceDesc.Width = static_cast<UINT>(impl_->importanceWidth);
	importanceDesc.Height = static_cast<UINT>(impl_->importanceHeight);
	importanceDesc.MipLevels = 1;
	importanceDesc.ArraySize = 1;
	importanceDesc.Format = DXGI_FORMAT_R32_UINT;
	importanceDesc.SampleDesc.Count = 1;
	importanceDesc.Usage = D3D11_USAGE_DEFAULT;
	importanceDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
	result = impl_->device->CreateTexture2D(&importanceDesc, nullptr,
		&impl_->importanceTexture);
	if (FAILED(result)) {
		error = hresultMessage("CreateTexture2D(importance)", result);
		return false;
	}
	result = impl_->device->CreateShaderResourceView(impl_->importanceTexture.Get(),
		nullptr, &impl_->importanceSrv);
	if (FAILED(result)) {
		error = hresultMessage("CreateShaderResourceView(importance)", result);
		return false;
	}
	result = impl_->device->CreateUnorderedAccessView(impl_->importanceTexture.Get(),
		nullptr, &impl_->importanceUav);
	if (FAILED(result)) {
		error = hresultMessage("CreateUnorderedAccessView(importance)", result);
		return false;
	}

	impl_->lightingHistoryIndex = 0;
	impl_->lightingTargetWidth = width;
	impl_->lightingTargetHeight = height;
	return true;
}

bool D3D11Viewport::ensureRayScene(const VoxelWorld& world, float gridScale,
	std::string& error) {
	if (!impl_ || !impl_->device) {
		error = "The D3D11 viewport is not initialized";
		return false;
	}
	if (impl_->sceneSrv && impl_->sceneRevision == world.revision()
		&& impl_->sceneGridScale == gridScale) {
		return true;
	}
	if (!std::isfinite(gridScale) || gridScale <= 0.0f) {
		error = "Invalid voxel grid scale for ray-traced lighting";
		return false;
	}

	RayScene scene = buildRayScene(world, gridScale, RaySceneMaxDimension);
	D3D11_TEXTURE3D_DESC desc{};
	desc.Width = static_cast<UINT>(std::max(scene.sizeX, 1));
	desc.Height = static_cast<UINT>(std::max(scene.sizeY, 1));
	desc.Depth = static_cast<UINT>(std::max(scene.sizeZ, 1));
	desc.MipLevels = 1;
	desc.Format = DXGI_FORMAT_R8_UINT;
	desc.Usage = D3D11_USAGE_IMMUTABLE;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

	const std::uint8_t emptyVoxel = 0;
	D3D11_SUBRESOURCE_DATA data{};
	if (scene.materials.empty()) {
		data.pSysMem = &emptyVoxel;
		data.SysMemPitch = 1;
		data.SysMemSlicePitch = 1;
	} else {
		data.pSysMem = scene.materials.data();
		data.SysMemPitch = static_cast<UINT>(scene.sizeX);
		data.SysMemSlicePitch = static_cast<UINT>(scene.sizeX * scene.sizeY);
	}

	ComPtr<ID3D11Texture3D> texture;
	HRESULT result = impl_->device->CreateTexture3D(&desc, &data, &texture);
	if (FAILED(result)) {
		error = hresultMessage("CreateTexture3D(ray scene)", result);
		return false;
	}
	ComPtr<ID3D11ShaderResourceView> srv;
	result = impl_->device->CreateShaderResourceView(texture.Get(), nullptr, &srv);
	if (FAILED(result)) {
		error = hresultMessage("CreateShaderResourceView(ray scene)", result);
		return false;
	}

	impl_->sceneTexture = std::move(texture);
	impl_->sceneSrv = std::move(srv);
	impl_->rayScene = std::move(scene);
	impl_->sceneRevision = world.revision();
	impl_->sceneGridScale = gridScale;
	impl_->lightingHistoryValid = false;
	return true;
}

void D3D11Viewport::setLightingSettings(const LightingSettings& settings) {
	if (!impl_) return;
	std::lock_guard<std::mutex> lock(impl_->mutex);
	impl_->lighting = sanitizeLightingSettings(settings);
	// A configuration change invalidates accumulated samples.
	impl_->lightingHistoryValid = false;
	if (impl_->lighting.allocationMode == 1) impl_->lightingBudgetScale = 1.0f;
}

LightingSettings D3D11Viewport::lightingSettings() const {
	if (!impl_) return {};
	std::lock_guard<std::mutex> lock(impl_->mutex);
	return impl_->lighting;
}

bool D3D11Viewport::compileShaders(std::string& error) {
	if (!impl_ || impl_->shaderPath.empty()) {
		error = "VoxelRenderer.hlsl path is not configured";
		return false;
	}
	ComPtr<ID3DBlob> vertexCode;
	ComPtr<ID3DBlob> pixelCode;
	ComPtr<ID3DBlob> diagnostics;
	UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#ifdef _DEBUG
	flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#else
	flags |= D3DCOMPILE_OPTIMIZATION_LEVEL3;
#endif
	HRESULT result = D3DCompileFromFile(impl_->shaderPath.c_str(), nullptr,
		D3D_COMPILE_STANDARD_FILE_INCLUDE, "VSMain", "vs_5_0", flags, 0,
		&vertexCode, &diagnostics);
	if (FAILED(result)) {
		error = diagnostics ? static_cast<const char*>(diagnostics->GetBufferPointer())
			: hresultMessage("Compile vertex shader", result);
		return false;
	}
	diagnostics.Reset();
	result = D3DCompileFromFile(impl_->shaderPath.c_str(), nullptr,
		D3D_COMPILE_STANDARD_FILE_INCLUDE, "PSMain", "ps_5_0", flags, 0,
		&pixelCode, &diagnostics);
	if (FAILED(result)) {
		error = diagnostics ? static_cast<const char*>(diagnostics->GetBufferPointer())
			: hresultMessage("Compile pixel shader", result);
		return false;
	}
	diagnostics.Reset();
	ComPtr<ID3DBlob> geometryCode;
	result = D3DCompileFromFile(impl_->shaderPath.c_str(), nullptr,
		D3D_COMPILE_STANDARD_FILE_INCLUDE, "GSMain", "gs_5_0", flags, 0,
		&geometryCode, &diagnostics);
	if (FAILED(result)) {
		error = diagnostics ? static_cast<const char*>(diagnostics->GetBufferPointer())
			: hresultMessage("Compile wireframe geometry shader", result);
		return false;
	}

	ComPtr<ID3D11VertexShader> vertexShader;
	ComPtr<ID3D11PixelShader> pixelShader;
	ComPtr<ID3D11GeometryShader> geometryShader;
	ComPtr<ID3D11InputLayout> inputLayout;
	result = impl_->device->CreateVertexShader(vertexCode->GetBufferPointer(),
		vertexCode->GetBufferSize(), nullptr, &vertexShader);
	if (FAILED(result)) {
		error = hresultMessage("CreateVertexShader", result);
		return false;
	}
	result = impl_->device->CreatePixelShader(pixelCode->GetBufferPointer(),
		pixelCode->GetBufferSize(), nullptr, &pixelShader);
	if (FAILED(result)) {
		error = hresultMessage("CreatePixelShader", result);
		return false;
	}
	result = impl_->device->CreateGeometryShader(geometryCode->GetBufferPointer(),
		geometryCode->GetBufferSize(), nullptr, &geometryShader);
	if (FAILED(result)) {
		error = hresultMessage("CreateGeometryShader", result);
		return false;
	}
	constexpr D3D11_INPUT_ELEMENT_DESC elements[] = {
		{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,
			static_cast<UINT>(offsetof(Vertex, position)), D3D11_INPUT_PER_VERTEX_DATA, 0},
		{"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,
			static_cast<UINT>(offsetof(Vertex, normal)), D3D11_INPUT_PER_VERTEX_DATA, 0}
	};
	result = impl_->device->CreateInputLayout(elements,
		static_cast<UINT>(std::size(elements)), vertexCode->GetBufferPointer(),
		vertexCode->GetBufferSize(), &inputLayout);
	if (FAILED(result)) {
		error = hresultMessage("CreateInputLayout", result);
		return false;
	}

	if (!impl_->constants) {
		D3D11_BUFFER_DESC bufferDesc{};
		bufferDesc.ByteWidth = sizeof(ViewConstants);
		bufferDesc.Usage = D3D11_USAGE_DEFAULT;
		bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		result = impl_->device->CreateBuffer(&bufferDesc, nullptr, &impl_->constants);
		if (FAILED(result)) {
			error = hresultMessage("CreateBuffer(constants)", result);
			return false;
		}
		D3D11_RASTERIZER_DESC rasterDesc{};
		rasterDesc.FillMode = D3D11_FILL_SOLID;
		rasterDesc.CullMode = D3D11_CULL_NONE;
		rasterDesc.DepthClipEnable = TRUE;
		result = impl_->device->CreateRasterizerState(&rasterDesc, &impl_->rasterizer);
		if (FAILED(result)) {
			error = hresultMessage("CreateRasterizerState", result);
			return false;
		}
		rasterDesc.FillMode = D3D11_FILL_WIREFRAME;
		result = impl_->device->CreateRasterizerState(&rasterDesc, &impl_->wireframeRasterizer);
		if (FAILED(result)) {
			error = hresultMessage("CreateRasterizerState(wireframe)", result);
			return false;
		}
		D3D11_DEPTH_STENCIL_DESC depthDesc{};
		depthDesc.DepthEnable = TRUE;
		depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
		depthDesc.DepthFunc = D3D11_COMPARISON_LESS;
		result = impl_->device->CreateDepthStencilState(&depthDesc, &impl_->depthStencil);
		if (FAILED(result)) {
			error = hresultMessage("CreateDepthStencilState", result);
			return false;
		}
	}

	impl_->vertexShader = std::move(vertexShader);
	impl_->pixelShader = std::move(pixelShader);
	impl_->geometryShader = std::move(geometryShader);
	impl_->inputLayout = std::move(inputLayout);

	// Compilation can take seconds. Continue rendering with the last working
	// lighting pipeline (or the forward renderer on first use) until it finishes.
	const auto lightingPath = std::filesystem::path(impl_->shaderPath).parent_path()
		/ L"RayTraceLighting.hlsl";
	impl_->lightingCompilation = requestLightingCompilation(lightingPath);
	return true;
}

bool D3D11Viewport::compileProjectShaders(std::string& error) {
	if (!impl_ || impl_->shaderPath.empty()) {
		error = "VoxelRenderer.hlsl path is not configured";
		return false;
	}

	const std::filesystem::path rendererShader(impl_->shaderPath);
	const auto shaderDirectory = rendererShader.parent_path().parent_path() / L"Shaders";
	std::error_code scanError;
	const bool hasShaderDirectory = std::filesystem::exists(shaderDirectory, scanError);
	if (scanError) {
		error = "Could not inspect project shader directory: " + scanError.message();
		return false;
	}

	if (hasShaderDirectory) {
		std::filesystem::recursive_directory_iterator current(shaderDirectory, scanError);
		const std::filesystem::recursive_directory_iterator end;
		if (scanError) {
			error = "Could not scan project shader directory: " + scanError.message();
			return false;
		}

		while (current != end) {
			const auto shaderFile = current->path();
			const bool isShader = current->is_regular_file(scanError)
				&& shaderFile.extension() == L".hlsl";
			if (scanError) {
				error = "Could not inspect project shader file: " + scanError.message();
				return false;
			}

			if (isShader && shaderFile.lexically_normal() != rendererShader.lexically_normal()) {
				const auto compileStage = [&](const char* entryPoint, const char* target,
					ComPtr<ID3DBlob>& bytecode) {
					ComPtr<ID3DBlob> diagnostics;
					UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#ifdef _DEBUG
					flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#else
					flags |= D3DCOMPILE_OPTIMIZATION_LEVEL3;
#endif
					const HRESULT result = D3DCompileFromFile(shaderFile.c_str(), nullptr,
						D3D_COMPILE_STANDARD_FILE_INCLUDE, entryPoint, target, flags, 0,
						&bytecode, &diagnostics);
					if (FAILED(result)) {
						const std::string details = diagnostics
							? static_cast<const char*>(diagnostics->GetBufferPointer())
							: hresultMessage("Compile project shader", result);
						error = shaderFile.string() + ": " + details;
						return false;
					}
					return true;
				};

				ComPtr<ID3DBlob> vertexCode;
				ComPtr<ID3DBlob> pixelCode;
				if (!compileStage("VSMain", "vs_5_0", vertexCode)
					|| !compileStage("PSMain", "ps_5_0", pixelCode)) {
					return false;
				}
			}

			current.increment(scanError);
			if (scanError) {
				error = "Could not continue scanning project shader directory: "
					+ scanError.message();
				return false;
			}
		}
	}

	return compileShaders(error);
}

RenderStats D3D11Viewport::renderStats() const {
	if (!impl_) return {};
	std::lock_guard<std::mutex> lock(impl_->mutex);
	return impl_->stats;
}

void D3D11Viewport::setShaderMessage(std::string message) {
	if (impl_) impl_->shaderMessage = std::move(message);
}

std::string D3D11Viewport::takeShaderMessage() {
	if (!impl_) return {};
	std::string message = std::move(impl_->shaderMessage);
	impl_->shaderMessage.clear();
	return message;
}

bool D3D11Viewport::render(VoxelWorld& world, const CameraState& camera,
	const LightState& light, float globalVoxelGridScale, std::size_t meshRebuildBudget,
	bool wireframe, int antiAliasingSamples, double& framesPerSecond, double& frameTimeMilliseconds,
	std::string& error) {
	if (!impl_) return true;
	if (!impl_->initialized) return true;
	// A resize may have been deferred while the viewport was hidden or
	// minimized. Retry at most a few times per second once it is visible again.
	if (impl_->needsResize && impl_->pendingWidth > 0 && impl_->pendingHeight > 0) {
		const auto now = std::chrono::steady_clock::now();
		if (now - impl_->lastResizeAttempt >= std::chrono::milliseconds(250)) {
			impl_->lastResizeAttempt = now;
			std::string resizeError;
			if (!handleResize(impl_->pendingWidth, impl_->pendingHeight, resizeError)) {
				debugLog("Deferred resize retry failed: " + resizeError);
			}
		}
	}
	std::lock_guard<std::mutex> lock(impl_->mutex);
	std::string compilationError;
	if (!compileLightingShaders(compilationError)) {
		impl_->shaderMessage = "Ray-traced lighting compilation failed: " + compilationError;
		debugLog(impl_->shaderMessage);
	}
	if (impl_->worldIdentity != world.identity()) {
		// Revisions are local to a world. Invalidate both caches on replacement,
		// even if an allocator reused its address or the revision is identical.
		impl_->worldIdentity = world.identity();
		impl_->gpuMeshes.clear();
		impl_->gpuBufferBytes = 0;
		impl_->sceneSrv.Reset();
		impl_->sceneTexture.Reset();
		impl_->lightingHistoryValid = false;
	}
	const auto frameStart = std::chrono::steady_clock::now();
	++impl_->frameCounter;
	RenderStats frameStats = impl_->stats;   // keeps the last GPU result across frames
	frameStats.frame = impl_->frameCounter;
	frameStats.meshRebuilds = 0;
	frameStats.chunksIterated = 0;
	frameStats.chunksDrawn = 0;
	frameStats.batchesDrawn = 0;
	frameStats.indicesDrawn = 0;
	frameStats.bufferUploads = 0;
	frameStats.lightingActive = false;
	frameStats.raySceneReady = false;
	frameStats.raySceneBytes = 0;
	frameStats.raySceneVoxels = 0;
	frameStats.opticalLod = 0;
	frameStats.averageSamplesPerPixel = 0;
	frameStats.lightingBudgetScale = impl_->lightingBudgetScale;
	frameStats.lightingDebugMode = impl_->lighting.debugMode;
	const auto millisecondsSince = [](std::chrono::steady_clock::time_point since) {
		return std::chrono::duration<double, std::milli>(
			std::chrono::steady_clock::now() - since).count();
	};
	// Poll timestamp queries issued on earlier frames, oldest first.
	if (impl_->gpuTimersAvailable) {
		for (std::size_t offset = 0; offset < GpuTimerSlotCount; ++offset) {
			auto& slot = impl_->gpuTimers[(impl_->gpuTimerNext + offset) % GpuTimerSlotCount];
			if (!slot.pending) continue;
			D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
			const HRESULT ready = impl_->context->GetData(slot.disjoint.Get(), &disjoint,
				sizeof(disjoint), D3D11_ASYNC_GETDATA_DONOTFLUSH);
			if (ready == S_FALSE) break;               // not finished yet; later slots are newer
			slot.pending = false;
			if (FAILED(ready) || disjoint.Disjoint || disjoint.Frequency == 0) continue;
			UINT64 beginTicks = 0;
			UINT64 endTicks = 0;
			if (impl_->context->GetData(slot.begin.Get(), &beginTicks, sizeof(beginTicks),
					D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK
				|| impl_->context->GetData(slot.end.Get(), &endTicks, sizeof(endTicks),
					D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK || endTicks < beginTicks) {
				continue;
			}
			const double gpuMs = static_cast<double>(endTicks - beginTicks) * 1000.0
				/ static_cast<double>(disjoint.Frequency);
			frameStats.gpuMs = gpuMs;
			frameStats.gpuMsSmoothed = frameStats.gpuMsSmoothed == 0.0
				? gpuMs : frameStats.gpuMsSmoothed * 0.9 + gpuMs * 0.1;
			frameStats.gpuTimingAvailable = true;
		}
	}
	if (!std::isfinite(globalVoxelGridScale) || globalVoxelGridScale <= 0.0f) {
		error = "globalVoxelGridScale must be positive and finite";
		return false;
	}
	const bool spaceDown = (GetAsyncKeyState(VK_SPACE) & 0x8000) != 0;
	if (!spaceDown) {
		impl_->spaceDown = false;
	} else if (!impl_->spaceDown) {
		impl_->spaceDown = true;
		POINT cursor{};
		RECT viewportRect{};
		if (GetCursorPos(&cursor) && GetWindowRect(impl_->window, &viewportRect)
			&& PtInRect(&viewportRect, cursor)) {
			std::string shaderError;
			if (compileProjectShaders(shaderError)) {
				setShaderMessage("D3D11 project shaders and viewport renderer compiled successfully.");
				OutputDebugStringA("[D3D11] Shader compilation succeeded.\n");
			} else {
				setShaderMessage("D3D11 shader compilation failed: " + shaderError);
				const std::string messageText = "[D3D11] Shader compilation failed: "
					+ shaderError + "\n";
				OutputDebugStringA(messageText.c_str());
			}
		}
	}
	if (!impl_->renderTarget) return true;
	const auto rebuildStart = std::chrono::steady_clock::now();
	frameStats.meshRebuilds = world.rebuildDirtyMeshes(meshRebuildBudget);
	frameStats.cpuMeshRebuildMs = millisecondsSince(rebuildStart);
	const int requestedSamples = antiAliasingSamples > 1 ? antiAliasingSamples : 1;
	// --- Hybrid ray-traced lighting decision -----------------------------
	// The forward shaders and their geometry shader form the wireframe pipeline.
	const bool lightingRequested = !wireframe && impl_->lighting.enabled
		&& impl_->lightingShadersReady;
	bool lightingActive = lightingRequested;
	if (lightingActive) {
		std::string lightingError;
		if (!ensureLightingTargets(impl_->width, impl_->height, lightingError)
			|| !ensureRayScene(world, globalVoxelGridScale, lightingError)) {
			debugLog("Ray-traced lighting disabled: " + lightingError);
			impl_->shaderMessage = "Ray-traced lighting disabled: " + lightingError;
			lightingActive = false;
		}
	}
	if (!lightingActive) impl_->lightingHistoryValid = false;
	if (lightingActive) {
		// Dynamic Physical Lighting Resolution: ray budgets follow measured GPU
		// time, falling back to CPU frame time until the first timestamp arrives.
		const bool automatic = impl_->lighting.allocationMode == 0
			|| (impl_->lighting.allocationMode == 2 && impl_->lighting.dynamicResolution);
		if (automatic && impl_->frameCounter % 12 == 0) {
			const double measured = frameStats.gpuMsSmoothed > 0.0
				? frameStats.gpuMsSmoothed : frameStats.cpuTotalMs;
			const double target = 1000.0
				/ static_cast<double>(std::max(1.0f, impl_->lighting.targetFrameRate)) * 0.75;
			if (measured > 0.0) {
				impl_->lightingBudgetScale = adjustBudgetScale(impl_->lightingBudgetScale,
					measured, target);
			}
		} else if (!automatic) {
			impl_->lightingBudgetScale = 1.0f;
		}
	}
	ID3D11RenderTargetView* renderTargetView = impl_->renderTarget.Get();
	ID3D11DepthStencilView* depthTargetView = impl_->depthView.Get();
	// msaaSampleCount == 0 means the swap-chain targets were just recreated.
	if (!lightingActive && (impl_->msaaSampleCount == 0
		|| impl_->msaaRequested != requestedSamples)) {
		impl_->msaaRequested = requestedSamples;
		const int effectiveSamples = supportedSampleCount(impl_->device.Get(), requestedSamples);
		if (impl_->msaaSampleCount == 0 || effectiveSamples != impl_->msaaSampleCount) {
			impl_->msaaSampleCount = effectiveSamples;
			impl_->msaaRenderTarget.Reset();
			impl_->msaaDepthView.Reset();
			impl_->msaaColorTexture.Reset();
			impl_->msaaDepthTexture.Reset();
			const bool wantMsaa = effectiveSamples > 1;
			D3D11_RASTERIZER_DESC rasterDesc{};
			rasterDesc.FillMode = D3D11_FILL_SOLID;
			rasterDesc.CullMode = D3D11_CULL_NONE;
			rasterDesc.DepthClipEnable = TRUE;
			rasterDesc.MultisampleEnable = wantMsaa;
			ComPtr<ID3D11RasterizerState> solidState;
			HRESULT rasterResult = impl_->device->CreateRasterizerState(&rasterDesc, &solidState);
			if (FAILED(rasterResult)) {
				error = hresultMessage("CreateRasterizerState(MSAA)", rasterResult);
				return false;
			}
			rasterDesc.FillMode = D3D11_FILL_WIREFRAME;
			ComPtr<ID3D11RasterizerState> wireframeState;
			rasterResult = impl_->device->CreateRasterizerState(&rasterDesc, &wireframeState);
			if (FAILED(rasterResult)) {
				error = hresultMessage("CreateRasterizerState(wireframe, MSAA)", rasterResult);
				return false;
			}
			impl_->rasterizer = std::move(solidState);
			impl_->wireframeRasterizer = std::move(wireframeState);
			if (wantMsaa) {
				const auto createMsaaTargets = [&]() -> std::string {
					D3D11_TEXTURE2D_DESC colorDesc{};
					colorDesc.Width = static_cast<UINT>(impl_->width);
					colorDesc.Height = static_cast<UINT>(impl_->height);
					colorDesc.MipLevels = 1;
					colorDesc.ArraySize = 1;
					colorDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
					colorDesc.SampleDesc.Count = static_cast<UINT>(effectiveSamples);
					colorDesc.Usage = D3D11_USAGE_DEFAULT;
					colorDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
					HRESULT hr = impl_->device->CreateTexture2D(&colorDesc, nullptr,
						&impl_->msaaColorTexture);
					if (FAILED(hr)) return hresultMessage("CreateTexture2D(MSAA color)", hr);
					D3D11_RENDER_TARGET_VIEW_DESC rtvDesc{};
					rtvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
					rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMS;
					hr = impl_->device->CreateRenderTargetView(impl_->msaaColorTexture.Get(),
						&rtvDesc, &impl_->msaaRenderTarget);
					if (FAILED(hr)) return hresultMessage("CreateRenderTargetView(MSAA)", hr);
					D3D11_TEXTURE2D_DESC depthDesc{};
					depthDesc.Width = static_cast<UINT>(impl_->width);
					depthDesc.Height = static_cast<UINT>(impl_->height);
					depthDesc.MipLevels = 1;
					depthDesc.ArraySize = 1;
					depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
					depthDesc.SampleDesc.Count = static_cast<UINT>(effectiveSamples);
					depthDesc.Usage = D3D11_USAGE_DEFAULT;
					depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
					hr = impl_->device->CreateTexture2D(&depthDesc, nullptr,
						&impl_->msaaDepthTexture);
					if (FAILED(hr)) return hresultMessage("CreateTexture2D(MSAA depth)", hr);
					D3D11_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
					dsvDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
					dsvDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
					hr = impl_->device->CreateDepthStencilView(impl_->msaaDepthTexture.Get(),
						&dsvDesc, &impl_->msaaDepthView);
					if (FAILED(hr)) return hresultMessage("CreateDepthStencilView(MSAA)", hr);
					return {};
				};
				const std::string msaaError = createMsaaTargets();
				if (!msaaError.empty()) {
					// Fall back to the non-multisampled path instead of failing every
					// frame; the failure is recorded in the debug output.
					debugLog("MSAA disabled: " + msaaError);
					impl_->msaaRenderTarget.Reset();
					impl_->msaaDepthView.Reset();
					impl_->msaaColorTexture.Reset();
					impl_->msaaDepthTexture.Reset();
				}
			}
		}
	}
	// Select the targets on EVERY frame, not only on the frame they were created.
	ID3D11RenderTargetView* gbufferTargets[2]{};
	UINT targetCount = 1;
	const bool useMsaa = !lightingActive && impl_->msaaSampleCount > 1
		&& impl_->msaaRenderTarget && impl_->msaaDepthView && impl_->msaaColorTexture;
	if (lightingActive) {
		gbufferTargets[0] = impl_->gbufferAlbedoView.Get();
		gbufferTargets[1] = impl_->gbufferNormalDepthView.Get();
		targetCount = 2;
		renderTargetView = nullptr;
		depthTargetView = impl_->gbufferDepthView.Get();
	} else if (useMsaa) {
		renderTargetView = impl_->msaaRenderTarget.Get();
		depthTargetView = impl_->msaaDepthView.Get();
	}
	if (depthTargetView == nullptr) return true;
	if (!lightingActive && renderTargetView == nullptr) return true;
	frameStats.msaaSamples = useMsaa ? impl_->msaaSampleCount : 1;
	// Open a GPU timing region. If every slot is still in flight (GPU more than
	// GpuTimerSlotCount frames behind) this frame is simply not timed.
	GpuTimerSlot* activeTimer = nullptr;
	if (impl_->gpuTimersAvailable) {
		auto& slot = impl_->gpuTimers[impl_->gpuTimerNext];
		if (!slot.pending) {
			impl_->context->Begin(slot.disjoint.Get());
			impl_->context->End(slot.begin.Get());
			activeTimer = &slot;
		}
	}
	const auto closeGpuTimer = [&]() {
		if (activeTimer == nullptr) return;
		impl_->context->End(activeTimer->end.Get());
		impl_->context->End(activeTimer->disjoint.Get());
		activeTimer->pending = true;
		impl_->gpuTimerNext = (impl_->gpuTimerNext + 1) % GpuTimerSlotCount;
		activeTimer = nullptr;
	};
	const auto submitStart = std::chrono::steady_clock::now();
	const float clearColor[] = {0.07f, 0.08f, 0.1f, 1.0f};
	if (lightingActive) {
		const float clearNormalDepth[] = {0.0f, 0.0f, 0.0f, 0.0f};
		impl_->context->ClearRenderTargetView(gbufferTargets[0], clearColor);
		impl_->context->ClearRenderTargetView(gbufferTargets[1], clearNormalDepth);
		impl_->context->ClearDepthStencilView(depthTargetView,
			D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
		impl_->context->OMSetRenderTargets(2, gbufferTargets, depthTargetView);
	} else {
		impl_->context->ClearRenderTargetView(renderTargetView, clearColor);
		impl_->context->ClearDepthStencilView(depthTargetView,
			D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
		impl_->context->OMSetRenderTargets(1, &renderTargetView, depthTargetView);
	}
	impl_->context->OMSetDepthStencilState(impl_->depthStencil.Get(), 0);
	impl_->context->RSSetState(wireframe ? impl_->wireframeRasterizer.Get()
		: impl_->rasterizer.Get());
	impl_->context->IASetInputLayout(impl_->inputLayout.Get());
	impl_->context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	if (lightingActive) {
		impl_->context->VSSetShader(impl_->gbufferVertexShader.Get(), nullptr, 0);
		impl_->context->PSSetShader(impl_->gbufferPixelShader.Get(), nullptr, 0);
	} else {
		impl_->context->VSSetShader(impl_->vertexShader.Get(), nullptr, 0);
		impl_->context->PSSetShader(impl_->pixelShader.Get(), nullptr, 0);
	}
	impl_->context->GSSetShader(wireframe ? impl_->geometryShader.Get() : nullptr,
		nullptr, 0);
	impl_->context->VSSetConstantBuffers(0, 1, impl_->constants.GetAddressOf());
	impl_->context->GSSetConstantBuffers(0, 1, impl_->constants.GetAddressOf());
	impl_->context->PSSetConstantBuffers(0, 1, impl_->constants.GetAddressOf());
	if (lightingActive) {
		// GBufferPS needs cameraPosition from the b1 lighting constants.
		impl_->context->VSSetConstantBuffers(1, 1,
			impl_->lightingConstants.GetAddressOf());
		impl_->context->PSSetConstantBuffers(1, 1,
			impl_->lightingConstants.GetAddressOf());
	}

	const float yaw = camera.yaw;
	const float pitch = camera.pitch;
	const XMVECTOR eye = XMVectorSet(camera.position[0], camera.position[1],
		camera.position[2], 1.0f);
	const XMVECTOR forward = XMVectorSet(std::sin(yaw) * std::cos(pitch),
		std::sin(pitch), std::cos(yaw) * std::cos(pitch), 0.0f);
	const XMMATRIX view = XMMatrixLookToLH(eye, forward, XMVectorSet(0, 1, 0, 0));
	const float fov = std::clamp(camera.fieldOfView, 5.0f, 150.0f)
		* XM_PI / 180.0f;
	const float aspect = static_cast<float>(impl_->width)
		/ static_cast<float>(std::max(impl_->height, 1));
	const XMMATRIX projection = XMMatrixPerspectiveFovLH(fov, aspect, 0.05f, 4096.0f);
	const XMMATRIX viewProjection = view * projection;

	bool lightingHistoryReset = !impl_->lightingHistoryValid;
	int lightingRayCount = 0;
	if (lightingActive) {
		LightingConstants lightingConstants{};
		const XMMATRIX inverseViewProjection = XMMatrixInverse(nullptr, viewProjection);
		XMStoreFloat4x4(&lightingConstants.inverseViewProjection,
			XMMatrixTranspose(inverseViewProjection));
		const XMVECTOR worldUp = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
		const XMVECTOR right = XMVector3Normalize(XMVector3Cross(worldUp, forward));
		const XMVECTOR cameraUp = XMVector3Normalize(XMVector3Cross(forward, right));
		XMFLOAT3 eyePosition{};
		XMFLOAT3 forwardVector{};
		XMFLOAT3 rightVector{};
		XMFLOAT3 upVector{};
		XMStoreFloat3(&eyePosition, eye);
		XMStoreFloat3(&forwardVector, forward);
		XMStoreFloat3(&rightVector, right);
		XMStoreFloat3(&upVector, cameraUp);
		lightingConstants.cameraPosition = {eyePosition.x, eyePosition.y,
			eyePosition.z, 1.0f};
		lightingConstants.cameraForward = {forwardVector.x, forwardVector.y,
			forwardVector.z, std::tan(fov * 0.5f)};
		lightingConstants.cameraRight = {rightVector.x, rightVector.y,
			rightVector.z, aspect};
		lightingConstants.cameraUp = {upVector.x, upVector.y, upVector.z, 1.0f};

		lightingConstants.sceneLightPosition = {light.position[0], light.position[1],
			light.position[2], light.radiantIntensity};
		lightingConstants.sceneLightColor = {light.color[0], light.color[1],
			light.color[2], 1.0f};

		const RayScene& scene = impl_->rayScene;
		const float texelScale = globalVoxelGridScale
			* static_cast<float>(std::max(scene.stride, 1));
		lightingConstants.sceneOrigin = {static_cast<float>(scene.originX)
			* globalVoxelGridScale, static_cast<float>(scene.originY)
			* globalVoxelGridScale, static_cast<float>(scene.originZ)
			* globalVoxelGridScale, globalVoxelGridScale};
		lightingConstants.sceneSize = {static_cast<float>(scene.sizeX),
			static_cast<float>(scene.sizeY), static_cast<float>(scene.sizeZ),
			static_cast<float>(std::max(scene.stride, 1))};

		lightingConstants.dplrWeights = {impl_->lighting.cameraDistanceInfluence,
			impl_->lighting.importanceInfluence, impl_->lighting.curvatureInfluence,
			0.25f};
		const int minimumSamples = impl_->lighting.minimumSamplesPerPixel;
		const int maximumSamples = std::max(minimumSamples,
			static_cast<int>(std::lround(static_cast<double>(
				impl_->lighting.maximumSamplesPerPixel) * impl_->lightingBudgetScale)));
		const int secondaryRays = std::clamp(static_cast<int>(std::lround(
			static_cast<double>(impl_->lighting.secondaryRayBudget)
			* impl_->lightingBudgetScale)), 0, 16);
		lightingRayCount = (minimumSamples + maximumSamples + 1) / 2;
		lightingConstants.dplrParams = {impl_->lighting.adaptiveSamplingStrength,
			static_cast<float>(impl_->lighting.spectralSamples),
			static_cast<float>(secondaryRays),
			static_cast<float>(impl_->lightingFrameIndex % 65536u)};

		const float schwarzschildRadius = impl_->lighting.spacetimeMassSolarMasses
			* 2953.25f;   // 2GM/c^2 for one solar mass, in metres
		lightingConstants.spacetimeParams = {impl_->lighting.spacetimePosition[0],
			impl_->lighting.spacetimePosition[1], impl_->lighting.spacetimePosition[2],
			schwarzschildRadius};

		const float* previousPosition = impl_->lastCameraPosition.data();
		const bool cameraMoved = std::abs(camera.position[0] - previousPosition[0]) > 1.0e-5f
			|| std::abs(camera.position[1] - previousPosition[1]) > 1.0e-5f
			|| std::abs(camera.position[2] - previousPosition[2]) > 1.0e-5f
			|| std::abs(camera.yaw - impl_->lastCameraYaw) > 1.0e-5f
			|| std::abs(camera.pitch - impl_->lastCameraPitch) > 1.0e-5f
			|| std::abs(camera.fieldOfView - impl_->lastCameraFov) > 1.0e-4f;
		if (cameraMoved) lightingHistoryReset = true;
		impl_->lastCameraPosition = {camera.position[0], camera.position[1],
			camera.position[2]};
		impl_->lastCameraYaw = camera.yaw;
		impl_->lastCameraPitch = camera.pitch;
		impl_->lastCameraFov = camera.fieldOfView;
		impl_->lightingHistoryValid = true;

		lightingConstants.temporalParams = {impl_->lighting.temporalAccumulation,
			impl_->lighting.exposure, lightingHistoryReset ? 1.0f : 0.0f,
			static_cast<float>(impl_->lighting.debugMode)};
		lightingConstants.opticalParams = {impl_->lighting.thinFilmThicknessNm,
			impl_->lighting.thinFilmIndex, 0.0f, 0.0f};

		const float extentX = static_cast<float>(scene.sizeX) * texelScale;
		const float extentY = static_cast<float>(scene.sizeY) * texelScale;
		const float extentZ = static_cast<float>(scene.sizeZ) * texelScale;
		const float diagonal = std::sqrt(extentX * extentX + extentY * extentY
			+ extentZ * extentZ);
		const float maximumDistance = scene.materials.empty() ? 64.0f
			: std::clamp(diagonal * 1.5f, 16.0f, 4096.0f);
		lightingConstants.opticalParams.w = maximumDistance;
		lightingConstants.targetParams = {static_cast<float>(impl_->width),
			static_cast<float>(impl_->height), static_cast<float>(LightingTileSize),
			static_cast<float>(std::clamp(scene.stride > 1 ? 512 : 256, 16, 1024))};

		const auto spectralScale = Spectral::uniformSpectrumScale();
		lightingConstants.spectralScale = {static_cast<float>(spectralScale[0]),
			static_cast<float>(spectralScale[1]), static_cast<float>(spectralScale[2]),
			0.0f};
		const float referenceDistance = std::max(1.0f,
			impl_->lighting.baseSpacing * 8.0f);
		lightingConstants.lodParams = {referenceDistance,
			static_cast<float>(minimumSamples), static_cast<float>(maximumSamples),
			impl_->lighting.lodBias};
		// Geodesic integration: step in world units, error tolerance, volumetric
		// step and a bounded step count so a near-horizon ray cannot stall the GPU.
		lightingConstants.integrationParams = {impl_->lighting.geodesicStepSize,
			impl_->lighting.numericalErrorTolerance, impl_->lighting.volumetricStepSize,
			96.0f};

		impl_->context->UpdateSubresource(impl_->lightingConstants.Get(), 0, nullptr,
			&lightingConstants, 0, 0);
		++impl_->lightingFrameIndex;
	}

	for (const auto& chunkKey : world.mortonOrderedChunkKeys()) {
		const auto chunkEntry = world.chunks().find(chunkKey);
		if (chunkEntry == world.chunks().end()) continue;
		const auto& chunk = chunkEntry->second;
		++frameStats.chunksIterated;
		if (chunk.dirty && chunk.meshRevision == 0) continue;
		const int lod = selectLod(chunkKey, camera, globalVoxelGridScale);
		const Mesh& mesh = chunk.lodMeshes[static_cast<std::size_t>(lod)];
		if (mesh.indexCount() == 0) continue;

		const XMMATRIX worldMatrix = XMMatrixScaling(globalVoxelGridScale,
			globalVoxelGridScale, globalVoxelGridScale) * XMMatrixTranslation(
				static_cast<float>(chunkKey.x * ChunkSize) * globalVoxelGridScale,
				static_cast<float>(chunkKey.y * ChunkSize) * globalVoxelGridScale,
				static_cast<float>(chunkKey.z * ChunkSize) * globalVoxelGridScale);
		bool chunkDrawn = false;
		ViewConstants constants{};
		XMStoreFloat4x4(&constants.worldViewProjection,
			XMMatrixTranspose(worldMatrix * viewProjection));
		XMStoreFloat4x4(&constants.world, XMMatrixTranspose(worldMatrix));
		constants.lightPositionIntensity = {light.position[0], light.position[1],
			light.position[2], light.radiantIntensity};
		constants.lightColor = {light.color[0], light.color[1], light.color[2], 1.0f};
		constants.viewportParams = {static_cast<float>(impl_->width),
			static_cast<float>(impl_->height), 4.0f, 0.0f};

		for (const auto& batch : mesh.batches) {
			if (batch.indices.empty() || batch.vertices.empty()) continue;
			const GpuKey key{chunkKey, lod, batch.material};
			auto& gpu = impl_->gpuMeshes[key];
			gpu.lastUsedFrame = impl_->frameCounter;
			if (gpu.revision != chunk.meshRevision || !gpu.vertices || !gpu.indices) {
				const auto vertexBytes = static_cast<std::uint64_t>(batch.vertices.size() * sizeof(Vertex));
				const auto indexBytes = static_cast<std::uint64_t>(batch.indices.size()
					* sizeof(std::uint32_t));
				D3D11_BUFFER_DESC vertexDesc{};
				vertexDesc.ByteWidth = static_cast<UINT>(batch.vertices.size() * sizeof(Vertex));
				vertexDesc.Usage = D3D11_USAGE_IMMUTABLE;
				vertexDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
				D3D11_SUBRESOURCE_DATA vertexData{};
				vertexData.pSysMem = batch.vertices.data();
				HRESULT result = impl_->device->CreateBuffer(&vertexDesc, &vertexData,
					&gpu.vertices);
				if (FAILED(result)) {
					error = hresultMessage("CreateBuffer(vertices)", result);
					closeGpuTimer();
					return false;
				}
				D3D11_BUFFER_DESC indexDesc{};
				indexDesc.ByteWidth = static_cast<UINT>(batch.indices.size()
					* sizeof(std::uint32_t));
				indexDesc.Usage = D3D11_USAGE_IMMUTABLE;
				indexDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
				D3D11_SUBRESOURCE_DATA indexData{};
				indexData.pSysMem = batch.indices.data();
				result = impl_->device->CreateBuffer(&indexDesc, &indexData, &gpu.indices);
				if (FAILED(result)) {
					error = hresultMessage("CreateBuffer(indices)", result);
					closeGpuTimer();
					return false;
				}
				gpu.indexCount = static_cast<UINT>(batch.indices.size());
				gpu.revision = chunk.meshRevision;
				impl_->gpuBufferBytes = impl_->gpuBufferBytes - gpu.bytes + vertexBytes + indexBytes;
				gpu.bytes = vertexBytes + indexBytes;
				++frameStats.bufferUploads;
			}

			const auto color = materialColor(batch.material);
			const MaterialProperties material = materialPropertiesForId(batch.material);
			if (lightingActive) {
				constants.materialColor = wireframe
					? XMFLOAT4{1.0f, 0.62f, 0.12f, 1.0f}
					: XMFLOAT4{material.albedo[0], material.albedo[1],
						material.albedo[2], 1.0f};
				constants.viewportParams = {static_cast<float>(impl_->width),
					static_cast<float>(impl_->height), material.roughness,
					static_cast<float>(batch.material)};
			} else {
				constants.materialColor = wireframe
					? XMFLOAT4{1.0f, 0.62f, 0.12f, 1.0f}
					: XMFLOAT4{color[0], color[1], color[2], color[3]};
			}
			impl_->context->UpdateSubresource(impl_->constants.Get(), 0, nullptr,
				&constants, 0, 0);
			const UINT stride = sizeof(Vertex);
			constexpr UINT offset = 0;
			impl_->context->IASetVertexBuffers(0, 1, gpu.vertices.GetAddressOf(),
				&stride, &offset);
			impl_->context->IASetIndexBuffer(gpu.indices.Get(), DXGI_FORMAT_R32_UINT, 0);
			impl_->context->DrawIndexed(gpu.indexCount, 0, 0);
			++frameStats.batchesDrawn;
			frameStats.indicesDrawn += gpu.indexCount;
			chunkDrawn = true;
		}
		if (chunkDrawn) ++frameStats.chunksDrawn;
	}

	// Sweep once a second instead of walking every entry every frame. Entries are
	// dropped when their chunk is gone, or when a (chunk, LOD, material) batch has
	// not been drawn for a while - otherwise every LOD a chunk ever used would stay
	// resident in GPU memory until the chunk itself was deleted.
	constexpr std::uint64_t SweepIntervalFrames = 60;
	constexpr std::uint64_t IdleFramesBeforeEviction = 300;
	if (impl_->frameCounter % SweepIntervalFrames == 0) {
		for (auto item = impl_->gpuMeshes.begin(); item != impl_->gpuMeshes.end();) {
			const bool chunkGone = world.chunks().find(item->first.chunk) == world.chunks().end();
			const bool idle = impl_->frameCounter - item->second.lastUsedFrame
				> IdleFramesBeforeEviction;
			if (chunkGone || idle) {
				impl_->gpuBufferBytes -= item->second.bytes;
				item = impl_->gpuMeshes.erase(item);
			} else {
				++item;
			}
		}
	}

	if (lightingActive) {
		const int writeIndex = 1 - impl_->lightingHistoryIndex;
		const int readIndex = impl_->lightingHistoryIndex;
		ID3D11Buffer* lightingBuffer = impl_->lightingConstants.Get();
		ID3D11UnorderedAccessView* nullUav = nullptr;

		// 1) Per-tile DPLR importance. Reads the rasterised G-buffer.
		ID3D11ShaderResourceView* gbufferViews[2] = {
			impl_->gbufferAlbedoSrv.Get(), impl_->gbufferNormalDepthSrv.Get()};
		ID3D11UnorderedAccessView* importanceTarget = impl_->importanceUav.Get();
		impl_->context->OMSetRenderTargets(0, nullptr, nullptr);
		impl_->context->CSSetShader(impl_->importanceComputeShader.Get(), nullptr, 0);
		impl_->context->CSSetConstantBuffers(1, 1, &lightingBuffer);
		impl_->context->CSSetShaderResources(1, 2, gbufferViews);
		impl_->context->CSSetUnorderedAccessViews(1, 1, &importanceTarget, nullptr);
		impl_->context->Dispatch(static_cast<UINT>((impl_->importanceWidth + 7) / 8),
			static_cast<UINT>((impl_->importanceHeight + 7) / 8), 1);
		impl_->context->CSSetUnorderedAccessViews(1, 1, &nullUav, nullptr);

		// 2) Voxel ray traversal: direct light, shadows, indirect bounces and
		// spectral specular. Writes the current ping-pong target.
		ID3D11ShaderResourceView* sceneViews[3] = {impl_->sceneSrv.Get(),
			impl_->gbufferAlbedoSrv.Get(), impl_->gbufferNormalDepthSrv.Get()};
		ID3D11ShaderResourceView* historyView = impl_->lightingSrvs[readIndex].Get();
		ID3D11ShaderResourceView* importanceView = impl_->importanceSrv.Get();
		ID3D11UnorderedAccessView* lightingTarget = impl_->lightingUavs[writeIndex].Get();
		impl_->context->CSSetShader(impl_->traceComputeShader.Get(), nullptr, 0);
		impl_->context->CSSetConstantBuffers(1, 1, &lightingBuffer);
		impl_->context->CSSetShaderResources(0, 3, sceneViews);
		impl_->context->CSSetShaderResources(3, 1, &historyView);
		impl_->context->CSSetShaderResources(4, 1, &importanceView);
		impl_->context->CSSetUnorderedAccessViews(0, 1, &lightingTarget, nullptr);
		impl_->context->Dispatch(static_cast<UINT>((impl_->width + 7) / 8),
			static_cast<UINT>((impl_->height + 7) / 8), 1);
		impl_->context->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
		ID3D11ShaderResourceView* nullViews[5] = {};
		impl_->context->CSSetShaderResources(0, 5, nullViews);
		impl_->context->CSSetShader(nullptr, nullptr, 0);

		// 3) Tonemap the HDR result into the swap-chain back buffer.
		ID3D11RenderTargetView* backTarget = impl_->renderTarget.Get();
		impl_->context->OMSetRenderTargets(1, &backTarget, nullptr);
		impl_->context->RSSetState(impl_->rasterizer.Get());
		impl_->context->IASetInputLayout(nullptr);
		impl_->context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		impl_->context->GSSetShader(nullptr, nullptr, 0);
		impl_->context->VSSetShader(impl_->fullscreenVertexShader.Get(), nullptr, 0);
		impl_->context->PSSetShader(impl_->compositePixelShader.Get(), nullptr, 0);
		ID3D11ShaderResourceView* lightingView = impl_->lightingSrvs[writeIndex].Get();
		ID3D11SamplerState* sampler = impl_->linearSampler.Get();
		impl_->context->PSSetShaderResources(5, 1, &lightingView);
		impl_->context->PSSetSamplers(0, 1, &sampler);
		impl_->context->Draw(3, 0);

		impl_->lightingHistoryIndex = writeIndex;
		frameStats.lightingActive = true;
		frameStats.raySceneReady = impl_->sceneSrv != nullptr;
		frameStats.raySceneBytes = raySceneBytes(impl_->rayScene);
		frameStats.raySceneVoxels = impl_->rayScene.materials.size();
		frameStats.averageSamplesPerPixel = lightingRayCount;
		frameStats.opticalLod = std::clamp(static_cast<int>(std::lround(
			2.0 + static_cast<double>(impl_->lighting.lodBias))), 0, 4);
		frameStats.lightingBudgetScale = impl_->lightingBudgetScale;
		frameStats.lightingDebugMode = impl_->lighting.debugMode;
	}

	if (useMsaa) {
		// [CHANGE 001-03] Anti-aliasing: resolve the multisample target into the back buffer
		impl_->context->ResolveSubresource(impl_->backBuffer.Get(), 0, impl_->msaaColorTexture.Get(), 0, DXGI_FORMAT_R8G8B8A8_UNORM);
	}

	closeGpuTimer();
	frameStats.cpuSubmitMs = millisecondsSince(submitStart);
	const auto presentStart = std::chrono::steady_clock::now();
	// Never block the UI thread inside Present. A blocking vsync present can stall for
	// seconds when the window is not being actively composited (for example after the
	// app loses focus), and a stalled UI thread makes Windows treat the app as hung.
	// DXGI_ERROR_WAS_STILL_DRAWING just means "the present queue is full": skip this
	// frame and try again on the next one.
	const HRESULT presentResult = impl_->swapChain->Present(1, DXGI_PRESENT_DO_NOT_WAIT);
	frameStats.cpuPresentMs = millisecondsSince(presentStart);
	if (FAILED(presentResult) && presentResult != DXGI_ERROR_WAS_STILL_DRAWING) {
		error = hresultMessage("IDXGISwapChain::Present", presentResult);
		return false;
	}
	const auto frameEnd = std::chrono::steady_clock::now();
	const double measuredMilliseconds = std::chrono::duration<double, std::milli>(
		frameEnd - frameStart).count();
	if (std::isfinite(measuredMilliseconds) && measuredMilliseconds > 0.0) {
		impl_->smoothedFrameTimeMilliseconds = impl_->smoothedFrameTimeMilliseconds == 0.0
			? measuredMilliseconds
			: impl_->smoothedFrameTimeMilliseconds * 0.9 + measuredMilliseconds * 0.1;
	}
	frameStats.cpuTotalMs = measuredMilliseconds;
	frameStats.gpuBatchCount = impl_->gpuMeshes.size();
	frameStats.gpuBufferBytes = impl_->gpuBufferBytes;
	impl_->stats = frameStats;
	frameTimeMilliseconds = impl_->smoothedFrameTimeMilliseconds;
	framesPerSecond = frameTimeMilliseconds > 0.0 ? 1000.0 / frameTimeMilliseconds : 0.0;
	return true;
}

void D3D11Viewport::destroy() noexcept {
	if (!impl_) return;
	std::lock_guard<std::mutex> lock(impl_->mutex);
	debugLog("Destroying viewport");
	impl_->initialized = false;
	impl_->needsResize = false;
	impl_->lightingCompilation.reset();
	releaseTargets();
	impl_->gpuMeshes.clear();
	impl_->context.Reset();
	impl_->swapChain.Reset();
	impl_->inputLayout.Reset();
	impl_->vertexShader.Reset();
	impl_->pixelShader.Reset();
	impl_->geometryShader.Reset();
	impl_->wireframeRasterizer.Reset();
	impl_->constants.Reset();
	impl_->rasterizer.Reset();
	impl_->depthStencil.Reset();
	// Hybrid ray-traced lighting resources.
	impl_->gbufferAlbedoTexture.Reset();
	impl_->gbufferNormalDepthTexture.Reset();
	impl_->gbufferDepthTexture.Reset();
	impl_->gbufferAlbedoView.Reset();
	impl_->gbufferNormalDepthView.Reset();
	impl_->gbufferAlbedoSrv.Reset();
	impl_->gbufferNormalDepthSrv.Reset();
	impl_->gbufferDepthView.Reset();
	for (int index = 0; index < 2; ++index) {
		impl_->lightingTextures[index].Reset();
		impl_->lightingSrvs[index].Reset();
		impl_->lightingUavs[index].Reset();
	}
	impl_->importanceTexture.Reset();
	impl_->importanceSrv.Reset();
	impl_->importanceUav.Reset();
	impl_->sceneTexture.Reset();
	impl_->sceneSrv.Reset();
	impl_->gbufferVertexShader.Reset();
	impl_->gbufferPixelShader.Reset();
	impl_->fullscreenVertexShader.Reset();
	impl_->compositePixelShader.Reset();
	impl_->importanceComputeShader.Reset();
	impl_->traceComputeShader.Reset();
	impl_->lightingConstants.Reset();
	impl_->linearSampler.Reset();
	impl_->lightingShadersReady = false;
	if (impl_->window != nullptr && IsWindow(impl_->window)) {
		DestroyWindow(impl_->window);
		impl_->window = nullptr;
	}
	debugLog("Viewport destroyed");
}

}
