#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace Spark
{
    using TemplateSceneSessionId = uint64_t;
    using TemplateEntityId = uint32_t;
    inline constexpr TemplateSceneSessionId InvalidTemplateSceneSession = 0;
    inline constexpr TemplateEntityId InvalidTemplateEntity = 0xFFFFFFFFu;

    /// Local transform. Rotations are Euler degrees (pitch, yaw, roll).
    struct TemplateTransform
    {
        float posX;
        float posY;
        float posZ;
        float rotX;
        float rotY;
        float rotZ;
        float scaleX;
        float scaleY;
        float scaleZ;
    };

    struct TemplateSpriteUvRect
    {
        float u0;
        float v0;
        float u1;
        float v1;
    };

    struct TemplateColorRgba
    {
        float r;
        float g;
        float b;
        float a;
    };

    static_assert(sizeof(TemplateTransform) == 36);
    static_assert(sizeof(TemplateSpriteUvRect) == 16);
    static_assert(sizeof(TemplateColorRgba) == 16);

    inline constexpr float TemplateRuntimeSheetSize = 1254.0f;
    inline constexpr float TemplateRuntimeSheetCellSize = 418.0f;
    inline constexpr float TemplateRuntimeSheetCellUv = TemplateRuntimeSheetCellSize / TemplateRuntimeSheetSize;

    [[nodiscard]] inline constexpr TemplateSpriteUvRect MakeTemplateSheetCell(uint32_t column, uint32_t row)
    {
        const uint32_t clampedCol = column < 2u ? column : 2u;
        const uint32_t clampedRow = row < 2u ? row : 2u;
        const float left = static_cast<float>(clampedCol) * TemplateRuntimeSheetCellUv;
        const float top = static_cast<float>(clampedRow) * TemplateRuntimeSheetCellUv;
        return {left, top, left + TemplateRuntimeSheetCellUv, top + TemplateRuntimeSheetCellUv};
    }

    namespace TemplateKey
    {
        inline constexpr int Return = 0x0D;
        inline constexpr int Shift = 0x10;
        inline constexpr int Escape = 0x1B;
        inline constexpr int Space = 0x20;
        inline constexpr int Left = 0x25;
        inline constexpr int Up = 0x26;
        inline constexpr int Right = 0x27;
        inline constexpr int Down = 0x28;
        inline constexpr int F1 = 0x70;
        inline constexpr int F5 = 0x74;
        inline constexpr int F9 = 0x78;
    } // namespace TemplateKey

    enum class BuiltinStateRuleKind : uint8_t
    {
        DeadAIStillInCombat = 0,
        IdleAIHasTarget = 1,
        DeadEntityHasDynamicRigidBody = 2,
        DeadAIStillPatrolling = 3,
        DeadAIStillPatrollingOrAlert = 4,
        DeadAIStillHasTarget = 5,
        DeadDynamicBodyHighSpeed = 6,
        MaxHealthNonPositive = 7,
        HealthNegative = 8,
        VisualScriptEntityHealthBounds = 9,
    };

    /// Host-owned, game thread only (including the main-thread render callback).
    /// Intended for small starter scenes. Loading allocates staging and session storage.
    /// Strings are borrowed for the call. Handles are scoped to this context and session.
    /// Close each session before detaching its world or unloading the module.
    class ITemplateSceneService
    {
      public:
        virtual ~ITemplateSceneService() = default;

        virtual TemplateSceneSessionId OpenSession(std::string_view moduleName) = 0;
        /// Try project-relative UTF-8 scenes in order. An open session becomes active on success.
        virtual bool LoadSceneFromCandidates(TemplateSceneSessionId session, const char* const* relativePaths,
                                             std::size_t candidateCount) = 0;
        virtual void CloseSession(TemplateSceneSessionId session) = 0;
        virtual bool IsSessionActive(TemplateSceneSessionId session) const = 0;
        virtual std::size_t GetOwnedEntityCount(TemplateSceneSessionId session) const = 0;

        virtual TemplateEntityId FindEntity(TemplateSceneSessionId session, std::string_view name) const = 0;
        virtual bool HasTransform(TemplateSceneSessionId session, TemplateEntityId entity) const = 0;
        virtual bool HasCamera(TemplateSceneSessionId session, TemplateEntityId entity) const = 0;
        virtual bool HasMeshRenderer(TemplateSceneSessionId session, TemplateEntityId entity) const = 0;
        virtual bool HasLight(TemplateSceneSessionId session, TemplateEntityId entity) const = 0;
        virtual bool GetTransform(TemplateSceneSessionId session, TemplateEntityId entity,
                                  TemplateTransform& outTransform) const = 0;
        virtual bool SetTransform(TemplateSceneSessionId session, TemplateEntityId entity,
                                  const TemplateTransform& transform) = 0;

        virtual TemplateEntityId CreateHudSprite(TemplateSceneSessionId session, std::string_view name,
                                                 std::string_view textureAsset, const TemplateSpriteUvRect& uv,
                                                 const TemplateColorRgba& tint) = 0;
        virtual bool PlaceHudSprite(TemplateSceneSessionId session, TemplateEntityId cameraEntity,
                                    TemplateEntityId spriteEntity, float offsetRight, float offsetUp, float distance,
                                    float width, float height) = 0;
        virtual void ResizeViewport(TemplateSceneSessionId session, int width, int height) = 0;
        virtual void RenderSession(TemplateSceneSessionId session, TemplateEntityId cameraEntity) = 0;
        virtual bool IsKeyDown(int virtualKey) const = 0;

        virtual bool HasCharacterController(TemplateSceneSessionId session, TemplateEntityId entity) const = 0;
        virtual bool GetCharacterMoveSpeed(TemplateSceneSessionId session, TemplateEntityId entity,
                                           float& outMoveSpeed) const = 0;
        virtual bool SetEntityVisible(TemplateSceneSessionId session, TemplateEntityId entity, bool visible) = 0;
        virtual bool SetEntityEmissive(TemplateSceneSessionId session, TemplateEntityId entity, float emissive) = 0;
        virtual bool SetSpriteUvRect(TemplateSceneSessionId session, TemplateEntityId spriteEntity,
                                     const TemplateSpriteUvRect& uv) = 0;
        virtual bool SetSpriteColor(TemplateSceneSessionId session, TemplateEntityId spriteEntity,
                                    const TemplateColorRgba& tint) = 0;
        virtual bool SetSpriteMetrics(TemplateSceneSessionId session, TemplateEntityId spriteEntity, int textureWidth,
                                      int textureHeight, float pixelsPerUnit, int sortingLayer) = 0;
        /// Borrowed until the session closes or its world is detached. Empty for inactive sessions.
        virtual std::string_view GetProjectRootUtf8(TemplateSceneSessionId session) const = 0;

        virtual bool WasKeyPressed(int virtualKey) const = 0;
        virtual bool IsMouseButtonDown(int button) const = 0;
        virtual bool WasMouseButtonPressed(int button) const = 0;
        virtual void GetMouseDelta(int& outDx, int& outDy) const = 0;
        virtual void SetMouseCaptured(bool captured) = 0;
        // Preserve the shared v15-v16 declaration layout across module migrations.
        // clang-format off
        virtual bool IsMouseCaptured() const = 0;

        virtual TemplateSceneSessionId OpenLiveWorldSession(std::string_view moduleName) = 0;
        virtual TemplateEntityId CreateMeshProp(TemplateSceneSessionId session, std::string_view name,
                                                std::string_view meshAssetPath,
                                                const TemplateTransform& transform) = 0;
        virtual bool SetMeshPropAsset(TemplateSceneSessionId session, TemplateEntityId entity,
                                      std::string_view meshAssetPath) = 0;
        virtual bool SetEntityColorTint(TemplateSceneSessionId session, TemplateEntityId entity,
                                        const TemplateColorRgba& tint) = 0;
        virtual TemplateEntityId CreateMainCamera(TemplateSceneSessionId session, std::string_view name,
                                                  const TemplateTransform& transform, float fovDegrees,
                                                  float nearPlane, float farPlane) = 0;
        virtual bool DestroyOwnedEntity(TemplateSceneSessionId session, TemplateEntityId entity) = 0;
        virtual bool AddBuiltinStateRule(std::string_view ruleName, std::string_view category, uint8_t severity,
                                         BuiltinStateRuleKind kind) = 0;
        virtual bool SetTimeOfDay(float hour) = 0;
        virtual bool ConfigureSaveSystem(std::string_view saveDirectory, int maxAutoSaves) = 0;
        virtual void StopReplayPlayback() = 0;
        virtual bool LoadLocalizationLanguage(std::string_view languageCode, std::string_view relativeFilePath) = 0;

        virtual float GetTimeOfDay() const = 0;
        virtual bool SetTimeOfDayScale(float timeScale, bool paused) = 0;
        virtual std::string_view GetCurrentWeatherName() const = 0;
        virtual bool LoadSoundCue(std::string_view soundName, std::string_view filePathUtf8) = 0;
        virtual void UnloadSoundCue(std::string_view soundName) = 0;
        virtual bool PlaySoundEffect(std::string_view soundName, float volume, float pitch) = 0;
        virtual bool RegisterStreamingArea(uint32_t areaId, std::string_view areaName, const float boundsMin[3],
                                           const float boundsMax[3], int priority, const char* const* meshPaths,
                                           std::size_t meshCount, const char* const* texturePaths,
                                           std::size_t textureCount, const char* const* audioPaths,
                                           std::size_t audioCount) = 0;
        virtual void UnregisterStreamingArea(uint32_t areaId) = 0;
        virtual void UpdateStreamingFocus(float x, float y, float z, float deltaTime) = 0;
        virtual void SetOriginRebasing(bool enabled, float thresholdMeters) = 0;
        // clang-format on
    };
} // namespace Spark
