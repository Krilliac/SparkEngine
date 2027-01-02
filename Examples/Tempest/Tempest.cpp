// Full-screen Spark D3D12 pass using Cinderfall's fenced queue and lossless BMP reader.
#include "TempestFrame.h"
#include "TempestOffline.h"

#include <array>
#include <chrono>
#include <climits>
#include <format>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <vector>
#include "Graphics/RHI/D3D12/D3D12Device.h"
#include <dxcapi.h>
#include "../Cinderfall/CinderFrames.h"

namespace Tempest
{
    using namespace CinderDX12;

    constexpr UINT ConstantCount = sizeof(Constants) / sizeof(float);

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
        // One upload per in-flight slot. Destroy the commands first so the
        // submission fence guards both buffers even during stack unwinding.
        std::unique_ptr<Spark::RHI::IRHIBuffer> surface;
        Commands<1> commands;
        Slot(D3D12Device& spark, Texture* target) : commands(spark.GetD3D12Device(), spark.GetDirectQueue())
        {
            if (target)
                capture = std::make_unique<Readback>(spark, Resource(*target));
            Spark::RHI::RHIBufferDesc desc;
            desc.size = SurfaceFloatCount() * sizeof(float);
            desc.stride = sizeof(float);
            desc.usage = Spark::RHI::RHIBufferUsage::Structured;
            desc.access = Spark::RHI::RHIBufferAccess::Dynamic;
            desc.debugName = "Tempest water surface";
            surface = spark.CreateBuffer(desc);
            if (!surface || !surface->GetNativeHandle() || surface->GetSize() < desc.size)
                throw std::runtime_error("Cannot allocate Spark surface upload");
        }

        D3D12_GPU_VIRTUAL_ADDRESS Upload(D3D12Device& spark, const Scene& scene, float time, bool spray) const
        {
            auto* mapped = spark.MapBuffer(surface.get());
            if (!mapped)
                throw std::runtime_error("Cannot map Spark surface upload");
            WriteSurface(scene, time, static_cast<float*>(mapped), spray);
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
            {
                // Only the render-target extent crosses into the Cinderfall D3D helper.
                Options target;
                target.width = o.width;
                target.height = o.height;
                m_output = Target(spark, target, false);
            }
            for (auto& slot : m_slots)
                slot = std::make_unique<Slot>(spark, o.benchmark ? nullptr : m_output.get());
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
            PrepareWater(m_scene, time);
            const auto address = slot.Upload(m_spark, m_scene, time, !m_options.noSpray);
            const Constants values = SampleFrame(m_scene, m_options, time);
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

    void Preview(D3D12Device& spark, Renderer& renderer, const Settings& opts, Scene& scene)
    {
        PreviewWindow window(scene, opts);
        Spark::RHI::RHISwapChainDesc desc{window.Handle(), opts.width, opts.height};
        auto chain = spark.CreateSwapChain(desc);
        if (!chain)
            throw std::runtime_error("Spark could not create a swap chain");
        window.Show(ExecutableDirectory(), opts.mute);
        UINT frame = 0;
        while (const auto time = window.NextFrame())
        {
            renderer.Draw(*time, frame++, chain->GetBackBuffer());
            if (!chain->Present(true))
                throw std::runtime_error("Spark presentation failed");
        }
        renderer.Finish();
    }

    void Render(const Settings& options, Scene& scene, Clock::time_point start)
    {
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
            InitializeWater(scene);
        Renderer renderer(spark, options, scene);
        const double setup = std::chrono::duration<double>(Clock::now() - start).count();
        std::cout << std::format("{}x{} quality {}  startup {:.3f} s\n", options.width, options.height, options.quality,
                                 setup)
                  << std::flush;
        if (options.count)
            Offscreen(renderer, options);
        else
            Preview(spark, renderer, options, scene);
    }
} // namespace Tempest
