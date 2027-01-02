#include "../Cinderfall/CinderFrames.h"
#include <chrono>
#include <fstream>
#include <cmath>
#include <format>
#include <mmsystem.h>
#include <DirectXMath.h>
#include "Villa.h"
#include "../../SparkEngine/Source/Engine/Cinematic/EnvironmentPreset.h"
#include <dxgi1_4.h>
namespace Sanctuary
{
    using namespace CinderDX12;
    using Clock = std::chrono::steady_clock;
    constexpr std::array ProofSeconds{1u, 5u, 9u, 13u, 17u, 21u, 25u, 29u, 32u, 36u, 40u, 44u, 47u};
    struct Settings : Options
    {
        bool proof = false, checkScene = false, native = false;
        UINT flags = 0, profileCount = 0;
        fs::path profile;
        float weather = 0, wind = 1, gi = 1;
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
            o.weather = std::max(0.f, preset.weather);
            o.wind = preset.wind;
            o.gi = preset.gi ? preset.intensity : 0;
            if (!preset.reflections)
                o.flags |= 4;
            first = 3;
        }
        for (int i = first; i < argc; i++)
        {
            std::wstring_view arg = argv[i];
            if (arg == L"--check-scene" && argc == 2)
                o.checkScene = true;
            else if (arg == L"--native")
                o.native = true;
            else if (arg == L"--neutral-gi")
                o.flags |= 256;
            else if (arg == L"--no-gi")
                o.flags |= 1;
            else if (arg == L"--no-shadows")
                o.flags |= 2;
            else if (arg == L"--no-reflections")
                o.flags |= 4;
            else if (arg == L"--no-wind")
                o.wind = 0;
            else if (arg == L"--no-lights")
                o.flags |= 8;
            else if (arg == L"--no-exposure")
                o.flags |= 16;
            else if (arg == L"--no-water")
                o.flags |= 32;
            else if (arg == L"--closed")
                o.flags |= 64;
            else if (arg == L"--no-glass")
                o.flags |= 128;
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
                "Sanctuary [--proof DIR | (--capture DIR | --benchmark) START COUNT FPS WIDTH HEIGHT [1]]");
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
        float day;
        float width, height;
        UINT flags, samples;
        float weather, wind, gi, lights;
        float open, drawer, solar, exposure;
    };
    static_assert(sizeof(Constants) == 112 && sizeof(Vertex) == 32);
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
        c.samples = (!settings.native && width <= 1920 && height <= 1080) ? 4 : 1;
        c.weather = settings.weather;
        c.wind = settings.wind;
        c.gi = (settings.flags & 1) ? 0 : settings.gi;
        c.solar = smooth(0, 43, t);
        c.day = 1 - smooth(24, 40, t);
        c.lights = (settings.flags & 8) ? 0 : smooth(22, 33, t);
        c.open = (settings.flags & 64) ? 0 : smooth(20, 25, t);
        c.drawer = (settings.flags & 64) ? 0 : smooth(15, 16.5f, t) * (1 - smooth(18, 19.7f, t));
        c.exposure = 1;
        XMFLOAT3 target;
        c.tanHalf = .49f;
        if (t < 8)
        {
            float u = t / 8;
            c.eye = {.65f - .8f * u, 1.46f + .09f * u, -4.72f + 3.5f * u};
            target = {-1.32f + 1.65f * u, 1.25f, 3.8f};
        }
        else if (t < 14)
        {
            float u = (t - 8) / 6;
            c.eye = {-1.25f - 3.6f * u, 1.12f - .34f * u, 2.59f - .92f * u};
            target = {-4.2f, .69f, -1.19f};
            c.tanHalf = .39f;
        }
        else if (t < 20)
        {
            float u = (t - 14) / 6;
            c.eye = {.84f + .67f * u, 1.62f - .46f * u, 1.16f - .54f * u};
            target = {3.64f - .61f * u, 1.06f - .21f * u, -.93f};
            c.tanHalf = .397f;
        }
        else if (t < 26)
        {
            float u = (t - 20) / 6;
            c.eye = {4.95f - 3.75f * u, 1.38f, 1.45f + 1.68f * u};
            target = {5.48f - 4.32f * u, 1.49f, 4.75f};
        }
        else if (t < 33)
        {
            float u = (t - 26) / 7;
            c.eye = {-1.6f + 4.45f * u, 1.41f - 1.03f * u, 5.1f + 4.73f * u};
            target = {3.55f, 1.14f, 18.4f};
            c.tanHalf = .405f;
        }
        else if (t < 40)
        {
            float u = (t - 33) / 7;
            c.eye = {5.18f - 6.25f * u, 1.18f - .62f * u, 13.22f - 1.65f * u};
            target = {-.63f, 1.35f, 1.88f};
            c.tanHalf = .47f;
        }
        else
        {
            float u = (t - 40) / 8;
            c.eye = {.05f - 1.37f * u, 1.49f, 5.8f - 3.3f * u};
            target = {.38f - 3.61f * u, 1.39f, -2.55f};
            c.tanHalf = .563f;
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
        D3D12_ROOT_PARAMETER parameters[6]{};
        for (UINT i = 1; i <= 4; i++)
        {
            parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            parameters[i].Descriptor.ShaderRegister = i - 1;
        }
        parameters[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        parameters[5].Descriptor.ShaderRegister = 0;
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[0].Constants.Num32BitValues = ConstantCount;
        D3D12_ROOT_SIGNATURE_DESC signature{};
        signature.NumParameters = UINT(std::size(parameters));
        signature.pParameters = parameters;
        ComPtr<ID3DBlob> blob;
        Check(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr),
              "Serialize Sanctuary root");
        ComPtr<ID3D12RootSignature> root;
        Check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)),
              "Create Sanctuary root");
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
              "Create Sanctuary buffer");
        return resource;
    }
    struct Slot
    {
        UINT number = 0;
        std::unique_ptr<Readback> capture;
        ComPtr<ID3D12Resource> vertices;
        Commands<1> commands;
        Slot(D3D12Device& spark, Texture* target) : commands(spark.GetD3D12Device(), spark.GetDirectQueue())
        {
            vertices = Buffer(spark.GetD3D12Device(), 131072 * sizeof(Vertex), true);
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
        const auto shader = directory / L"Sanctuary.hlsl";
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
        Check(hr, "Compile Sanctuary.hlsl");
        ComPtr<IDxcBlob> code;
        Check(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&code), nullptr), "Read DXIL");
        const auto* bytes = static_cast<const BYTE*>(code->GetBufferPointer());
        return {bytes, bytes + code->GetBufferSize()};
    }
    void Validate(const Mesh& mesh)
    {
        if (mesh.empty() || mesh.size() % 3)
            throw std::runtime_error("Invalid triangle list");
        for (const auto& v : mesh)
        {
            if (!std::isfinite(v.p.x + v.p.y + v.p.z + v.n.x + v.n.y + v.n.z) || v.material > 19)
                throw std::runtime_error("Invalid mesh vertex");
        }
    }
    void CheckScene()
    {
        Mesh fixed, previous, current;
        BuildVilla(fixed);
        Validate(fixed);
        if (fixed.size() < 3000)
            throw std::runtime_error("Missing villa");
        for (int i = 0; i < 48; i++)
        {
            current.clear();
            auto c = Camera(float(i), 1920, 1080, {});
            BuildMoving(current, c.time, c.wind, c.open, c.drawer);
            Validate(current);
            if (current.size() > 131072 || (!previous.empty() && current.size() != previous.size()))
                throw std::runtime_error("Invalid topology");
            previous.swap(current);
        }
        Mesh closed, opened, drawer, wind;
        BuildMoving(closed, 2, 0, 0, 0);
        BuildMoving(opened, 2, 0, 1, 0);
        BuildMoving(drawer, 2, 0, 0, 1);
        BuildMoving(wind, 2, 1, 0, 0);
        for (auto* sample : {&opened, &drawer, &wind})
        {
            if (closed.empty() || sample->size() != closed.size() ||
                !memcmp(closed.data(), sample->data(), closed.size() * sizeof(Vertex)))
                throw std::runtime_error("Inactive prop");
        }
        std::cout << std::format(
            "Sanctuary scene check passed (CPU, 48 samples, glass, drawer, wind, {} static and {} moving triangles)\n",
            fixed.size() / 3, closed.size() / 3);
    }
