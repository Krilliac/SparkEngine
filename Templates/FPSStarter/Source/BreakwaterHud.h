/**
 * @file BreakwaterHud.h
 * @brief Camera-space range instruments shared by the standalone SDK and ImGui hosts.
 */
#pragma once

#include <Spark/ITemplateSceneService.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace Breakwater
{
    /// All dimensions are in a 720-high design space. Maintain a usable minimum width in portrait.
    struct HudFrame
    {
        static constexpr float kMargin = 20.0f;
        static constexpr float kCardWidth = 224.0f;
        static constexpr float kCardHeight = 48.0f;
        static constexpr float kSlotWidth = 200.0f;
        static constexpr float kSlotHeight = 8.0f;
        static constexpr float kDesignHeight = 720.0f;
        static constexpr float kMinimumWidth = 360.0f;

        float width = 1280.0f;
        float height = kDesignHeight;

        void Resize(float w, float h)
        {
            if (w > 0.0f && h > 0.0f)
            {
                const float scale = std::min(w / kMinimumWidth, h / kDesignHeight);
                width = w / scale;
                height = h / scale;
            }
        }

        float AmmoLeft() const { return width - kMargin - kCardWidth; }
        float AmmoTop() const { return height - kMargin - kCardHeight; }
    };

    class RangeHud
    {
      public:
        static constexpr const char* kAtlas = "Assets/Textures/Breakwater/range_hud.png";
        static constexpr uint32_t kCapacity = 8;

        void Resize(float w, float h) { m_frame.Resize(w, h); }

        float Aspect() const { return m_frame.width / m_frame.height; }

        // The tour borrows the lens. The HUD must not appear as scenery at the old eye position.
        void SetTouring(Spark::ITemplateSceneService& scene, Spark::TemplateSceneSessionId session, bool touring) const
        {
            for (const auto id : {m_crosshair, m_ammo, m_target, m_weapon, m_reload, m_health, m_rounds})
            {
                if (id != Spark::InvalidTemplateEntity)
                {
                    scene.SetEntityVisible(session, id, !touring);
                }
            }
        }

        // Copy semantic colors during the host's ImGui pass. Gameplay updates never touch ImGui.
        void SetAccents(Spark::TemplateColorRgba ammo, Spark::TemplateColorRgba target,
                        Spark::TemplateColorRgba loading)
        {
            m_ammoTint = ammo;
            m_targetTint = target;
            m_loadingTint = loading;
        }

        void Create(Spark::ITemplateSceneService& scene, Spark::TemplateSceneSessionId session, bool haveAtlas)
        {
            m_atlas = haveAtlas;
            constexpr auto sheet = "Assets/fps_starter_runtime_sheet.png";
            constexpr Spark::TemplateColorRgba icon{1, 1, 1, 0.95f};
            m_crosshair =
                scene.CreateHudSprite(session, "FPS HUD Crosshair", sheet, Spark::MakeTemplateSheetCell(2, 0), icon);
            m_weapon =
                scene.CreateHudSprite(session, "FPS HUD Weapon", sheet, Spark::MakeTemplateSheetCell(0, 0), icon);
            m_reload =
                scene.CreateHudSprite(session, "FPS HUD Reload", sheet, Spark::MakeTemplateSheetCell(1, 1), icon);
            constexpr int side = static_cast<int>(Spark::TemplateRuntimeSheetSize);
            scene.SetSpriteMetrics(session, m_reload, side, side, Spark::TemplateRuntimeSheetCellSize, 103);

            // One atlas texel pair per design unit. The renderer already multiplies scale by the
            // sampled rectangle in pixels / pixelsPerUnit. Only untextured fallback quads use unit UVs.
            const auto instrument = [&](const char* name, bool fill)
            {
                const auto id = scene.CreateHudSprite(session, name, m_atlas ? kAtlas : "", kFull,
                                                      m_atlas || fill ? kWhite : kBacking);
                const int size = m_atlas ? 1024 : 1;
                scene.SetSpriteMetrics(session, id, size, size, m_atlas ? 2.0f : 1.0f, fill ? 102 : 101);
                return id;
            };
            m_ammo = instrument("FPS HUD Ammo Background", false);
            m_rounds = instrument("FPS HUD Ammo Fill", true);
            m_target = instrument("FPS HUD Target Background", false);
            m_health = instrument("FPS HUD Target Fill", true);
        }

        void Update(Spark::ITemplateSceneService& scene, Spark::TemplateSceneSessionId session,
                    Spark::TemplateEntityId camera, uint32_t magazine, uint32_t reserve, float health, bool reloading,
                    bool equipped = false, bool alive = true) const
        {
            if (m_crosshair == Spark::InvalidTemplateEntity)
            {
                return;
            }
            // Arena.sparkscene uses a vertical 68-degree lens. PlaceHudSprite takes camera-space
            // offsets and world scale at a depth, so use the same projection for tracks and fills.
            // WorldBasicRenderer uses read-only depth and explicit sprite layers for blending.
            // The arena near plane is at 0.10 m. Even at full recoil the slide stays beyond 0.12 m.
            const float depth = equipped ? 0.108f : 0.24f;
            const float unit = 2.0f * depth * std::tan(34.0f * std::numbers::pi_v<float> / 180.0f) / m_frame.height;
            const auto place = [&](Spark::TemplateEntityId id, float cx, float cy, float sx, float sy)
            {
                scene.PlaceHudSprite(session, camera, id, (cx - m_frame.width * 0.5f) * unit,
                                     (m_frame.height * 0.5f - cy) * unit, depth, sx * unit, sy * unit);
            };
            constexpr float left = HudFrame::kMargin, top = HudFrame::kMargin;
            const float ammoX = m_frame.AmmoLeft(), ammoY = m_frame.AmmoTop();
            place(m_crosshair, m_frame.width * 0.5f, m_frame.height * 0.5f, 72, 72);
            scene.SetEntityVisible(session, m_weapon, alive && !equipped);
            place(m_weapon, ammoX + HudFrame::kCardWidth * 0.5f, ammoY - 132.0f, 180, 180);
            scene.SetEntityVisible(session, m_reload, reloading);
            place(m_reload, ammoX + 21.0f, ammoY + 17.0f, 56, 56);

            scene.SetSpriteColor(session, m_rounds, reloading ? m_loadingTint : m_ammoTint);
            scene.SetSpriteColor(session, m_health, m_targetTint);

            const auto gauge = [&](Spark::TemplateEntityId card, Spark::TemplateEntityId fill, float x, float y,
                                   Spark::TemplateSpriteUvRect label, float maskY, float ratio)
            {
                using F = HudFrame;
                if (m_atlas)
                {
                    scene.SetSpriteUvRect(session, card, label);
                }
                place(card, x + F::kCardWidth * 0.5f, y + F::kCardHeight * 0.5f, m_atlas ? 1.0f : F::kCardWidth,
                      m_atlas ? 1.0f : F::kCardHeight);
                scene.SetEntityVisible(session, fill, ratio > 0.0f);
                if (ratio <= 0.0f)
                {
                    return;
                }
                const float span = F::kSlotWidth * ratio;
                if (m_atlas)
                {
                    scene.SetSpriteUvRect(session, fill, Rect(284, maskY, span, F::kSlotHeight));
                }
                // Cropping UVs shortens the physical quad. Translate by half its remaining
                // width so every shot removes a rightmost slot without moving the left edge.
                place(fill, x + 12.0f + span * 0.5f, y + 35.0f, m_atlas ? 1.0f : span, m_atlas ? 1.0f : F::kSlotHeight);
            };
            const uint32_t rounds = std::min(magazine, kCapacity);
            const auto ammoTile = reloading ? Tile(1, 5) : (rounds == 0 && reserve == 0) ? Tile(1, 6) : Tile(0, rounds);
            const float integrity = std::isfinite(health) ? std::clamp(health / 100.0f, 0.0f, 1.0f) : 0.0f;
            gauge(m_ammo, m_rounds, ammoX, ammoY, ammoTile, 460.0f, static_cast<float>(rounds) / kCapacity);
            gauge(m_target, m_health, left, top, Tile(1, static_cast<uint32_t>(std::lround(integrity * 4.0f))), 480.0f,
                  integrity);
        }

      private:
        // Native sprite colors for installed SDK builds that have no ImGui runtime block.
        static constexpr Spark::TemplateColorRgba kWhite{1, 1, 1, 1};
        static constexpr Spark::TemplateColorRgba kBacking{0.04f, 0.08f, 0.12f, 0.94f};
        static constexpr Spark::TemplateColorRgba kAmmo{0.22f, 0.91f, 1.0f, 1.0f};
        static constexpr Spark::TemplateColorRgba kTarget{1.0f, 0.53f, 0.16f, 1.0f};
        static constexpr Spark::TemplateSpriteUvRect kFull{0, 0, 1, 1};

        static constexpr Spark::TemplateSpriteUvRect Rect(float x, float y, float width, float height)
        {
            constexpr float side = 512;
            return {x / side, y / side, (x + width) / side, (y + height) / side};
        }

        static constexpr Spark::TemplateSpriteUvRect Tile(uint32_t column, uint32_t row)
        {
            return Rect(16.0f + 256.0f * static_cast<float>(column), 4.0f + 56.0f * static_cast<float>(row),
                        HudFrame::kCardWidth, HudFrame::kCardHeight);
        }

        Spark::TemplateColorRgba m_ammoTint = kAmmo;
        Spark::TemplateColorRgba m_targetTint = kTarget;
        Spark::TemplateColorRgba m_loadingTint{1.0f, 0.84f, 0.36f, 1.0f};
        HudFrame m_frame;
        bool m_atlas = false;
        Spark::TemplateEntityId m_crosshair = Spark::InvalidTemplateEntity;
        Spark::TemplateEntityId m_weapon = Spark::InvalidTemplateEntity;
        Spark::TemplateEntityId m_reload = Spark::InvalidTemplateEntity;
        Spark::TemplateEntityId m_ammo = Spark::InvalidTemplateEntity;
        Spark::TemplateEntityId m_rounds = Spark::InvalidTemplateEntity;
        Spark::TemplateEntityId m_target = Spark::InvalidTemplateEntity;
        Spark::TemplateEntityId m_health = Spark::InvalidTemplateEntity;
    };
} // namespace Breakwater
