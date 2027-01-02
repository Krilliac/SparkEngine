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

class Mesh;
class World;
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

    enum class NativeBasicBlendMode
    {
        Opaque,
        Alpha,
        Additive
    };

    enum class NativeBasicDepthMode
    {
        Default,
        ReadOnly
    };

    struct NativeBasicMaterialView
    {
        ID3D11ShaderResourceView* srv = nullptr;
        ID3D11ShaderResourceView* normalSrv = nullptr;
        ID3D11ShaderResourceView* roughnessSrv = nullptr;
        XMFLOAT2 tiling{1.0f, 1.0f};
        bool valid = false;
    };

    struct NativeWorldBasicRenderStats
    {
        uint32_t candidates = 0;
        uint32_t visible = 0;
        uint32_t drawn = 0;
        uint32_t rejected = 0;
    };

    struct NativeWorldMeshCache;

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

        void UpdateFrameConstants(const XMMATRIX& view, const XMMATRIX& proj, const XMFLOAT3& cameraPos) const;
        XMFLOAT3 GetFrameCameraPosition() const;
        void SetBasicShaders() const;
        void SetBasicShadersInstanced() const;
        bool HasInstancedBasicPipeline() const;
        void SetBasicTexture(ID3D11ShaderResourceView* srv) const;
        void SetBasicMaterialTextures(ID3D11ShaderResourceView* normalSrv,
                                      ID3D11ShaderResourceView* roughnessSrv) const;
        void SetBasicBlendMode(NativeBasicBlendMode mode) const;
        void SetBasicDepthMode(NativeBasicDepthMode mode) const;
        void UpdateBasicConstants(const XMMATRIX& world, const XMMATRIX& view, const XMMATRIX& proj) const;
        void UpdateBasicConstants(const XMMATRIX& world, const XMMATRIX& view, const XMMATRIX& proj,
                                  const XMFLOAT4& color, const XMFLOAT2& uvTiling) const;
        void UpdateBasicConstants(const XMMATRIX& world, const XMMATRIX& view, const XMMATRIX& proj,
                                  const XMFLOAT4& color, const XMFLOAT2& uvTiling, float emissive, float alpha = 1.0f,
                                  const XMFLOAT2& uvOffset = {0.0f, 0.0f}) const;
        ID3D11ShaderResourceView* GetOrLoadTextureSRV(const std::string& path) const;
        ID3D11ShaderResourceView* GetOrCreateSoftCircleShadowSRV() const;
        NativeBasicMaterialView GetOrLoadBasicMaterial(const std::string& jsonPath,
                                                       std::string_view projectRootUtf8) const;
        bool DrawMeshInstanced(::Mesh& mesh, const XMFLOAT4X4* instanceWorlds, uint32_t instanceCount,
                               uint32_t indexStart = 0, uint32_t indexCount = 0) const;
        void SetEnvironmentLighting(const XMFLOAT3& lightDir, const XMFLOAT3& lightColor, float lightIntensity,
                                    const XMFLOAT3& ambientColor, float ambientIntensity) const;
        static void LoadOrPlaceholderMesh(::Mesh& mesh, ID3D11Device* device, ID3D11DeviceContext* context,
                                          const std::wstring& path);
        static NativeWorldMeshCache* CreateWorldMeshCache();
        static void DestroyWorldMeshCache(NativeWorldMeshCache* cache);
        ::Mesh* WorldMeshCacheGetOrLoad(NativeWorldMeshCache* cache, const std::string& path,
                                        std::string_view projectRootUtf8) const;
        NativeWorldBasicRenderStats RenderWorldBasic(::World& world, NativeWorldMeshCache* cache, const XMMATRIX& view,
                                                     const XMMATRIX& proj, std::string_view projectRootUtf8) const;

      private:
        ::GraphicsEngine& m_engine;
    };
} // namespace Spark
