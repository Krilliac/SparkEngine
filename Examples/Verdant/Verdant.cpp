#include "../Cinderfall/CinderFrames.h"
#include <chrono>
#include <fstream>
#include <cmath>
#include <format>
#include <optional>
#include "Audio.h"
#include <DirectXMath.h>
#include "Stream.h"
#include "../../SparkEngine/Source/Engine/Cinematic/EnvironmentPreset.h"
#include <dxgi1_4.h>
namespace Verdant
{
    using namespace CinderDX12;
    using Clock = std::chrono::steady_clock;
    constexpr std::array ProofSeconds{1u, 5u, 9u, 13u, 17u, 21u, 25u, 29u, 32u, 36u, 40u, 44u, 47u};
    struct Settings : Options
    {
        bool proof = false, tour = false, clusters = false, checkStream = false, noReflection = false, puddles = true;
        UINT gi = 2, profileCount = 0;
        float weather = -1, wind = 1, intensity = 1;
        fs::path profile, audioOut;
        bool checkAudio = false;
        UINT Frame(UINT i) const { return proof ? ProofSeconds.at(i) * fps : start + i; }
    };
    Settings Parse(int argc, wchar_t** argv)
    {
        Settings o;
        o.fps = 60;
        std::vector<std::wstring_view> args;
        int first = 1;
        if (argc >= 2 && std::wstring_view(argv[1]) == L"--preset")
        {
            Spark::Cinematic::EnvironmentPreset preset;
            if (argc < 3 || !preset.Load(fs::path(argv[2])))
                throw std::invalid_argument("Cannot read environment preset");
            o.tour = preset.tour;
            o.noReflection = !preset.reflections;
            o.puddles = preset.puddles;
            o.clusters = preset.clusters;
            o.weather = preset.weather;
            o.wind = preset.wind;
            o.intensity = preset.intensity;
            o.gi = preset.gi;
            first = 3;
        }
        for (int a = first; a < argc; ++a)
        {
            std::wstring_view arg = argv[a];
            if (arg == L"--tour")
                o.tour = true;
            else if (arg == L"--no-puddles")
                o.puddles = false;
            else if (arg == L"--clusters")
                o.clusters = true;
            else if (arg == L"--no-gi")
                o.gi = 0;
            else if (arg == L"--one-bounce")
                o.gi = 1;
            else if (arg == L"--no-reflections")
                o.noReflection = true;
            else if (arg == L"--check-stream" && argc == 2)
                o.checkStream = true;
            else
                args.push_back(arg);
        }
        if (args.empty())
            return o;
        const auto mode = args[0];
        auto read = [&](size_t i, UINT low, UINT high)
        {
            const auto s = args.at(i);
            if (s.empty() || s.size() > 9 || s.find_first_not_of(L"0123456789") != s.npos)
                throw std::invalid_argument("Expected an unsigned integer");
            const auto n = std::stoul(std::wstring(s));
            if (n < low || n > high)
                throw std::invalid_argument("Argument out of range");
            return static_cast<UINT>(n);
        };
        if (mode == L"--check-audio" && args.size() == 1)
        {
            o.checkAudio = true;
            return o;
        }
        if (mode == L"--audio" && args.size() == 2)
        {
            o.audioOut = args[1];
            if (o.audioOut.empty() || fs::exists(o.audioOut))
                throw std::invalid_argument("Use a new output WAV path");
            return o;
        }
        if (mode == L"--live-profile" && args.size() == 3)
        {
            o.profile = args[1];
            if (o.profile.empty() || fs::exists(o.profile))
                throw std::invalid_argument("Use a new live profile CSV path");
            o.profileCount = read(2, 60, 6000);
            o.width = 1280;
            o.height = 720;
            return o;
        }
        o.benchmark = mode == L"--benchmark";
        const size_t offset = o.benchmark ? 1 : 2;
        if (mode == L"--proof" && (args.size() == 2 || args.size() == 3))
        {
            o.proof = true;
            o.width = 960;
            o.height = 540;
            o.count = static_cast<UINT>(ProofSeconds.size());
            if (args.size() == 3)
                o.quality = read(2, 1, 1);
        }
        else if ((mode == L"--capture" || o.benchmark) && (args.size() == offset + 5 || args.size() == offset + 6))
        {
            o.fps = read(offset + 2, 1, 240);
            o.start = read(offset, 0, 48 * o.fps - 1);
            o.count = read(offset + 1, 1, 48 * o.fps - o.start);
            o.width = read(offset + 3, 1, 8192);
            o.height = read(offset + 4, 1, 8192);
            if (args.size() == offset + 6)
                o.quality = read(offset + 5, 1, 1);
        }
        else
            throw std::invalid_argument(
                "Verdant [--proof DIR | (--capture DIR | --benchmark) START COUNT FPS WIDTH HEIGHT [1]]");
        if (!o.benchmark)
        {
            o.directory = args[1];
            if (!fs::is_directory(o.directory))
                throw std::invalid_argument("Capture directory must exist");
        }
        return o;
    }

