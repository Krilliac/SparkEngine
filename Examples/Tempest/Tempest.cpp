// Full-screen Spark D3D12 pass using Cinderfall's fenced queue and lossless BMP reader.
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <vector>
#include "../Cinderfall/CinderFrames.h"
#include "TempestControls.h"
#include "CheckFluid.h"
#include "WaterPlayback.h"
#include "CheckPressure.h"
#include "CheckPreview.h"
#include <mmsystem.h>

namespace Tempest
{
    using namespace CinderDX12;
    using Clock = std::chrono::steady_clock;
    constexpr std::array<unsigned, 8> ProofSeconds{4u, 12u, 21u, 30u, 37u, 40u, 42u, 47u};

    struct Settings : Options
    {
        Controls controls;
        bool proof = false, trace = false;
        bool oneWay = false, mute = false, checkAudio = false, checkFluid = false;
        bool section = false, surfaceOnly = false, noSpray = false, checkWater = false;
        bool checkPreview = false, noPressure = false, checkPressure = false, pressureTrace = false;
        fs::path csv, audio, turn;
        UINT Frame(UINT i) const { return proof ? ProofSeconds.at(i) * fps : start + i; }
    };

    Settings Parse(int argc, wchar_t** argv)
    {
        Settings o;
        o.fps = 60;
        bool configured = false;
        std::vector<std::wstring_view> args;
        for (int i = 1; i < argc; ++i)
        {
            const std::wstring_view token = argv[i];
            if (token == L"--one-way")
                o.oneWay = true;
            else if (token == L"--no-pressure")
                o.noPressure = true;
            else if (token == L"--section")
                o.section = true;
            else if (token == L"--surface-only")
                o.surfaceOnly = true;
            else if (token == L"--no-spray")
                o.noSpray = true;
            else if (token == L"--mute")
                o.mute = true;
            else if (token == L"--preset" || token == L"--controls")
            {
                if (configured)
                    throw std::invalid_argument("Specify one control source");
                configured = true;
                if (token == L"--preset" && i + 1 < argc)
                    o.controls = Controls::Load(argv[++i]);
                else if (token == L"--controls" && i + 3 < argc)
                {
                    std::wistringstream input(std::format(L"{} {} {}", argv[i + 1], argv[i + 2], argv[i + 3]));
                    o.controls = Controls::Read(input);
                    i += 3;
                }
                else
                    throw std::invalid_argument("Expected --preset FILE or --controls SEA WIND BUOYANCY");
            }
            else
                args.push_back(token);
        }
        if (o.section && o.surfaceOnly)
            throw std::invalid_argument("Section view needs the 3D solver");
        if (args.empty())
            return o;
        const auto mode = args[0];
        if ((mode == L"--check-audio" || mode == L"--check-fluid" || mode == L"--check-water" ||
             mode == L"--check-pressure" || mode == L"--check-preview") &&
            args.size() == 1)
        {
            if (configured || o.noPressure || o.oneWay || o.mute || o.surfaceOnly || o.noSpray || o.section)
                throw std::invalid_argument("Run each check without scene overrides");
            o.checkPreview = mode == L"--check-preview";
            o.checkPressure = mode == L"--check-pressure";
            o.checkWater = mode == L"--check-water";
            o.checkAudio = mode == L"--check-audio";
            o.checkFluid = mode == L"--check-fluid";
            return o;
        }
        if (mode == L"--turn" && args.size() == 2 && !args[1].empty())
        {
            if (configured || o.noPressure || o.oneWay || o.mute || o.surfaceOnly || o.noSpray || o.section)
                throw std::invalid_argument("Run the listener demo without scene overrides");
            o.turn = args[1];
            return o;
        }
        if (mode == L"--audio" && args.size() == 2 && !args[1].empty())
        {
            o.audio = args[1];
            return o;
        }
        if ((mode == L"--events" || mode == L"--trace" || mode == L"--pressure-trace") && args.size() == 2)
        {
            if (args[1].empty())
                throw std::invalid_argument("Missing CSV filename");
            o.csv = args[1];
            o.pressureTrace = mode == L"--pressure-trace";
            o.trace = mode == L"--trace";
            return o;
        }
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
        o.benchmark = mode == L"--benchmark";
        const size_t offset = o.benchmark ? 1 : 2;
        if (mode == L"--proof" && (args.size() == 2 || args.size() == 3))
        {
            o.proof = true;
            o.width = 960;
            o.height = 540;
            o.count = static_cast<UINT>(ProofSeconds.size());
            if (args.size() == 3)
                o.quality = read(2, 1, 4);
        }
        else if ((mode == L"--capture" || o.benchmark) && (args.size() == offset + 5 || args.size() == offset + 6))
        {
            o.fps = read(offset + 2, 1, 240);
            o.start = read(offset, 0, 50 * o.fps - 1);
            o.count = read(offset + 1, 1, 50 * o.fps - o.start);
            o.width = read(offset + 3, 1, 8192);
            o.height = read(offset + 4, 1, 8192);
            if (args.size() == offset + 6)
                o.quality = read(offset + 5, 1, 4);
        }
        else
            throw std::invalid_argument("Tempest [--no-pressure] [--one-way] [--mute] [--surface-only | --section] "
                                        "[--no-spray] [--controls SEA WIND BUOYANCY | --preset FILE] "
                                        "[--check-preview | --check-pressure | --check-water | --check-audio | "
                                        "--check-fluid | --turn WAV | --audio WAV | "
                                        "--pressure-trace CSV | --events CSV | --trace CSV | --proof DIR [QUALITY] | "
                                        "(--capture DIR | --benchmark) START COUNT FPS WIDTH HEIGHT [QUALITY]]");
        if (!o.benchmark)
        {
            o.directory = args[1];
            if (!fs::is_directory(o.directory))
                throw std::invalid_argument("Capture directory must exist");
        }
        return o;
    }

