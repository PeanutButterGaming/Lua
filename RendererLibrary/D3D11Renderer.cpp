#include "D3D11Renderer.h"

#include <DirectXMath.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <sstream>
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
	UINT indexCount{};
};

struct alignas(16) ViewConstants {
	XMFLOAT4X4 worldViewProjection;
	XMFLOAT4X4 world;
	XMFLOAT4 materialColor;
	XMFLOAT4 lightPositionIntensity;
	XMFLOAT4 lightColor;
	XMFLOAT4 viewportParams;
};

std::string hresultMessage(const char* operation, HRESULT result) {
	std::ostringstream stream;
	stream << operation << " failed (HRESULT 0x" << std::hex
		<< static_cast<unsigned long>(result) << ")";
	return stream.str();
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
	} else if (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN) {
		SetFocus(window);
	} else if (message == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT
		&& GetCapture() == window) {
		if ((GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0) {
			SetCursor(nullptr);
			return TRUE;
		}
		SetCursor(LoadCursorW(nullptr, IDC_ARROW));
		return TRUE;
	} else if (message == WM_CAPTURECHANGED && viewport != nullptr) {
		ClipCursor(nullptr);
		SetCursor(LoadCursorW(nullptr, IDC_ARROW));
	} else if (message == WM_KILLFOCUS && viewport != nullptr
		&& GetCapture() == window) {
		ClipCursor(nullptr);
		SetCursor(LoadCursorW(nullptr, IDC_ARROW));
		ReleaseCapture();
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
	const auto createDeviceAndSwapChain = [&](DXGI_SWAP_CHAIN_DESC& description) {
		HRESULT result = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE,
			nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, featureLevels,
			static_cast<UINT>(std::size(featureLevels)), D3D11_SDK_VERSION, &description,
			&impl->swapChain, &impl->device, &featureLevel, &impl->context);
		if (result == E_INVALIDARG) {
			result = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE,
				nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, &featureLevels[1], 1,
				D3D11_SDK_VERSION, &description, &impl->swapChain, &impl->device,
				&featureLevel, &impl->context);
		}
		return result;
	};
	HRESULT result = createDeviceAndSwapChain(swapDesc);
	if (FAILED(result) && (result == E_INVALIDARG || result == DXGI_ERROR_UNSUPPORTED
		|| result == DXGI_ERROR_INVALID_CALL)) {
		impl->swapChain.Reset();
		impl->context.Reset();
		impl->device.Reset();
		swapDesc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
		swapDesc.BufferDesc.RefreshRate.Numerator = 60;
		swapDesc.BufferDesc.RefreshRate.Denominator = 1;
		result = createDeviceAndSwapChain(swapDesc);
	}
	if (FAILED(result)) {
		error = hresultMessage("D3D11CreateDeviceAndSwapChain", result);
		return nullptr;
	}

	auto viewport = std::unique_ptr<D3D11Viewport>(
		new D3D11Viewport(std::move(impl)));
	SetWindowLongPtrW(viewport->impl_->window, GWLP_USERDATA,
		reinterpret_cast<LONG_PTR>(viewport.get()));
	if (!viewport->compileShaders(error)
		|| !viewport->handleResize(viewport->impl_->width,
			viewport->impl_->height, error)) {
		return nullptr;
	}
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
	const int safeWidth = std::max(width, 1);
	const int safeHeight = std::max(height, 1);
	if (!MoveWindow(impl_->window, 0, 0, safeWidth, safeHeight, TRUE)) {
		error = "Could not resize the D3D11 viewport window";
		return false;
	}
	return handleResize(safeWidth, safeHeight, error);
}

