#include "../Cinderfall/CinderFrames.h"
#include <chrono>
#include <fstream>
#include <cmath>
#include <format>
#include <mmsystem.h>
#include <DirectXMath.h>
#include "District.h"
#include "../../SparkEngine/Source/Engine/Cinematic/EnvironmentPreset.h"
#include <dxgi1_4.h>
namespace NeonDivide
{
    using namespace CinderDX12;
    using Clock = std::chrono::steady_clock;
    constexpr std::array ProofSeconds{1u, 5u, 9u, 13u, 17u, 21u, 25u, 29u, 32u, 36u, 40u, 44u, 47u};
    struct Settings : Options
    {
        bool proof = false, checkStream = false, native = false;
        UINT flags = 0, profileCount = 0;
        fs::path profile;
        float rain = 1, wind = 1;
        UINT Frame(UINT i) const { return proof ? ProofSeconds.at(i) * fps : start + i; }
    };
    Settings Parse(int argc, wchar_t** argv)
    {
        Settings o;
        o.fps = 60;
        std::vector<std::wstring_view> args;
        int first = 1;
        if (argc > 1 && std::wstring_view(argv[1]) == L"--preset")
        {
            Spark::Cinematic::EnvironmentPreset preset;
            if (argc < 3 || !preset.Load(fs::path(argv[2])))
                throw std::invalid_argument("Cannot read .sparkenv preset");
            o.rain = preset.weather < 0 ? 1 : preset.weather;
            o.wind = preset.wind;
            if (!preset.reflections)
                o.flags |= 8;
            first = 3;
        }
        for (int i = first; i < argc; i++)
        {
            std::wstring_view arg = argv[i];
            if (arg == L"--check-stream" && argc == 2)
                o.checkStream = true;
            else if (arg == L"--native")
                o.native = true;
            else if (arg == L"--no-signs")
                o.flags |= 1;
            else if (arg == L"--no-traffic")
                o.flags |= 2;
            else if (arg == L"--no-crowds")
                o.flags |= 4;
            else if (arg == L"--no-reflections")
                o.flags |= 8;
            else if (arg == L"--no-lights")
                o.flags |= 16;
            else if (arg == L"--no-steam")
                o.flags |= 32;
            else if (arg == L"--no-holograms")
                o.flags |= 64;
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
                "NeonDivide [--proof DIR | (--capture DIR | --benchmark) START COUNT FPS WIDTH HEIGHT [1]]");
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
        float width, height;
        UINT flags, mirror;
        float rain, wind, reserved[2];
    };
    static_assert(sizeof(Constants) == 96);
    Constants Camera(float t, float width, float height, const Settings& settings)
    {
        const auto smooth = [](float a, float b, float t)
        {
            const float x = std::clamp((t - a) / (b - a), 0.f, 1.f);
            return x * x * (3 - 2 * x);
        };
        Constants c{};
        c.time = t;
        c.width = width;
        c.height = height;
        c.aspect = width / height;
        c.flags = settings.flags;
        c.rain = settings.rain;
        c.wind = settings.wind;
        float x = 2.8f + 1.6f * std::sin(.59f * t), y = 118 * smooth(24, 42, t), z = t * 20;
        XMFLOAT3 target{x, y + .78f, z};
        c.tanHalf = .53f;
        if (t < 8)
        {
            float u = smooth(0, 8, t);
            c.eye = {x - 2.8f + 2.2f * u, .67f + 1.1f * u, z - 6.55f - 1.6f * u};
            target.y = 1.24f;
        }
        else if (t < 14)
        {
            float u = smooth(8, 14, t);
            c.eye = {x - 5.35f, 1.f + .48f * u, z - 3.8f + 8 * u};
            c.tanHalf = .48f;
        }
        else if (t < 20)
        {
            float u = smooth(14, 20, t);
            c.eye = {x - 1 - 2 * u, 1.22f + .9f * u, z + 7.4f};
            target.y = 1.1f;
        }
        else if (t < 32)
        {
            float u = smooth(20, 32, t);
            c.eye = {-.8f + 1.5f * u, y + 5.4f - 7.6f * u, z - 18 + 6 * u};
            target = {.8f, y + 1.25f, z - 1};
        }
        else if (t < 40)
        {
            float u = smooth(32, 40, t);
            c.eye = {x - 9, y + 3.4f + 9 * u, z - 7 + 13 * u};
            c.tanHalf = .59f;
        }
        else
        {
            float u = smooth(40, 48, t);
            c.eye = {x + 4 - 9 * u, y + 3 + 15 * u, z - 10 - 31 * u};
            target.y += 11 * u;
            c.tanHalf = .57f;
        }
        auto forward = XMVector3Normalize(XMVectorSubtract(XMLoadFloat3(&target), XMLoadFloat3(&c.eye)));
        auto right = XMVector3Normalize(XMVector3Cross(XMVectorSet(0, 1, 0, 0), forward));
        XMStoreFloat3(&c.forward, forward);
        XMStoreFloat3(&c.right, right);
        XMStoreFloat3(&c.up, XMVector3Cross(forward, right));
        return c;
    }
    constexpr UINT ConstantCount = sizeof(Constants) / 4;
    ComPtr<ID3D12RootSignature> SceneRoot(ID3D12Device* device)
    {
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0};
        D3D12_DESCRIPTOR_RANGE reflection{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 10, 0, 0};
        D3D12_ROOT_PARAMETER parameters[12]{};
        parameters[11].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        parameters[11].Descriptor.ShaderRegister = 5;
        parameters[11].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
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
              "Serialize NeonDivide root");
        ComPtr<ID3D12RootSignature> root;
        Check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)),
              "Create NeonDivide root");
        return root;
    }

    ComPtr<ID3D12Resource> Buffer(ID3D12Device* device, UINT64 bytes, bool upload, bool acceleration = false)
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
                                              upload         ? D3D12_RESOURCE_STATE_GENERIC_READ
                                              : acceleration ? D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE
                                                             : D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                              nullptr, IID_PPV_ARGS(&resource)),
              "Create NeonDivide buffer");
        return resource;
    }
    struct Slot
    {
        UINT number = 0;
        std::unique_ptr<Readback> capture;
        ComPtr<ID3D12Resource> lots, instances;
        Commands<1> commands;
        Slot(D3D12Device& spark, Texture* target) : commands(spark.GetD3D12Device(), spark.GetDirectQueue())
        {
            lots = Buffer(spark.GetD3D12Device(), District::Count * sizeof(Tower), true);
            instances =
                Buffer(spark.GetD3D12Device(), District::Count * 8 * sizeof(D3D12_RAYTRACING_INSTANCE_DESC), true);
            if (target)
                capture = std::make_unique<Readback>(spark, Resource(*target));
        }
    };
    // Inline ray queries require shader model 6.5 and DXR 1.1.
    std::vector<BYTE> Compile(const wchar_t* entry, const wchar_t* profile)
    {
        ComPtr<IDxcUtils> utils;
        ComPtr<IDxcCompiler3> compiler;
        ComPtr<IDxcIncludeHandler> includes;
        Check(DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&utils)), "Create DXC utilities");
        Check(DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler)), "Create DXC compiler");
        Check(utils->CreateDefaultIncludeHandler(&includes), "Create DXC include handler");
        const auto directory = ExecutableDirectory();
        const auto shader = directory / L"NeonDivide.hlsl";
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
        Check(hr, "Compile NeonDivide.hlsl");
        ComPtr<IDxcBlob> code;
        Check(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&code), nullptr), "Read DXIL");
        const auto* bytes = static_cast<const BYTE*>(code->GetBufferPointer());
        return {bytes, bytes + code->GetBufferSize()};
    }