    void Export(const Settings& o, const Dynamics& dynamics)
    {
        std::ofstream csv;
        csv.exceptions(std::ios::failbit | std::ios::badbit);
        csv.open(o.csv, std::ios::noreplace);
        csv << std::setprecision(9);
        if (o.pressureTrace)
        {
            csv << "t,heave_mps2,pitch_radps2,roll_radps2,cargo_x_mps2,cargo_y_mps2,cargo_z_mps2,spin_radps2\n";
            for (int i = 0; i < 50 * Fluid::Hz; ++i)
            {
                const float t = float(i) / Fluid::Hz;
                const auto a = dynamics.Applied(t);
                csv << t << ',' << a.heave << ',' << a.pitch << ',' << a.roll << ',' << a.cargoX << ',' << a.cargoY
                    << ',' << a.cargoZ << ',' << a.spin << '\n';
            }
            csv.close();
            return;
        }
        if (o.trace)
            csv << "t,heave_m,pitch_rad,roll_rad,wash_depth_m,cargo_x_m,cargo_y_m,cargo_z_m,cargo_angle_z_rad,"
                   "impact_time_s,impact_x_m,impact_z_m,impact_speed_mps,break_time_s,damage_01,bow_wash_01,stern_wash_"
                   "01,cargo_pitch_rad,impact_surface_m\n";
        auto validate = [](const auto& s)
        {
            for (auto value : s)
                if (!std::isfinite(value))
                    throw std::runtime_error("Nonfinite dynamics sample");
            if ((s[8] != -1 && (s[8] < 0 || s[8] > 50 || s[11] < 0 || s[12] < 0 || s[12] > s[8])) ||
                (s[12] != -1 && (s[12] < 0 || s[12] > 50)))
                throw std::runtime_error("Invalid cargo event sequence");
        };
        for (UINT i = 0; i < 3000; ++i)
        {
            const float time = float(i) / 60;
            const auto s = dynamics.Sample(time);
            validate(s);
            const float pitch = dynamics.CargoPitch(time);
            const float surface = s[8] < 0 ? 0.f : dynamics.ImpactSurface();
            if (!std::isfinite(surface))
                throw std::runtime_error("Invalid impact surface height");
            if (!std::isfinite(pitch))
                throw std::runtime_error("Invalid cargo pitch");
            if (o.trace)
            {
                csv << time;
                for (float value : s)
                    csv << ',' << value;
                csv << ',' << pitch << ',' << surface << '\n';
            }
        }
        const auto final = dynamics.Sample(49.99f);
        validate(final);
        if (!o.trace)
        {
            csv << "sea,wind,buoyancy,impact_time,impact_x,impact_z,impact_speed,break_time,samples,valid\n";
            csv << o.controls.sea << ',' << o.controls.wind << ',' << o.controls.buoyancy;
            for (int i = 8; i <= 12; ++i)
                csv << ',' << final[i];
            csv << ",3000,1\n";
        }
        csv.close();
    }