    using namespace DirectX;
    struct Constants
    {
        XMFLOAT3 eye;
        float time;
        XMFLOAT3 forward;
        float aspect;
        XMFLOAT3 right;
        float tanHalf;
        XMFLOAT3 up;
        UINT pass;
        float width, height, storm, wet;
        XMFLOAT3 sun;
        float flash;
        UINT gi, iteration;
        float wind, intensity;
        float reflectionHeight;
        UINT reflecting, reflections, puddles;
    };
    static_assert(sizeof(Constants) == 128);
    Constants Camera(float t, float width, float height, const Settings& settings)
    {
        const auto smooth = [](float a, float b, float t)
        {
            const float x = std::clamp((t - a) / (b - a), 0.f, 1.f);
            return x * x * (3 - 2 * x);
        };
        const float storm = smooth(15, 32, t) * (1 - .42f * smooth(42, 48, t));
        const auto strike = [&](float start)
        {
            float x = t - start;
            return x < 0 ? 0.f : std::exp(-x * 12.f) + .48f * std::exp(-std::abs(x - .18f) * 45);
        };
        Constants c{};
        c.time = t;
        c.width = width;
        c.height = height;
        c.aspect = width / height;
        c.storm = storm;
        c.wet = smooth(21, 38, t);
        c.flash = strike(32) + strike(40.5f);
        XMFLOAT3 target;
        c.tanHalf = .51f;
        if (t < 12)
        {
            float z = -18 + 1.7f * t;
            c.eye = {1.75f * std::sin(.134f * z) + .65f * std::sin(t * .45f), 1.2f + .35f * std::cos(t * .51f), z};
            target = {1.75f * std::sin(.134f * (z + 8)) + .9f * std::cos(.44f * t), 2.6f + .85f * std::sin(.48f * t),
                      z + 9};
        }
        else if (t < 22)
        {
            float u = (t - 12) / 10;
            c.eye = {-11 + 14 * u, 47 - 10 * u, 7 + 30 * u};
            target = {.5f, 19 - 8 * u, 52};
            c.tanHalf = .498f;
        }
        else if (t < 32)
        {
            float u = (t - 22) / 10;
            c.eye = {1.8f - 3.4f * u, 1.5f + .9f * u, 18 + 16 * u};
            target = {-3.1f + 4 * u, 2 + 5 * u, 30 + 18 * u};
        }
        else if (t < 41)
        {
            float u = (t - 32) / 9;
            c.eye = {-4 + 7 * u, .92f + .45f * u, 35 + 10 * u};
            target = {0, 5 + 6 * u, 52};
            c.tanHalf = .645f;
        }
        else
        {
            float u = (t - 41) / 7;
            c.eye = {5.2f - 8 * u, 6 + 25 * u, 41 - 3 * u};
            target = {0, 6 + 12 * u, 53};
            c.tanHalf = .55f;
        }
        if (settings.tour && t < 22)
        {
            // Continuous upstream run through multiple negative tile rows.
            const float u = t / 22;
            // Ease past close trees and cover more ground above the canopy.
            const float z = -354 + u * 368 - 42 * std::sin(6.2831853f * u);
            auto bend = [](float z)
            {
                const float f = std::clamp((-z - 30) / 55.f, 0.f, 1.f);
                return 1.75f * std::sin(.134f * z) +
                       f * f * (3 - 2 * f) * (8 * std::sin(.046f * z) + 4 * std::sin(.089f * z));
            };
            float rise = smooth(.5f, 6.f, t) * (1 - smooth(15, 21.95f, t));
            c.eye = {bend(z), 2.3f + 39 * rise, z};
            target = {std::lerp(bend(z + 13), bend(z) * .65f, rise), 3.1f + 24 * rise, z + 13};
            c.tanHalf = .62f;
        }
        if (t >= 27 && t < 32)
        {
            // Track the east bank as the first pools collect in the stone.
            const float u = (t - 27) / 5;
            c.eye = {1.1f - .85f * u, 1.35f - .43f * u, 22.f + 3 * u};
            target = {3.15f - .7f * u, .29f + .08f * u, 25.5f + 2.8f * u};
            c.tanHalf = .49f;
        }
        if (settings.weather >= 0)
        {
            c.storm = settings.weather;
            c.wet = settings.weather * smooth(0, 12, t);
            c.flash *= settings.weather;
        }
        c.gi = settings.gi;
        c.wind = settings.wind;
        c.intensity = settings.intensity;
        c.reflections = !settings.noReflection;
        c.puddles = settings.puddles;
        auto forward = XMVector3Normalize(XMVectorSubtract(XMLoadFloat3(&target), XMLoadFloat3(&c.eye)));
        auto right = XMVector3Normalize(XMVector3Cross(XMVectorSet(0, 1, 0, 0), forward));
        XMStoreFloat3(&c.forward, forward);
        XMStoreFloat3(&c.right, right);
        XMStoreFloat3(&c.up, XMVector3Cross(forward, right));
        XMStoreFloat3(&c.sun, XMVector3Normalize(XMVectorSet(-.43f, .55f, .71f, 0)));
        return c;
    }
    constexpr UINT ConstantCount = sizeof(Constants) / 4;
    ComPtr<ID3D12RootSignature> SceneRoot(ID3D12Device* device)
    {
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0};
        D3D12_DESCRIPTOR_RANGE reflection{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 10, 0, 0};
        D3D12_ROOT_PARAMETER parameters[11]{};
        for (UINT i = 2; i <= 4; i++)
        {
            parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            parameters[i].Descriptor.ShaderRegister = i;
        }
        for (UINT i = 5; i < 10; i++)
        {
            parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            parameters[i].Descriptor.ShaderRegister = i - 5;
        }
        parameters[10].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[10].DescriptorTable = {1, &reflection};
        parameters[10].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[0].Constants.Num32BitValues = ConstantCount;
        parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[1].DescriptorTable = {1, &range};
        parameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC signature{};
        signature.NumParameters = UINT(std::size(parameters));
        signature.pParameters = parameters;
        ComPtr<ID3DBlob> blob;
        Check(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr),
              "Serialize Verdant root");
        ComPtr<ID3D12RootSignature> root;
        Check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)),
              "Create Verdant root");
        return root;
    }

    ComPtr<ID3D12Resource> Buffer(ID3D12Device* device, UINT64 bytes, bool upload)
    {
        D3D12_HEAP_PROPERTIES props{upload ? D3D12_HEAP_TYPE_UPLOAD : D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width = bytes;
        d.Height = d.DepthOrArraySize = d.MipLevels = d.SampleDesc.Count = 1;
        d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (!upload)
            d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        ComPtr<ID3D12Resource> resource;
        Check(device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &d,
                                              upload ? D3D12_RESOURCE_STATE_GENERIC_READ
                                                     : D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                              nullptr, IID_PPV_ARGS(&resource)),
              "Create Verdant buffer");
        return resource;
    }
    struct Slot
    {
        UINT number = 0;
        std::unique_ptr<Readback> capture;
        ComPtr<ID3D12Resource> plants;
        Commands<1> commands;
        Slot(D3D12Device& spark, Texture* target) : commands(spark.GetD3D12Device(), spark.GetDirectQueue())
        {
            plants = Buffer(spark.GetD3D12Device(), 16384 * 16, true);
            if (target)
                capture = std::make_unique<Readback>(spark, Resource(*target));
        }
    };
    // This pass needs shader model 6.0, without Cinderfall Ultra's DXR requirement.
    std::vector<BYTE> Compile(const wchar_t* entry, const wchar_t* profile)
    {
        ComPtr<IDxcUtils> utils;
        ComPtr<IDxcCompiler3> compiler;
        ComPtr<IDxcIncludeHandler> includes;
        Check(DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&utils)), "Create DXC utilities");
        Check(DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler)), "Create DXC compiler");
        Check(utils->CreateDefaultIncludeHandler(&includes), "Create DXC include handler");
        const auto directory = ExecutableDirectory();
        const auto shader = directory / L"Verdant.hlsl";
        LPCWSTR args[]{shader.c_str(), L"-E", entry, L"-T", profile, L"-I", directory.c_str(), L"-O3", L"-HV", L"2018"};
        ComPtr<IDxcBlobEncoding> source;
        Check(utils->LoadFile(shader.c_str(), nullptr, &source), "Load DXC source");
        DxcBuffer input{source->GetBufferPointer(), source->GetBufferSize(), DXC_CP_UTF8};
        ComPtr<IDxcResult> result;
        Check(compiler->Compile(&input, args, static_cast<UINT32>(std::size(args)), includes.Get(),
                                IID_PPV_ARGS(&result)),
              "Run DXC");
        ComPtr<IDxcBlobUtf8> diagnostics;
        Check(result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&diagnostics), nullptr), "Read DXC diagnostics");
        if (diagnostics && diagnostics->GetStringLength())
            std::cerr << diagnostics->GetStringPointer() << '\n';
        HRESULT hr = E_FAIL;
        Check(result->GetStatus(&hr), "Read DXC status");
        Check(hr, "Compile Verdant.hlsl");
        ComPtr<IDxcBlob> code;
        Check(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&code), nullptr), "Read DXIL");
        const auto* bytes = static_cast<const BYTE*>(code->GetBufferPointer());
        return {bytes, bytes + code->GetBufferSize()};
    }
    class Renderer
    {
      public:
        Renderer(D3D12Device& spark, const Settings& o) : m_spark(spark), m_options(o)
        {
            auto* device = spark.GetD3D12Device();
            m_root = SceneRoot(device);
            m_color = Target(spark, o, true);
            m_mirror = Target(spark, o, true);
            constexpr LPCWSTR kernels[] = {L"GITerrainCS", L"GIForestCS", L"GIInjectCS", L"GIBounceCS", L"GIProbeCS"};
            for (UINT i = 0; i < 5; ++i)
            {
                m_fields[i] = Buffer(device, i == 4 ? 12582912 : 4194304, false);
                if (o.gi)
                {
                    auto cs = Compile(kernels[i], L"cs_6_0");
                    D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
                    d.pRootSignature = m_root.Get();
                    d.CS = {cs.data(), cs.size()};
                    Check(device->CreateComputePipelineState(&d, IID_PPV_ARGS(&m_compute[i])), "Radiance pipeline");
                }
            }
            D3D12_DESCRIPTOR_HEAP_DESC heapDesc{D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1};
            Check(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_dsv)), "Depth view");
            heapDesc = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 3, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
            Check(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_heap)), "Shader views");
            D3D12_HEAP_PROPERTIES gpu{D3D12_HEAP_TYPE_DEFAULT};
            D3D12_RESOURCE_DESC depth{};
            depth.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            depth.Width = o.width;
            depth.Height = o.height;
            depth.DepthOrArraySize = depth.MipLevels = 1;
            depth.Format = DXGI_FORMAT_R32_TYPELESS;
            depth.SampleDesc.Count = 1;
            depth.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
            D3D12_CLEAR_VALUE clear{};
            clear.Format = DXGI_FORMAT_D32_FLOAT;
            clear.DepthStencil.Depth = 1;
            Check(device->CreateCommittedResource(&gpu, D3D12_HEAP_FLAG_NONE, &depth, D3D12_RESOURCE_STATE_DEPTH_WRITE,
                                                  &clear, IID_PPV_ARGS(&m_depth)),
                  "Depth allocation");
            D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
            dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
            dsv.Format = DXGI_FORMAT_D32_FLOAT;
            device->CreateDepthStencilView(m_depth.Get(), &dsv, m_dsv->GetCPUDescriptorHandleForHeapStart());
            auto cpu = m_heap->GetCPUDescriptorHandleForHeapStart();
            device->CreateShaderResourceView(Resource(*m_color), nullptr, cpu);
            cpu.ptr += device->GetDescriptorHandleIncrementSize(heapDesc.Type);
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Format = DXGI_FORMAT_R32_FLOAT;
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.Texture2D.MipLevels = 1;
            device->CreateShaderResourceView(m_depth.Get(), &srv, cpu);
            cpu.ptr += device->GetDescriptorHandleIncrementSize(heapDesc.Type);
            device->CreateShaderResourceView(Resource(*m_mirror), nullptr, cpu);
            auto pipeline = [&](LPCWSTR vertex, LPCWSTR pixel, bool display, ComPtr<ID3D12PipelineState>& state)
            {
                auto vs = Compile(vertex, L"vs_6_0"), ps = Compile(pixel, L"ps_6_0");
                D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
                desc.pRootSignature = m_root.Get();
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

                desc.NumRenderTargets = 1;

                desc.RTVFormats[0] = display ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R16G16B16A16_FLOAT;
                desc.DepthStencilState.DepthEnable = !display;
                desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
                desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
                desc.DSVFormat = display ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_D32_FLOAT;
                Check(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&state)), "Verdant pipeline");
            };
            pipeline(L"VS", L"FallsPS", false, m_land);
            pipeline(L"GroveVS", L"GrovePS", false, m_grove);
            pipeline(L"WingVS", L"WingPS", false, m_wings);
            pipeline(L"VS", L"PostPS", true, m_post);
            if (o.count)
                m_output = Target(spark, o, false);
            for (auto& slot : m_slots)
                slot = std::make_unique<Slot>(spark, o.benchmark ? nullptr : m_output.get());
        }

        void Illuminate(ID3D12GraphicsCommandList* list, const Constants& c, D3D12_GPU_VIRTUAL_ADDRESS plants)
        {
            list->SetComputeRootSignature(m_root.Get());
            list->SetComputeRoot32BitConstants(0, ConstantCount, &c, 0);
            list->SetComputeRootShaderResourceView(2, plants);
            for (UINT i = 0; i < 5; ++i)
                list->SetComputeRootUnorderedAccessView(i + 5, m_fields[i]->GetGPUVirtualAddress());
            auto dispatch = [&](UINT index, UINT x, UINT y, UINT z)
            {
                list->SetPipelineState(m_compute[index].Get());
                list->Dispatch(x, y, z);
                D3D12_RESOURCE_BARRIER barrier{};
                barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                list->ResourceBarrier(1, &barrier);
            };
            dispatch(0, 16, 16, 1);
            dispatch(1, 1312, 1, 1);
            dispatch(2, 32, 16, 32);
            if (c.gi == 2)
            {
                for (UINT n = 0; n < 2; n++)
                {
                    list->SetComputeRoot32BitConstant(0, n, 25);
                    dispatch(3, 32, 16, 32);
                }
            }
            dispatch(4, 16, 8, 16);
        }

        void Draw(float time, UINT number, Texture* preview = nullptr, const Constants* custom = nullptr)
        {
            if (m_submitted - m_retired == m_slots.size())
                Retire();
            auto& slot = *m_slots[m_submitted % m_slots.size()];
            slot.number = number;
            auto* target = m_output ? m_output.get() : preview;
            if (!target || !target->GetRenderTargetView() || !Resource(*target) ||
                Resource(*target)->GetDesc().Format != DXGI_FORMAT_R8G8B8A8_UNORM)
                throw std::runtime_error("Invalid Spark RGBA8 target");

            auto* resource = Resource(*target);
            const auto values =
                custom ? *custom : Camera(time, float(m_options.width), float(m_options.height), m_options);
            const auto& tiles = m_world.Update(values.eye.x, values.eye.z);
            static_assert(sizeof(Plant) == 16);
            if (tiles.size() != 512 + 64 + 1024 + 1536 + 4096 + 256)
                throw std::runtime_error("Stream layout mismatch");
            void* mapped = nullptr;
            const D3D12_RANGE empty{};
            Check(slot.plants->Map(0, &empty, &mapped), "Map streamed instances");
            std::memcpy(mapped, tiles.data(), tiles.size() * sizeof(Plant));
            slot.plants->Unmap(0, nullptr);
            auto plants = slot.plants->GetGPUVirtualAddress();
            auto* list = slot.commands.Begin();
            if (values.gi)
                Illuminate(list, values, plants);
            auto* field = m_fields[values.gi == 2 ? 3 : 1].Get();
            auto* probes = m_fields[4].Get();
            const auto shading = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            const auto write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            Transition(list, field, write, shading);
            Transition(list, probes, write, shading);
            auto heap = m_heap.Get();
            list->SetDescriptorHeaps(1, &heap);
            list->SetGraphicsRootSignature(m_root.Get());
            list->SetGraphicsRootShaderResourceView(2, plants);
            list->SetGraphicsRootShaderResourceView(3, probes->GetGPUVirtualAddress());
            list->SetGraphicsRootShaderResourceView(4, field->GetGPUVirtualAddress());
            const D3D12_VIEWPORT viewport{0, 0, values.width, values.height, 0, 1};
            const D3D12_RECT rect{0, 0, LONG(m_options.width), LONG(m_options.height)};
            const auto view = Rtv(*target);
            Transition(list, resource, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
            list->RSSetViewports(1, &viewport);
            list->RSSetScissorRects(1, &rect);
            list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

            const auto hdr = Rtv(*m_color);
            const auto depth = m_dsv->GetCPUDescriptorHandleForHeapStart();
            Transition(list, Resource(*m_color), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
            auto vegetation = [&](bool mirror)
            {
                list->SetPipelineState(m_grove.Get());
                constexpr UINT draws[][2] = {{576, 736}, {108, 8320}, {240, 1280}, {6, 122880}, {72, 1152},
                                             {72, 9216}, {36, 12288}, {12, 49152}, {18, 4096},  {0, 0},
                                             {576, 576}, {108, 6656}, {240, 1024}, {6, 98304},  {72, 768},
                                             {72, 9216}, {36, 12288}, {12, 32768}, {18, 4096}};
                for (UINT i = 0; i < std::size(draws); ++i)
                {
                    if (!draws[i][1])
                        continue;
                    bool leaves = !mirror && !m_options.clusters && i % 10 == 3;
                    list->SetGraphicsRoot32BitConstant(0, leaves ? 20 + i / 10 : i, 15);
                    list->DrawInstanced(draws[i][0], draws[i][1] * (leaves ? 14 : 1), 0, 0);
                }
            };
            auto* mirror = Resource(*m_mirror);
            Transition(list, mirror, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
            auto reflected = values;
            reflected.reflectionHeight = values.eye.z > 54.5f ? 24.f : 0.f;
            reflected.eye.y = 2 * reflected.reflectionHeight - values.eye.y;
            reflected.forward.y *= -1;
            reflected.right.y *= -1;
            reflected.up.y *= -1;
            reflected.reflecting = 1;
            auto mirrorRtv = Rtv(*m_mirror);
            const float clear[4]{};
            list->ClearRenderTargetView(mirrorRtv, clear, 0, nullptr);
            if (values.reflections)
            {
                list->ClearDepthStencilView(depth, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
                list->OMSetRenderTargets(1, &mirrorRtv, FALSE, &depth);
                list->SetGraphicsRoot32BitConstants(0, ConstantCount, &reflected, 0);
                vegetation(true);
            }
            list->OMSetRenderTargets(1, &hdr, FALSE, &depth);
            Transition(list, mirror, D3D12_RESOURCE_STATE_RENDER_TARGET, shading);
            auto table = m_heap->GetGPUDescriptorHandleForHeapStart();
            table.ptr += 2ull * m_spark.GetD3D12Device()->GetDescriptorHandleIncrementSize(
                                    D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            list->SetGraphicsRootDescriptorTable(10, table);
            list->ClearDepthStencilView(depth, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
            list->SetGraphicsRoot32BitConstants(0, ConstantCount, &values, 0);
            list->SetPipelineState(m_land.Get());
            list->DrawInstanced(3, 1, 0, 0);
            vegetation(false);
            list->SetPipelineState(m_wings.Get());
            list->DrawInstanced(12, 470, 0, 0);
            list->OMSetRenderTargets(1, &view, FALSE, nullptr);
            Transition(list, Resource(*m_color), D3D12_RESOURCE_STATE_RENDER_TARGET,
                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            Transition(list, m_depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE,
                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

            list->SetGraphicsRootDescriptorTable(1, m_heap->GetGPUDescriptorHandleForHeapStart());
            list->SetPipelineState(m_post.Get());
            list->DrawInstanced(3, 1, 0, 0);
            Transition(list, Resource(*m_color), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                       D3D12_RESOURCE_STATE_COMMON);
            Transition(list, m_depth.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                       D3D12_RESOURCE_STATE_DEPTH_WRITE);
            Transition(list, mirror, shading, D3D12_RESOURCE_STATE_COMMON);
            Transition(list, probes, shading, write);
            Transition(list, field, shading, write);
            slot.commands.timer.Mark(list);
            if (slot.capture)
            {
                Transition(list, resource, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
                slot.capture->Copy(list, resource);
                Transition(list, resource, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
            }
            else
                Transition(list, resource, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
            slot.commands.Submit();
            ++m_submitted;
        }

        void Finish()
        {
            while (m_retired < m_submitted)
                Retire();
            if (m_options.count && m_retired != m_options.count)
                throw std::runtime_error("Incomplete capture");
            m_world.Report();
            if (m_retired)
                std::cout << std::format("Completed {} frames, GPU draw {:.3f} ms/frame\n", m_retired,
                                         m_gpuMs / m_retired);
        }

      private:
        void Retire()
        {
            auto& slot = *m_slots[m_retired % m_slots.size()];
            slot.commands.Complete();
            Check(m_spark.GetD3D12Device()->GetDeviceRemovedReason(), "GPU execution");
            m_gpuMs += slot.commands.timer.ReadMilliseconds(1)[0];
            if (m_options.count && slot.number != m_options.Frame(m_retired))
                throw std::runtime_error("Unexpected frame ID");
            if (slot.capture)
            {
                const auto name = std::format("frame-{:05}.bmp", slot.number);
                slot.capture->Save(m_options.directory / name);
                if (m_options.proof || !m_retired || (m_retired + 1) % m_options.fps == 0 ||
                    m_retired + 1 == m_options.count)
                    std::cout << std::format("{} {}/{}\n", name, m_retired + 1, m_options.count) << std::flush;
            }
            ++m_retired;
        }
        D3D12Device& m_spark;
        const Settings& m_options;

        ComPtr<ID3D12RootSignature> m_root;
        ComPtr<ID3D12PipelineState> m_land, m_grove, m_wings, m_post;
        ComPtr<ID3D12DescriptorHeap> m_heap, m_dsv;
        ComPtr<ID3D12Resource> m_depth;
        WorldStream m_world;
        std::array<ComPtr<ID3D12Resource>, 5> m_fields;
        std::array<ComPtr<ID3D12PipelineState>, 5> m_compute;
        std::unique_ptr<Texture> m_mirror;
        std::unique_ptr<Texture> m_color;
        std::unique_ptr<Texture> m_output;
        std::array<std::unique_ptr<Slot>, 3> m_slots;
        UINT m_submitted = 0, m_retired = 0;
        double m_gpuMs = 0;
    };

    void Offscreen(Renderer& renderer, const Settings& opts)
    {
        const auto begin = Clock::now();
        for (UINT i = 0; i < opts.count; ++i)
        {
            const UINT frame = opts.Frame(i);
            renderer.Draw(float(frame) / float(opts.fps), frame);
        }
        renderer.Finish();
        const double elapsed = std::chrono::duration<double>(Clock::now() - begin).count();
        std::cout << std::format("capture={} wall_s={:.4f} submitted_fps={:.2f}\n", !opts.benchmark, elapsed,
                                 opts.count / elapsed);
    }

    LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM key, LPARAM data)
    {
        if (message == WM_CLOSE || (message == WM_KEYDOWN && key == VK_ESCAPE))
        {
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(window, message, key, data);
    }

    void Preview(D3D12Device& spark, Renderer& renderer, const Settings& opts)
    {
        SetProcessDPIAware();
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"Verdant";
        wc.lpfnWndProc = WindowProc;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        if (!RegisterClassW(&wc))
            throw std::runtime_error("Window registration failed");
        constexpr DWORD style = WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
        RECT rect{0, 0, static_cast<LONG>(opts.width), static_cast<LONG>(opts.height)};
        AdjustWindowRect(&rect, style, FALSE);
        HWND window = CreateWindowExW(0, wc.lpszClassName,
                                      L"Verdant | F free camera | WASD / QE move | Arrows look | R restart | Esc exit",
                                      style, CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left,
                                      rect.bottom - rect.top, nullptr, nullptr, wc.hInstance, nullptr);
        if (!window)
            throw std::runtime_error("Window creation failed");
        Spark::RHI::RHISwapChainDesc desc{window, opts.width, opts.height};
        auto chain = spark.CreateSwapChain(desc);
        if (!chain)
            throw std::runtime_error("Spark could not create a swap chain");

        std::ofstream profile;
        ComPtr<IDXGIAdapter3> adapter;
        if (opts.profileCount)
        {
            profile.exceptions(std::ios::failbit | std::ios::badbit);
            profile.open(opts.profile, std::ios::noreplace);
            profile << "frame,interval_ms,submit_ms,present_ms,local_bytes,budget_bytes\n";
            Check(spark.GetAdapter()->QueryInterface(IID_PPV_ARGS(&adapter)), "Profile adapter");
        }
        ShowWindow(window, opts.profileCount ? SW_SHOWNOACTIVATE : SW_SHOW);
        auto start = Clock::now();
        UINT frame = 0;
        MSG message{};
        std::optional<Audio> audio;
        if (!opts.profileCount)
        {
            try
            {
                audio.emplace(ExecutableDirectory() / L"Verdant.stems.wav");
            }
            catch (const std::exception& ex)
            {
                std::cerr << "Silent preview: " << ex.what() << '\n';
            }
        }
        auto restart = [&]
        {
            if (audio)
                audio->Restart();
            start = Clock::now();
        };
        restart();
        auto last = start, previous = start;
        bool freeCam = false;
        XMFLOAT3 position{};
        float yaw = 0, pitch = 0;
        while (message.message != WM_QUIT)
        {
            if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                if (message.message == WM_KEYDOWN && !(message.lParam & (1u << 30)))
                {
                    if (message.wParam == 'R')
                    {
                        restart();
                        freeCam = false;
                    }
                    if (message.wParam == 'F')
                    {
                        freeCam = !freeCam;
                        const auto shot =
                            Camera(float(std::fmod(std::chrono::duration<double>(Clock::now() - start).count(), 48.)),
                                   float(opts.width), float(opts.height), opts);
                        position = shot.eye;
                        yaw = std::atan2(shot.forward.x, shot.forward.z);
                        pitch = std::asin(shot.forward.y);
                    }
                }
                TranslateMessage(&message);
                DispatchMessageW(&message);
                continue;
            }
            if (IsIconic(window))
            {
                WaitMessage();
                continue;
            }
            const float time = float(std::fmod(std::chrono::duration<double>(Clock::now() - start).count(), 48.));
            auto custom = Camera(time, float(opts.width), float(opts.height), opts);
            const auto now = Clock::now();
            float dt = std::min(.05f, std::chrono::duration<float>(now - last).count());
            last = now;
            if (freeCam)
            {
                auto held = [&](int k)
                { return GetForegroundWindow() == window && (GetKeyState(k) & 0x8000) ? 1.f : 0.f; };
                yaw += dt * 1.3f * (held(VK_RIGHT) - held(VK_LEFT));
                pitch = std::clamp(pitch + dt * 1.3f * (held(VK_UP) - held(VK_DOWN)), -1.52f, 1.52f);
                auto f =
                    XMVectorSet(std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch), 0);
                auto r = XMVectorSet(std::cos(yaw), 0, -std::sin(yaw), 0);
                auto v = XMVectorAdd(XMVectorScale(f, held('W') - held('S')), XMVectorScale(r, held('D') - held('A')));
                v = XMVectorAdd(v, XMVectorSet(0, held('E') - held('Q'), 0, 0));
                XMStoreFloat3(&position,
                              XMVectorAdd(XMLoadFloat3(&position), XMVectorScale(v, dt * (6 + 12 * held(VK_SHIFT)))));
                position.y = std::clamp(position.y, .45f, 60.f);
                custom.eye = position;
                custom.tanHalf = .55f;
                XMStoreFloat3(&custom.forward, f);
                XMStoreFloat3(&custom.right, r);
                XMStoreFloat3(&custom.up, XMVector3Cross(f, r));
            }
            if (audio)
            {
                try
                {
                    audio->Update(custom);
                }
                catch (const std::exception& ex)
                {
                    std::cerr << "Silent preview: " << ex.what() << '\n';
                    audio.reset();
                }
            }
            const auto submit = Clock::now();
            renderer.Draw(time, frame++, chain->GetBackBuffer(), &custom);
            const auto present = Clock::now();
            if (!chain->Present(true))
                throw std::runtime_error("Spark presentation failed");
            if (opts.profileCount)
            {
                const auto end = Clock::now();
                DXGI_QUERY_VIDEO_MEMORY_INFO info{};
                Check(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info), "VRAM usage");
                auto ms = [](auto d) { return std::chrono::duration<double, std::milli>(d).count(); };
                profile << std::format("{},{:.5f},{:.5f},{:.5f},{},{}\n", frame, ms(end - previous),
                                       ms(present - submit), ms(end - present), info.CurrentUsage, info.Budget);
                previous = end;
                if (frame == opts.profileCount)
                    break;
            }
        }
        renderer.Finish();
        if (profile.is_open())
            profile.close();
        if (opts.profileCount && frame != opts.profileCount)
            throw std::runtime_error("Live profile interrupted before all frames were presented");
        audio.reset();
        chain.reset();
        DestroyWindow(window);
    }
} // namespace Verdant

int wmain(int argc, wchar_t** argv)
{
    try
    {
        using namespace Verdant;
        const auto start = Clock::now();
        const auto options = Parse(argc, argv);
        if (options.checkStream)
        {
            CheckStream();
            return 0;
        }
        if (options.checkAudio || !options.audioOut.empty())
        {
            Audio audio(ExecutableDirectory() / L"Verdant.stems.wav");
            auto listener = [&](float t) { return Camera(t, 1920, 1080, options); };
            if (options.checkAudio)
                std::cout << std::format("Muted device consumed {} samples\n", audio.CheckDevice(listener));
            else
                audio.Export(options.audioOut, listener);
            return 0;
        }
        D3D12Device spark;
        Spark::RHI::RHIDeviceDesc desc;
        desc.applicationName = "Verdant";
        desc.preferredBackend = Spark::RHI::GraphicsBackend::D3D12;
        if (!spark.Initialize(desc) || !spark.GetAdapter() || !spark.GetDirectQueue())
            throw std::runtime_error("Spark D3D12 initialization failed");
        DXGI_ADAPTER_DESC1 adapter{};
        Check(spark.GetAdapter()->GetDesc1(&adapter), "Read adapter details");
        std::cout << spark.GetDeviceInfo() << std::flush;
        if (spark.IsSoftwareDevice() || (adapter.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            throw std::runtime_error("Verdant requires hardware D3D12, software adapter rejected");
        Renderer renderer(spark, options);
        const double setup = std::chrono::duration<double>(Clock::now() - start).count();
        std::cout << std::format("{}x{} quality {}  startup {:.3f} s\n", options.width, options.height, options.quality,
                                 setup)
                  << std::flush;
        if (options.count)
            Offscreen(renderer, options);
        else
            Preview(spark, renderer, options);
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Verdant: " << error.what() << '\n';
        return 1;
    }
}
