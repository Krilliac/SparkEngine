#include "TestFramework.h"
#include "TestWarnings.h"

#include "Core/Platform.h"
#include "Graphics/RHI/D3D11/D3DValidation.h"
#include "Graphics/RHI/RHIPipelineTypes.h"
#include "Graphics/RHI/RHIResources.h"
#include "Graphics/RHI/RHITypes.h"

#include <array>
#include <cstdint>
#include <limits>

namespace
{
    using namespace Spark::RHI;
    constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInf = std::numeric_limits<float>::infinity();
    constexpr RHIViewport kInvalidViews[] = {
        {0, 0, kNan, 1},       {0, 0, 1, kInf}, {kInf, 0, 2, 2}, {0, kNan, 2, 2}, {0, 0, 2, 2, kNan, 1},
        {0, 0, 2, 2, 0, kInf}, {0, 0, -1, 2},   {0, 0, 1, -1},   {0, 0, 0, 1},    {0, 0, 1, 0}};
} // namespace

TEST(Wave8RhiHybridParity_ConstantWidthsRespectRegisterLimits)
{
    RHIBufferDesc desc{};
    desc.usage = RHIBufferUsage::Constant;
    EXPECT_EQ(D3D::ConstantBufferWidth(desc.size, 16), 0u);
    EXPECT_EQ(D3D::ConstantBufferWidth(1, 16), 16u);
    EXPECT_EQ(D3D::ConstantBufferWidth(17, 16), 32u);
    EXPECT_EQ(D3D::ConstantBufferWidth(257, 256), 512u);
    EXPECT_EQ(D3D::ConstantBufferWidth(65536, 256), 65536u);
    EXPECT_EQ(D3D::ConstantBufferWidth(65537, 16), 0u);
    EXPECT_EQ(D3D::ConstantBufferWidth(UINT64_MAX, 256), 0u);
}

TEST(Wave8RhiHybridParity_UpdateRangesCannotWrapOrUsePadding)
{
    RHIBufferDesc desc{};
    desc.size = 17;
    EXPECT_TRUE(IsBufferRangeValid(desc.size, 16, 1));
    EXPECT_FALSE(IsBufferRangeValid(desc.size, 17, 1));
    EXPECT_FALSE(IsBufferRangeValid(desc.size, 0, 0));
    EXPECT_FALSE(IsBufferRangeValid(desc.size, UINT64_MAX, 2));
    EXPECT_FALSE(IsBufferRangeValid(desc.size, 2, UINT64_MAX));
}

TEST(Wave8RhiHybridParity_RejectsNonFiniteAndEmptyViews)
{
    for (RHIViewport view : kInvalidViews)
    {
        EXPECT_FALSE(D3D::SanitizeViewport(view));
    }
}

TEST(Wave8RhiHybridParity_ClampsViewportExtentAndDepth)
{
    RHIViewport view{-2, 32760, 40000, 100, 3, -1};
    ASSERT_TRUE(D3D::SanitizeViewport(view));
    EXPECT_TRUE(view.x == 0 && view.width == 32767 && view.height == 7);
    EXPECT_TRUE(view.minDepth == 1 && view.maxDepth == 1);
}

TEST(Wave8RhiHybridParity_ScissorClipsWithoutIntegerOverflow)
{
    const RHIScissorRect rect = D3D::SanitizeScissor({INT32_MIN, INT32_MAX, -1, INT32_MIN});
    EXPECT_TRUE(rect.left == 0 && rect.right == 0);
    EXPECT_TRUE(rect.top == INT32_MAX && rect.bottom == INT32_MAX);
}

#if defined(SPARK_PLATFORM_WINDOWS) && !defined(SPARK_NO_D3D12)
#include "Graphics/RHI/D3D11/D3D11Device.h"
#include "Graphics/RHI/D3D12/D3D12Device.h"
#include "Utils/ScopeGuard.h"
#include <d3d12sdklayers.h>

