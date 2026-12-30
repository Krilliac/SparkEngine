/**
 * @file PipelineStateCache.h
 * @brief Immutable flyweight cache for pipeline state objects
 *
 * Inspired by Panda3D's immutable flyweight TransformState/RenderState pattern.
 * Identical PSO descriptions share a single pointer, enabling fast pointer
 * comparison during render sorting instead of deep equality checks.
 */

#pragma once

#include "../../Core/Platform.h"
#include "RHIDevice.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace Spark::Graphics
{

    /// @brief Pipeline state object description
    struct PipelineStateDesc
    {
        uint64_t shaderHash = 0;        ///< Combined vertex+pixel shader hash
        uint32_t blendState = 0;        ///< Encoded blend state
        uint32_t depthStencilState = 0; ///< Encoded depth/stencil state
        uint32_t rasterizerState = 0;   ///< Encoded rasterizer state
        uint32_t vertexFormat = 0;      ///< Vertex input layout hash

        bool operator==(const PipelineStateDesc&) const = default;
    };

    /// @brief Hash functor for PipelineStateDesc
    struct PipelineStateDescHash
    {
        size_t operator()(const PipelineStateDesc& desc) const
        {
            // FNV-1a over the raw bytes
            size_t hash = 14695981039346656037ULL;
            const auto* bytes = reinterpret_cast<const uint8_t*>(&desc);
            for (size_t i = 0; i < sizeof(PipelineStateDesc); ++i)
            {
                hash ^= bytes[i];
                hash *= 1099511628211ULL;
            }
            return hash;
        }
    };

    /// @brief Flyweight cache — identical PSO descriptions share a single allocation
    class PipelineStateCache
    {
      public:
        static PipelineStateCache& GetInstance()
        {
            static PipelineStateCache instance;
            return instance;
        }

        /// The borrowed device must outlive the cache. Shutdown before device teardown.
        bool Initialize(RHI::IRHIDevice* device = nullptr);

        /// @brief Get or create a cached PSO description (thread-safe)
        std::shared_ptr<const PipelineStateDesc> GetOrCreate(const PipelineStateDesc& desc);

        /// The caller supplies the shader and fixed-function state hashes in key.
        /// Shader identity comes from shaderHash. Fixed-function hash collisions are resolved by
        /// comparing the actual descriptors, including attachment, sample and topology state.
        std::shared_ptr<RHI::IRHIPipelineState> GetOrCreate(const PipelineStateDesc& key,
                                                            const RHI::RHIPipelineStateDesc& desc,
                                                            RHI::IRHIShader* vertexShader,
                                                            RHI::IRHIShader* pixelShader);

        /// @brief Invalidate all PSOs using a specific shader
        void Invalidate(uint64_t shaderHash);

        /// @brief Get number of cached states
        uint32_t GetCachedStateCount() const;

        /// @brief Clear entire cache
        void Clear();

        /// @brief Console status
        std::string Console_GetStatus() const;

        /// @brief Shutdown
        void Shutdown();

      private:
        PipelineStateCache() = default;
        ~PipelineStateCache() = default;
        PipelineStateCache(const PipelineStateCache&) = delete;
        PipelineStateCache& operator=(const PipelineStateCache&) = delete;

        uint32_t CountStatesLocked() const;
        mutable std::mutex m_mutex;
        struct Entry
        {
            std::shared_ptr<const PipelineStateDesc> metadata;
            std::vector<std::shared_ptr<RHI::IRHIPipelineState>> pipelines;
        };

        RHI::IRHIDevice* m_device = nullptr;
        std::unordered_map<PipelineStateDesc, Entry, PipelineStateDescHash> m_cache;
    };

} // namespace Spark::Graphics
