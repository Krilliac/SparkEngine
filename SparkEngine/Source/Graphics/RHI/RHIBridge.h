/**
 * @file RHIBridge.h
 * @brief Integration bridge between the RHI abstraction and the existing GraphicsEngine
 * @author Spark Engine Team
 * @date 2025
 *
 * Provides the glue layer that allows the legacy DirectX 11 GraphicsEngine to
 * operate through the new RHI abstraction, enabling transparent backend switching
 * between D3D11, Vulkan, and OpenGL without modifying existing rendering code.
 *
 * Usage:
 *   // At initialization (replaces direct D3D11 creation):
 *   RHIBridge bridge;
 *   bridge.Initialize(hwnd, GraphicsBackend::Vulkan);
 *
 *   // During rendering (existing code works through bridge):
 *   auto* cmd = bridge.GetCommandList();
 *   cmd->SetRenderTargets(&backBuffer, 1, depthBuffer);
 *   cmd->ClearRenderTarget(backBuffer, clearColor);
 *   // ... draw calls ...
 *   bridge.Present(true);
 */

#pragma once

#include "RHIDevice.h"
#include "RHIResources.h"
#include "RHITypes.h"
#include <memory>
#include <optional>
#include <string>
#include <functional>
#include <unordered_map>

namespace Spark
{
    namespace RHI
    {

        // ============================================================================
        // SHADER CACHE
        // ============================================================================

        /**
 * @brief Cross-platform shader cache that loads the correct shader variant
 *        based on the active graphics backend.
 */
        class ShaderCache
        {
          public:
            struct ShaderEntry
            {
                std::string hlslPath;
                std::string glslPath;
                std::string spirvPath;
                std::string entryPoint;
                RHIShaderStage stage;
            };

            void RegisterShader(const std::string& name, const ShaderEntry& entry);

            /**
             * @brief Borrow a cached shader.
             *
             * The returned pointer is owned by the cache and is invalidated by
             * Clear()/ReloadAll() (e.g. the `shader.reload` console command).
             * Anything that outlives a reload — a pipeline state object, for
             * instance — must pin the shader with GetShaderShared() instead.
             */
            IRHIShader* GetShader(const std::string& name, IRHIDevice* device);

            /**
             * @brief Load (or fetch) a shader and share ownership with the caller.
             *
             * A pinned shader stays alive after ReloadAll() replaces the cache
             * entry, so long-lived consumers never observe a freed shader.
             */
            std::shared_ptr<IRHIShader> GetShaderShared(const std::string& name, IRHIDevice* device);

            void Clear(IRHIDevice* device);
            void ReloadAll(IRHIDevice* device);

          private:
            std::unordered_map<std::string, ShaderEntry> m_entries;
            std::unordered_map<std::string, std::shared_ptr<IRHIShader>> m_loadedShaders;
        };

        // ============================================================================
        // RHI BRIDGE
        // ============================================================================

        class RHIBridge
        {
          public:
            RHIBridge();
            ~RHIBridge();

            /**
     * @brief Initialize the RHI with the specified backend
     * @param windowHandle Platform window handle (HWND on Windows)
     * @param width Initial window width
     * @param height Initial window height
     * @param backend Graphics backend to use (Auto = best available)
     * @param enableDebug Enable GPU debug/validation layers
     * @param allowHeadlessFallback Permit a silent NullRHIDevice fallback for a windowed
     *        request. Defaults to false: when a window handle is supplied and every GPU
     *        backend fails, Initialize() returns false instead of reporting success with
     *        a device that can never draw. A null window handle (or an explicit
     *        GraphicsBackend::None) is a headless request and always allows the fallback.
     * @return true on success
     */
            bool Initialize(void* windowHandle, uint32_t width, uint32_t height,
                            GraphicsBackend backend = GraphicsBackend::Auto, bool enableDebug = false,
                            bool allowHeadlessFallback = false);

            /**
     * @brief Shutdown and release all RHI resources
     */
            void Shutdown();

            /**
     * @brief Resize the swap chain and related render targets
     * Render-thread only. If a changed surface cannot acquire matching depth,
     * frame operations and attachment access stop until Resize or Initialize succeeds.
     */
            bool Resize(uint32_t width, uint32_t height);

            // ========================================================================
            // FRAME MANAGEMENT
            // ========================================================================

            void BeginFrame();
            void EndFrame();
            bool Present(bool vsync = true);

            // ========================================================================
            // DEVICE ACCESS
            // ========================================================================

            IRHIDevice* GetDevice() const { return m_device.get(); }
            IRHISwapChain* GetSwapChain() const { return m_surfaceValid ? m_swapChain.get() : nullptr; }
            IRHICommandList* GetCommandList() const;
            IRHITexture* GetBackBuffer() const;
            IRHITexture* GetDepthBuffer() const { return m_surfaceValid ? m_depthBuffer.get() : nullptr; }
            GraphicsBackend GetActiveBackend() const;

            /** @brief True when running on NullRHIDevice (no GPU / headless). */
            bool IsHeadless() const { return m_headless; }

            /**
             * @brief NullRHI resources still live when Shutdown released the device.
             *
             * Empty until a Shutdown has released a NullRHIDevice. Counted after the
             * bridge dropped its own shader cache, depth buffer and swap chain and the
             * device dropped its transient buffers, so any non-zero value is a
             * resource some other owner kept past teardown.
             */
            std::optional<uint32_t> GetNullResourcesLiveAtShutdown() const { return m_nullResourcesLiveAtShutdown; }

            // ========================================================================
            // RESOURCE CONVENIENCE METHODS
            // ========================================================================