#include "Trace.h"
    class Renderer
    {
      public:
        Renderer(D3D12Device& spark, const Settings& o) : m_spark(spark), m_options(o)
        {
            auto* device = spark.GetD3D12Device();
            m_root = SceneRoot(device);
            auto internal = o;
            m_scale = !o.native && o.width <= 1920 && o.height <= 1080 ? 2 : 1;
            internal.width *= m_scale;
            internal.height *= m_scale;
            std::cout << std::format("Internal scene {}x{} ({} samples per output pixel)\n", internal.width,
                                     internal.height, m_scale * m_scale);
            m_color = Target(spark, internal, true);
            m_mirror = Target(spark, internal, true);
            m_trace.Init(device);
            auto cs = Compile(L"GenerateCS", L"cs_6_5");
            D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
            d.pRootSignature = m_root.Get();
            d.CS = {cs.data(), cs.size()};
            Check(device->CreateComputePipelineState(&d, IID_PPV_ARGS(&m_compute)), "Generate city lights");
            D3D12_DESCRIPTOR_HEAP_DESC heapDesc{D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1};
            Check(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_dsv)), "Depth view");
            heapDesc = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 3, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
            Check(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_heap)), "Shader views");
            D3D12_HEAP_PROPERTIES gpu{D3D12_HEAP_TYPE_DEFAULT};
            D3D12_RESOURCE_DESC depth{};
            depth.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            depth.Width = internal.width;
            depth.Height = internal.height;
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
                auto vs = Compile(vertex, L"vs_6_5"), ps = Compile(pixel, L"ps_6_5");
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
                Check(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&state)), "NeonDivide pipeline");
            };
            pipeline(L"VS", L"CityPS", false, m_land);
            pipeline(L"MotionVS", L"MotionPS", false, m_motion);
            pipeline(L"VS", L"PostPS", true, m_post);
            if (o.count)
                m_output = Target(spark, o, false);
            for (auto& slot : m_slots)
                slot = std::make_unique<Slot>(spark, o.benchmark ? nullptr : m_output.get());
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
            auto values = custom ? *custom : Camera(time, float(m_options.width), float(m_options.height), m_options);
            values.width *= m_scale;
            values.height *= m_scale;
            values.reserved[0] = float(m_scale);
            m_world.Update(values.eye.z);
            auto* list = slot.commands.Begin();
            m_trace.Build(list, slot, m_world);
            auto lots = slot.lots->GetGPUVirtualAddress();
            list->SetComputeRootSignature(m_root.Get());
            list->SetComputeRoot32BitConstants(0, ConstantCount, &values, 0);
            list->SetComputeRootShaderResourceView(2, lots);
            list->SetComputeRootUnorderedAccessView(5, m_trace.lights->GetGPUVirtualAddress());
            list->SetComputeRootUnorderedAccessView(6, m_trace.args->GetGPUVirtualAddress());
            list->SetPipelineState(m_compute.Get());
            list->Dispatch(99, 1, 1);
            auto shading = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            auto write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            Transition(list, m_trace.lights.Get(), write, shading);
            Transition(list, m_trace.args.Get(), write,
                       (D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE));
            auto heap = m_heap.Get();
            list->SetDescriptorHeaps(1, &heap);
            list->SetGraphicsRootSignature(m_root.Get());
            list->SetGraphicsRootShaderResourceView(2, lots);
            list->SetGraphicsRootShaderResourceView(11, m_trace.args->GetGPUVirtualAddress());
            list->SetGraphicsRootShaderResourceView(3, m_trace.tlas->GetGPUVirtualAddress());
            list->SetGraphicsRootShaderResourceView(4, m_trace.lights->GetGPUVirtualAddress());
            const D3D12_VIEWPORT viewport{0, 0, values.width, values.height, 0, 1};
            const D3D12_RECT rect{0, 0, LONG(values.width), LONG(values.height)};
            const auto view = Rtv(*target);
            Transition(list, resource, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
            list->RSSetViewports(1, &viewport);
            list->RSSetScissorRects(1, &rect);
            list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

            const auto hdr = Rtv(*m_color);
            const auto depth = m_dsv->GetCPUDescriptorHandleForHeapStart();
            Transition(list, Resource(*m_color), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
            auto motion = [&]
            {
                list->SetPipelineState(m_motion.Get());
                for (UINT i = 0; i < 4; i++)
                {
                    list->SetGraphicsRoot32BitConstant(0, i, 15);
                    list->ExecuteIndirect(m_trace.draw.Get(), 1, m_trace.args.Get(), i * 16, nullptr, 0);
                }
            };
            auto* mirror = Resource(*m_mirror);
            Transition(list, mirror, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
            auto reflected = values;
            reflected.eye.y *= -1;
            reflected.forward.y *= -1;
            reflected.right.y *= -1;
            reflected.up.y *= -1;
            reflected.mirror = 1;
            auto rt = Rtv(*m_mirror);
            const float clear[4]{};
            list->ClearRenderTargetView(rt, clear, 0, nullptr);
            if (!(values.flags & 8))
            {
                list->ClearDepthStencilView(depth, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
                list->OMSetRenderTargets(1, &rt, FALSE, &depth);
                list->SetGraphicsRoot32BitConstants(0, ConstantCount, &reflected, 0);
                motion();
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
            motion();
            list->OMSetRenderTargets(1, &view, FALSE, nullptr);
            Transition(list, Resource(*m_color), D3D12_RESOURCE_STATE_RENDER_TARGET,
                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            Transition(list, m_depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE,
                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

            const D3D12_VIEWPORT display{0, 0, float(m_options.width), float(m_options.height), 0, 1};
            list->RSSetViewports(1, &display);
            list->SetGraphicsRootDescriptorTable(1, m_heap->GetGPUDescriptorHandleForHeapStart());
            list->SetPipelineState(m_post.Get());
            list->DrawInstanced(3, 1, 0, 0);
            Transition(list, Resource(*m_color), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                       D3D12_RESOURCE_STATE_COMMON);
            Transition(list, m_depth.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                       D3D12_RESOURCE_STATE_DEPTH_WRITE);
            Transition(list, mirror, shading, D3D12_RESOURCE_STATE_COMMON);
            Transition(list, m_trace.lights.Get(), shading, write);
            Transition(list, m_trace.args.Get(),
                       (D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                       write);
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
        ComPtr<ID3D12PipelineState> m_land, m_motion, m_post, m_compute;
        ComPtr<ID3D12DescriptorHeap> m_heap, m_dsv;
        ComPtr<ID3D12Resource> m_depth;
        UINT m_scale = 1;
        District m_world;
        Trace m_trace;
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
        wc.lpszClassName = L"NeonDivide";
        wc.lpfnWndProc = WindowProc;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        if (!RegisterClassW(&wc))
            throw std::runtime_error("Window registration failed");
        constexpr DWORD style = WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
        RECT rect{0, 0, static_cast<LONG>(opts.width), static_cast<LONG>(opts.height)};
        AdjustWindowRect(&rect, style, FALSE);
        HWND window = CreateWindowExW(
            0, wc.lpszClassName, L"NeonDivide | F free camera | WASD / QE move | Arrows look | R restart | Esc exit",
            style, CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr,
            wc.hInstance, nullptr);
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
        auto wav = ExecutableDirectory() / L"NeonDivide.wav";
        auto restart = [&]
        {
            if (!opts.profileCount &&
                !PlaySoundW(wav.c_str(), nullptr, SND_FILENAME | SND_ASYNC | SND_LOOP | SND_NODEFAULT))
                std::cerr << "Missing NeonDivide.wav\n";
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
                position.y = std::clamp(position.y, .45f, 280.f);
                custom.eye = position;
                custom.tanHalf = .55f;
                XMStoreFloat3(&custom.forward, f);
                XMStoreFloat3(&custom.right, r);
                XMStoreFloat3(&custom.up, XMVector3Cross(f, r));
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
        if (!opts.profileCount)
            PlaySoundW(nullptr, nullptr, 0);
        chain.reset();
        DestroyWindow(window);
    }
} // namespace NeonDivide

int wmain(int argc, wchar_t** argv)
{
    try
    {
        using namespace NeonDivide;
        const auto start = Clock::now();
        const auto options = Parse(argc, argv);
        if (options.checkStream)
        {
            CheckStream();
            return 0;
        }
        D3D12Device spark;
        Spark::RHI::RHIDeviceDesc desc;
        desc.applicationName = "NeonDivide";
        desc.preferredBackend = Spark::RHI::GraphicsBackend::D3D12;
        if (!spark.Initialize(desc) || !spark.GetAdapter() || !spark.GetDirectQueue())
            throw std::runtime_error("Spark D3D12 initialization failed");
        DXGI_ADAPTER_DESC1 adapter{};
        Check(spark.GetAdapter()->GetDesc1(&adapter), "Read adapter details");
        std::cout << spark.GetDeviceInfo() << std::flush;
        if (spark.IsSoftwareDevice() || (adapter.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            throw std::runtime_error("NeonDivide requires hardware D3D12, software adapter rejected");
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
        std::cerr << "NeonDivide: " << error.what() << '\n';
        return 1;
    }
}