#include <algorithm>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace
{
    using D3D11::D3D11Device;
    using D3D12::D3D12CommandList;
    using D3D12::D3D12Device;
    using D3D12::D3D12Texture;

    std::optional<std::wstring> ReadVariable(const wchar_t* name)
    {
        const DWORD capacity = GetEnvironmentVariableW(name, nullptr, 0);
        if (!capacity)
        {
            ASSERT_EQ(GetLastError(), ERROR_ENVVAR_NOT_FOUND);
            return std::nullopt;
        }
        std::wstring value(capacity, L'\0');
        const DWORD length = GetEnvironmentVariableW(name, value.data(), capacity);
        ASSERT_TRUE(length < capacity);
        value.resize(length);
        return value;
    }

    void SetVariable(const wchar_t* name, const wchar_t* value)
    {
        if (value || ReadVariable(name).has_value())
        {
            ASSERT_TRUE(SetEnvironmentVariableW(name, value) != FALSE);
        }
    }

    auto SelectAdapter(const wchar_t* selection = L"warp")
    {
        const auto adapter = ReadVariable(L"SPARK_RHI_ADAPTER");
        const auto driver = ReadVariable(L"SPARK_D3D11_DRIVER");
        auto restore = Spark::MakeScopeExit(
            [adapter, driver]()
            {
                EXPECT_TRUE(SetEnvironmentVariableW(L"SPARK_RHI_ADAPTER", adapter ? adapter->c_str() : nullptr) ||
                            (!adapter && GetLastError() == ERROR_ENVVAR_NOT_FOUND));
                EXPECT_TRUE(SetEnvironmentVariableW(L"SPARK_D3D11_DRIVER", driver ? driver->c_str() : nullptr) ||
                            (!driver && GetLastError() == ERROR_ENVVAR_NOT_FOUND));
            });
        SetVariable(L"SPARK_D3D11_DRIVER", nullptr);
        SetVariable(L"SPARK_RHI_ADAPTER", selection);
        return restore;
    }

    void Open11(D3D11Device& device)
    {
        // Probe once so missing Graphics Tools cannot hide any other debug-device failure.
        static const bool debugAvailable = []()
        {
            ComPtr<ID3D11Device> probe;
            const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_DEBUG,
                                                 nullptr, 0, D3D11_SDK_VERSION, &probe, nullptr, nullptr);
            ASSERT_TRUE(SUCCEEDED(hr) || hr == DXGI_ERROR_SDK_COMPONENT_MISSING);
            return SUCCEEDED(hr);
        }();
        RHIDeviceDesc desc{};
        desc.enableDebugLayer = debugAvailable;
        ASSERT_TRUE(device.Initialize(desc));
        ASSERT_TRUE(device.IsSoftwareDevice());
        if (debugAvailable)
        {
            ASSERT_TRUE(device.GetInfoQueue() != nullptr);
            device.GetInfoQueue()->ClearStoredMessages();
        }
    }

    void Check11(D3D11Device& device)
    {
        auto* queue = device.GetInfoQueue();
        if (!queue)
        {
            return;
        }
        EXPECT_EQ(queue->GetNumMessagesDiscardedByMessageCountLimit(), 0u);
        for (UINT64 i = 0; i < queue->GetNumStoredMessages(); ++i)
        {
            SIZE_T length = 0;
            ASSERT_TRUE(SUCCEEDED(queue->GetMessage(i, nullptr, &length)) && length >= sizeof(D3D11_MESSAGE));
            std::vector<uint64_t> storage((length + 7) / 8);
            auto* message = reinterpret_cast<D3D11_MESSAGE*>(storage.data());
            ASSERT_TRUE(SUCCEEDED(queue->GetMessage(i, message, &length)));
            if (message->Severity <= D3D11_MESSAGE_SEVERITY_WARNING)
            {
                std::cerr << message->pDescription << '\n';
            }
            EXPECT_TRUE(message->Severity > D3D11_MESSAGE_SEVERITY_WARNING);
        }
    }

    D3D12CommandList* Open12(D3D12Device& device)
    {
        ComPtr<ID3D12Debug> debug;
        RHIDeviceDesc desc{};
        desc.enableDebugLayer = SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
        ASSERT_TRUE(device.Initialize(desc));
        ASSERT_TRUE(device.IsSoftwareDevice());
        ASSERT_TRUE(!desc.enableDebugLayer || device.GetValidationCounts().active);
        device.BeginFrame();
        auto* cmd = static_cast<D3D12CommandList*>(device.GetImmediateCommandList());
        cmd->Begin();
        ASSERT_TRUE(cmd->IsRecording());
        return cmd;
    }

    void Submit12(D3D12Device& device, D3D12CommandList* cmd)
    {
        cmd->End();
        device.ExecuteCommandList(cmd);
        device.EndFrame();
        device.WaitForIdle();
        EXPECT_TRUE(SUCCEEDED(device.GetD3D12Device()->GetDeviceRemovedReason()));
        const auto counts = device.GetValidationCounts();
        EXPECT_EQ(counts.errors + counts.corruption + counts.discarded, 0u);
    }

    RHITextureDesc ColorTarget()
    {
        RHITextureDesc desc{};
        desc.clearColor[0] = 1;
        desc.usage = RHITextureUsage::RenderTarget | RHITextureUsage::ShaderResource;
        return desc;
    }
} // namespace

TEST(Wave8RhiHybridParity_DefaultAdaptersShareHardwareLuid)
{
    const auto restore = SelectAdapter(nullptr);
    D3D11Device first;
    D3D12Device second;
    ASSERT_TRUE(first.Initialize({}));
    ASSERT_TRUE(second.Initialize({}));
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    ASSERT_TRUE(SUCCEEDED(first.GetD3D11Device()->QueryInterface(IID_PPV_ARGS(&dxgi))));
    ASSERT_TRUE(SUCCEEDED(dxgi->GetAdapter(&adapter)));
    ASSERT_TRUE(SUCCEEDED(adapter->GetDesc(&desc)));
    const auto luid = second.GetD3D12Device()->GetAdapterLuid();
    EXPECT_EQ(first.IsSoftwareDevice(), second.IsSoftwareDevice());
    // Basic Render Driver and EnumWarpAdapter can expose different software LUIDs.
    if (!first.IsSoftwareDevice())
    {
        EXPECT_EQ(desc.AdapterLuid.LowPart, luid.LowPart);
        EXPECT_EQ(desc.AdapterLuid.HighPart, luid.HighPart);
    }
}