    // HLSL b0 is eleven packed float4s, passed inline instead of a descriptor.
    struct Constants
    {
        float shot[4];
        std::array<float, 16> motion;
        float controls[4], eye[4], view[4], position[4], right[4], forward[4];
    };
    constexpr UINT ConstantCount = sizeof(Constants) / sizeof(float);
    static_assert(ConstantCount == 44);
    ComPtr<ID3D12RootSignature> SceneRoot(ID3D12Device* device)
    {
        D3D12_ROOT_PARAMETER parameters[2]{};
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[0].Constants.Num32BitValues = ConstantCount;
        parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        parameters[1].Descriptor.ShaderRegister = 0;
        parameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC signature{};
        signature.NumParameters = 2;
        signature.pParameters = parameters;
        ComPtr<ID3DBlob> blob;
        Check(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr),
              "Serialize Tempest root");
        ComPtr<ID3D12RootSignature> root;
        Check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)),
              "Create Tempest root");
        return root;
    }

    struct Slot
    {
        UINT number = 0;
        std::unique_ptr<Readback> capture;
        static_assert(Fluid::Width == 80 && Fluid::Height == 128, "Update HLSL cell indexing with the solver");
        // One upload per in-flight slot. Destroy the commands first so the
        // submission fence guards both buffers even during stack unwinding.
        std::unique_ptr<Spark::RHI::IRHIBuffer> surface;
        Commands<1> commands;
        Slot(D3D12Device& spark, Texture* target) : commands(spark.GetD3D12Device(), spark.GetDirectQueue())
        {
            if (target)
                capture = std::make_unique<Readback>(spark, Resource(*target));
            Spark::RHI::RHIBufferDesc desc;
            static_assert(Dynamics::DeckCount == 4305 && Fluid::Hz == 30, "Update Ship.hlsli rail and history offsets");
            desc.size = (Fluid::Count + Dynamics::DeckCount + WaterPlayback::Count) * sizeof(float);
            desc.stride = sizeof(float);
            desc.usage = Spark::RHI::RHIBufferUsage::Structured;
            desc.access = Spark::RHI::RHIBufferAccess::Dynamic;
            desc.debugName = "Tempest water surface";
            surface = spark.CreateBuffer(desc);
            if (!surface || !surface->GetNativeHandle() || surface->GetSize() < desc.size)
                throw std::runtime_error("Cannot allocate Spark surface upload");
        }

        D3D12_GPU_VIRTUAL_ADDRESS Upload(D3D12Device& spark, const Dynamics& dynamics, float time,
                                         const WaterPlayback* water, bool spray) const
        {
            auto* mapped = spark.MapBuffer(surface.get());
            if (!mapped)
                throw std::runtime_error("Cannot map Spark surface upload");
            dynamics.Surface(time, static_cast<float*>(mapped));
            dynamics.Deck(time, static_cast<float*>(mapped) + Fluid::Count);
            auto* field = static_cast<float*>(mapped) + Fluid::Count + Dynamics::DeckCount;
            if (water)
                water->Write(time, field, spray);
            else
                std::fill_n(field, WaterPlayback::Count, 0.f);
            spark.UnmapBuffer(surface.get());
            return static_cast<ID3D12Resource*>(surface->GetNativeHandle())->GetGPUVirtualAddress();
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
        const auto shader = directory / L"Tempest.hlsl";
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
        Check(hr, "Compile Tempest.hlsl");
        ComPtr<IDxcBlob> code;
        Check(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&code), nullptr), "Read DXIL");
        const auto* bytes = static_cast<const BYTE*>(code->GetBufferPointer());
        return {bytes, bytes + code->GetBufferSize()};
    }

    class Renderer
    {
      public:
        Renderer(D3D12Device& spark, const Settings& o, const Scene& scene)
            : m_spark(spark), m_options(o), m_scene(scene)
        {
            auto* device = spark.GetD3D12Device();

            const auto vs = Compile(L"VS", L"vs_6_0");
            const auto ps = Compile(L"PS", L"ps_6_0");
            m_root = SceneRoot(device);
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
            desc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
            Check(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&m_pipeline)), "Create Tempest pipeline");
            if (o.count)
                m_output = Target(spark, o, false);
            for (auto& slot : m_slots)
                slot = std::make_unique<Slot>(spark, o.benchmark ? nullptr : m_output.get());
        }

        void PrepareWater(float time)
        {
            const auto& c = m_scene.controls;
            if (!m_options.surfaceOnly)
                m_scene.water->Prepare(*m_scene.dynamics, c.sea, c.wind, c.buoyancy, m_scene.feedback, time);
        }

        void Draw(float time, UINT number, Texture* preview = nullptr)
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
            const auto& c = m_scene.controls;
            const auto& cam = m_scene.camera;
            const auto& dynamics = *m_scene.dynamics;
            PrepareWater(time);
            const auto address = slot.Upload(m_spark, dynamics, time, m_scene.water.get(), !m_options.noSpray);
            const auto listener =
                cam.active ? FreeListener(cam.x, cam.y, cam.z, cam.yaw, cam.pitch) : FilmListener(time, dynamics);
            const auto motion = dynamics.Sample(time);
            const Constants values{{time, float(m_options.width), float(m_options.height), float(m_options.quality)},
                                   motion,
                                   {c.sea, c.wind, c.buoyancy, float(cam.active)},
                                   {cam.x, cam.y, cam.z, cam.yaw},
                                   {cam.pitch, dynamics.CargoPitch(time),
                                    motion[8] < 0 ? 0.f : dynamics.ImpactSurface(), m_options.surfaceOnly ? 0.f : 1.f},
                                   {listener.position[0], listener.position[1], listener.position[2], 0},
                                   {listener.right[0], listener.right[1], listener.right[2], float(m_scene.section)},
                                   {listener.forward[0], listener.forward[1], listener.forward[2], 0}};
            auto* list = slot.commands.Begin();
            const D3D12_VIEWPORT viewport{0, 0, values.shot[1], values.shot[2], 0, 1};
            const D3D12_RECT rect{0, 0, LONG(m_options.width), LONG(m_options.height)};
            const auto view = Rtv(*target);
            Transition(list, resource, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
            list->RSSetViewports(1, &viewport);
            list->RSSetScissorRects(1, &rect);
            list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            list->OMSetRenderTargets(1, &view, FALSE, nullptr);
            list->SetPipelineState(m_pipeline.Get());
            list->SetGraphicsRootSignature(m_root.Get());
            list->SetGraphicsRoot32BitConstants(0, ConstantCount, &values, 0);
            list->SetGraphicsRootShaderResourceView(1, address);
            list->DrawInstanced(3, 1, 0, 0);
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
        const Scene& m_scene;
        ComPtr<ID3D12RootSignature> m_root;
        ComPtr<ID3D12PipelineState> m_pipeline;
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
        auto* editor = reinterpret_cast<Editor*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (editor && editor->Input(window, message, key, data))
            return 0;
        return DefWindowProcW(window, message, key, data);
    }

    void Preview(D3D12Device& spark, Renderer& renderer, const Settings& opts, Scene& scene)
    {
        SetProcessDPIAware();
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"Tempest";
        wc.lpfnWndProc = WindowProc;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        if (!RegisterClassW(&wc))
            throw std::runtime_error("Window registration failed");
        constexpr DWORD style = WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
        RECT rect{0, 0, static_cast<LONG>(opts.width), static_cast<LONG>(opts.height)};
        AdjustWindowRect(&rect, style, FALSE);
        HWND window =
            CreateWindowExW(0, wc.lpszClassName, L"Tempest | SparkEngine D3D12", style, CW_USEDEFAULT, CW_USEDEFAULT,
                            rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, wc.hInstance, nullptr);
        if (!window)
            throw std::runtime_error("Window creation failed");
        Spark::RHI::RHISwapChainDesc desc{window, opts.width, opts.height};
        auto chain = spark.CreateSwapChain(desc);
        if (!chain)
            throw std::runtime_error("Spark could not create a swap chain");
        Editor editor(scene, ExecutableDirectory(), opts.mute);
        SetLastError(ERROR_SUCCESS);
        if (!SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&editor)) &&
            GetLastError() != ERROR_SUCCESS)
            throw std::runtime_error("Could not attach editor");
        ShowWindow(window, SW_SHOW);
        auto last = Clock::now();
        UINT frame = 0;
        MSG message{};
        while (message.message != WM_QUIT)
        {
            if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&message);
                DispatchMessageW(&message);
                continue;
            }
            if (IsIconic(window))
            {
                WaitMessage();
                continue;
            }
            const auto now = Clock::now();
            // Seek and physics edits can require replaying from a checkpoint.
            // Finish that work before restarting audio and advancing the shot clock.
            const double elapsed = std::chrono::duration<double>(now - last).count();
            last = now;
            const float time = editor.Tick(window, elapsed,
                                           [&](float target)
                                           {
                                               renderer.PrepareWater(target);
                                               last = Clock::now();
                                           });
            renderer.Draw(time, frame++, chain->GetBackBuffer());
            if (!chain->Present(true))
                throw std::runtime_error("Spark presentation failed");
        }
        renderer.Finish();
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        chain.reset();
        DestroyWindow(window);
    }
} // namespace Tempest

