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
#include "Physics/PhysicsSystem.h"
#include "Physics/PhysicsBody.h"
#include "Input/InputManager.h"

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
    void NativePhysics::ApplyImpulse(::PhysicsBody& body, const XMFLOAT3& impulse)
    {
        body.ApplyImpulse(impulse);
    }
    std::string NativePhysics::ListBodies() const
    {
        return m_physics.Console_ListBodies();
    }
    void NativePhysics::SetGravity(float x, float y, float z) const
    {
        m_physics.Console_SetGravity(x, y, z);
    }
} // namespace Spark
