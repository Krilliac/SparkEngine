// Spark owns the D3D12 device, queues, render targets, uploads and CPU readback.
// Compute outputs and submission resources are private to each in-flight slot.
#include "CinderFrames.h"

#include <chrono>
#include <cmath>
#include <mmsystem.h>

namespace CinderDX12
{
    using Clock = std::chrono::steady_clock;
    using Constants = std::array<float, 8>;

    UINT SlowConsumerDelay()
    {
        wchar_t text[16]{};
        const auto length = GetEnvironmentVariableW(L"CINDER_SLOW_MS", text, static_cast<DWORD>(std::size(text)));
        if (!length)
            return 0;
        if (length > 5 || std::wstring_view(text).find_first_not_of(L"0123456789") != std::wstring_view::npos ||
            std::stoul(text) > 60000)
            throw std::invalid_argument("CINDER_SLOW_MS must be a delay in [0, 60000]");
        return static_cast<UINT>(std::stoul(text));
    }

    void RunCompute(Frame& slot, const Pipelines& passes, const Options& opts, const Constants& constants)
    {
        auto* list = slot.compute.Begin();
        list->SetComputeRootSignature(passes.computeRoot.Get());
        list->SetComputeRoot32BitConstants(0, 8, constants.data(), 0);
        list->SetComputeRootShaderResourceView(1, slot.current.Address());
        list->SetComputeRootUnorderedAccessView(2, slot.tiles->GetGPUVirtualAddress());
        list->SetComputeRootUnorderedAccessView(3, slot.particles->GetGPUVirtualAddress());
        for (auto* buffer : {slot.tiles.Get(), slot.particles.Get()})
            Transition(list, buffer, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

        const auto dispatch = [&](ID3D12PipelineState* pipeline, UINT threads)
        {
            const UINT groups = (threads + 63) / 64;
            constexpr UINT limit = D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION;
            list->SetPipelineState(pipeline);
            list->Dispatch(std::min(groups, limit), (groups + limit - 1) / limit, 1);
        };
        dispatch(passes.clear.Get(), std::max(TileWords(opts), opts.width * opts.height));
        // Both atomic passes must see the clear. They write independent buffers.
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        list->ResourceBarrier(1, &barrier);
        slot.compute.timer.Mark(list);
        dispatch(passes.cull.Get(), Fracture::CullCount);
        slot.compute.timer.Mark(list);
        dispatch(passes.particles.Get(), 131072);
        for (auto* buffer : {slot.tiles.Get(), slot.particles.Get()})
            Transition(list, buffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
        slot.compute.timer.Mark(list);
        slot.compute.Submit();
    }

    class Renderer
    {
      public:
        Renderer(D3D12Device& spark, const Options& options)
            : m_spark(spark), m_options(options), m_pass(spark.GetD3D12Device(), options), m_images(spark, options),
              m_output(options.count ? Target(spark, options, false) : nullptr),
              m_delay(m_output && !options.benchmark ? SlowConsumerDelay() : 0)
        {
            for (auto& slot : m_slots)
                slot = std::make_unique<Frame>(spark, options, m_output.get());
            std::cout << std::format("D3D12 {} slots={} compute=Clear,Cull,Particles direct={}Scene,Resolve{}\n",
                                     options.ultra ? "Ultra SM6.5 DXR1.1" : "SM5", Depth, options.ultra ? "DXR," : "",
                                     m_slots[0]->capture ? ",Copy" : "")
                      << std::flush;
        }

        void Draw(float time, UINT number, Texture* preview = nullptr)
        {
            if (m_submitted == 0)
                m_start = Clock::now();
            if (m_submitted - m_retired == Depth)
                Retire();
            auto& slot = *m_slots[m_submitted % Depth];
            auto* target = m_output ? m_output.get() : preview;
            if (!target || !target->GetRenderTargetView() || !Resource(*target) ||
                Resource(*target)->GetDesc().Format != OutputFormat(m_options.hdr))
                throw std::runtime_error("Invalid Spark render target or display format");

            slot.number = number;
            const bool valid = m_submitted && time >= m_previousTime;
            const Constants constants{time,
                                      float(m_options.width),
                                      float(m_options.height),
                                      float(m_options.quality),
                                      valid ? m_previousTime : time,
                                      float(m_options.hdr),
                                      valid ? 1.f : 0.f,
                                      float(number)};
            m_fracture.Sample(time, m_current);
            slot.current.Write(m_spark, m_current.data());
            slot.previous.Write(m_spark, valid ? m_previous.data() : m_current.data());
            RunCompute(slot, m_pass, m_options, constants);

            auto* list = slot.direct.Begin();
            D3D12_GPU_VIRTUAL_ADDRESS tlas = 0;
            if (m_options.ultra)
            {
                tlas = slot.rays.Build(m_spark.GetD3D12Device(), list, m_current.data(), m_options.maskRays);
                if (!tlas)
                    throw std::runtime_error("Missing DXR acceleration structure");
                slot.direct.timer.Mark(list);
            }
            const D3D12_VIEWPORT viewport{0, 0, constants[1], constants[2], 0, 1};
            const D3D12_RECT rect{0, 0, static_cast<LONG>(m_options.width), static_cast<LONG>(m_options.height)};
            list->RSSetViewports(1, &viewport);
            list->RSSetScissorRects(1, &rect);
            list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            Scene(list, slot, constants, tlas);
            slot.direct.timer.Mark(list);
            Resolve(list, *target, constants, slot.capture != nullptr);
            slot.direct.timer.Mark(list);
            if (slot.capture)
            {
                slot.capture->Copy(list, Resource(*target));
                Transition(list, Resource(*target), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
                slot.direct.timer.Mark(list);
            }
            // GPU-side dependency only. Neither queue may reuse a slot until
            // both fences and CPU consumption have completed.
            slot.compute.MakeConsumerWait(m_spark.GetDirectQueue());
            slot.direct.Submit();
            ++m_submitted;
            m_previousTime = time;
            m_previous.swap(m_current);
        }

        void Finish()
        {
            while (m_retired < m_submitted)
                Retire();
            if (m_options.count && m_retired != m_options.count)
                throw std::runtime_error("Incomplete D3D12 capture or benchmark");
            if (!m_retired)
                return;

            const double elapsed = std::chrono::duration<double>(Clock::now() - m_start).count();
            const double n = static_cast<double>(m_retired);
            std::cout << std::format(
                "D3D12 compute GPU ms/frame samples={} clear={:.5f} cull={:.5f} particles={:.5f}\n", m_retired,
                m_compute[0] / n, m_compute[1] / n, m_compute[2] / n);
            std::cout << std::format("D3D12 direct GPU ms/frame samples={}", m_retired);
            const UINT scene = m_options.ultra ? 1 : 0;
            if (m_options.ultra)
                std::cout << std::format(" dxr={:.5f}", m_direct[0] / n);
            std::cout << std::format(" scene={:.5f} resolve={:.5f}", m_direct[scene] / n, m_direct[scene + 1] / n);
            if (m_slots[0]->capture)
                std::cout << std::format(" copy={:.5f}", m_direct[scene + 2] / n);
            std::cout << std::format("\nD3D12 wall time {:.3f} s  {:.2f} fps\n", elapsed, n / elapsed) << std::flush;
        }

      private:
        void Scene(ID3D12GraphicsCommandList* list, const Frame& slot, const Constants& constants,
                   D3D12_GPU_VIRTUAL_ADDRESS tlas)
        {
            for (auto* buffer : {slot.tiles.Get(), slot.particles.Get()})
                Transition(list, buffer, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            for (auto* image : {m_images.color.get(), m_images.motion.get()})
                Transition(list, Resource(*image), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
            const D3D12_CPU_DESCRIPTOR_HANDLE targets[]{Rtv(*m_images.color), Rtv(*m_images.motion)};
            list->OMSetRenderTargets(2, targets, FALSE, nullptr);
            list->SetPipelineState(m_pass.scene.Get());
            list->SetGraphicsRootSignature(m_pass.sceneRoot.Get());
            list->SetGraphicsRoot32BitConstants(0, 8, constants.data(), 0);
            list->SetGraphicsRootShaderResourceView(1, slot.current.Address());
            list->SetGraphicsRootShaderResourceView(2, slot.tiles->GetGPUVirtualAddress());
            list->SetGraphicsRootShaderResourceView(3, slot.previous.Address());
            list->SetGraphicsRootShaderResourceView(4, slot.particles->GetGPUVirtualAddress());
            if (tlas)
                list->SetGraphicsRootShaderResourceView(5, tlas);
            list->DrawInstanced(3, 1, 0, 0);
            for (auto* buffer : {slot.tiles.Get(), slot.particles.Get()})
                Transition(list, buffer, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
            for (auto* image : {m_images.color.get(), m_images.motion.get()})
                Transition(list, Resource(*image), D3D12_RESOURCE_STATE_RENDER_TARGET,
                           D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }

        void Resolve(ID3D12GraphicsCommandList* list, Texture& target, const Constants& constants, bool capture)
        {
            const UINT index = m_submitted % 2;
            auto& previous = *m_images.history[index];
            auto& next = *m_images.history[1 - index];
            Transition(list, Resource(previous), D3D12_RESOURCE_STATE_COMMON,
                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            Transition(list, Resource(next), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
            Transition(list, Resource(target), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
            const D3D12_CPU_DESCRIPTOR_HANDLE targets[]{Rtv(target), Rtv(next)};
            list->OMSetRenderTargets(2, targets, FALSE, nullptr);
            list->SetPipelineState(m_pass.resolve.Get());
            list->SetGraphicsRootSignature(m_pass.resolveRoot.Get());
            list->SetGraphicsRoot32BitConstants(0, 8, constants.data(), 0);
            ID3D12DescriptorHeap* heaps[]{m_images.views.Get()};
            list->SetDescriptorHeaps(1, heaps);
            list->SetGraphicsRootDescriptorTable(1, m_images.table[index]);
            list->DrawInstanced(3, 1, 0, 0);

            for (auto* image : {m_images.color.get(), m_images.motion.get(), &previous})
                Transition(list, Resource(*image), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                           D3D12_RESOURCE_STATE_COMMON);
            Transition(list, Resource(next), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON);
            Transition(list, Resource(target), D3D12_RESOURCE_STATE_RENDER_TARGET,
                       capture ? D3D12_RESOURCE_STATE_COPY_SOURCE : D3D12_RESOURCE_STATE_COMMON);
        }

        void Retire()
        {
            auto& slot = *m_slots[m_retired % Depth];
            slot.direct.Complete();
            slot.compute.Complete();
            Check(m_spark.GetD3D12Device()->GetDeviceRemovedReason(), "GPU execution");
            const auto compute = slot.compute.timer.ReadMilliseconds(3);
            const auto direct = slot.direct.timer.ReadMilliseconds(2 + UINT(m_options.ultra) + (slot.capture ? 1 : 0));
            for (size_t i = 0; i < compute.size(); ++i)
                m_compute[i] += compute[i];
            for (size_t i = 0; i < direct.size(); ++i)
                m_direct[i] += direct[i];

            if (slot.capture)
            {
                if (slot.number != m_options.start + m_retired)
                    throw std::runtime_error("Unexpected frame in capture queue");
                const auto name = std::format("frame-{:05}.bmp", slot.number);
                if (m_delay)
                    Sleep(m_delay);
                slot.capture->Save(m_options.directory / name);
                if (m_delay)
                    std::cout << std::format("D3D12 consumed frame={} slot={} delay_ms={}\n", slot.number,
                                             m_retired % Depth, m_delay)
                              << std::flush;
                const UINT done = m_retired + 1;
                if (done == 1 || done % m_options.fps == 0 || done == m_options.count)
                {
                    const double elapsed = std::chrono::duration<double>(Clock::now() - m_start).count();
                    std::cout << std::format("{}  {}/{}  {:.3f} s  {:.2f} fps\n", name, done, m_options.count, elapsed,
                                             done / elapsed)
                              << std::flush;
                }
            }
            ++m_retired;
        }

        static constexpr UINT Depth = 3;
        D3D12Device& m_spark;
        const Options& m_options;
        Pipelines m_pass;
        Images m_images;
        std::unique_ptr<Texture> m_output;
        UINT m_delay;
        Fracture m_fracture;
        std::vector<Shard> m_current = std::vector<Shard>(Fracture::SampleCount);
        std::vector<Shard> m_previous = std::vector<Shard>(Fracture::SampleCount);
        float m_previousTime = 0;
        UINT m_submitted = 0, m_retired = 0;
        Clock::time_point m_start;
        std::array<double, 3> m_compute{};
        std::array<double, 4> m_direct{};
        std::array<std::unique_ptr<Frame>, Depth> m_slots;
    };

    void Offscreen(Renderer& renderer, const Options& opts)
    {
        for (UINT i = 0; i < opts.count; ++i)
        {
            const UINT frame = opts.start + i;
            const float seconds = static_cast<float>(frame % (24 * opts.fps)) / static_cast<float>(opts.fps);
            renderer.Draw(seconds, frame);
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
        wc.lpszClassName = L"Cinderfall";
        wc.lpfnWndProc = WindowProc;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        if (!RegisterClassW(&wc))
            throw std::runtime_error("Window registration failed");
        constexpr DWORD style = WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
        RECT rect{0, 0, static_cast<LONG>(opts.width), static_cast<LONG>(opts.height)};
        AdjustWindowRect(&rect, style, FALSE);
        HWND window =
            CreateWindowExW(0, wc.lpszClassName, L"Cinderfall | SparkEngine D3D12", style, CW_USEDEFAULT, CW_USEDEFAULT,
                            rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, wc.hInstance, nullptr);
        if (!window)
            throw std::runtime_error("Window creation failed");
        Spark::RHI::RHISwapChainDesc desc{window, opts.width, opts.height};
        if (opts.hdr == 1)
            desc.format = Spark::RHI::PixelFormat::R10G10B10A2_UNORM;
        if (opts.hdr == 2)
            desc.format = Spark::RHI::PixelFormat::R16G16B16A16_FLOAT;
        auto chain = spark.CreateSwapChain(desc);
        if (!chain)
            throw std::runtime_error("Spark could not create a swap chain");
        auto* dxgi = static_cast<Spark::RHI::D3D12::D3D12SwapChain*>(chain.get())->GetDXGISwapChain();
        ConfigureHDR(dxgi, opts.hdr);
        wchar_t probe[2]{};
        if (opts.hdr && GetEnvironmentVariableW(L"CINDER_HDR_PROBE", probe, 2) == 1 && probe[0] == L'1')
        {
            // Hidden one-frame diagnostic. Bypass the bool Present wrapper so
            // the caller can distinguish S_OK from e.g. DXGI_STATUS_OCCLUDED.
            DXGI_SWAP_CHAIN_DESC1 actual{};
            Check(dxgi->GetDesc1(&actual), "Inspect HDR swap chain");
            renderer.Draw(16.6f, 996, chain->GetBackBuffer());
            const auto hr = dxgi->Present(1, 0);
            std::cout << std::format("D3D12 HDR probe mode={} format={} Present HRESULT=0x{:08X}\n",
                                     opts.hdr == 1 ? "hdr10" : "scrgb", UINT(actual.Format), UINT(hr))
                      << std::flush;
            renderer.Finish();
            chain.reset();
            DestroyWindow(window);
            Check(hr, "HDR probe Present");
            if (hr != S_OK)
                throw std::runtime_error("HDR presentation inconclusive");
            return;
        }
        ShowWindow(window, SW_SHOW);
        const auto audio = ExecutableDirectory() / L"Cinderfall.wav";
        std::error_code error;
        const bool hasAudio = fs::is_regular_file(audio, error);
        constexpr DWORD flags = SND_FILENAME | SND_ASYNC | SND_LOOP | SND_NODEFAULT;
        const bool playing = hasAudio && PlaySoundW(audio.c_str(), nullptr, flags);
        if (hasAudio && !playing)
            std::cerr << "Could not play Cinderfall.wav. Continuing silently.\n";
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
            renderer.Draw(static_cast<float>(std::fmod(elapsed, 24.0)), frame++, chain->GetBackBuffer());
            if (!chain->Present(true))
                throw std::runtime_error("Spark presentation failed");
        }
        renderer.Finish();
        if (playing)
            PlaySoundW(nullptr, nullptr, 0);
        chain.reset();
        DestroyWindow(window);
    }
} // namespace CinderDX12

int wmain(int argc, wchar_t** argv)
{
    try
    {
        using namespace CinderDX12;
        const auto options = ParseOptions(argc, argv);
        if (options.maskRays)
            std::cout << "DXR diagnostic: all acceleration structure instances masked\n";
        if (options.dx11)
            return RunEleven(options);
        const auto start = Clock::now();
        D3D12Device spark;
        Spark::RHI::RHIDeviceDesc desc;
        desc.applicationName = "Cinderfall";
        desc.preferredBackend = Spark::RHI::GraphicsBackend::D3D12;
        if (!spark.Initialize(desc) || !spark.GetAdapter() || !spark.GetDirectQueue() || !spark.GetComputeQueue())
            throw std::runtime_error("Spark D3D12 initialization failed");
        DXGI_ADAPTER_DESC1 adapter{};
        Check(spark.GetAdapter()->GetDesc1(&adapter), "Read adapter details");
        std::cout << spark.GetDeviceInfo() << std::flush;
        if (spark.IsSoftwareDevice() || (adapter.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            throw std::runtime_error("Cinderfall requires hardware D3D12, software adapter rejected");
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
        std::cerr << "Cinderfall: " << error.what() << '\n';
        return 1;
    }
}