TEST(Wave8RhiHybridParity_ExplicitWarpSelectsBothSoftwareDevices)
{
    const auto restore = SelectAdapter();
    D3D11Device first;
    D3D12Device second;
    ASSERT_TRUE(first.Initialize({}));
    ASSERT_TRUE(second.Initialize({}));
    EXPECT_TRUE(first.IsSoftwareDevice() && second.IsSoftwareDevice());
}

TEST(Wave8RhiHybridParity_InvalidAdapterFailsClosed)
{
    const auto restore = SelectAdapter(L"invalid");
    D3D11Device first;
    D3D12Device second;
    EXPECT_FALSE(first.Initialize({}));
    EXPECT_FALSE(second.Initialize({}));
}

TEST(Wave8RhiHybridParity_UnmatchedIdsCannotFallBack)
{
    const auto restore = SelectAdapter(L"ffff:ffff");
    D3D11Device first;
    D3D12Device second;
    EXPECT_FALSE(first.Initialize({}));
    EXPECT_FALSE(second.Initialize({}));
}

namespace
{
    uint32_t ReadPixel11(D3D11Device& device, IRHITexture* texture)
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        ASSERT_TRUE(SUCCEEDED(device.GetD3D11Device()->CreateTexture2D(&desc, nullptr, &staging)));
        auto* context = device.GetD3D11Context();
        context->CopyResource(staging.Get(), static_cast<ID3D11Resource*>(texture->GetNativeHandle()));
        D3D11_MAPPED_SUBRESOURCE mapped{};
        ASSERT_TRUE(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)) && mapped.pData);
        uint32_t pixel = 0;
        std::memcpy(&pixel, mapped.pData, sizeof(pixel));
        context->Unmap(staging.Get(), 0);
        return pixel;
    }

    std::unique_ptr<IRHIPipelineState> MakeSamplingPipeline(IRHIDevice& device)
    {
        RHIShaderDesc vs{};
        vs.filePath = vs.debugName = "Wave8VS";
        vs.sourceCode = R"(
            float4 main(uint id : SV_VertexID) : SV_Position {
                return float4(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0, 0, 1);
            })";
        RHIShaderDesc ps{};
        ps.stage = RHIShaderStage::Pixel;
        ps.filePath = ps.debugName = "Wave8PS";
        ps.sourceCode = R"(
            Texture2D<float4> inputColor : register(t0);
            float4 main() : SV_Target { return inputColor.Load(int3(0,0,0)); })";
        auto vertex = device.CreateShader(vs);
        auto pixel = device.CreateShader(ps);
        ASSERT_TRUE(vertex && pixel);
        RHIPipelineStateDesc pipeline{};
        pipeline.rasterizer.cullMode = RHICullMode::None;
        pipeline.depthStencil.depthEnable = false;
        pipeline.depthStencil.depthWrite = false;
        pipeline.depthStencilFormat = PixelFormat::Unknown;
        pipeline.numRenderTargets = 1;
        pipeline.renderTargetFormats[0] = PixelFormat::R8G8B8A8_UNORM;
        auto state = device.CreatePipelineState(pipeline, vertex.get(), pixel.get());
        ASSERT_TRUE(state != nullptr);
        return state;
    }

    uint32_t SubmitAndReadPixel12(D3D12Device& device, D3D12CommandList* cmd, D3D12Texture* texture)
    {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width = D3D12_TEXTURE_DATA_PITCH_ALIGNMENT;
        buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1;
        buffer.SampleDesc.Count = 1;
        buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> staging;
        ASSERT_TRUE(SUCCEEDED(device.GetD3D12Device()->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&staging))));
        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = texture->GetD3D12Resource();
        source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION dest{};
        dest.pResource = staging.Get();
        dest.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dest.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, 1, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT};
        cmd->RequireState(texture, D3D12_RESOURCE_STATE_COPY_SOURCE);
        cmd->FlushBarriers();
        cmd->GetCommandList()->CopyTextureRegion(&dest, 0, 0, 0, &source, nullptr);
        Submit12(device, cmd);
        void* mapped = nullptr;
        ASSERT_TRUE(SUCCEEDED(staging->Map(0, nullptr, &mapped)) && mapped);
        uint32_t pixel = 0;
        std::memcpy(&pixel, mapped, sizeof(pixel));
        staging->Unmap(0, nullptr);
        return pixel;
    }

    constexpr float kRed[] = {1, 0, 0, 1};
    constexpr float kGreen[] = {0, 1, 0, 1};
} // namespace