int wmain(int argc, wchar_t** argv)
{
    try
    {
        using namespace Tempest;
        const auto start = Clock::now();
        const auto options = Parse(argc, argv);
        if (options.checkAudio)
        {
            CheckAudio();
            return 0;
        }
        if (options.checkPreview)
        {
            CheckPreview();
            return 0;
        }
        if (options.checkPressure)
        {
            CheckPressureFaces();
            CheckPressure();
            return 0;
        }
        if (options.checkWater)
        {
            CheckTopside();
            CheckVolume();
            CheckSpray();
            CheckPlayback();
            return 0;
        }
        if (options.checkFluid)
        {
            CheckFluid();
            return 0;
        }
        if (!options.turn.empty())
        {
            if (fs::exists(options.turn))
                throw std::invalid_argument("Demo file already exists");
            TurnDemo(options.turn);
            return 0;
        }
        Scene scene(options.controls, !options.oneWay, !options.noPressure);
        scene.section = options.section;
        scene.hasVolume = !options.surfaceOnly;
        if (!options.audio.empty())
        {
            if (fs::exists(options.audio))
                throw std::invalid_argument("Audio file already exists");
            RenderAudio(options.audio, *scene.dynamics, scene.controls);
            return 0;
        }
        if (!options.csv.empty())
        {
            Export(options, *scene.dynamics);
            return 0;
        }
        D3D12Device spark;
        Spark::RHI::RHIDeviceDesc desc;
        desc.applicationName = "Tempest";
        desc.preferredBackend = Spark::RHI::GraphicsBackend::D3D12;
        if (!spark.Initialize(desc) || !spark.GetAdapter() || !spark.GetDirectQueue())
            throw std::runtime_error("Spark D3D12 initialization failed");
        DXGI_ADAPTER_DESC1 adapter{};
        Check(spark.GetAdapter()->GetDesc1(&adapter), "Read adapter details");
        std::cout << spark.GetDeviceInfo() << std::flush;
        if (spark.IsSoftwareDevice() || (adapter.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            throw std::runtime_error("Tempest requires hardware D3D12, software adapter rejected");
        if (!options.surfaceOnly)
            scene.water = std::make_unique<WaterPlayback>();
        Renderer renderer(spark, options, scene);
        const double setup = std::chrono::duration<double>(Clock::now() - start).count();
        std::cout << std::format("{}x{} quality {}  startup {:.3f} s\n", options.width, options.height, options.quality,
                                 setup)
                  << std::flush;
        if (options.count)
            Offscreen(renderer, options);
        else
            Preview(spark, renderer, options, scene);
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Tempest: " << error.what() << '\n';
        return 1;
    }
}
