#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
using Microsoft::WRL::ComPtr;

void check(HRESULT result, const char* operation) {
	if (FAILED(result)) throw std::runtime_error(operation);
}

// Matches b1 in RayTraceLighting.hlsl. Each row is a float4, including the
// four rows of inverseViewProjection, so the test uses the real shader ABI.
using Constants = std::array<std::array<float, 4>, 21>;

ComPtr<ID3D11ComputeShader> compile(ID3D11Device* device,
	const std::string& source, const char* entry) {
	ComPtr<ID3DBlob> code, diagnostics;
	const HRESULT result = D3DCompile(source.data(), source.size(), "lighting-regression",
		nullptr, nullptr, entry, "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS
		| D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &diagnostics);
	if (FAILED(result) && diagnostics) {
		std::cerr << static_cast<const char*>(diagnostics->GetBufferPointer()) << '\n';
	}
	check(result, "Compile lighting regression shader");
	ComPtr<ID3D11ComputeShader> shader;
	check(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(),
		nullptr, &shader), "Create lighting regression shader");
	return shader;
}
}

bool runLightingShaderTests() {
	try {
		const auto path = std::filesystem::absolute(std::filesystem::path(__FILE__))
			.parent_path().parent_path() / "RayTraceLighting.hlsl";
		std::ifstream file(path, std::ios::binary);
		if (!file) throw std::runtime_error("Could not open lighting shader for regression tests");
		std::string source((std::istreambuf_iterator<char>(file)), {});
		// Call the production functions, including the production temporal blend.
		source += R"(
RWStructuredBuffer<float4> TestResults : register(u2);
[numthreads(1, 1, 1)]
void TestGeodesic(uint3 id : SV_DispatchThreadID) {
    GeodesicTrace ray = TraceGeodesic(float3(0, 0, 1), float3(0, 0, 1), 1.0);
    TestResults[0] = float4(ray.worldPosition, ray.captured ? 1.0 : 0.0);
}
[numthreads(1, 1, 1)]
void TestHistory(uint3 id : SV_DispatchThreadID) {
    TraceLighting(uint3(0, 0, 0));
}
[numthreads(1, 1, 1)]
void TestComposite(uint3 id : SV_DispatchThreadID) {
    FullscreenOutput input;
    input.position = float4(0, 0, 0, 1);
    input.uv = float2(0.5, 0.5);
    TestResults[0] = CompositePS(input);
}
)";
		ComPtr<ID3D11Device> device;
		ComPtr<ID3D11DeviceContext> context;
		D3D_FEATURE_LEVEL level{};
		check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
			D3D11_SDK_VERSION, &device, &level, &context), "Create WARP test device");
		const auto geodesic = compile(device.Get(), source, "TestGeodesic");
		const auto history = compile(device.Get(), source, "TestHistory");
		const auto composite = compile(device.Get(), source, "TestComposite");

		Constants constants{};
		for (int row = 0; row < 4; ++row) constants[row][row] = 1.0f;
		constants[4] = {0, 0, -2, 1}; // camera position
		constants[14] = {0, 0, 0, 0.01f}; // spacetime radius
		constants[20] = {0.001f, 0.000001f, 0.5f, 8}; // eight integration steps
		D3D11_BUFFER_DESC cbDesc{};
		cbDesc.ByteWidth = sizeof(constants);
		cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		ComPtr<ID3D11Buffer> cb;
		check(device->CreateBuffer(&cbDesc, nullptr, &cb), "Create test constants");
		context->CSSetConstantBuffers(1, 1, cb.GetAddressOf());

		D3D11_BUFFER_DESC resultDesc{};
		resultDesc.ByteWidth = 4 * sizeof(float);
		resultDesc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
		resultDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		resultDesc.StructureByteStride = 4 * sizeof(float);
		ComPtr<ID3D11Buffer> resultBuffer, stagingBuffer;
		check(device->CreateBuffer(&resultDesc, nullptr, &resultBuffer), "Create result buffer");
		ComPtr<ID3D11UnorderedAccessView> resultUav;
		check(device->CreateUnorderedAccessView(resultBuffer.Get(), nullptr, &resultUav),
			"Create result UAV");
		resultDesc.Usage = D3D11_USAGE_STAGING;
		resultDesc.BindFlags = resultDesc.MiscFlags = resultDesc.StructureByteStride = 0;
		resultDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		check(device->CreateBuffer(&resultDesc, nullptr, &stagingBuffer), "Create staging buffer");
		context->CSSetUnorderedAccessViews(2, 1, resultUav.GetAddressOf(), nullptr);
		const auto dispatch = [&](ID3D11ComputeShader* shader) {
			context->UpdateSubresource(cb.Get(), 0, nullptr, constants.data(), 0, 0);
			context->CSSetShader(shader, nullptr, 0);
			context->Dispatch(1, 1, 1);
		};
		const auto readBuffer = [&] {
			context->CopyResource(stagingBuffer.Get(), resultBuffer.Get());
			D3D11_MAPPED_SUBRESOURCE mapped{};
			check(context->Map(stagingBuffer.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Read test result");
			std::array<float, 4> result{};
			std::copy_n(static_cast<const float*>(mapped.pData), 4, result.begin());
			context->Unmap(stagingBuffer.Get(), 0);
			return result;
		};
		dispatch(geodesic.Get());
		const auto ray = readBuffer();
		// A radial outgoing ray has zero angular momentum and advances .002 per
		// iteration. Without the counter increment it travels the whole metre.
		if (std::abs(ray[2] - 1.016f) > 0.001f) {
			throw std::runtime_error("Geodesic ignored its integration step limit");
		}

		D3D11_TEXTURE2D_DESC textureDesc{};
		textureDesc.Width = textureDesc.Height = textureDesc.MipLevels = textureDesc.ArraySize = 1;
		textureDesc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
		textureDesc.SampleDesc.Count = 1;
		textureDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		const float historyPixel[] = {0.1f, 0.2f, 0.3f, 1};
		D3D11_SUBRESOURCE_DATA initial{historyPixel, sizeof(historyPixel), 0};
		ComPtr<ID3D11Texture2D> historyTexture, outputTexture, stagingTexture;
		check(device->CreateTexture2D(&textureDesc, &initial, &historyTexture), "Create history texture");
		ComPtr<ID3D11ShaderResourceView> historySrv;
		check(device->CreateShaderResourceView(historyTexture.Get(), nullptr, &historySrv), "Create history SRV");
		context->CSSetShaderResources(3, 1, historySrv.GetAddressOf());
		context->CSSetShaderResources(5, 1, historySrv.GetAddressOf());
		textureDesc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
		check(device->CreateTexture2D(&textureDesc, nullptr, &outputTexture), "Create output texture");
		ComPtr<ID3D11UnorderedAccessView> outputUav;
		check(device->CreateUnorderedAccessView(outputTexture.Get(), nullptr, &outputUav), "Create output UAV");
		context->CSSetUnorderedAccessViews(0, 1, outputUav.GetAddressOf(), nullptr);
		textureDesc.BindFlags = 0;
		textureDesc.Usage = D3D11_USAGE_STAGING;
		textureDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		check(device->CreateTexture2D(&textureDesc, nullptr, &stagingTexture), "Create staging texture");
		const auto readTexture = [&] {
			context->CopyResource(stagingTexture.Get(), outputTexture.Get());
			D3D11_MAPPED_SUBRESOURCE mapped{};
			check(context->Map(stagingTexture.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Read history result");
			std::array<float, 4> result{};
			std::copy_n(static_cast<const float*>(mapped.pData), 4, result.begin());
			context->Unmap(stagingTexture.Get(), 0);
			return result;
		};
		constants[14][3] = 0; // no spacetime for the history test
		constants[15] = {0.85f, 1, 0, 0}; // history weight, exposure, reset, debug
		constants[17] = {1, 1, 16, 256}; // target size
		dispatch(history.Get());
		const auto atOne = readTexture();
		constants[15][1] = 2;
		dispatch(history.Get());
		const auto atTwo = readTexture();
		for (int channel = 0; channel < 3; ++channel) {
			if (!std::isfinite(atOne[channel]) || atOne[channel] <= 0
				|| std::abs(atOne[channel] - atTwo[channel]) > 0.00001f) {
				throw std::runtime_error("Temporal history contains exposed radiance");
			}
		}
		D3D11_SAMPLER_DESC samplerDesc{};
		samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
		ComPtr<ID3D11SamplerState> sampler;
		check(device->CreateSamplerState(&samplerDesc, &sampler), "Create composite sampler");
		context->CSSetSamplers(0, 1, sampler.GetAddressOf());
		constants[15][1] = 1;
		dispatch(composite.Get());
		const auto compositeOne = readBuffer();
		constants[15][1] = 2;
		dispatch(composite.Get());
		const auto compositeTwo = readBuffer();
		for (int channel = 0; channel < 3; ++channel) {
			if (!(compositeTwo[channel] > compositeOne[channel] && compositeOne[channel] > 0)) {
				throw std::runtime_error("Composite pass did not apply exposure");
			}
		}
		std::cout << "GPU lighting step-limit, history and exposure checks passed\n";
		return true;
	} catch (const std::exception& error) {
		std::cerr << "Lighting shader test failed: " << error.what() << '\n';
		return false;
	}
}