TEST(Wave8RhiHybridParity_D3D11SamplesThenRebindsTheSameTarget)
{
    const auto restore = SelectAdapter();
    D3D11Device device;
    Open11(device);
    auto source = device.CreateTexture(ColorTarget());
    auto dest = device.CreateTexture(ColorTarget());
    ASSERT_TRUE(source && dest);
    auto state = MakeSamplingPipeline(device);
    auto* cmd = device.GetImmediateCommandList();
    auto* target = source.get();
    cmd->SetRenderTargets(&target, 1, nullptr);
    cmd->ClearRenderTarget(target, kRed);
    cmd->SetShaderResource(RHIShaderStage::Pixel, 0, target);
    ComPtr<ID3D11RenderTargetView> output;
    device.GetD3D11Context()->OMGetRenderTargets(1, &output, nullptr);
    EXPECT_TRUE(output == nullptr);
    auto* destination = dest.get();
    cmd->SetRenderTargets(&destination, 1, nullptr);
    cmd->SetPipelineState(state.get());
    cmd->SetPrimitiveTopology(RHIPrimitiveTopology::TriangleList);
    cmd->SetViewport({0, 0, 1, 1});
    cmd->SetScissorRect({0, 0, 1, 1});
    cmd->Draw(3);
    cmd->SetRenderTargets(&target, 1, nullptr);
    ComPtr<ID3D11ShaderResourceView> input;
    device.GetD3D11Context()->PSGetShaderResources(0, 1, &input);
    EXPECT_TRUE(input == nullptr);
    cmd->ClearRenderTarget(target, kGreen);
    cmd->SetRenderTargets(nullptr, 0, nullptr);
    EXPECT_EQ(ReadPixel11(device, dest.get()), 0xff0000ffu);
    EXPECT_EQ(ReadPixel11(device, source.get()), 0xff00ff00u);
    Check11(device);
}

TEST(Wave8RhiHybridParity_D3D11DeferredAliasesResolveByNativeResource)
{
    const auto restore = SelectAdapter();
    D3D11Device device;
    Open11(device);
    auto color = device.CreateTexture(ColorTarget());
    ASSERT_TRUE(color != nullptr);
    ComPtr<ID3D11Texture2D> native;
    auto* resource = static_cast<ID3D11Resource*>(color->GetNativeHandle());
    ASSERT_TRUE(SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&native))));
    auto alias = device.WrapNativeTexture(native.Get(), ColorTarget());
    auto cmd = device.CreateDeferredCommandList();
    ASSERT_TRUE(alias && cmd);
    auto* target = color.get();
    cmd->Begin();
    cmd->SetRenderTargets(&target, 1, nullptr);
    cmd->SetShaderResource(RHIShaderStage::Pixel, 42, alias.get());
    cmd->SetRenderTargets(&target, 1, nullptr);
    cmd->ClearRenderTarget(target, kGreen);
    cmd->End();
    device.ExecuteCommandList(cmd.get());
    EXPECT_EQ(ReadPixel11(device, alias.get()), 0xff00ff00u);
    Check11(device);
}

TEST(Wave8RhiHybridParity_D3D11AllStagesHighSlotsSurviveCacheInvalidation)
{
    const auto restore = SelectAdapter();
    D3D11Device device;
    Open11(device);
    auto color = device.CreateTexture(ColorTarget());
    ASSERT_TRUE(color != nullptr);
    auto* target = color.get();
    auto* cmd = device.GetImmediateCommandList();
    auto* context = device.GetD3D11Context();
    constexpr UINT slot = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT - 1;
    for (auto stage : {RHIShaderStage::Vertex, RHIShaderStage::Pixel, RHIShaderStage::Hull, RHIShaderStage::Domain,
                       RHIShaderStage::Geometry, RHIShaderStage::Compute})
    {
        cmd->SetShaderResource(stage, slot, target);
    }
    cmd->Begin();
    cmd->SetRenderTargets(&target, 1, nullptr);
    for (auto get : {&ID3D11DeviceContext::VSGetShaderResources, &ID3D11DeviceContext::PSGetShaderResources,
                     &ID3D11DeviceContext::GSGetShaderResources, &ID3D11DeviceContext::HSGetShaderResources,
                     &ID3D11DeviceContext::DSGetShaderResources, &ID3D11DeviceContext::CSGetShaderResources})
    {
        ComPtr<ID3D11ShaderResourceView> input;
        (context->*get)(slot, 1, &input);
        EXPECT_TRUE(input == nullptr);
    }
    Check11(device);
}

TEST(Wave8RhiHybridParity_D3D11DepthReadPreservesOtherOutputs)
{
    const auto restore = SelectAdapter();
    D3D11Device device;
    Open11(device);
    auto color = device.CreateTexture(ColorTarget());
    RHITextureDesc desc{};
    desc.format = PixelFormat::D32_FLOAT;
    desc.usage = RHITextureUsage::DepthStencil | RHITextureUsage::ShaderResource;
    auto depth = device.CreateTexture(desc);
    ASSERT_TRUE(color && depth);
    auto* target = color.get();
    auto* cmd = device.GetImmediateCommandList();
    cmd->SetRenderTargets(&target, 1, depth.get());
    cmd->SetShaderResource(RHIShaderStage::Pixel, 1, depth.get());
    ComPtr<ID3D11DepthStencilView> dsv;
    ComPtr<ID3D11RenderTargetView> rtv;
    device.GetD3D11Context()->OMGetRenderTargets(1, &rtv, &dsv);
    EXPECT_TRUE(dsv == nullptr && rtv.Get() == color->GetRenderTargetView());
    cmd->SetRenderTargets(&target, 1, depth.get());
    ComPtr<ID3D11ShaderResourceView> input;
    device.GetD3D11Context()->PSGetShaderResources(1, 1, &input);
    EXPECT_TRUE(input == nullptr);
    Check11(device);
}