#include "Scene.h"
    class Renderer
    {
      public:
        Renderer(D3D12Device& spark, const Settings& o) : m_spark(spark), m_options(o)
        {
            auto* device = spark.GetD3D12Device();
            m_root = SceneRoot(device);
            m_trace.Init(device);
            auto cs = Compile(L"ProbeCS", L"cs_6_5");
            D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
            d.pRootSignature = m_root.Get();
            d.CS = {cs.data(), cs.size()};
            Check(device->CreateComputePipelineState(&d, IID_PPV_ARGS(&m_compute)), "Irradiance probes");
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
                Check(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&state)), "Sanctuary pipeline");
            };
            pipeline(L"VS", L"BeautyPS", true, m_land);
            std::cout << std::format("Scene samples per output pixel {}\n",
                                     Camera(0, float(o.width), float(o.height), o).samples);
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
            auto* list = slot.commands.Begin();
            m_trace.Build(list, slot, values);
            auto uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            auto srv = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            auto fixed = m_trace.fixedVertices->GetGPUVirtualAddress();
            auto dynamic = slot.vertices->GetGPUVirtualAddress();
            auto scene = m_trace.top->GetGPUVirtualAddress();
            auto field = m_trace.probes->GetGPUVirtualAddress();
            if (values.gi > 0)
            {
                list->SetComputeRootSignature(m_root.Get());
                list->SetComputeRoot32BitConstants(0, ConstantCount, &values, 0);
                list->SetComputeRootShaderResourceView(1, fixed);
                list->SetComputeRootShaderResourceView(2, dynamic);
                list->SetComputeRootShaderResourceView(3, scene);
                list->SetComputeRootUnorderedAccessView(5, field);
                list->SetPipelineState(m_compute.Get());
                list->Dispatch(32, 8, 40);
            }
            Transition(list, m_trace.probes.Get(), uav, srv);
            list->SetGraphicsRootSignature(m_root.Get());
            list->SetGraphicsRoot32BitConstants(0, ConstantCount, &values, 0);
            list->SetGraphicsRootShaderResourceView(1, fixed);
            list->SetGraphicsRootShaderResourceView(2, dynamic);
            list->SetGraphicsRootShaderResourceView(3, scene);
            list->SetGraphicsRootShaderResourceView(4, field);
            const D3D12_VIEWPORT viewport{0, 0, values.width, values.height, 0, 1};
            const D3D12_RECT rect{0, 0, LONG(values.width), LONG(values.height)};
            const auto view = Rtv(*target);
            Transition(list, resource, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
            list->RSSetViewports(1, &viewport);
            list->RSSetScissorRects(1, &rect);
            list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            list->OMSetRenderTargets(1, &view, FALSE, nullptr);
            list->SetPipelineState(m_land.Get());
            list->DrawInstanced(3, 1, 0, 0);
            Transition(list, m_trace.probes.Get(), srv, uav);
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
        ComPtr<ID3D12PipelineState> m_land, m_compute;
        Trace m_trace;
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
        wc.lpszClassName = L"Sanctuary";
        wc.lpfnWndProc = WindowProc;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        if (!RegisterClassW(&wc))
            throw std::runtime_error("Window registration failed");
        constexpr DWORD style = WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
        RECT rect{0, 0, static_cast<LONG>(opts.width), static_cast<LONG>(opts.height)};
        AdjustWindowRect(&rect, style, FALSE);
        HWND window = CreateWindowExW(0, wc.lpszClassName,
                                      L"Sanctuary | F free camera | WASD / QE move | Arrows look | G doors | C drawer "
                                      L"| L lights | T sky | R reset | Esc exit",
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
        auto wav = ExecutableDirectory() / L"Sanctuary.wav";
        auto restart = [&]
        {
            if (!opts.profileCount &&
                !PlaySoundW(wav.c_str(), nullptr, SND_FILENAME | SND_ASYNC | SND_LOOP | SND_NODEFAULT))
                std::cerr << "Missing Sanctuary.wav\n";
            start = Clock::now();
        };
        restart();
        auto last = start, previous = start;
        bool freeCam = false;
        float door = -1, drawer = -1, lamp = -1, sky = -1;
        float doorGoal = 0, drawerGoal = 0;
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
                        door = drawer = lamp = sky = -1;
                    }
                    auto cue =
                        Camera(float(std::fmod(std::chrono::duration<double>(Clock::now() - start).count(), 48.)),
                               float(opts.width), float(opts.height), opts);
                    if (message.wParam == 'G')
                    {
                        if (door < 0)
                        {
                            door = cue.open;
                            doorGoal = door >= .5f ? 0.f : 1.f;
                        }
                        else
                            doorGoal = 1 - doorGoal;
                    }
                    if (message.wParam == 'C')
                    {
                        if (drawer < 0)
                        {
                            drawer = cue.drawer;
                            drawerGoal = drawer >= .5f ? 0.f : 1.f;
                        }
                        else
                            drawerGoal = 1 - drawerGoal;
                    }
                    if (message.wParam == 'L')
                        lamp = (lamp < 0 ? cue.lights : lamp) > .5f ? 0.f : 1.f;
                    if (message.wParam == 'T')
                        sky = (sky < 0 ? cue.day : sky) > .5f ? 0.f : 1.f;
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
            if (door >= 0)
            {
                door += std::clamp(doorGoal - door, -dt * .45f, dt * .45f);
                custom.open = door;
            }
            if (drawer >= 0)
            {
                drawer += std::clamp(drawerGoal - drawer, -dt, dt);
                custom.drawer = drawer;
            }
            if (lamp >= 0)
                custom.lights = lamp;
            if (sky >= 0)
            {
                custom.day = sky;
                custom.solar = sky > .5f ? .2f : 1.f;
            }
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
                XMStoreFloat3(&position, XMVectorAdd(XMLoadFloat3(&position),
                                                     XMVectorScale(v, dt * (1.7f + 3.4f * held(VK_SHIFT)))));
                position.y = std::clamp(position.y, .45f, 20.f);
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
} // namespace Sanctuary

int wmain(int argc, wchar_t** argv)
{
    try
    {
        using namespace Sanctuary;
        const auto start = Clock::now();
        const auto options = Parse(argc, argv);
        if (options.checkScene)
        {
            CheckScene();
            return 0;
        }
        D3D12Device spark;
        Spark::RHI::RHIDeviceDesc desc;
        desc.applicationName = "Sanctuary";
        desc.preferredBackend = Spark::RHI::GraphicsBackend::D3D12;
        if (!spark.Initialize(desc) || !spark.GetAdapter() || !spark.GetDirectQueue())
            throw std::runtime_error("Spark D3D12 initialization failed");
        DXGI_ADAPTER_DESC1 adapter{};
        Check(spark.GetAdapter()->GetDesc1(&adapter), "Read adapter details");
        std::cout << spark.GetDeviceInfo() << std::flush;
        if (spark.IsSoftwareDevice() || (adapter.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            throw std::runtime_error("Sanctuary requires hardware D3D12, software adapter rejected");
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
        std::cerr << "Sanctuary: " << error.what() << '\n';
        return 1;
    }
}
