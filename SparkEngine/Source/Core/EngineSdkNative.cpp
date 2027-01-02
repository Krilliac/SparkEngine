/**
 * @file EngineSdkNative.cpp
 * @brief Native SDK calls operate on the supplied engine instances.
 */
#include <Spark/NativeGraphics.h>
#include <Spark/NativeInput.h>
#include <Spark/NativePhysics.h>
#include "Graphics/GraphicsEngine.h"
#include "Graphics/AssetPipeline.h"
#include "Graphics/TextureSystem.h"
#include "Graphics/WorldBasicRenderer.h"
#include "Game/PlaceholderMesh.h"
#include "Physics/PhysicsSystem.h"
#include "Physics/PhysicsBody.h"
#include "Physics/VehiclePhysics.h"
#include "Input/InputManager.h"
#include <algorithm>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace Spark
{
    bool NativeInput::IsKeyDown(int key) const
    {
        return m_input.IsKeyDown(key);
    }
    bool NativeInput::IsFrameKeyDown(int key) const
    {
        return m_input.IsFrameKeyDown(key);
    }
    bool NativeInput::WasKeyPressed(int key) const
    {
        return m_input.WasKeyPressed(key);
    }
    bool NativeInput::WasKeyReleased(int key) const
    {
        return m_input.WasKeyReleased(key);
    }
    unsigned long long NativeInput::GetInputFrameSequence() const noexcept
    {
        return m_input.GetInputFrameSequence();
    }
    bool NativeInput::IsMouseButtonDown(int button) const
    {
        return m_input.IsMouseButtonDown(button);
    }
    bool NativeInput::IsMouseCaptured() const
    {
        return m_input.IsMouseCaptured();
    }
    std::pair<int, int> NativeInput::GetMouseDelta() const
    {
        const auto delta = m_input.GetMouseDelta();
        return {delta.x, delta.y};
    }
    void NativeInput::SetKeyHeld(int key, bool held) const
    {
        m_input.HandleMessage(held ? WM_KEYDOWN : WM_KEYUP, static_cast<WPARAM>(key), 0);
    }

    void NativeInput::CaptureMouse(bool capture) const
    {
        m_input.CaptureMouse(capture);
    }
    bool NativeInput::WasMouseButtonPressed(int button) const
    {
        return m_input.WasMouseButtonPressed(button);
    }
    bool NativeInput::WasMouseButtonReleased(int button) const
    {
        return m_input.WasMouseButtonReleased(button);
    }

    std::string NativeTextureCommands::List() const
    {
        return m_textures.Console_ListTextures();
    }
    std::string NativeTextureCommands::GetInfo(const std::string& name) const
    {
        return m_textures.Console_GetTextureInfo(name);
    }
    void NativeTextureCommands::SetQuality(const std::string& quality) const
    {
        m_textures.Console_SetQuality(quality);
    }
    void NativeTextureCommands::SetMemoryBudget(std::size_t megabytes) const
    {
        m_textures.Console_SetMemoryBudget(megabytes);
    }
    std::string NativeAssetCommands::List() const
    {
        return m_assets.Console_ListAssets();
    }
    bool NativeAssetCommands::Load(const std::string& path) const
    {
        return m_assets.Console_LoadAsset(path);
    }

    ID3D11Device* NativeGraphics::GetDevice() const
    {
        return m_engine.GetDevice();
    }
    ID3D11DeviceContext* NativeGraphics::GetContext() const
    {
        return m_engine.GetContext();
    }
    unsigned NativeGraphics::GetWindowWidth() const
    {
        return m_engine.GetWindowWidth();
    }
    unsigned NativeGraphics::GetWindowHeight() const
    {
        return m_engine.GetWindowHeight();
    }
    void NativeGraphics::BeginFrame() const
    {
        m_engine.BeginFrame();
    }
    void NativeGraphics::EndFrame() const
    {
        m_engine.EndFrame();
    }
    void NativeGraphics::RenderScene(const XMMATRIX& view, const XMMATRIX& projection,
                                     const std::vector<::GameObject*>& objects) const
    {
        m_engine.RenderScene(view, projection, objects);
    }
    bool NativeGraphics::InvalidateBasicMaterial(const std::string& path, std::string_view root) const
    {
        return m_engine.InvalidateBasicMaterial(path, root);
    }
    void NativeGraphics::UpdateResources(float deltaTime) const
    {
        if (auto* textures = m_engine.GetTextureSystem())
        {
            textures->Update(deltaTime);
        }
        if (auto* assets = m_engine.GetAssetPipeline())
        {
            assets->Update(deltaTime);
        }
    }
    std::optional<NativeTextureCommands> NativeGraphics::Textures() const
    {
        if (auto* textures = m_engine.GetTextureSystem())
        {
            return NativeTextureCommands(*textures);
        }
        return std::nullopt;
    }
    std::optional<NativeAssetCommands> NativeGraphics::Assets() const
    {
        if (auto* assets = m_engine.GetAssetPipeline())
        {
            return NativeAssetCommands(*assets);
        }
        return std::nullopt;
    }
    FrameStatistics NativeGraphics::GetStatistics() const
    {
        const auto stats = m_engine.Console_GetStatistics();
        return {stats.frameTime, stats.renderTime, stats.presentTime,    stats.fps,
                stats.drawCalls, stats.triangles,  stats.visibleObjects, stats.totalObjects};
    }
    std::string NativeGraphics::GetSystemInfo() const
    {
        return m_engine.Console_GetSystemInfo();
    }
    void NativeGraphics::SetQuality(const std::string& preset) const
    {
        m_engine.Console_SetQuality(preset);
    }
    void NativeGraphics::SetWireframe(bool enabled) const
    {
        m_engine.Console_SetWireframe(enabled);
    }
    void NativeGraphics::SetVSync(bool enabled) const
    {
        m_engine.Console_SetVSync(enabled);
    }
    void NativeGraphics::SetHDR(bool enabled) const
    {
        m_engine.Console_SetHDR(enabled);
    }
    void NativeGraphics::SetDebugMode(bool enabled) const
    {
        auto settings = m_engine.GetGraphicsSettings();
        settings.debugMode = enabled;
        m_engine.Console_ApplySettings(settings);
    }
    bool NativeGraphics::Screenshot(const std::string& filename) const
    {
        return m_engine.Console_Screenshot(filename);
    }
    bool NativeGraphics::ReloadShaders() const
    {
        return m_engine.Console_ReloadShaders();
    }
    void NativeGraphics::ResetDevice() const
    {
        m_engine.Console_ResetDevice();
    }

    // Graphics bridges borrow the supplied renderer and run on its render thread. Resource views and mesh
    // pointers borrow engine/cache storage. Lazy resource creation may allocate, as in the native renderer.
    void NativeGraphics::UpdateFrameConstants(const XMMATRIX& view, const XMMATRIX& proj,
                                              const XMFLOAT3& cameraPos) const
    {
        m_engine.UpdateFrameConstants(view, proj, cameraPos);
    }
    XMFLOAT3 NativeGraphics::GetFrameCameraPosition() const
    {
        return m_engine.GetFrameCameraPosition();
    }
    void NativeGraphics::SetBasicShaders() const
    {
        m_engine.SetBasicShaders();
    }
    void NativeGraphics::SetBasicShadersInstanced() const
    {
        m_engine.SetBasicShadersInstanced();
    }
    bool NativeGraphics::HasInstancedBasicPipeline() const
    {
        return m_engine.HasInstancedBasicPipeline();
    }
    void NativeGraphics::SetBasicTexture(ID3D11ShaderResourceView* srv) const
    {
        m_engine.SetBasicTexture(srv);
    }
    void NativeGraphics::SetBasicMaterialTextures(ID3D11ShaderResourceView* normalSrv,
                                                  ID3D11ShaderResourceView* roughnessSrv) const
    {
        m_engine.SetBasicMaterialTextures(normalSrv, roughnessSrv);
    }
    void NativeGraphics::SetBasicBlendMode(NativeBasicBlendMode mode) const
    {
        switch (mode)
        {
        case NativeBasicBlendMode::Opaque:
            m_engine.SetBasicBlendMode(GraphicsEngine::BasicBlendMode::Opaque);
            break;
        case NativeBasicBlendMode::Alpha:
            m_engine.SetBasicBlendMode(GraphicsEngine::BasicBlendMode::Alpha);
            break;
        case NativeBasicBlendMode::Additive:
            m_engine.SetBasicBlendMode(GraphicsEngine::BasicBlendMode::Additive);
            break;
        }
    }
    void NativeGraphics::SetBasicDepthMode(NativeBasicDepthMode mode) const
    {
        switch (mode)
        {
        case NativeBasicDepthMode::Default:
            m_engine.SetBasicDepthMode(GraphicsEngine::BasicDepthMode::Default);
            break;
        case NativeBasicDepthMode::ReadOnly:
            m_engine.SetBasicDepthMode(GraphicsEngine::BasicDepthMode::ReadOnly);
            break;
        }
    }
    void NativeGraphics::UpdateBasicConstants(const XMMATRIX& world, const XMMATRIX& view, const XMMATRIX& proj) const
    {
        m_engine.UpdateBasicConstants(world, view, proj);
    }
    void NativeGraphics::UpdateBasicConstants(const XMMATRIX& world, const XMMATRIX& view, const XMMATRIX& proj,
                                              const XMFLOAT4& color, const XMFLOAT2& uvTiling) const
    {
        m_engine.UpdateBasicConstants(world, view, proj, color, uvTiling);
    }
    void NativeGraphics::UpdateBasicConstants(const XMMATRIX& world, const XMMATRIX& view, const XMMATRIX& proj,
                                              const XMFLOAT4& color, const XMFLOAT2& uvTiling, float emissive,
                                              float alpha, const XMFLOAT2& uvOffset) const
    {
        m_engine.UpdateBasicConstants(world, view, proj, color, uvTiling, emissive, alpha, uvOffset);
    }
    ID3D11ShaderResourceView* NativeGraphics::GetOrLoadTextureSRV(const std::string& path) const
    {
        return m_engine.GetOrLoadTextureSRV(path);
    }
    ID3D11ShaderResourceView* NativeGraphics::GetOrCreateSoftCircleShadowSRV() const
    {
        return m_engine.GetOrCreateSoftCircleShadowSRV();
    }
    NativeBasicMaterialView NativeGraphics::GetOrLoadBasicMaterial(const std::string& jsonPath,
                                                                   std::string_view projectRootUtf8) const
    {
        const auto* material = m_engine.GetOrLoadBasicMaterial(jsonPath, projectRootUtf8);
        if (!material)
        {
            return {};
        }
        return {material->srv.Get(), material->normalSrv.Get(), material->roughnessSrv.Get(), material->tiling, true};
    }
    bool NativeGraphics::DrawMeshInstanced(::Mesh& mesh, const XMFLOAT4X4* instanceWorlds, uint32_t instanceCount,
                                           uint32_t indexStart, uint32_t indexCount) const
    {
        if (!instanceWorlds || instanceCount == 0)
        {
            return false;
        }
        return m_engine.DrawMeshInstanced(mesh, instanceWorlds, instanceCount, indexStart, indexCount);
    }
    void NativeGraphics::SetEnvironmentLighting(const XMFLOAT3& lightDir, const XMFLOAT3& lightColor,
                                                float lightIntensity, const XMFLOAT3& ambientColor,
                                                float ambientIntensity) const
    {
        m_engine.SetEnvironmentLighting(lightDir, lightColor, lightIntensity, ambientColor, ambientIntensity);
    }
    void NativeGraphics::LoadOrPlaceholderMesh(::Mesh& mesh, ID3D11Device* device, ID3D11DeviceContext* context,
                                               const std::wstring& path)
    {
        ::LoadOrPlaceholderMesh(mesh, device, context, path);
    }

    // Host-allocated cache with unique ownership. Create/destroy and access run on the renderer's thread.
    // Its member cache is noncopyable, and callers retain only borrowed mesh pointers until destruction.
    struct NativeWorldMeshCache
    {
        WorldMeshCache cache;
    };

    NativeWorldMeshCache* NativeGraphics::CreateWorldMeshCache()
    {
        return new NativeWorldMeshCache;
    }
    void NativeGraphics::DestroyWorldMeshCache(NativeWorldMeshCache* cache)
    {
        delete cache;
    }
    ::Mesh* NativeGraphics::WorldMeshCacheGetOrLoad(NativeWorldMeshCache* cache, const std::string& path,
                                                    std::string_view projectRootUtf8) const
    {
        return cache ? cache->cache.GetOrLoad(m_engine, path, projectRootUtf8) : nullptr;
    }
    NativeWorldBasicRenderStats NativeGraphics::RenderWorldBasic(::World& world, NativeWorldMeshCache* cache,
                                                                 const XMMATRIX& view, const XMMATRIX& proj,
                                                                 std::string_view projectRootUtf8) const
    {
        if (!cache)
        {
            return {};
        }
        const auto stats = Spark::RenderWorldBasic(world, m_engine, cache->cache, view, proj, projectRootUtf8);
        return {stats.candidates, stats.visible, stats.drawn, stats.rejected};
    }

    void NativePhysics::Update(float deltaTime) const
    {
        m_physics.Update(deltaTime);
    }
    bool NativePhysics::SphereOverlap(const XMFLOAT3& center, float radius, std::vector<::PhysicsBody*>& results) const
    {
        return m_physics.SphereOverlap(center, radius, results);
    }
    XMFLOAT3 NativePhysics::GetPosition(const ::PhysicsBody& body)
    {
        return body.GetPosition();
    }
    std::string NativePhysics::ListBodies() const
    {
        return m_physics.Console_ListBodies();
    }
    void NativePhysics::SetGravity(float x, float y, float z) const
    {
        m_physics.Console_SetGravity(x, y, z);
    }

    bool NativePhysics::HasJoltBackend() const
    {
        return m_physics.GetJoltSystem() != nullptr;
    }

    void NativePhysics::StepFixed(float fixedDeltaTime) const
    {
        if (std::isfinite(fixedDeltaTime) && fixedDeltaTime > 0.0f)
        {
            m_physics.SetTimeStep(fixedDeltaTime);
            m_physics.StepFixed(1, 1.0f);
        }
    }

    void NativePhysics::OptimizeBroadPhase() const
    {
        m_physics.OptimizeBroadPhase();
    }

    namespace
    {
        bool IsFiniteVector(const XMFLOAT3& value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        bool IsValidBox(const XMFLOAT3& dimensions)
        {
            return IsFiniteVector(dimensions) && dimensions.x > 0.0f && dimensions.y > 0.0f && dimensions.z > 0.0f;
        }

        bool IsValidSurface(float friction, float restitution)
        {
            return std::isfinite(friction) && friction >= 0.0f && std::isfinite(restitution) && restitution >= 0.0f &&
                   restitution <= 1.0f;
        }
    } // namespace

    // Queries and body mutations run on the borrowed physics world's game thread. Hits borrow body pointers.
    // Query result conversion adds no allocation. Overlap allocation follows the supplied vector's capacity.
    NativeRaycastHit NativePhysics::RaycastFiltered(const XMFLOAT3& origin, const XMFLOAT3& direction,
                                                    float maxDistance, uint16_t layerMask,
                                                    const ::PhysicsBody* ignoreBody) const
    {
        if (!HasJoltBackend() || !IsFiniteVector(origin) || !IsFiniteVector(direction) || !std::isfinite(maxDistance) ||
            maxDistance <= 0.0f || layerMask == 0 ||
            (direction.x == 0.0f && direction.y == 0.0f && direction.z == 0.0f))
        {
            return {};
        }
        const auto hit = m_physics.RaycastFiltered(origin, direction, maxDistance, layerMask, ignoreBody);
        return {hit.hasHit, hit.point, hit.normal, hit.distance, hit.body, hit.entityId};
    }
    NativeRaycastHit NativePhysics::CapsuleCastFiltered(float radius, float height, const XMFLOAT3& from,
                                                        const XMFLOAT3& to, uint16_t layerMask,
                                                        const ::PhysicsBody* ignoreBody) const
    {
        if (!HasJoltBackend() || !std::isfinite(radius) || radius <= 0.0f || !std::isfinite(height) || height < 0.0f ||
            !IsFiniteVector(from) || !IsFiniteVector(to) || layerMask == 0)
        {
            return {};
        }
        const auto hit = m_physics.CapsuleCastFiltered(radius, height, from, to, layerMask, ignoreBody);
        return {hit.hasHit, hit.point, hit.normal, hit.distance, hit.body, hit.entityId};
    }
    bool NativePhysics::SphereOverlapFiltered(const XMFLOAT3& center, float radius, uint16_t layerMask,
                                              std::vector<::PhysicsBody*>& results,
                                              const ::PhysicsBody* ignoreBody) const
    {
        results.clear();
        if (!HasJoltBackend() || !IsFiniteVector(center) || !std::isfinite(radius) || radius <= 0.0f || layerMask == 0)
        {
            return false;
        }
        return m_physics.SphereOverlapFiltered(center, radius, layerMask, results, ignoreBody);
    }

    // Creation copies descriptors/mesh arrays on the physics world's game thread. Registration remains owned
    // by the world, and returned shared handles retain the wrapper. Mesh descriptor copies allocate.
    std::shared_ptr<::PhysicsBody> NativePhysics::CreateDynamicBoxBody(
        std::string_view name, uint32_t entityId, float mass, const XMFLOAT3& position, const XMFLOAT3& rotationRadians,
        const XMFLOAT3& fullDimensions, float friction, float restitution, float linearDamping, float angularDamping,
        uint16_t collisionGroup, uint16_t collisionMask) const
    {
        if (!HasJoltBackend() || !std::isfinite(mass) || mass <= 0.0f || !IsFiniteVector(position) ||
            !IsFiniteVector(rotationRadians) || !IsValidBox(fullDimensions) || !IsValidSurface(friction, restitution) ||
            !std::isfinite(linearDamping) || linearDamping < 0.0f || linearDamping > 1.0f ||
            !std::isfinite(angularDamping) || angularDamping < 0.0f || angularDamping > 1.0f)
        {
            return nullptr;
        }
        PhysicsBodyDesc desc;
        desc.name = name;
        desc.entityId = entityId;
        desc.type = PhysicsBodyType::Dynamic;
        desc.mass = mass;
        desc.position = position;
        desc.rotation = rotationRadians;
        desc.shape.type = CollisionShapeType::Box;
        desc.shape.dimensions = fullDimensions;
        desc.material.friction = friction;
        desc.material.restitution = restitution;
        desc.material.linearDamping = linearDamping;
        desc.material.angularDamping = angularDamping;
        desc.collisionGroup = collisionGroup;
        desc.collisionMask = collisionMask;
        auto body = m_physics.CreateBody(desc);
        if (body)
        {
            body->SetCollisionGroup(collisionGroup);
            body->SetCollisionMask(collisionMask);
        }
        return body;
    }

    std::shared_ptr<::PhysicsBody> NativePhysics::CreateStaticLayerBoxBody(
        std::string_view name, uint32_t entityId, const XMFLOAT3& position, const XMFLOAT3& rotationRadians,
        const XMFLOAT3& fullDimensions, float friction, float restitution, uint16_t collisionGroup,
        uint16_t collisionMask, bool isTrigger) const
    {
        if (!HasJoltBackend() || !IsFiniteVector(position) || !IsFiniteVector(rotationRadians) ||
            !IsValidBox(fullDimensions) || !IsValidSurface(friction, restitution))
        {
            return nullptr;
        }
        PhysicsBodyDesc desc;
        desc.name = name;
        desc.entityId = entityId;
        desc.type = PhysicsBodyType::Static;
        desc.mass = 0.0f;
        desc.position = position;
        desc.rotation = rotationRadians;
        desc.shape.type = CollisionShapeType::Box;
        desc.shape.dimensions = fullDimensions;
        desc.material.friction = friction;
        desc.material.restitution = restitution;
        desc.isTrigger = isTrigger;
        desc.collisionGroup = collisionGroup;
        desc.collisionMask = collisionMask;
        auto body = m_physics.CreateBody(desc);
        if (body)
        {
            body->SetCollisionGroup(collisionGroup);
            body->SetCollisionMask(collisionMask);
        }
        return body;
    }

    std::shared_ptr<::PhysicsBody> NativePhysics::CreateStaticLayerMeshBody(
        std::string_view name, uint32_t entityId, const XMFLOAT3* vertices, std::size_t vertexCount,
        const uint32_t* indices, std::size_t indexCount, float friction, float restitution, uint16_t collisionGroup,
        uint16_t collisionMask) const
    {
        if (!HasJoltBackend() || !vertices || vertexCount < 3 || !indices || indexCount < 3 || indexCount % 3 != 0 ||
            !IsValidSurface(friction, restitution))
        {
            return nullptr;
        }
        for (std::size_t i = 0; i < vertexCount; ++i)
        {
            if (!IsFiniteVector(vertices[i]))
            {
                return nullptr;
            }
        }
        for (std::size_t i = 0; i < indexCount; ++i)
        {
            if (indices[i] >= vertexCount)
            {
                return nullptr;
            }
        }
        PhysicsBodyDesc desc;
        desc.name = name;
        desc.entityId = entityId;
        desc.type = PhysicsBodyType::Static;
        desc.mass = 0.0f;
        desc.shape.type = CollisionShapeType::Mesh;
        desc.shape.vertices.assign(vertices, vertices + vertexCount);
        desc.shape.indices.assign(indices, indices + indexCount);
        desc.material.friction = friction;
        desc.material.restitution = restitution;
        desc.collisionGroup = collisionGroup;
        desc.collisionMask = collisionMask;
        auto body = m_physics.CreateBody(desc);
        if (body)
        {
            body->SetCollisionGroup(collisionGroup);
            body->SetCollisionMask(collisionMask);
        }
        return body;
    }

    XMFLOAT3 NativePhysics::GetAngularVelocity(const ::PhysicsBody& body)
    {
        return body.GetAngularVelocity();
    }
    void NativePhysics::SetCollisionGroup(::PhysicsBody& body, uint16_t group)
    {
        body.SetCollisionGroup(group);
    }
    void NativePhysics::SetCollisionMask(::PhysicsBody& body, uint16_t mask)
    {
        body.SetCollisionMask(mask);
    }
    void NativePhysics::SetKinematic(::PhysicsBody& body, bool kinematic)
    {
        body.SetKinematic(kinematic);
    }
    void NativePhysics::ApplyTorque(::PhysicsBody& body, const XMFLOAT3& torque)
    {
        if (IsFiniteVector(torque))
        {
            body.ApplyTorque(torque);
        }
    }

    // Creation runs on the borrowed physics world's game thread and copies input arrays into engine-owned
    // descriptors. The engine owns each body's registration. Returned shared handles keep the wrapper alive.
    std::shared_ptr<::PhysicsBody> NativePhysics::CreateStaticMeshBody(std::string_view name, const XMFLOAT3* vertices,
                                                                       std::size_t vertexCount, const uint32_t* indices,
                                                                       std::size_t indexCount, float friction,
                                                                       float restitution) const
    {
        if (!HasJoltBackend() || !vertices || vertexCount < 3 || !indices || indexCount < 3 || indexCount % 3 != 0 ||
            !IsValidSurface(friction, restitution))
        {
            return nullptr;
        }
        for (std::size_t i = 0; i < vertexCount; ++i)
        {
            if (!IsFiniteVector(vertices[i]))
            {
                return nullptr;
            }
        }
        for (std::size_t i = 0; i < indexCount; ++i)
        {
            if (indices[i] >= vertexCount)
            {
                return nullptr;
            }
        }
        PhysicsBodyDesc desc;
        desc.name = name;
        desc.type = PhysicsBodyType::Static;
        desc.mass = 0.0f;
        desc.shape.type = CollisionShapeType::Mesh;
        desc.shape.vertices.assign(vertices, vertices + vertexCount);
        desc.shape.indices.assign(indices, indices + indexCount);
        desc.material.friction = friction;
        desc.material.restitution = restitution;
        desc.collisionGroup = CollisionLayers::WorldStatic;
        return m_physics.CreateBody(desc);
    }

    std::shared_ptr<::PhysicsBody> NativePhysics::CreateStaticBoxBody(std::string_view name, const XMFLOAT3& position,
                                                                      const XMFLOAT3& rotationRadians,
                                                                      const XMFLOAT3& fullDimensions, float friction,
                                                                      float restitution, bool isTrigger) const
    {
        if (!HasJoltBackend() || !IsFiniteVector(position) || !IsFiniteVector(rotationRadians) ||
            !IsValidBox(fullDimensions) || !IsValidSurface(friction, restitution))
        {
            return nullptr;
        }
        PhysicsBodyDesc desc;
        desc.name = name;
        desc.type = PhysicsBodyType::Static;
        desc.mass = 0.0f;
        desc.position = position;
        desc.rotation = rotationRadians;
        desc.shape.type = CollisionShapeType::Box;
        desc.shape.dimensions = fullDimensions;
        desc.material.friction = friction;
        desc.material.restitution = restitution;
        desc.isTrigger = isTrigger;
        desc.collisionGroup = isTrigger ? CollisionLayers::Trigger : CollisionLayers::WorldStatic;
        return m_physics.CreateBody(desc);
    }

    std::shared_ptr<::PhysicsBody> NativePhysics::CreateOffsetBoxBody(
        std::string_view name, uint32_t entityId, float mass, const XMFLOAT3& position, const XMFLOAT3& rotationRadians,
        const XMFLOAT3& linearVelocity, const XMFLOAT3& fullDimensions, const XMFLOAT3& centerOfMassOffset,
        float friction, float restitution, float linearDamping, float angularDamping) const
    {
        if (!HasJoltBackend() || !std::isfinite(mass) || mass <= 0.0f || !IsFiniteVector(position) ||
            !IsFiniteVector(rotationRadians) || !IsFiniteVector(linearVelocity) ||
            !IsFiniteVector(centerOfMassOffset) || !IsValidBox(fullDimensions) ||
            !IsValidSurface(friction, restitution) || !std::isfinite(linearDamping) || linearDamping < 0.0f ||
            linearDamping > 1.0f || !std::isfinite(angularDamping) || angularDamping < 0.0f || angularDamping > 1.0f)
        {
            return nullptr;
        }
        PhysicsBodyDesc desc;
        desc.name = name;
        desc.entityId = entityId;
        desc.type = PhysicsBodyType::Dynamic;
        desc.mass = mass;
        desc.position = position;
        desc.rotation = rotationRadians;
        desc.linearVelocity = linearVelocity;
        desc.shape.type = CollisionShapeType::OffsetCenterOfMass;
        desc.shape.dimensions = fullDimensions;
        desc.shape.localOffset = centerOfMassOffset;
        desc.material.friction = friction;
        desc.material.restitution = restitution;
        desc.material.linearDamping = linearDamping;
        desc.material.angularDamping = angularDamping;
        desc.collisionGroup = CollisionLayers::Vehicle;
        return m_physics.CreateBody(desc);
    }

    std::shared_ptr<::VehiclePhysics> NativePhysics::CreateWheeledVehicle(
        const std::shared_ptr<::PhysicsBody>& chassisBody, const NativeVehicleSpec& spec) const
    {
        if (!chassisBody || chassisBody->GetOwningSystem() != &m_physics || !HasJoltBackend() ||
            chassisBody->GetType() != PhysicsBodyType::Dynamic || chassisBody->GetMass() <= 0.0f ||
            spec.wheels.size() < 2 || !std::isfinite(spec.minRPM) || spec.minRPM <= 0.0f ||
            !std::isfinite(spec.maxRPM) || spec.maxRPM <= spec.minRPM || !std::isfinite(spec.differentialRatio) ||
            spec.differentialRatio <= 0.0f || !std::isfinite(spec.maxEngineTorque) || spec.maxEngineTorque < 0.0f ||
            !std::isfinite(spec.antiRollBarStiffness) || spec.antiRollBarStiffness < 0.0f)
        {
            return nullptr;
        }
        for (float ratio : spec.gearRatios)
        {
            if (!std::isfinite(ratio) || ratio <= 0.0f)
            {
                return nullptr;
            }
        }
        VehicleDesc desc;
        desc.type = PhysicsVehicleType::Wheeled;
        desc.minRPM = spec.minRPM;
        desc.maxRPM = spec.maxRPM;
        desc.differentialRatio = spec.differentialRatio;
        desc.maxEngineTorque = spec.maxEngineTorque;
        desc.antiRollBarStiffness = spec.antiRollBarStiffness;
        if (!spec.gearRatios.empty())
        {
            desc.gearRatios = spec.gearRatios;
        }
        desc.wheels.reserve(spec.wheels.size());
        for (const auto& wheel : spec.wheels)
        {
            if (!IsFiniteVector(wheel.position) || !std::isfinite(wheel.radius) || wheel.radius <= 0.0f ||
                !std::isfinite(wheel.width) || wheel.width <= 0.0f || !std::isfinite(wheel.suspensionMinLength) ||
                wheel.suspensionMinLength < 0.0f || !std::isfinite(wheel.suspensionMaxLength) ||
                wheel.suspensionMaxLength < wheel.suspensionMinLength || !std::isfinite(wheel.suspensionFrequency) ||
                wheel.suspensionFrequency <= 0.0f || !std::isfinite(wheel.suspensionDamping) ||
                wheel.suspensionDamping < 0.0f || !std::isfinite(wheel.maxSteerAngle) || wheel.maxSteerAngle < 0.0f ||
                !std::isfinite(wheel.maxBrakeTorque) || wheel.maxBrakeTorque < 0.0f ||
                !std::isfinite(wheel.maxHandBrakeTorque) || wheel.maxHandBrakeTorque < 0.0f)
            {
                return nullptr;
            }
            VehicleWheelDesc native;
            native.position = wheel.position;
            native.radius = wheel.radius;
            native.width = wheel.width;
            native.suspensionMinLength = wheel.suspensionMinLength;
            native.suspensionMaxLength = wheel.suspensionMaxLength;
            native.suspensionFrequency = wheel.suspensionFrequency;
            native.suspensionDamping = wheel.suspensionDamping;
            native.maxSteerAngle = wheel.maxSteerAngle;
            native.maxBrakeTorque = wheel.maxBrakeTorque;
            native.maxHandBrakeTorque = wheel.maxHandBrakeTorque;
            desc.wheels.push_back(native);
        }
        return m_physics.CreateVehicle(chassisBody, desc);
    }

    void NativePhysics::RemoveBody(const std::shared_ptr<::PhysicsBody>& body) const
    {
        if (body && body->GetOwningSystem() == &m_physics)
        {
            m_physics.RemoveBody(body);
        }
    }

    // The staged and outgoing tracks can coexist until reload commits or rolls back.
    void NativePhysics::SetTriggerCallback(TriggerContactFn callback, void* userData) const
    {
        struct Binding
        {
            void* owner;
            TriggerContactFn callback;
        };
        static std::mutex mutex;
        static std::unordered_map<::PhysicsSystem*, std::vector<Binding>> bindings;

        auto* physics = &m_physics;
        std::lock_guard lock(mutex);
        if (!callback && !userData)
        {
            bindings.erase(physics);
            physics->SetTriggerCallback({});
            return;
        }

        if (!callback && !bindings.contains(physics))
        {
            return;
        }
        auto& stack = bindings[physics];
        std::erase_if(stack, [userData](const Binding& entry) { return entry.owner == userData; });
        if (!callback)
        {
            if (stack.empty())
            {
                physics->SetTriggerCallback({});
                bindings.erase(physics);
            }
            return;
        }

        stack.push_back({userData, callback});
        physics->SetTriggerCallback(
            [physics](::PhysicsBody* first, ::PhysicsBody* second, bool entered)
            {
                Binding current;
                {
                    std::lock_guard snapshotLock(mutex);
                    const auto it = bindings.find(physics);
                    if (it == bindings.end() || it->second.empty())
                    {
                        return;
                    }
                    current = it->second.back();
                }
                current.callback(first, second, entered, current.owner);
            });
    }

    uint32_t NativePhysics::GetEntityId(const ::PhysicsBody& body)
    {
        return body.GetEntityID();
    }
    float NativePhysics::GetMass(const ::PhysicsBody& body)
    {
        return body.GetMass();
    }
    XMFLOAT3 NativePhysics::GetRotation(const ::PhysicsBody& body)
    {
        return body.GetRotation();
    }
    XMFLOAT3 NativePhysics::GetLinearVelocity(const ::PhysicsBody& body)
    {
        return body.GetLinearVelocity();
    }
    void NativePhysics::SetPosition(::PhysicsBody& body, const XMFLOAT3& position)
    {
        if (IsFiniteVector(position))
        {
            body.SetPosition(position);
        }
    }
    void NativePhysics::SetRotation(::PhysicsBody& body, const XMFLOAT3& rotationRadians)
    {
        if (IsFiniteVector(rotationRadians))
        {
            body.SetRotation(rotationRadians);
        }
    }
    void NativePhysics::SetLinearVelocity(::PhysicsBody& body, const XMFLOAT3& velocity)
    {
        if (IsFiniteVector(velocity))
        {
            body.SetLinearVelocity(velocity);
        }
    }
    void NativePhysics::SetAngularVelocity(::PhysicsBody& body, const XMFLOAT3& angularVelocity)
    {
        if (IsFiniteVector(angularVelocity))
        {
            body.SetAngularVelocity(angularVelocity);
        }
    }
    void NativePhysics::ApplyImpulse(::PhysicsBody& body, const XMFLOAT3& impulse)
    {
        if (IsFiniteVector(impulse))
        {
            body.ApplyImpulse(impulse);
        }
    }
    void NativePhysics::ApplyForce(::PhysicsBody& body, const XMFLOAT3& force)
    {
        if (IsFiniteVector(force))
        {
            body.ApplyForce(force);
        }
    }
    void NativePhysics::SetVehicleInput(::VehiclePhysics& vehicle, float throttle, float brake, float steerRadians,
                                        float handBrake)
    {
        if (!std::isfinite(throttle) || !std::isfinite(brake) || !std::isfinite(steerRadians) ||
            !std::isfinite(handBrake))
        {
            return;
        }
        vehicle.SetInput(throttle, brake, steerRadians, handBrake);
    }
    float NativePhysics::GetVehicleEngineRPM(const ::VehiclePhysics& vehicle)
    {
        return vehicle.GetEngineRPM();
    }
} // namespace Spark