TEST(Wave8RhiHybridParity_D3D11NativeComputeWritesAreUnbound)
{
    const auto restore = SelectAdapter();
    D3D11Device device;
    Open11(device);
    auto desc = ColorTarget();
    desc.usage = desc.usage | RHITextureUsage::UnorderedAccess;
    auto color = device.CreateTexture(desc);
    ASSERT_TRUE(color != nullptr);
    auto* target = color.get();
    auto* resource = static_cast<ID3D11Resource*>(target->GetNativeHandle());
    ComPtr<ID3D11UnorderedAccessView> uav;
    ASSERT_TRUE(SUCCEEDED(device.GetD3D11Device()->CreateUnorderedAccessView(resource, nullptr, &uav)));
    auto* cmd = device.GetImmediateCommandList();
    auto* context = device.GetD3D11Context();
    for (bool read : {false, true})
    {
        context->CSSetUnorderedAccessViews(3, 1, uav.GetAddressOf(), nullptr);
        if (read)
        {
            cmd->SetShaderResource(RHIShaderStage::Compute, 0, target);
        }
        else
        {
            cmd->SetRenderTargets(&target, 1, nullptr);
        }
        ComPtr<ID3D11UnorderedAccessView> bound;
        context->CSGetUnorderedAccessViews(3, 1, &bound);
        EXPECT_TRUE(bound == nullptr);
        cmd->SetRenderTargets(nullptr, 0, nullptr);
    }
    Check11(device);
}

