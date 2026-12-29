#pragma once

#include "../RHI/RHIDevice.h"
#include "../../Utils/LogMacros.h"
#include <fstream>
#include <iterator>
#ifdef SPARK_PLATFORM_WINDOWS
#include "../RHI/D3D11/D3D11Device.h"
#endif

namespace Spark::Graphics
{
    /// Initialization-thread only. Owns source bytes until synchronous CreateShader returns.
    /// Returns no shader on read/compile failure, with diagnostics for the affected entry point.
    inline std::unique_ptr<RHI::IRHIShader> CreateHybridRTComputeShader(RHI::IRHIDevice* device,
                                                                        RHI::RHIShaderDesc desc)
    {
        if (!device)
        {
            return nullptr;
        }
        std::ifstream source(desc.filePath, std::ios::binary);
        if (!source)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "Cannot read HybridRT shader %s", desc.filePath.c_str());
            return nullptr;
        }
        desc.sourceCode.assign(std::istreambuf_iterator<char>(source), std::istreambuf_iterator<char>());
        if (source.bad() || desc.sourceCode.empty())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "Invalid HybridRT shader source %s", desc.filePath.c_str());
            return nullptr;
        }
        // D3DCompile uses debugName as its source name for relative #includes.
        desc.debugName = desc.filePath;
        auto shader = device->CreateShader(desc);
        if (!shader)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "HybridRT shader creation failed for %s (%s)",
                            desc.filePath.c_str(), desc.entryPoint.c_str());
        }
        return shader;
    }

    /**
     * Render-thread scoped bindings for the D3D11 immediate command list.
     * Borrows the device/list/resources and owns the temporary UAV reference.
     * Copy and move are disabled because destruction clears these bindings.
     * Texture dispatches create one UAV view. No CPU heap allocation occurs
     * for buffer binding. Destruction unbinds views and invalidates RHI caches.
     * Other backends and deferred lists fail explicitly until RHI exposes
     * compute shader, buffer SRV and UAV binding operations.
     */
    class HybridRTComputeBindings
    {
      public:
        HybridRTComputeBindings(RHI::IRHIDevice* device, RHI::IRHICommandList* cmd)
        {
#ifdef SPARK_PLATFORM_WINDOWS
            if (cmd && device && device->GetBackendType() == RHI::GraphicsBackend::D3D11 &&
                cmd == device->GetImmediateCommandList())
            {
                m_device = static_cast<RHI::D3D11::D3D11Device*>(device)->GetD3D11Device();
                m_context = static_cast<RHI::D3D11::D3D11Device*>(device)->GetD3D11Context();
                m_list = static_cast<RHI::D3D11::D3D11CommandList*>(cmd);
                m_list->InvalidateStateCache();
            }
#else
            (void)device;
            (void)cmd;
#endif
        }

        ~HybridRTComputeBindings() { Unbind(); }
        HybridRTComputeBindings(const HybridRTComputeBindings&) = delete;
        HybridRTComputeBindings& operator=(const HybridRTComputeBindings&) = delete;
        HybridRTComputeBindings(HybridRTComputeBindings&&) = delete;
        HybridRTComputeBindings& operator=(HybridRTComputeBindings&&) = delete;

        bool BindShader(RHI::IRHIShader* shader)
        {
#ifdef SPARK_PLATFORM_WINDOWS
            if (m_context && shader && shader->GetStage() == RHI::RHIShaderStage::Compute && shader->GetNativeHandle())
            {
                m_context->CSSetShader(static_cast<RHI::D3D11::D3D11Shader*>(shader)->GetComputeShader(), nullptr, 0);
                return true;
            }
#else
            (void)shader;
#endif
            return false;
        }

        bool BindBufferResource(uint32_t slot, RHI::IRHIBuffer* buffer)
        {
#ifdef SPARK_PLATFORM_WINDOWS
            if (m_context && buffer)
            {
                auto* srv = static_cast<RHI::D3D11::D3D11Buffer*>(buffer)->GetD3D11SRV();
                if (srv)
                {
                    m_context->CSSetShaderResources(slot, 1, &srv);
                    return true;
                }
            }
#else
            (void)slot;
            (void)buffer;
#endif
            return false;
        }

        bool BindBufferOutput(RHI::IRHIBuffer* buffer)
        {
#ifdef SPARK_PLATFORM_WINDOWS
            if (m_context && buffer)
            {
                auto* uav = static_cast<RHI::D3D11::D3D11Buffer*>(buffer)->GetD3D11UAV();
                if (uav)
                {
                    m_context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                    return true;
                }
            }
#else
            (void)buffer;
#endif
            return false;
        }

        bool BindTextureOutput(RHI::IRHITexture* texture)
        {
#ifdef SPARK_PLATFORM_WINDOWS
            if (m_context && texture && texture->GetNativeHandle())
            {
                auto* resource = static_cast<ID3D11Resource*>(texture->GetNativeHandle());
                if (SUCCEEDED(
                        m_device->CreateUnorderedAccessView(resource, nullptr, m_output.ReleaseAndGetAddressOf())))
                {
                    // The output may have been the caller's render target.
                    m_context->OMGetRenderTargets(8, m_renderTargets, &m_depthStencil);
                    m_savedTargets = true;
                    m_context->OMSetRenderTargets(0, nullptr, nullptr);
                    auto* uav = m_output.Get();
                    m_context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                    return true;
                }
            }
#else
            (void)texture;
#endif
            return false;
        }

        void Unbind()
        {
#ifdef SPARK_PLATFORM_WINDOWS
            if (m_context)
            {
                ID3D11ShaderResourceView* nullSRVs[9] = {};
                ID3D11UnorderedAccessView* nullUAV = nullptr;
                m_context->CSSetShaderResources(0, 9, nullSRVs);
                m_context->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
                ID3D11Buffer* nullCB = nullptr;
                m_context->CSSetConstantBuffers(0, 1, &nullCB);
                m_context->CSSetShader(nullptr, nullptr, 0);
                if (m_savedTargets)
                {
                    m_context->OMSetRenderTargets(8, m_renderTargets, m_depthStencil);
                    for (auto*& target : m_renderTargets)
                    {
                        if (target)
                        {
                            target->Release();
                            target = nullptr;
                        }
                    }
                    if (m_depthStencil)
                    {
                        m_depthStencil->Release();
                        m_depthStencil = nullptr;
                    }
                }
                m_list->InvalidateStateCache();
                m_context = nullptr;
            }
#endif
        }

      private:
#ifdef SPARK_PLATFORM_WINDOWS
        ID3D11Device* m_device = nullptr;
        ID3D11DeviceContext* m_context = nullptr;
        RHI::D3D11::D3D11CommandList* m_list = nullptr;
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> m_output;
        ID3D11RenderTargetView* m_renderTargets[8] = {};
        ID3D11DepthStencilView* m_depthStencil = nullptr;
        bool m_savedTargets = false;
#endif
    };
} // namespace Spark::Graphics
