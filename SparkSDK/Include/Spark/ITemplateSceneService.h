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
    };
} // namespace Spark