            /**
     * @brief Create a vertex buffer from data
     */
            std::unique_ptr<IRHIBuffer> CreateVertexBuffer(const void* data, uint64_t size, uint32_t stride);

            /**
     * @brief Create an index buffer from data
     */
            std::unique_ptr<IRHIBuffer> CreateIndexBuffer(const void* data, uint64_t size, uint32_t stride = 4);

            /**
     * @brief Create a constant buffer
     */
            std::unique_ptr<IRHIBuffer> CreateConstantBuffer(uint64_t size);

            /**
     * @brief Create a 2D texture with optional initial data
     */
            std::unique_ptr<IRHITexture> CreateTexture2D(uint32_t width, uint32_t height, PixelFormat format,
                                                         RHITextureUsage usage, const void* data = nullptr);

            /**
     * @brief Create a depth buffer
     */
            std::unique_ptr<IRHITexture> CreateDepthBuffer(uint32_t width, uint32_t height,
                                                           PixelFormat format = PixelFormat::D24_UNORM_S8_UINT);

            /**
     * @brief Create a render target texture
     */
            std::unique_ptr<IRHITexture> CreateRenderTarget(uint32_t width, uint32_t height,
                                                            PixelFormat format = PixelFormat::R8G8B8A8_UNORM);

            // ========================================================================
            // RENDER TARGET REGISTRY
            // ========================================================================
            // Non-owning registry of platform-created GBuffer/HDR textures. The
            // platform rendering layer (GraphicsEngineWindows / -Linux) owns the
            // textures and their native handles; it registers `IRHITexture*`
            // views here after creation so cross-platform code (HybridRT
            // dispatch, debug viewers, capture tools) can look them up by slot
            // without reaching into platform-specific fields.
            //
            // Ownership stays with the registering code. Lifetime contract:
            // deregister (or re-register with nullptr) before the underlying
            // `IRHITexture` is destroyed. Typical pattern: register right
            // after GBuffer creation in `GraphicsEngine::Initialize*`,
            // deregister in the matching Shutdown. The bridge also clears all
            // slots on shutdown and whenever a resize changes the surface, including
            // failure to allocate matching depth after a constrained resize.

            enum class RenderTargetSlot : uint32_t
            {
                GBufferAlbedo = 0,
                GBufferNormals = 1,
                GBufferMaterial = 2,
                GBufferMotion = 3,
                DepthStencil = 4,
                HDRLighting = 5,
                Count = 6,
            };

            /// Register a platform-created RHI texture under a named slot.
            /// Passing `nullptr` clears the slot. Overwrites any existing
            /// registration — callers should guard against double-register
            /// of the same slot by different subsystems.
            void RegisterRenderTarget(RenderTargetSlot slot, IRHITexture* texture);

            /// Return the texture registered for `slot`, or `nullptr` if the
            /// slot was never registered (or was cleared).
            IRHITexture* GetRenderTarget(RenderTargetSlot slot) const;

            /**
     * @brief Create a sampler state with common presets
     */
            std::unique_ptr<IRHISampler> CreateSamplerLinearWrap();
            std::unique_ptr<IRHISampler> CreateSamplerLinearClamp();
            std::unique_ptr<IRHISampler> CreateSamplerPointClamp();
            std::unique_ptr<IRHISampler> CreateSamplerAnisotropic(uint32_t maxAnisotropy = 16);

            // ========================================================================
            // SHADER CACHE
            // ========================================================================

            ShaderCache& GetShaderCache() { return m_shaderCache; }

            /**
     * @brief Register a shader pair (HLSL + GLSL)
     */
            void RegisterShader(const std::string& name, RHIShaderStage stage, const std::string& hlslPath,
                                const std::string& glslPath, const std::string& spirvPath = "",
                                const std::string& entryPoint = "main");

            /**
     * @brief Get a loaded shader by name
     */
            IRHIShader* GetShader(const std::string& name);

            // ========================================================================
            // CAPABILITIES & INFO
            // ========================================================================

            const RHIDeviceCapabilities& GetCapabilities() const;
            const RHIStatistics& GetFrameStatistics() const;
            std::string GetDeviceInfo() const;
            std::string GetBackendName() const;

            /**
     * @brief Check if a specific backend is available on this system
     */
            static bool IsBackendAvailable(GraphicsBackend backend);

            /**
     * @brief Get a list of all available backends
     */
            static std::vector<GraphicsBackend> GetAvailableBackends();

            /**
     * @brief Get the recommended backend for this system
     */
            static GraphicsBackend GetRecommendedBackend();

          private:
            friend struct Wave12RHIBridgeFixture;
            GraphicsBackend SelectBestBackend() const;

            std::unique_ptr<IRHIDevice> m_device;
            std::unique_ptr<IRHISwapChain> m_swapChain;
            std::unique_ptr<IRHITexture> m_depthBuffer;
            ShaderCache m_shaderCache;

            // Non-owning render target registry — see the block of comments
            // at RegisterRenderTarget() above for the lifetime contract.
            // Indexed by `RenderTargetSlot`; size fixed at compile time so
            // lookups are bounds-checked by the enum itself (no map hashing).
            IRHITexture* m_renderTargets[static_cast<uint32_t>(RenderTargetSlot::Count)] = {};

            void* m_windowHandle = nullptr;
            uint32_t m_width = 0;
            uint32_t m_height = 0;
            bool m_initialized = false;
            // Owned surface/depth may remain alive for recovery while rendering is suspended.
            bool m_surfaceValid = false;
            bool m_headless = false;
            std::optional<uint32_t> m_nullResourcesLiveAtShutdown;
        };

    } // namespace RHI
} // namespace Spark