bool D3D11Viewport::handleResize(int width, int height, std::string& error) {
	if (!impl_ || width <= 0 || height <= 0) return true;
	if (impl_->width == width && impl_->height == height && impl_->renderTarget) return true;
	impl_->width = width;
	impl_->height = height;
	impl_->context->OMSetRenderTargets(0, nullptr, nullptr);
	impl_->renderTarget.Reset();
	impl_->depthView.Reset();
	impl_->depthTexture.Reset();
	HRESULT result = impl_->swapChain->ResizeBuffers(0, static_cast<UINT>(width),
		static_cast<UINT>(height), DXGI_FORMAT_UNKNOWN, 0);
	if (FAILED(result)) {
		error = hresultMessage("IDXGISwapChain::ResizeBuffers", result);
		return false;
	}
	ComPtr<ID3D11Texture2D> backBuffer;
	result = impl_->swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
	if (FAILED(result)) {
		error = hresultMessage("IDXGISwapChain::GetBuffer", result);
		return false;
	}
	result = impl_->device->CreateRenderTargetView(backBuffer.Get(), nullptr,
		&impl_->renderTarget);
	if (FAILED(result)) {
		error = hresultMessage("CreateRenderTargetView", result);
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
	result = impl_->device->CreateTexture2D(&depthDesc, nullptr, &impl_->depthTexture);
	if (FAILED(result)) {
		error = hresultMessage("CreateTexture2D(depth)", result);
		return false;
	}
	result = impl_->device->CreateDepthStencilView(impl_->depthTexture.Get(), nullptr,
		&impl_->depthView);
	if (FAILED(result)) {
		error = hresultMessage("CreateDepthStencilView", result);
		return false;
	}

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
	bool wireframe, double& framesPerSecond, double& frameTimeMilliseconds,
	std::string& error) {
	if (!impl_) return true;
	const auto frameStart = std::chrono::steady_clock::now();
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
	world.rebuildDirtyMeshes(meshRebuildBudget);
	const float clearColor[] = {0.07f, 0.08f, 0.1f, 1.0f};
	impl_->context->ClearRenderTargetView(impl_->renderTarget.Get(), clearColor);
	impl_->context->ClearDepthStencilView(impl_->depthView.Get(),
		D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
	impl_->context->OMSetRenderTargets(1, impl_->renderTarget.GetAddressOf(),
		impl_->depthView.Get());
	impl_->context->OMSetDepthStencilState(impl_->depthStencil.Get(), 0);
	impl_->context->RSSetState(wireframe ? impl_->wireframeRasterizer.Get()
		: impl_->rasterizer.Get());
	impl_->context->IASetInputLayout(impl_->inputLayout.Get());
	impl_->context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	impl_->context->VSSetShader(impl_->vertexShader.Get(), nullptr, 0);
	impl_->context->PSSetShader(impl_->pixelShader.Get(), nullptr, 0);
	impl_->context->GSSetShader(wireframe ? impl_->geometryShader.Get() : nullptr,
		nullptr, 0);
	impl_->context->VSSetConstantBuffers(0, 1, impl_->constants.GetAddressOf());
	impl_->context->GSSetConstantBuffers(0, 1, impl_->constants.GetAddressOf());
	impl_->context->PSSetConstantBuffers(0, 1, impl_->constants.GetAddressOf());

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

	for (const auto& chunkKey : world.mortonOrderedChunkKeys()) {
		const auto chunkEntry = world.chunks().find(chunkKey);
		if (chunkEntry == world.chunks().end()) continue;
		const auto& chunk = chunkEntry->second;
		if (chunk.dirty && chunk.meshRevision == 0) continue;
		const int lod = selectLod(chunkKey, camera, globalVoxelGridScale);
		const Mesh& mesh = chunk.lodMeshes[static_cast<std::size_t>(lod)];
		if (mesh.indexCount() == 0) continue;

		const XMMATRIX worldMatrix = XMMatrixScaling(globalVoxelGridScale,
			globalVoxelGridScale, globalVoxelGridScale) * XMMatrixTranslation(
				static_cast<float>(chunkKey.x * ChunkSize) * globalVoxelGridScale,
				static_cast<float>(chunkKey.y * ChunkSize) * globalVoxelGridScale,
				static_cast<float>(chunkKey.z * ChunkSize) * globalVoxelGridScale);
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
			if (gpu.revision != chunk.meshRevision || !gpu.vertices || !gpu.indices) {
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
					return false;
				}
				gpu.indexCount = static_cast<UINT>(batch.indices.size());
				gpu.revision = chunk.meshRevision;
			}

			const auto color = materialColor(batch.material);
			constants.materialColor = wireframe
				? XMFLOAT4{1.0f, 0.62f, 0.12f, 1.0f}
				: XMFLOAT4{color[0], color[1], color[2], color[3]};
			impl_->context->UpdateSubresource(impl_->constants.Get(), 0, nullptr,
				&constants, 0, 0);
			const UINT stride = sizeof(Vertex);
			constexpr UINT offset = 0;
			impl_->context->IASetVertexBuffers(0, 1, gpu.vertices.GetAddressOf(),
				&stride, &offset);
			impl_->context->IASetIndexBuffer(gpu.indices.Get(), DXGI_FORMAT_R32_UINT, 0);
			impl_->context->DrawIndexed(gpu.indexCount, 0, 0);
		}
	}

	for (auto item = impl_->gpuMeshes.begin(); item != impl_->gpuMeshes.end();) {
		const auto chunk = world.chunks().find(item->first.chunk);
		if (chunk == world.chunks().end()) {
			item = impl_->gpuMeshes.erase(item);
		} else {
			++item;
		}
	}

	const HRESULT presentResult = impl_->swapChain->Present(1, 0);
	if (FAILED(presentResult)) {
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
	frameTimeMilliseconds = impl_->smoothedFrameTimeMilliseconds;
	framesPerSecond = frameTimeMilliseconds > 0.0 ? 1000.0 / frameTimeMilliseconds : 0.0;
	return true;
}

void D3D11Viewport::destroy() noexcept {
	if (!impl_) return;
	impl_->gpuMeshes.clear();
	impl_->context.Reset();
	impl_->swapChain.Reset();
	impl_->renderTarget.Reset();
	impl_->depthView.Reset();
	impl_->depthTexture.Reset();
	impl_->inputLayout.Reset();
	impl_->vertexShader.Reset();
	impl_->pixelShader.Reset();
	impl_->geometryShader.Reset();
	impl_->wireframeRasterizer.Reset();
	impl_->constants.Reset();
	impl_->rasterizer.Reset();
	impl_->depthStencil.Reset();
	if (impl_->window != nullptr && IsWindow(impl_->window)) {
		DestroyWindow(impl_->window);
		impl_->window = nullptr;
	}
}

}
