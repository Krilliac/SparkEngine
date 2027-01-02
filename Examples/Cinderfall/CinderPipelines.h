#pragma once

#include "Graphics/RHI/D3D12/D3D12Device.h"
#include "Common.h"
#include <dxcapi.h>

#include <bit>
#include <format>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace CinderDX12
{
    using Microsoft::WRL::ComPtr;
    namespace fs = std::filesystem;

    inline void Check(HRESULT result, const char* operation)
    {
        if (FAILED(result))
            throw std::runtime_error(std::format("{} failed (HRESULT 0x{:08X})", operation, static_cast<UINT>(result)));
    }

    inline fs::path ExecutableDirectory()
    {
        wchar_t exe[32768];
        const DWORD length = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
        if (!length || length >= std::size(exe))
            throw std::runtime_error("Cannot locate executable");
        return fs::path(exe).parent_path();
    }

    // Only Ultra requires DXC. Keep the module loaded until all DXC COM objects
    // have gone away. Bytecode is owned by the host during PSO creation.
    class ShaderCompiler
    {
      public:
        ShaderCompiler(ID3D12Device* device, bool ultra)
        {
            if (!ultra)
                return;
            D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_5};
            D3D12_FEATURE_DATA_D3D12_OPTIONS5 features{};
            if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model))) ||
                model.HighestShaderModel < D3D_SHADER_MODEL_6_5 ||
                FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &features, sizeof(features))) ||
                features.RaytracingTier < D3D12_RAYTRACING_TIER_1_1)
                throw std::runtime_error("Ultra requires SM 6.5 and DXR 1.1. Use --backend dx12 on this adapter.");

            m_module.reset(LoadLibraryExW(L"dxcompiler.dll", nullptr,
                                          LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32));
            const auto create =
                m_module ? std::bit_cast<DxcCreateInstanceProc>(GetProcAddress(m_module.get(), "DxcCreateInstance"))
                         : nullptr;
            if (!create)
                throw std::runtime_error("Ultra requires dxcompiler.dll and dxil.dll next to Cinderfall.exe");
            Check(create(CLSID_DxcUtils, IID_PPV_ARGS(&m_utils)), "Create DXC utilities");
            Check(create(CLSID_DxcCompiler, IID_PPV_ARGS(&m_compiler)), "Create DXC compiler");
            Check(m_utils->CreateDefaultIncludeHandler(&m_includes), "Create DXC include handler");
        }

        std::vector<BYTE> Compile(const wchar_t* name, const char* entry, const char* stage) const
        {
            const auto shader = m_directory / name;
            if (!m_compiler)
            {
                ComPtr<ID3DBlob> code, diagnostics;
                const auto profile = std::format("{}_5_0", stage);
                const auto hr = D3DCompileFromFile(
                    shader.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, profile.c_str(),
                    D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_IEEE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                    &code, &diagnostics);
                if (diagnostics)
                    std::cerr << static_cast<const char*>(diagnostics->GetBufferPointer()) << '\n';
                Check(hr, entry);
                const auto* bytes = static_cast<const BYTE*>(code->GetBufferPointer());
                return {bytes, bytes + code->GetBufferSize()};
            }

            const std::wstring wideEntry = fs::path(entry).wstring();
            const std::wstring profile = fs::path(stage).wstring() + L"_6_5";
            LPCWSTR args[] = {shader.c_str(),      L"-E", wideEntry.c_str(), L"-T",  profile.c_str(), L"-I",
                              m_directory.c_str(), L"-D", L"ULTRA=1",        L"-O3", L"-HV",          L"2018"};
            ComPtr<IDxcBlobEncoding> source;
            Check(m_utils->LoadFile(shader.c_str(), nullptr, &source), "Load DXC source");
            DxcBuffer input{source->GetBufferPointer(), source->GetBufferSize(), DXC_CP_UTF8};
            ComPtr<IDxcResult> result;
            Check(m_compiler->Compile(&input, args, static_cast<UINT32>(std::size(args)), m_includes.Get(),
                                      IID_PPV_ARGS(&result)),
                  "Run DXC");
            ComPtr<IDxcBlobUtf8> diagnostics;
            Check(result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&diagnostics), nullptr), "Read DXC diagnostics");
            if (diagnostics && diagnostics->GetStringLength())
                std::cerr << diagnostics->GetStringPointer() << '\n';
            HRESULT hr = E_FAIL;
            Check(result->GetStatus(&hr), "Read DXC status");
            Check(hr, entry);
            ComPtr<IDxcBlob> code;
            Check(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&code), nullptr), "Read DXIL");
            const auto* bytes = static_cast<const BYTE*>(code->GetBufferPointer());
            return {bytes, bytes + code->GetBufferSize()};
        }

      private:
        fs::path m_directory = ExecutableDirectory();
        std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> m_module{nullptr, &FreeLibrary};
        ComPtr<IDxcUtils> m_utils;
        ComPtr<IDxcCompiler3> m_compiler;
        ComPtr<IDxcIncludeHandler> m_includes;
    };

    // b0 contains the eight frame constants. Structured buffers and the TLAS
    // bind by GPU address. Only the temporal textures need a descriptor table.
    inline ComPtr<ID3D12RootSignature> Root(ID3D12Device* device, UINT srvs, UINT uavs, bool textures = false)
    {
        D3D12_ROOT_PARAMETER params[6]{};
        UINT count = 0;
        auto& constants = params[count++];
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        constants.Constants.Num32BitValues = 8;
        for (UINT i = 0; i < srvs; ++i)
        {
            auto& srv = params[count++];
            srv.ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            srv.Descriptor.ShaderRegister = i;
        }
        for (UINT i = 0; i < uavs; ++i)
        {
            auto& uav = params[count++];
            uav.ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            uav.Descriptor.ShaderRegister = i;
        }
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 0, 0, 0};
        if (textures)
        {
            auto& table = params[count++];
            table.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            table.DescriptorTable = {1, &range};
        }
        D3D12_ROOT_SIGNATURE_DESC signature{};
        signature.NumParameters = count;
        signature.pParameters = params;
        ComPtr<ID3DBlob> blob;
        Check(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr),
              "Serialize root signature");
        ComPtr<ID3D12RootSignature> root;
        Check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)),
              "Create root signature");
        return root;
    }

    struct Pipelines
    {
        ComPtr<ID3D12RootSignature> computeRoot, sceneRoot, resolveRoot;
        ComPtr<ID3D12PipelineState> clear, cull, particles, scene, resolve;

        Pipelines(ID3D12Device* device, const Options& options)
        {
            ShaderCompiler compiler(device, options.ultra);
            computeRoot = Root(device, 1, 2);
            sceneRoot = Root(device, options.ultra ? 5 : 4, 0);
            resolveRoot = Root(device, 0, 0, true);
            auto compute = [&](const char* entry, ComPtr<ID3D12PipelineState>& pipeline)
            {
                const auto cs = compiler.Compile(L"Cull.hlsl", entry, "cs");
                D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
                desc.pRootSignature = computeRoot.Get();
                desc.CS = {cs.data(), cs.size()};
                Check(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pipeline)), entry);
            };
            compute("Clear", clear);
            compute("Cull", cull);
            compute("Particles", particles);

            const auto vs = compiler.Compile(L"Cinderfall.hlsl", "VS", "vs");
            const auto ps = compiler.Compile(L"Cinderfall.hlsl", "PS", "ps");
            const auto post = compiler.Compile(L"Resolve.hlsl", "PS", "ps");
            D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
            desc.pRootSignature = sceneRoot.Get();
            desc.VS = {vs.data(), vs.size()};
            desc.PS = {ps.data(), ps.size()};
            desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            desc.RasterizerState.DepthClipEnable = TRUE;
            desc.BlendState.RenderTarget[0] = {FALSE,
                                               FALSE,
                                               D3D12_BLEND_ONE,
                                               D3D12_BLEND_ZERO,
                                               D3D12_BLEND_OP_ADD,
                                               D3D12_BLEND_ONE,
                                               D3D12_BLEND_ZERO,
                                               D3D12_BLEND_OP_ADD,
                                               D3D12_LOGIC_OP_NOOP,
                                               D3D12_COLOR_WRITE_ENABLE_ALL};
            desc.SampleMask = UINT_MAX;
            desc.SampleDesc.Count = 1;
            desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            desc.NumRenderTargets = 2;
            desc.RTVFormats[0] = desc.RTVFormats[1] = DXGI_FORMAT_R16G16B16A16_FLOAT;
            Check(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&scene)), "Create scene pipeline");

            desc.pRootSignature = resolveRoot.Get();
            desc.PS = {post.data(), post.size()};
            desc.RTVFormats[0] = OutputFormat(options.hdr);
            Check(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&resolve)), "Create resolve pipeline");
        }
    };
} // namespace CinderDX12