TEST(Wave8RhiHybridParity_D3D12RepeatedAndEqualTransitions)
{
    const auto restore = SelectAdapter();
    D3D12Device device;
    auto* cmd = Open12(device);
    auto color = device.CreateTexture(ColorTarget());
    ASSERT_TRUE(color != nullptr);
    auto* texture = static_cast<D3D12Texture*>(color.get());
    cmd->TransitionBarrier(texture, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON);
    cmd->FlushBarriers();
    for (int i = 0; i < 2; ++i)
    {
        cmd->TransitionBarrier(texture, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
        cmd->TransitionBarrier(texture, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET);
        cmd->RequireState(texture, D3D12_RESOURCE_STATE_RENDER_TARGET);
        EXPECT_EQ(texture->GetCurrentState(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
    cmd->FlushBarriers();
    cmd->FlushBarriers();
    cmd->ClearRenderTarget(texture, kRed);
    Submit12(device, cmd);
    // Reset fails if the previous recording could not close, even without Graphics Tools.
    cmd->Begin();
    ASSERT_TRUE(cmd->IsRecording());
    cmd->End();
}

TEST(Wave8RhiHybridParity_D3D12RenderReadRenderRoundTrip)
{
    const auto restore = SelectAdapter();
    D3D12Device device;
    auto* cmd = Open12(device);
    auto color = device.CreateTexture(ColorTarget());
    ASSERT_TRUE(color != nullptr);
    auto* target = color.get();
    auto* texture = static_cast<D3D12Texture*>(target);
    cmd->SetRenderTargets(&target, 1, nullptr);
    cmd->ClearRenderTarget(target, kRed);
    cmd->SetRenderTargets(nullptr, 0, nullptr);
    cmd->SetShaderResource(RHIShaderStage::Pixel, 0, target);
    const auto read = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    EXPECT_EQ(texture->GetCurrentState(), read);
    cmd->RequireState(texture, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    EXPECT_EQ(texture->GetCurrentState(), read);

    auto dest = device.CreateTexture(ColorTarget());
    ASSERT_TRUE(dest != nullptr);
    auto* destination = dest.get();
    auto state = MakeSamplingPipeline(device);
    cmd->SetRenderTargets(&destination, 1, nullptr);
    cmd->SetPipelineState(state.get());
    cmd->SetPrimitiveTopology(RHIPrimitiveTopology::TriangleList);
    cmd->SetViewport({-1, -1, 1, 1, -1, 2});
    for (const auto& view : kInvalidViews)
    {
        cmd->SetViewport(view);
    }
    cmd->SetScissorRect({-1, -1, 1, 1});
    cmd->Draw(3, 0);
    cmd->SetRenderTargets(&target, 1, nullptr);
    EXPECT_EQ(texture->GetCurrentState(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    // The SRV has been evicted. A second draw must bind a null descriptor, not sample its own RTV.
    cmd->Draw(3, 0);
    const auto pixel = SubmitAndReadPixel12(device, cmd, static_cast<D3D12Texture*>(destination));
    EXPECT_EQ(pixel, 0xff0000ffu);
}

TEST(Wave8RhiHybridParity_D3D12MipUploadRestoresCombinedReadState)
{
    const auto restore = SelectAdapter();
    D3D12Device device;
    auto* cmd = Open12(device);
    auto desc = ColorTarget();
    desc.width = desc.height = 2;
    desc.mipLevels = 2;
    desc.type = RHITextureType::Texture2DArray;
    desc.arraySize = 2;
    auto color = device.CreateTexture(desc);
    ASSERT_TRUE(color != nullptr);
    auto* texture = static_cast<D3D12Texture*>(color.get());
    cmd->SetShaderResource(RHIShaderStage::Pixel, 0, texture);
    const auto before = texture->GetCurrentState();
    const uint32_t pixel = 0xff0000ff;
    device.UpdateTexture(texture, &pixel, 1, 1);
    device.UpdateTexture(texture, &pixel, 1, 0);
    EXPECT_EQ(texture->GetCurrentState(), before);
    cmd->RequireState(texture, D3D12_RESOURCE_STATE_RENDER_TARGET);
    Submit12(device, cmd);
}

TEST(Wave8RhiHybridParity_D3D11InvalidViewportPreservesNativeState)
{
    const auto restore = SelectAdapter();
    D3D11Device device;
    Open11(device);
    auto* cmd = device.GetImmediateCommandList();
    cmd->SetViewport({-1, -2, 12, 14, 3, -2});
    for (const auto& view : kInvalidViews)
    {
        cmd->SetViewport(view);
    }
    D3D11_VIEWPORT vp{};
    UINT count = 1;
    device.GetD3D11Context()->RSGetViewports(&count, &vp);
    EXPECT_EQ(count, 1u);
    EXPECT_TRUE(vp.TopLeftX == 0 && vp.TopLeftY == 0 && vp.Width == 12 && vp.Height == 14);
    EXPECT_TRUE(vp.MinDepth == 1 && vp.MaxDepth == 1);
    Check11(device);
}

TEST(Wave8RhiHybridParity_D3D11ScissorCannotInvert)
{
    const auto restore = SelectAdapter();
    D3D11Device device;
    Open11(device);
    device.GetImmediateCommandList()->SetScissorRect({-1, 8, -3, 1});
    D3D11_RECT rect{};
    UINT count = 1;
    device.GetD3D11Context()->RSGetScissorRects(&count, &rect);
    EXPECT_EQ(count, 1u);
    EXPECT_TRUE(rect.left == 0 && rect.top == 8 && rect.right == 0 && rect.bottom == 8);
    Check11(device);
}

TEST(Wave8RhiHybridParity_D3D12RejectsInvalidRasterState)
{
    const auto restore = SelectAdapter();
    D3D12Device device;
    auto* cmd = Open12(device);
    const auto before = device.GetValidationCounts();
    cmd->SetViewport({-1, -2, 12, 14, 3, -2});
    for (const auto& view : kInvalidViews)
    {
        cmd->SetViewport(view);
    }
    cmd->SetScissorRect({-2, 8, -3, 1});
    cmd->SetScissorRect({10, -2, 3, -7});
    Submit12(device, cmd);
    EXPECT_EQ(device.GetValidationCounts().warnings, before.warnings);
}

namespace
{
    RHIBufferDesc Constants(uint64_t bytes)
    {
        RHIBufferDesc desc{};
        desc.usage = RHIBufferUsage::Constant;
        desc.access = RHIBufferAccess::Dynamic;
        desc.size = bytes;
        return desc;
    }

    void RejectInvalidConstants(IRHIDevice& device)
    {
        EXPECT_TRUE(device.CreateBuffer(Constants(0)) == nullptr);
        EXPECT_TRUE(device.CreateBuffer(Constants(65537)) == nullptr);
        EXPECT_TRUE(device.CreateBuffer(Constants(UINT64_MAX)) == nullptr);
        EXPECT_TRUE(device.MapBuffer(nullptr) == nullptr);
        device.UpdateBuffer(nullptr, nullptr, 0);
    }

    void InvalidUpdates(IRHIDevice& device, IRHIBuffer* buffer)
    {
        const uint8_t data[] = {0xaa, 0xbb};
        device.UpdateBuffer(buffer, data, 0);
        device.UpdateBuffer(buffer, nullptr, 1);
        device.UpdateBuffer(buffer, data, 2, 16);
        device.UpdateBuffer(buffer, data, 1, 17);
        device.UpdateBuffer(buffer, data, 2, SIZE_MAX);
    }

    std::array<uint8_t, 32> ReadConstants11(D3D11Device& device, IRHIBuffer* buffer)
    {
        std::array<uint8_t, 32> bytes{};
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = static_cast<UINT>(bytes.size());
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> staging;
        ASSERT_TRUE(SUCCEEDED(device.GetD3D11Device()->CreateBuffer(&desc, nullptr, &staging)));
        auto* context = device.GetD3D11Context();
        context->CopyResource(staging.Get(), static_cast<ID3D11Buffer*>(buffer->GetNativeHandle()));
        D3D11_MAPPED_SUBRESOURCE mapped{};
        ASSERT_TRUE(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)) && mapped.pData);
        std::memcpy(bytes.data(), mapped.pData, bytes.size());
        context->Unmap(staging.Get(), 0);
        return bytes;
    }
} // namespace

TEST(Wave8RhiHybridParity_D3D11ConstantByteWidths)
{
    const auto restore = SelectAdapter();
    D3D11Device device;
    Open11(device);
    for (const UINT size : {1u, 17u, 257u, 65536u})
    {
        auto buffer = device.CreateBuffer(Constants(size));
        ASSERT_TRUE(buffer != nullptr);
        D3D11_BUFFER_DESC desc{};
        static_cast<ID3D11Buffer*>(buffer->GetNativeHandle())->GetDesc(&desc);
        EXPECT_EQ(desc.ByteWidth, ((size + 15u) / 16u) * 16u);
        EXPECT_EQ(buffer->GetSize(), size);
    }
    RejectInvalidConstants(device);
    Check11(device);
}

TEST(Wave8RhiHybridParity_D3D11InvalidUpdatesNeverDiscard)
{
    const auto restore = SelectAdapter();
    D3D11Device device;
    Open11(device);
    auto buffer = device.CreateBuffer(Constants(17));
    ASSERT_TRUE(buffer != nullptr);
    std::array<uint8_t, 17> bytes{};
    bytes.fill(0x43);
    device.UpdateBuffer(buffer.get(), bytes.data(), bytes.size(), 0);
    InvalidUpdates(device, buffer.get());
    const auto actual = ReadConstants11(device, buffer.get());
    EXPECT_TRUE(std::equal(bytes.begin(), bytes.end(), actual.begin()));
    Check11(device);
}

TEST(Wave8RhiHybridParity_D3D11StaticConstantPaddingAndPartialWrite)
{
    const auto restore = SelectAdapter();
    D3D11Device device;
    Open11(device);
    std::array<uint8_t, 17> bytes{};
    bytes.fill(0x32);
    auto desc = Constants(bytes.size());
    desc.access = RHIBufferAccess::Static;
    desc.initialData = bytes.data();
    auto buffer = device.CreateBuffer(desc);
    ASSERT_TRUE(buffer != nullptr);
    EXPECT_TRUE(device.MapBuffer(buffer.get()) == nullptr);
    auto actual = ReadConstants11(device, buffer.get());
    EXPECT_TRUE(std::equal(bytes.begin(), bytes.end(), actual.begin()));
    EXPECT_TRUE(std::all_of(actual.begin() + 17, actual.end(), [](uint8_t b) { return b == 0; }));
    bytes[16] = 0x71;
    device.UpdateBuffer(buffer.get(), &bytes[16], 1, 16);
    actual = ReadConstants11(device, buffer.get());
    EXPECT_TRUE(std::equal(bytes.begin(), bytes.end(), actual.begin()));
    Check11(device);
}

TEST(Wave8RhiHybridParity_D3D12ConstantSizeAndAddressAlignment)
{
    const auto restore = SelectAdapter();
    D3D12Device device;
    ASSERT_TRUE(device.Initialize({}));
    for (const UINT size : {1u, 17u, 257u, 65536u})
    {
        auto buffer = device.CreateBuffer(Constants(size));
        ASSERT_TRUE(buffer != nullptr);
        auto* native = static_cast<ID3D12Resource*>(buffer->GetNativeHandle());
        EXPECT_EQ(native->GetDesc().Width, ((size + 255u) / 256u) * 256u);
        EXPECT_EQ(native->GetGPUVirtualAddress() % D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT, 0u);
        EXPECT_EQ(buffer->GetSize(), size);
    }
    RejectInvalidConstants(device);
}

TEST(Wave8RhiHybridParity_D3D12InvalidUpdatesPreserveUploadAndPadding)
{
    const auto restore = SelectAdapter();
    D3D12Device device;
    ASSERT_TRUE(device.Initialize({}));
    auto desc = Constants(17);
    std::array<uint8_t, 17> bytes{};
    bytes.fill(0x19);
    desc.initialData = bytes.data();
    auto buffer = device.CreateBuffer(desc);
    ASSERT_TRUE(buffer != nullptr);
    ASSERT_TRUE(static_cast<ID3D12Resource*>(buffer->GetNativeHandle())->GetDesc().Width >= 18);
    device.UnmapBuffer(buffer.get());
    bytes[16] = 0x41;
    device.UpdateBuffer(buffer.get(), &bytes[16], 1, 16);
    InvalidUpdates(device, buffer.get());
    const auto* actual = static_cast<const uint8_t*>(device.MapBuffer(buffer.get()));
    ASSERT_TRUE(actual != nullptr);
    EXPECT_TRUE(std::equal(bytes.begin(), bytes.end(), actual));
    EXPECT_EQ(actual[17], 0u);
    device.UnmapBuffer(buffer.get());
}

TEST(Wave8RhiHybridParity_D3D12InFrameUpdateTextureFlushesPendingAllSubresourceBarriers)
{
    const auto restore = SelectAdapter();
    D3D12Device device;
    auto* cmd = Open12(device);
    auto desc = ColorTarget();
    desc.width = desc.height = 2;
    desc.mipLevels = 2;
    desc.type = RHITextureType::Texture2DArray;
    desc.arraySize = 2;
    auto source = device.CreateTexture(desc);
    auto dest = device.CreateTexture(ColorTarget());
    ASSERT_TRUE(source && dest);

    auto* srcTarget = source.get();
    auto* srcTex = static_cast<D3D12Texture*>(srcTarget);
    cmd->SetRenderTargets(&srcTarget, 1, nullptr);
    cmd->ClearRenderTarget(srcTarget, kRed);
    cmd->SetRenderTargets(nullptr, 0, nullptr);
    // Queue an all-subresource RENDER_TARGET -> SHADER_RESOURCE transition WITHOUT flushing yet,
    // then issue back-to-back in-frame subresource UpdateTexture uploads.
    cmd->SetShaderResource(RHIShaderStage::Pixel, 0, srcTarget);
    const std::array<uint32_t, 4> greenMip0{0xff00ff00u, 0xff00ff00u, 0xff00ff00u, 0xff00ff00u};
    const uint32_t blueMip1 = 0xffff0000u;
    device.UpdateTexture(srcTex, greenMip0.data(), 0, 0);
    device.UpdateTexture(srcTex, &blueMip1, 1, 1);

    auto state = MakeSamplingPipeline(device);
    auto* destination = dest.get();
    cmd->SetRenderTargets(&destination, 1, nullptr);
    cmd->SetPipelineState(state.get());
    cmd->SetPrimitiveTopology(RHIPrimitiveTopology::TriangleList);
    cmd->SetViewport({0, 0, 1, 1});
    cmd->SetScissorRect({0, 0, 1, 1});
    cmd->Draw(3, 0);
    const uint32_t pixel = SubmitAndReadPixel12(device, cmd, static_cast<D3D12Texture*>(destination));
    EXPECT_EQ(pixel, 0xff00ff00u);
}

TEST(Wave8RhiHybridParity_D3D11DeferredResetClearsStaleHazardTracking)
{
    const auto restore = SelectAdapter();
    D3D11Device device;
    Open11(device);
    auto first = device.CreateTexture(ColorTarget());
    auto second = device.CreateTexture(ColorTarget());
    auto deferred = device.CreateDeferredCommandList();
    ASSERT_TRUE(first && second && deferred);

    auto* firstPtr = first.get();
    auto* secondPtr = second.get();
    deferred->Begin();
    deferred->SetRenderTargets(&secondPtr, 1, nullptr);
    deferred->ClearRenderTarget(secondPtr, kRed);
    deferred->SetShaderResource(RHIShaderStage::Pixel, 5, firstPtr);

    // Abandon the unfinished recording via Reset() + Begin(); neither the discarded clear
    // on `second` nor the stale SRV hazard slot on `first` may carry into the new recording.
    device.GetImmediateCommandList()->SetRenderTargets(&secondPtr, 1, nullptr);
    device.GetImmediateCommandList()->ClearRenderTarget(secondPtr, kGreen);
    device.GetImmediateCommandList()->SetRenderTargets(nullptr, 0, nullptr);

    deferred->Reset();
    deferred->Begin();
    deferred->SetRenderTargets(&firstPtr, 1, nullptr);
    deferred->ClearRenderTarget(firstPtr, kGreen);
    deferred->End();
    device.ExecuteCommandList(deferred.get());

    EXPECT_EQ(ReadPixel11(device, first.get()), 0xff00ff00u);
    EXPECT_EQ(ReadPixel11(device, second.get()), 0xff00ff00u);
    Check11(device);
}

TEST(Wave8RhiHybridParity_D3D12UnboundSamplerUsesDefaultNullSamplerTable)
{
    const auto restore = SelectAdapter();
    D3D12Device device;
    auto* cmd = Open12(device);
    auto source = device.CreateTexture(ColorTarget());
    auto dest = device.CreateTexture(ColorTarget());
    ASSERT_TRUE(source && dest);

    RHIShaderDesc vs{};
    vs.filePath = vs.debugName = "Wave8NullSampVS";
    vs.sourceCode = R"(
        float4 main(uint id : SV_VertexID) : SV_Position {
            return float4(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0, 0, 1);
        })";
    RHIShaderDesc ps{};
    ps.stage = RHIShaderStage::Pixel;
    ps.filePath = ps.debugName = "Wave8NullSampPS";
    ps.sourceCode = R"(
        Texture2D<float4> inputColor : register(t0);
        SamplerState defaultSamp : register(s0);
        float4 main() : SV_Target {
            return inputColor.SampleLevel(defaultSamp, float2(0.5, 0.5), 0);
        })";
    auto vertex = device.CreateShader(vs);
    auto pixel = device.CreateShader(ps);
    ASSERT_TRUE(vertex && pixel);

    RHIPipelineStateDesc pipeline{};
    pipeline.rasterizer.cullMode = RHICullMode::None;
    pipeline.depthStencil.depthEnable = false;
    pipeline.depthStencil.depthWrite = false;
    pipeline.depthStencilFormat = PixelFormat::Unknown;
    pipeline.numRenderTargets = 1;
    pipeline.renderTargetFormats[0] = PixelFormat::R8G8B8A8_UNORM;
    auto state = device.CreatePipelineState(pipeline, vertex.get(), pixel.get());
    ASSERT_TRUE(state != nullptr);

    auto* srcPtr = source.get();
    cmd->SetRenderTargets(&srcPtr, 1, nullptr);
    cmd->ClearRenderTarget(srcPtr, kRed);

    auto* dstPtr = dest.get();
    cmd->SetRenderTargets(&dstPtr, 1, nullptr);
    cmd->SetShaderResource(RHIShaderStage::Pixel, 0, srcPtr);
    // Intentionally omit SetSampler(): SetPipelineState switches root signature on a fresh list
    // while m_boundSamplers == 0, and PrepareDraw must still bind the default null-sampler table.
    cmd->SetPipelineState(state.get());
    cmd->SetPrimitiveTopology(RHIPrimitiveTopology::TriangleList);
    cmd->SetViewport({0, 0, 1, 1});
    cmd->SetScissorRect({0, 0, 1, 1});
    cmd->Draw(3, 0);

    const uint32_t sampled = SubmitAndReadPixel12(device, cmd, static_cast<D3D12Texture*>(dstPtr));
    EXPECT_EQ(sampled, 0xff0000ffu);
}
#endif
