// Full-screen Spark D3D12 pass using Cinderfall's fenced queue and lossless BMP reader.
#include "../Cinderfall/CinderFrames.h"
#include <chrono>
#include <cmath>
#include <mmsystem.h>

namespace Tempest
{
    using namespace CinderDX12;
    using Clock = std::chrono::steady_clock;
    constexpr std::array ProofSeconds{4u, 12u, 21u, 30u, 37u, 40u, 42u, 47u};

    struct Settings : Options
    {
        bool proof = false;
        UINT Frame(UINT i) const { return proof ? ProofSeconds.at(i) * fps : start + i; }
    };

    Settings Parse(int argc, wchar_t** argv)
    {
        Settings o;
        o.fps = 60;
        if (argc == 1)
            return o;
        auto read = [&](int i, UINT low, UINT high)
        {
            const std::wstring_view s = argv[i];
            if (s.empty() || s.size() > 9 || s.find_first_not_of(L"0123456789") != s.npos)
                throw std::invalid_argument("Expected an unsigned integer");
            const auto n = std::stoul(std::wstring(s));
            if (n < low || n > high)
                throw std::invalid_argument("Argument out of range");
            return static_cast<UINT>(n);
        };
        const std::wstring_view mode = argv[1];
        if (mode == L"--proof" && (argc == 3 || argc == 4))
        {
            o.proof = true;
            o.width = 960;
            o.height = 540;
            o.count = static_cast<UINT>(ProofSeconds.size());
            if (argc == 4)
                o.quality = read(3, 1, 4);
        }
        else if (mode == L"--capture" && (argc == 8 || argc == 9))
        {
            o.fps = read(5, 1, 240);
            o.start = read(3, 0, 50 * o.fps - 1);
            o.count = read(4, 1, 50 * o.fps - o.start);
            o.width = read(6, 1, 8192);
            o.height = read(7, 1, 8192);
            if (argc == 9)
                o.quality = read(8, 1, 4);
        }
        else
            throw std::invalid_argument(
                "Tempest [--capture DIR START COUNT FPS WIDTH HEIGHT [QUALITY] | --proof DIR [QUALITY]]");
        o.directory = argv[2];
        if (!fs::is_directory(o.directory))
            throw std::invalid_argument("Capture directory must exist");
        return o;
    }

    struct Slot
    {
        UINT number = 0;
        std::unique_ptr<Readback> capture;
        Commands<1> commands;
        Slot(D3D12Device& spark, Texture* target) : commands(spark.GetD3D12Device(), spark.GetDirectQueue())
        {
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
        Renderer(D3D12Device& spark, const Settings& o) : m_spark(spark), m_options(o)
        {
            auto* device = spark.GetD3D12Device();

            const auto vs = Compile(L"VS", L"vs_6_0");
            const auto ps = Compile(L"PS", L"ps_6_0");
            m_root = Root(device, 0, 0);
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
                slot = std::make_unique<Slot>(spark, m_output.get());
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
            auto* list = slot.commands.Begin();
            const float shot[]{time, float(m_options.width), float(m_options.height), float(m_options.quality)};
            const D3D12_VIEWPORT viewport{0, 0, shot[1], shot[2], 0, 1};
            const D3D12_RECT rect{0, 0, LONG(m_options.width), LONG(m_options.height)};
            const auto view = Rtv(*target);
            Transition(list, resource, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
            list->RSSetViewports(1, &viewport);
            list->RSSetScissorRects(1, &rect);
            list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            list->OMSetRenderTargets(1, &view, FALSE, nullptr);
            list->SetPipelineState(m_pipeline.Get());
            list->SetGraphicsRootSignature(m_root.Get());
            list->SetGraphicsRoot32BitConstants(0, 4, shot, 0);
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
            if (slot.capture)
            {
                if (slot.number != m_options.Frame(m_retired))
                    throw std::runtime_error("Unexpected frame ID");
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
        ComPtr<ID3D12PipelineState> m_pipeline;
        std::unique_ptr<Texture> m_output;
        std::array<std::unique_ptr<Slot>, 3> m_slots;
        UINT m_submitted = 0, m_retired = 0;
        double m_gpuMs = 0;
    };

    void Offscreen(Renderer& renderer, const Settings& opts)
    {
        for (UINT i = 0; i < opts.count; ++i)
        {
            const UINT frame = opts.Frame(i);
            renderer.Draw(float(frame) / float(opts.fps), frame);
        }
        renderer.Finish();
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

    void Preview(D3D12Device& spark, Renderer& renderer, const Options& opts)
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
        ShowWindow(window, SW_SHOW);
        const auto audio = ExecutableDirectory() / L"Tempest.wav";
        std::error_code error;
        const bool hasAudio = fs::is_regular_file(audio, error);
        constexpr DWORD flags = SND_FILENAME | SND_ASYNC | SND_LOOP | SND_NODEFAULT;
        const bool playing = hasAudio && PlaySoundW(audio.c_str(), nullptr, flags);
        if (hasAudio && !playing)
            std::cerr << "Could not play Tempest.wav. Continuing silently.\n";
        const auto start = Clock::now();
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
            const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
            renderer.Draw(static_cast<float>(std::fmod(elapsed, 50.0)), frame++, chain->GetBackBuffer());
            if (!chain->Present(true))
                throw std::runtime_error("Spark presentation failed");
        }
        renderer.Finish();
        if (playing)
            PlaySoundW(nullptr, nullptr, 0);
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
        std::cerr << "Tempest: " << error.what() << '\n';
        return 1;
    }
}
