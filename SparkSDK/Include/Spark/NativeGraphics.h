/**
 * @file NativeGraphics.h
 * @brief Engine-linked graphics operations for native actor modules.
 *
 * All views borrow an existing engine object on the game thread. They do not
 * initialize or retain resources. Obtain resource views for immediate use only
 * and release them before a device reset. Device and context may both be null.
 */
#pragma once

#include <Spark/NativeTypes.h>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class GraphicsEngine;
class GameObject;
class TextureSystem;
class AssetPipeline;

namespace Spark
{
    struct FrameStatistics
    {
        float frameTime;
        float renderTime;
        float presentTime;
        std::uint32_t fps;
        std::uint32_t drawCalls;
        std::uint32_t triangles;
        std::uint32_t visibleObjects;
        std::uint32_t totalObjects;
    };

    class NativeTextureCommands
    {
      public:
        explicit NativeTextureCommands(::TextureSystem& textures) : m_textures(textures) {}
        std::string List() const;
        std::string GetInfo(const std::string& name) const;
        void SetQuality(const std::string& quality) const;
        void SetMemoryBudget(std::size_t megabytes) const;

      private:
        ::TextureSystem& m_textures;
    };

    class NativeAssetCommands
    {
      public:
        explicit NativeAssetCommands(::AssetPipeline& assets) : m_assets(assets) {}
        std::string List() const;
        bool Load(const std::string& path) const;

      private:
        ::AssetPipeline& m_assets;
    };

    class NativeGraphics
    {
      public:
        explicit NativeGraphics(::GraphicsEngine& engine) : m_engine(engine) {}
        ID3D11Device* GetDevice() const;
        ID3D11DeviceContext* GetContext() const;
        unsigned GetWindowWidth() const;
        unsigned GetWindowHeight() const;
        void BeginFrame() const;
        void RenderScene(const XMMATRIX& view, const XMMATRIX& projection,
                         const std::vector<::GameObject*>& objects) const;
        void EndFrame() const;
        bool InvalidateBasicMaterial(const std::string& path, std::string_view root) const;
        void UpdateResources(float deltaTime) const;
        std::optional<NativeTextureCommands> Textures() const;
        std::optional<NativeAssetCommands> Assets() const;
        FrameStatistics GetStatistics() const;
        std::string GetSystemInfo() const;
        void SetQuality(const std::string& preset) const;
        void SetWireframe(bool enabled) const;
        void SetVSync(bool enabled) const;
        void SetHDR(bool enabled) const;
        void SetDebugMode(bool enabled) const;
        bool Screenshot(const std::string& filename) const;
        bool ReloadShaders() const;
        void ResetDevice() const;

      private:
        ::GraphicsEngine& m_engine;
    };
} // namespace Spark
