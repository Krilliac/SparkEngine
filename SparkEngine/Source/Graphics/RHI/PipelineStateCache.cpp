/**
 * @file PipelineStateCache.cpp
 * @brief Immutable flyweight PSO cache implementation
 */

#include "PipelineStateCache.h"
#include "../../Utils/LogMacros.h"
#include <algorithm>
#include <iterator>

namespace Spark::Graphics
{

    bool PipelineStateCache::Initialize(RHI::IRHIDevice* device)
    {
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "PipelineStateCache initialized");
        std::lock_guard<std::mutex> lock(m_mutex);
        m_cache.clear();
        m_device = device;
        return true;
    }

    std::shared_ptr<const PipelineStateDesc> PipelineStateCache::GetOrCreate(const PipelineStateDesc& desc)
    {
        std::lock_guard<std::mutex> lock(m_mutex);

        auto& metadata = m_cache[desc].metadata;
        if (!metadata)
        {
            metadata = std::make_shared<const PipelineStateDesc>(desc);
        }
        return metadata;
    }

    std::shared_ptr<RHI::IRHIPipelineState> PipelineStateCache::GetOrCreate(const PipelineStateDesc& key,
                                                                            const RHI::RHIPipelineStateDesc& desc,
                                                                            RHI::IRHIShader* vertexShader,
                                                                            RHI::IRHIShader* pixelShader)
    {
        std::lock_guard lock(m_mutex);
        if (!m_device || desc.numRenderTargets > std::size(desc.renderTargetFormats))
        {
            return {};
        }

        if (auto it = m_cache.find(key); it != m_cache.end())
        {
            for (const auto& pipeline : it->second.pipelines)
            {
                const auto& cached = pipeline->GetDesc();
                // The fixed-function hashes only select a bucket. Compare the actual state as well,
                // excluding debug names and unused attachment formats from the identity.
                if (pipeline->IsValid() && desc.numRenderTargets == cached.numRenderTargets &&
                    desc.topology == cached.topology && desc.rasterizer == cached.rasterizer &&
                    desc.depthStencil == cached.depthStencil && desc.blend == cached.blend &&
                    desc.inputLayout.elements == cached.inputLayout.elements &&
                    desc.sampleCount == cached.sampleCount && desc.depthStencilFormat == cached.depthStencilFormat &&
                    std::equal(desc.renderTargetFormats, desc.renderTargetFormats + desc.numRenderTargets,
                               cached.renderTargetFormats))
                {
                    return pipeline;
                }
            }
        }

        std::shared_ptr<RHI::IRHIPipelineState> pipeline =
            m_device->CreatePipelineState(desc, vertexShader, pixelShader);
        if (!pipeline || !pipeline->IsValid())
        {
            return {};
        }
        m_cache[key].pipelines.push_back(pipeline);
        return pipeline;
    }

    void PipelineStateCache::Invalidate(uint64_t shaderHash)
    {
        SPARK_LOG_DEBUG(Spark::LogCategory::Graphics, "Invalidating PSO cache entries for shader hash 0x%llx",
                        static_cast<unsigned long long>(shaderHash));
        std::lock_guard<std::mutex> lock(m_mutex);

        auto it = m_cache.begin();
        while (it != m_cache.end())
        {
            if (it->first.shaderHash == shaderHash)
            {
                it = m_cache.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    uint32_t PipelineStateCache::GetCachedStateCount() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return CountStatesLocked();
    }

    uint32_t PipelineStateCache::CountStatesLocked() const
    {
        uint32_t count = 0;
        for (const auto& [key, entry] : m_cache)
        {
            count += entry.pipelines.empty() ? 1u : static_cast<uint32_t>(entry.pipelines.size());
        }
        return count;
    }

    void PipelineStateCache::Clear()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_cache.clear();
    }

    std::string PipelineStateCache::Console_GetStatus() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::string status = "PipelineStateCache:\n";
        status += "  Cached states: " + std::to_string(CountStatesLocked()) + "\n";
        return status;
    }

    void PipelineStateCache::Shutdown()
    {
        std::lock_guard lock(m_mutex);
        m_cache.clear();
        m_device = nullptr;
    }

} // namespace Spark::Graphics
