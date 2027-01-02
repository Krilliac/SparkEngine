/**
 * @file HUDSystem.cpp
 * @brief Implementation of the FPS Tactical HUD system & SparkUI runtime overlay
 * @author Spark Engine Team
 * @date 2025
 */

#include "HUDSystem.h"
#include "Core/FPSLog.h"
#include <Spark/AngleUtils.h>
#include "ClassSystem.h"
#include "Game.h"
#include "GameMechanics.h"
#include "GameMode.h"
#include "LootSystem.h"
#include "Player.h"
#include "ProgressionSystem.h"
#include "WaveSpawner.h"
#include "Projectiles/WeaponStats.h"

#ifdef SPARK_HAS_IMGUI
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace DirectX;

namespace Spark
{

    HUDSystem::HUDSystem() = default;

    bool HUDSystem::Initialize()
    {
        FPS_LOG_INFO("Initializing HUDSystem");
        m_damageIndicators.reserve(MAX_DAMAGE_INDICATORS);
        m_objectives.reserve(16);
        m_minimapBlips.reserve(64);
        m_hitMarkerTimer = 0.0f;
        m_damageFlashTimer = 0.0f;
        m_damageFlashIntensity = 0.0f;
        m_comboCount = 0;
        m_bestCombo = 0;
        m_comboTimer = 0.0f;
        return true;
    }

    void HUDSystem::Update(float deltaTime)
    {
        if (!std::isfinite(deltaTime) || deltaTime < 0.0f)
        {
            return;
        }

        UpdateDamageIndicators(deltaTime);
        UpdateKillFeed(deltaTime);
        UpdateLowHealthEffects(deltaTime);

        if (m_hitMarkerTimer > 0.0f)
        {
            m_hitMarkerTimer = std::max(0.0f, m_hitMarkerTimer - deltaTime);
        }

        if (m_damageFlashTimer > 0.0f)
        {
            m_damageFlashTimer = std::max(0.0f, m_damageFlashTimer - deltaTime);
        }

        if (m_comboTimer > 0.0f)
        {
            m_comboTimer = std::max(0.0f, m_comboTimer - deltaTime);
            if (m_comboTimer <= 0.0f)
            {
                m_comboCount = 0;
            }
        }

        if (m_weaponSwitchTimer > 0.0f)
        {
            m_weaponSwitchTimer = std::max(0.0f, m_weaponSwitchTimer - deltaTime);
        }

        if (m_classChangeTimer > 0.0f)
        {
            m_classChangeTimer = std::max(0.0f, m_classChangeTimer - deltaTime);
        }

        if (m_abilityNotifTimer > 0.0f)
        {
            m_abilityNotifTimer = std::max(0.0f, m_abilityNotifTimer - deltaTime);
        }

        if (m_player)
        {
            m_currentClass = m_player->GetClass();
        }
    }

    // === Damage Indicators ===

    void HUDSystem::AddDamageIndicator(float angle, float intensity, float duration)
    {
        if (m_damageIndicators.size() >= MAX_DAMAGE_INDICATORS)
        {
            m_damageIndicators.erase(m_damageIndicators.begin());
        }
        m_damageIndicators.emplace_back(angle, std::clamp(intensity, 0.0f, 1.0f), duration);
    }

    void HUDSystem::AddDamageFromWorldPos(const DirectX::XMFLOAT3& damageSource, const DirectX::XMFLOAT3& playerPos,
                                          const DirectX::XMFLOAT3& playerForward, float intensity)
    {
        const float dx = damageSource.x - playerPos.x;
        const float dz = damageSource.z - playerPos.z;
        const float angle = Spark::AngleUtils::AngleDelta(atan2f(playerForward.x, playerForward.z), atan2f(dx, dz));
        AddDamageIndicator(angle, intensity);
    }

    void HUDSystem::UpdateDamageIndicators(float dt)
    {
        auto it = m_damageIndicators.begin();
        while (it != m_damageIndicators.end())
        {
            it->timeRemaining -= dt;
            if (it->timeRemaining <= 0.0f)
            {
                it = m_damageIndicators.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    // === Kill Feed ===

    void HUDSystem::AddKillFeedEntry(const std::string& killer, const std::string& victim, const std::string& weapon,
                                     bool headshot)
    {
        m_killFeed.emplace_front(killer, victim, weapon, headshot);
        while (m_killFeed.size() > MAX_KILL_FEED)
        {
            m_killFeed.pop_back();
        }
    }

    void HUDSystem::UpdateKillFeed(float dt)
    {
        auto it = m_killFeed.begin();
        while (it != m_killFeed.end())
        {
            it->timeRemaining -= dt;
            if (it->timeRemaining <= 0.0f)
            {
                it = m_killFeed.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    // === Objectives ===

    void HUDSystem::AddObjective(const std::string& label, const DirectX::XMFLOAT3& position, int priority)
    {
        ObjectiveMarker marker;
        marker.label = label;
        marker.worldPosition = position;
        marker.priority = priority;
        marker.isActive = true;
        m_objectives.push_back(marker);
    }

    void HUDSystem::RemoveObjective(const std::string& label)
    {
        m_objectives.erase(std::remove_if(m_objectives.begin(), m_objectives.end(),
                                          [&label](const ObjectiveMarker& m) { return m.label == label; }),
                           m_objectives.end());
    }

    void HUDSystem::UpdateObjectivePosition(const std::string& label, const DirectX::XMFLOAT3& position)
    {
        for (auto& obj : m_objectives)
        {
            if (obj.label == label)
            {
                obj.worldPosition = position;
                break;
            }
        }
    }

    // === Minimap ===

    void HUDSystem::ClearMinimapBlips()
    {
        m_minimapBlips.clear();
    }

    void HUDSystem::AddMinimapBlip(const DirectX::XMFLOAT3& pos, MinimapBlipType type, bool pulsing)
    {
        MinimapBlip blip;
        blip.worldPosition = pos;
        blip.type = type;
        blip.isPulsing = pulsing;
        m_minimapBlips.push_back(blip);
    }

    // === Interaction Prompt ===

    void HUDSystem::SetInteractionPrompt(const std::string& action, const std::string& object, const std::string& key)
    {
        m_interactionPrompt.actionText = action;
        m_interactionPrompt.objectName = object;
        m_interactionPrompt.keyHint = key;
        m_interactionPrompt.isVisible = true;
    }

    void HUDSystem::ClearInteractionPrompt()
    {
        m_interactionPrompt.isVisible = false;
    }

    // === Scoreboard ===

    void HUDSystem::SetScoreboard(const std::vector<ScoreboardEntry>& entries)
    {
        m_scoreboard = entries;
    }

    // === Crosshair ===

    void HUDSystem::SetCrosshairSpread(float spread)
    {
        m_config.crosshairSpread = std::max(0.0f, spread);
    }

    // === Hit Marker ===

    void HUDSystem::ShowHitMarker(bool headshot)
    {
        // Keep an active Kill marker from being downgraded by a simultaneous pellet body hit
        if (m_hitMarkerTimer > 0.0f && m_hitMarkerTier == HitMarkerTier::Kill)
        {
            if (headshot)
            {
                m_hitMarkerHeadshot = true;
            }
            return;
        }
        m_hitMarkerHeadshot = headshot;
        m_hitMarkerTier = headshot ? HitMarkerTier::Critical : HitMarkerTier::Body;
        m_hitMarkerMaxDuration = headshot ? HIT_MARKER_CRIT_DURATION : HIT_MARKER_BODY_DURATION;
        m_hitMarkerTimer = m_hitMarkerMaxDuration;
    }

    void HUDSystem::ShowKillHitMarker(bool headshot)
    {
        m_hitMarkerHeadshot = headshot;
        m_hitMarkerTier = HitMarkerTier::Kill;
        m_hitMarkerMaxDuration = HIT_MARKER_KILL_DURATION;
        m_hitMarkerTimer = m_hitMarkerMaxDuration;
    }

    float HUDSystem::GetHitMarkerAlpha() const
    {
        if (m_hitMarkerTimer <= 0.0f || m_hitMarkerMaxDuration <= 0.0f)
        {
            return 0.0f;
        }
        return std::clamp(m_hitMarkerTimer / m_hitMarkerMaxDuration, 0.0f, 1.0f);
    }

    // === Damage Flash & Multi-Kill Combo ===

    void HUDSystem::TriggerDamageFlash(float intensity)
    {
        if (!std::isfinite(intensity) || intensity <= 0.0f)
        {
            return;
        }
        m_damageFlashIntensity =
            std::clamp(std::max(m_damageFlashIntensity * GetDamageFlashAlpha(), intensity), 0.15f, 1.0f);
        m_damageFlashTimer = DAMAGE_FLASH_DURATION;
    }

    float HUDSystem::GetDamageFlashAlpha() const
    {
        if (m_damageFlashTimer <= 0.0f)
        {
            return 0.0f;
        }
        return std::clamp((m_damageFlashTimer / DAMAGE_FLASH_DURATION) * m_damageFlashIntensity, 0.0f, 1.0f);
    }

    void HUDSystem::RegisterComboKill(bool headshot)
    {
        (void)headshot;
        ++m_comboCount;
        m_bestCombo = std::max(m_bestCombo, m_comboCount);
        m_comboTimer = COMBO_WINDOW_SECONDS;
    }

    // === Low Health Effects ===

    void HUDSystem::UpdateLowHealthEffects(float dt)
    {
        if (!m_player || m_player->GetMaxHealth() <= 0.0f)
        {
            m_lowHealthVignette = 0.0f;
            return;
        }

        const float healthPct = m_player->GetHealth() / m_player->GetMaxHealth();
        if (healthPct < 0.3f && m_player->IsAlive())
        {
            m_lowHealthVignette = 1.0f - (healthPct / 0.3f);
            m_lowHealthPulseTimer += dt * 3.0f;
            if (m_lowHealthPulseTimer > 6.2832f)
            {
                m_lowHealthPulseTimer -= 6.2832f;
            }
            m_lowHealthVignette *= (0.7f + 0.3f * sinf(m_lowHealthPulseTimer));
        }
        else
        {
            m_lowHealthVignette = 0.0f;
            m_lowHealthPulseTimer = 0.0f;
        }
    }

    // === Weapon Switch ===

    void HUDSystem::ShowWeaponSwitch(const std::string& weaponName, int slotIndex)
    {
        m_weaponSwitchName = weaponName;
        m_weaponSwitchSlot = slotIndex;
        m_weaponSwitchTimer = WEAPON_SWITCH_DURATION;
    }

    float HUDSystem::GetWeaponSwitchAlpha() const
    {
        if (m_weaponSwitchTimer <= 0.0f)
        {
            return 0.0f;
        }
        if (m_weaponSwitchTimer > WEAPON_SWITCH_DURATION - 0.3f)
        {
            return (WEAPON_SWITCH_DURATION - m_weaponSwitchTimer) / 0.3f;
        }
        if (m_weaponSwitchTimer < 0.5f)
        {
            return m_weaponSwitchTimer / 0.5f;
        }
        return 1.0f;
    }

    // === Class System HUD ===

    void HUDSystem::ShowClassChange(const std::string& className, SparkEditor::PlayerClass classType)
    {
        m_classChangeName = className;
        m_currentClass = classType;
        m_classChangeTimer = CLASS_CHANGE_DURATION;
    }

    float HUDSystem::GetClassChangeAlpha() const
    {
        if (m_classChangeTimer <= 0.0f)
        {
            return 0.0f;
        }
        if (m_classChangeTimer > CLASS_CHANGE_DURATION - 0.5f)
        {
            return (CLASS_CHANGE_DURATION - m_classChangeTimer) / 0.5f;
        }
        if (m_classChangeTimer < 0.8f)
        {
            return m_classChangeTimer / 0.8f;
        }
        return 1.0f;
    }

    void HUDSystem::ShowAbilityActivation(const std::string& abilityName, bool isPrimary)
    {
        m_abilityNotifText = (isPrimary ? "[F] " : "[G] ") + abilityName;
        m_abilityNotifTimer = ABILITY_NOTIF_DURATION;
    }

#ifdef SPARK_HAS_IMGUI
    namespace
    {
        inline ImU32 PackCol(int r, int g, int b, int a = 255)
        {
            return IM_COL32(std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(b, 0, 255), std::clamp(a, 0, 255));
        }

        inline ImU32 ModAlpha(ImU32 col, float alphaScale)
        {
            ImVec4 v = ImGui::ColorConvertU32ToFloat4(col);
            v.w = std::clamp(v.w * alphaScale, 0.0f, 1.0f);
            return ImGui::ColorConvertFloat4ToU32(v);
        }

        inline float ResolveHudScale()
        {
            if (const auto* block = Spark::Ui::Sdk::Runtime(); block != nullptr && block->scale > 0.0f)
            {
                return block->scale;
            }
            const ImGuiStyle& style = ImGui::GetStyle();
            return std::max(0.5f, style.FontScaleMain * style.FontScaleDpi);
        }

        inline void DrawShadowText(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, ImU32 col, const char* text,
                                   float shadowOffset)
        {
            if (!dl || !font || !text || !*text)
                return;
            const ImU32 shadowCol = ModAlpha(PackCol(6, 8, 12, 220), ImGui::ColorConvertU32ToFloat4(col).w);
            dl->AddText(font, size, ImVec2(pos.x + shadowOffset, pos.y + shadowOffset), shadowCol, text);
            dl->AddText(font, size, pos, col, text);
        }

        inline void DrawShadowTextCentered(ImDrawList* dl, ImFont* font, float size, ImVec2 center, ImU32 col,
                                           const char* text, float shadowOffset)
        {
            if (!dl || !font || !text || !*text)
                return;
            const ImVec2 sz = font->CalcTextSizeA(size, 1.0e9f, 0.0f, text);
            DrawShadowText(dl, font, size, ImVec2(center.x - sz.x * 0.5f, center.y - sz.y * 0.5f), col, text,
                           shadowOffset);
        }

        inline void DrawMeterBar(ImDrawList* dl, ImVec2 minPt, ImVec2 maxPt, float ratio, ImU32 fillCol, ImU32 trackCol,
                                 ImU32 borderCol, float rounding)
        {
            dl->AddRectFilled(minPt, maxPt, trackCol, rounding);
            const float clamped = std::clamp(ratio, 0.0f, 1.0f);
            if (clamped > 0.005f)
            {
                const float fillW = (maxPt.x - minPt.x) * clamped;
                dl->AddRectFilled(minPt, ImVec2(minPt.x + fillW, maxPt.y), fillCol, rounding);
            }
            dl->AddRect(minPt, maxPt, borderCol, rounding);
        }

        const char* CompassCardinal(int deg)
        {
            const int wrapped = ((deg % 360) + 360) % 360;
            if (wrapped >= 338 || wrapped < 23)
                return "N";
            if (wrapped < 68)
                return "NE";
            if (wrapped < 113)
                return "E";
            if (wrapped < 158)
                return "SE";
            if (wrapped < 203)
                return "S";
            if (wrapped < 248)
                return "SW";
            if (wrapped < 293)
                return "W";
            return "NW";
        }
    } // namespace
#endif // SPARK_HAS_IMGUI

    void HUDSystem::RenderImGui(Game* game, const WaveSpawner* waveSpawner, const GameMode* gameMode,
                                const ProgressionSystem* progression, const LootSystem* lootSystem,
                                const RespawnSystem* respawnSystem, const ClassSystem* classSystem, bool isPaused)
    {
#ifdef SPARK_HAS_IMGUI
        if (!m_player || ImGui::GetCurrentContext() == nullptr)
            return;

        using Spark::Ui::Sdk::Color;
        using Spark::Ui::Sdk::HudFont;
        using Spark::Ui::Sdk::HudFontBold;
        using Spark::Ui::Sdk::UiRole;

        const ImGuiViewport* vp = ImGui::GetMainViewport();
        if (!vp || vp->Size.x < 160.0f || vp->Size.y < 120.0f)
            return;

        const auto* runtimeBlock = Spark::Ui::Sdk::Runtime();
        const bool highContrast = (runtimeBlock != nullptr && runtimeBlock->highContrast != 0);
        const bool reduceMotion = (runtimeBlock != nullptr && runtimeBlock->reduceMotion != 0);
        const float scale = ResolveHudScale();
        const auto px = [scale](float logical) { return logical * scale; };
        const float opacity = std::clamp(m_config.globalOpacity, 0.1f, 1.0f);

        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        if (!dl)
            return;

        ImFont* fontBody = HudFont();
        ImFont* fontBold = HudFontBold();
        if (!fontBody)
            fontBody = ImGui::GetFont();
        if (!fontBold)
            fontBold = fontBody;

        // Runtime theme palette tokens with high-contrast fallbacks
        const ImU32 colText = ModAlpha(Color(UiRole::Text, PackCol(242, 245, 250, 255)), opacity);
        const ImU32 colMuted = ModAlpha(Color(UiRole::TextSecondary, PackCol(172, 182, 196, 235)), opacity);
        const ImU32 colAccent = ModAlpha(Color(UiRole::Accent, PackCol(255, 146, 56, 255)), opacity);
        const ImU32 colSuccess = ModAlpha(Color(UiRole::Success, Spark::Ui::Sdk::kFallbackSuccess), opacity);
        const ImU32 colWarning = ModAlpha(Color(UiRole::Warning, Spark::Ui::Sdk::kFallbackWarning), opacity);
        const ImU32 colError = ModAlpha(Color(UiRole::Error, Spark::Ui::Sdk::kFallbackError), opacity);
        const ImU32 colInfo = ModAlpha(Color(UiRole::Info, PackCol(92, 214, 255, 255)), opacity);
        const ImU32 colPanel =
            ModAlpha(Color(UiRole::SurfaceOverlay, PackCol(12, 16, 24, 224)), (highContrast ? 0.98f : 0.84f) * opacity);
        const ImU32 colTrack = ModAlpha(PackCol(18, 24, 34, 210), opacity);
        const ImU32 colBorder = ModAlpha(highContrast ? colText : colAccent, highContrast ? 0.85f : 0.42f);
        const float shadowOff = px(1.0f);
        const float cardRound = px(6.0f);
        const float margin = px(18.0f);

        const ImVec2 screenMin = vp->Pos;
        const ImVec2 screenSize = vp->Size;
        const ImVec2 screenMax(screenMin.x + screenSize.x, screenMin.y + screenSize.y);
        const ImVec2 center(screenMin.x + screenSize.x * 0.5f, screenMin.y + screenSize.y * 0.5f);

        // =====================================================================
        // 1. PERIMETER DAMAGE FLASH & LOW-HEALTH EDGE VIGNETTE (outer 5% only)
        // =====================================================================
        const float flashAlpha = GetDamageFlashAlpha();
        const float lowHpAlpha = reduceMotion ? (m_lowHealthVignette > 0.0f ? 0.35f : 0.0f) : m_lowHealthVignette;
        const float edgeUrgency = std::clamp(std::max(flashAlpha * 0.65f, lowHpAlpha * 0.48f), 0.0f, 0.72f);
        if (edgeUrgency > 0.01f)
        {
            const ImU32 edgeOuter = ModAlpha(PackCol(220, 36, 36, 220), edgeUrgency * opacity);
            const ImU32 edgeInner = PackCol(220, 36, 36, 0);
            const float bandX = screenSize.x * 0.055f;
            const float bandY = screenSize.y * 0.065f;
            dl->AddRectFilledMultiColor(screenMin, ImVec2(screenMax.x, screenMin.y + bandY), edgeOuter, edgeOuter,
                                        edgeInner, edgeInner);
            dl->AddRectFilledMultiColor(ImVec2(screenMin.x, screenMax.y - bandY), screenMax, edgeInner, edgeInner,
                                        edgeOuter, edgeOuter);
            dl->AddRectFilledMultiColor(screenMin, ImVec2(screenMin.x + bandX, screenMax.y), edgeOuter, edgeInner,
                                        edgeInner, edgeOuter);
            dl->AddRectFilledMultiColor(ImVec2(screenMax.x - bandX, screenMin.y), screenMax, edgeInner, edgeOuter,
                                        edgeOuter, edgeInner);
        }

        // =====================================================================
        // 2. CENTER DYNAMIC RETICLE, 3-TIER HITMARKERS & DIRECTIONAL ARCS
        // =====================================================================
        if (m_config.showCrosshair && m_player->IsAlive() && !isPaused)
        {
            const float spreadPx = px(m_config.crosshairGap + m_config.crosshairSpread * 18.0f);
            const float armLen = px(m_config.crosshairSize * 0.75f);
            const float thickness = px(highContrast ? 2.5f : m_config.crosshairThickness);
            const float outlineThick = thickness + px(1.5f);
            const ImU32 outlineCol = ModAlpha(PackCol(8, 10, 14, 210), opacity);
            const ImU32 reticleCol = m_player->IsReloading() ? ModAlpha(colWarning, 0.75f) : ModAlpha(colText, 0.92f);

            const auto drawTick = [&](ImVec2 a, ImVec2 b)
            {
                dl->AddLine(a, b, outlineCol, outlineThick);
                dl->AddLine(a, b, reticleCol, thickness);
            };
            if (m_config.crosshairStyle != CrosshairStyle::Dot)
            {
                drawTick(ImVec2(center.x - spreadPx - armLen, center.y), ImVec2(center.x - spreadPx, center.y));
                drawTick(ImVec2(center.x + spreadPx, center.y), ImVec2(center.x + spreadPx + armLen, center.y));
                drawTick(ImVec2(center.x, center.y - spreadPx - armLen), ImVec2(center.x, center.y - spreadPx));
                drawTick(ImVec2(center.x, center.y + spreadPx), ImVec2(center.x, center.y + spreadPx + armLen));
            }
            dl->AddCircleFilled(center, px(1.8f), reticleCol);

            // 3-Tier 45-degree Hit-Confirm X-Markers (Body / Critical / Kill)
            const float hitAlpha = GetHitMarkerAlpha();
            if (hitAlpha > 0.01f)
            {
                const bool isKill = (m_hitMarkerTier == HitMarkerTier::Kill);
                const bool isCrit = m_hitMarkerHeadshot || (m_hitMarkerTier == HitMarkerTier::Critical);
                const float scaleMul = isKill ? 1.35f : (isCrit ? 1.15f : 1.0f);
                const float popExpand = (1.0f - hitAlpha) * px(3.5f);
                const float inner = px(5.0f) * scaleMul + popExpand;
                const float outer = px(12.5f) * scaleMul + popExpand;
                const float hitThick = px(isKill ? 2.8f : (isCrit ? 2.4f : 2.0f));
                const ImU32 hitBaseCol = isKill ? colError : (isCrit ? colWarning : colText);
                const ImU32 hitCol = ModAlpha(hitBaseCol, hitAlpha);
                const ImU32 hitShadow = ModAlpha(PackCol(8, 10, 14, 220), hitAlpha);

                const auto drawDiag = [&](float sx, float sy)
                {
                    const ImVec2 p0(center.x + sx * inner, center.y + sy * inner);
                    const ImVec2 p1(center.x + sx * outer, center.y + sy * outer);
                    dl->AddLine(p0, p1, hitShadow, hitThick + px(1.2f));
                    dl->AddLine(p0, p1, hitCol, hitThick);
                };
                drawDiag(-1.0f, -1.0f);
                drawDiag(1.0f, -1.0f);
                drawDiag(-1.0f, 1.0f);
                drawDiag(1.0f, 1.0f);

                if (isCrit)
                {
                    DrawShadowTextCentered(dl, fontBold, px(11.0f), ImVec2(center.x, center.y + outer + px(10.0f)),
                                           hitCol, isKill ? "CRIT ELIM" : "CRITICAL", shadowOff);
                }
            }
        }

        // Directional Damage Indicator Arcs around reticle
        if (m_config.showDamageIndicators && !m_damageIndicators.empty())
        {
            const float arcRadius = px(68.0f);
            for (const auto& ind : m_damageIndicators)
            {
                const float fade =
                    (ind.maxTime > 0.0f) ? std::clamp(ind.timeRemaining / ind.maxTime, 0.0f, 1.0f) : 0.0f;
                if (fade <= 0.01f)
                    continue;
                // ind.angle: 0 = ahead (up on screen = -PI/2), +PI/2 = right (0 rad on screen)
                const float screenAngle = ind.angle - 1.5707963f;
                const float halfSpan = 0.28f + 0.18f * ind.intensity;
                const ImU32 arcCol = ModAlpha(PackCol(245, 58, 52, 235), fade * (0.55f + 0.45f * ind.intensity));
                dl->PathClear();
                dl->PathArcTo(center, arcRadius, screenAngle - halfSpan, screenAngle + halfSpan, 14);
                dl->PathStroke(arcCol, 0, px(3.5f + 2.5f * ind.intensity));
            }
        }

        // =====================================================================
        // 3. TOP-CENTER TACTICAL COMPASS, WAVE OBJECTIVE & COMBO BANNER
        // =====================================================================
        {
            const float bannerW = std::min(px(460.0f), screenSize.x * 0.46f);
            const float bannerH = px(54.0f);
            const ImVec2 topMin(center.x - bannerW * 0.5f, screenMin.y + px(12.0f));
            const ImVec2 topMax(topMin.x + bannerW, topMin.y + bannerH);
            dl->AddRectFilled(topMin, topMax, colPanel, cardRound);
            dl->AddRect(topMin, topMax, colBorder, cardRound);

            // Top accent hairline
            dl->AddLine(ImVec2(topMin.x + px(8.0f), topMin.y + px(1.0f)),
                        ImVec2(topMax.x - px(8.0f), topMin.y + px(1.0f)), colAccent, px(2.0f));

            const XMFLOAT3 fwd = m_player->GetForwardDirection();
            const float yawRad = std::atan2(fwd.x, fwd.z);
            const int headingDeg = ((static_cast<int>(std::round(yawRad * 57.2957795f)) % 360) + 360) % 360;

            char compassLine[64];
            std::snprintf(compassLine, sizeof(compassLine), "%s  %03d DEG", CompassCardinal(headingDeg), headingDeg);
            DrawShadowText(dl, fontBold, px(12.0f), ImVec2(topMin.x + px(12.0f), topMin.y + px(8.0f)), colInfo,
                           compassLine, shadowOff);

            // Score & Level readout on right side of top banner
            int scoreVal = 0;
            int killsVal = 0;
            if (gameMode)
            {
                if (const auto* ps = gameMode->GetPlayerScore("Player1"))
                {
                    scoreVal = ps->totalScore;
                    killsVal = ps->kills;
                }
            }
            const int levelVal = progression ? progression->GetLevel() : 1;
            char scoreLine[80];
            std::snprintf(scoreLine, sizeof(scoreLine), "LVL %d  |  KILLS %d  |  SCORE %d", levelVal, killsVal,
                          scoreVal);
            const ImVec2 scoreSz = fontBold->CalcTextSizeA(px(12.0f), 1.0e9f, 0.0f, scoreLine);
            DrawShadowText(dl, fontBold, px(12.0f), ImVec2(topMax.x - scoreSz.x - px(12.0f), topMin.y + px(8.0f)),
                           colText, scoreLine, shadowOff);

            // Wave / Match objective status line + progress bar
            char waveLine[112];
            float waveRatio = 1.0f;
            ImU32 waveCol = colSuccess;
            if (waveSpawner && waveSpawner->GetState() != WaveState::Idle)
            {
                const int curWave = waveSpawner->GetCurrentWave();
                const int maxWave = std::max(1, waveSpawner->GetTotalWaves());
                if (waveSpawner->GetState() == WaveState::Countdown)
                {
                    std::snprintf(waveLine, sizeof(waveLine), "WAVE %d/%d INCOMING  •  %.1fs", curWave + 1, maxWave,
                                  waveSpawner->GetCountdownRemaining());
                    waveRatio = std::clamp(1.0f - waveSpawner->GetCountdownRemaining() / 8.0f, 0.0f, 1.0f);
                    waveCol = colWarning;
                }
                else if (waveSpawner->GetState() == WaveState::Completed)
                {
                    std::snprintf(waveLine, sizeof(waveLine), "VICTORY  •  ALL %d WAVES CLEARED", maxWave);
                    waveRatio = 1.0f;
                    waveCol = colSuccess;
                }
                else
                {
                    const size_t alive = game ? game->GetAliveEnemyCount() : 0u;
                    const int spawned = std::max(1, waveSpawner->GetEnemiesSpawnedThisWave());
                    const int killed = std::clamp(waveSpawner->GetEnemiesKilledThisWave(), 0, spawned);
                    waveRatio = static_cast<float>(killed) / static_cast<float>(spawned);
                    waveCol = waveSpawner->IsBossWave() ? colError : colAccent;
                    std::snprintf(waveLine, sizeof(waveLine), "%s %d/%d  •  %zu HOSTILES REMAINING",
                                  waveSpawner->IsBossWave() ? "BOSS WAVE" : "WAVE", curWave, maxWave, alive);
                }
            }
            else
            {
                const size_t alive = game ? game->GetAliveEnemyCount() : 0u;
                std::snprintf(waveLine, sizeof(waveLine), "ARENA PATROL  •  %zu HOSTILES  [F11: SURVIVAL]", alive);
                waveRatio = progression ? progression->GetLevelProgress() : 0.0f;
                waveCol = colInfo;
            }

            DrawShadowText(dl, fontBold, px(12.5f), ImVec2(topMin.x + px(12.0f), topMin.y + px(26.0f)), waveCol,
                           waveLine, shadowOff);
            DrawMeterBar(dl, ImVec2(topMin.x + px(12.0f), topMax.y - px(9.0f)),
                         ImVec2(topMax.x - px(12.0f), topMax.y - px(4.0f)), waveRatio, waveCol, colTrack,
                         ModAlpha(colBorder, 0.4f), px(2.0f));

            // Multi-kill Combo Pill directly beneath banner (still within top 12% perimeter)
            if (m_comboCount >= 2 && m_comboTimer > 0.0f)
            {
                const float comboFade = std::clamp(m_comboTimer / 1.0f, 0.0f, 1.0f);
                char comboBuf[64];
                std::snprintf(comboBuf, sizeof(comboBuf), "x%d COMBO STREAK  (%.1fs)", m_comboCount, m_comboTimer);
                const float pillW = px(188.0f);
                const float pillH = px(22.0f);
                const ImVec2 cMin(center.x - pillW * 0.5f, topMax.y + px(4.0f));
                const ImVec2 cMax(cMin.x + pillW, cMin.y + pillH);
                dl->AddRectFilled(cMin, cMax, ModAlpha(colPanel, comboFade), px(11.0f));
                dl->AddRect(cMin, cMax, ModAlpha(colWarning, comboFade), px(11.0f));
                DrawShadowTextCentered(dl, fontBold, px(11.5f), ImVec2(center.x, cMin.y + pillH * 0.5f),
                                       ModAlpha(colWarning, comboFade), comboBuf, shadowOff);
            }
        }

        // =====================================================================
        // 4. TOP-RIGHT ROTATING TACTICAL RADAR MINIMAP & KILL FEED
        // =====================================================================
        float rightColumnTopY = screenMin.y + px(12.0f);
        if (m_config.showMinimap)
        {
            const float radarSize = px(124.0f);
            const ImVec2 radarMin(screenMax.x - margin - radarSize, rightColumnTopY);
            const ImVec2 radarMax(radarMin.x + radarSize, radarMin.y + radarSize);
            const ImVec2 radarCenter(radarMin.x + radarSize * 0.5f, radarMin.y + radarSize * 0.5f);
            const float radarRadius = radarSize * 0.46f;

            dl->AddCircleFilled(radarCenter, radarRadius + px(4.0f), ModAlpha(colPanel, m_config.minimapOpacity), 36);
            dl->AddCircle(radarCenter, radarRadius + px(4.0f), colBorder, 36, px(1.5f));
            dl->AddCircle(radarCenter, radarRadius * 0.5f, ModAlpha(colMuted, 0.22f), 28, px(1.0f));

            // 90-degree forward FOV cone
            dl->AddLine(radarCenter, ImVec2(radarCenter.x - radarRadius * 0.68f, radarCenter.y - radarRadius * 0.68f),
                        ModAlpha(colInfo, 0.28f), px(1.0f));
            dl->AddLine(radarCenter, ImVec2(radarCenter.x + radarRadius * 0.68f, radarCenter.y - radarRadius * 0.68f),
                        ModAlpha(colInfo, 0.28f), px(1.0f));
            DrawShadowTextCentered(dl, fontBold, px(10.0f), ImVec2(radarCenter.x, radarMin.y + px(9.0f)), colMuted,
                                   "RADAR", shadowOff);

            const XMFLOAT3 playerPos = m_player->GetPosition();
            const XMFLOAT3 fwd = m_player->GetForwardDirection();
            const float playerYaw = std::atan2(fwd.x, fwd.z);
            const float cosYaw = m_config.minimapRotateWithPlayer ? std::cos(playerYaw) : 1.0f;
            const float sinYaw = m_config.minimapRotateWithPlayer ? std::sin(playerYaw) : 0.0f;
            const float worldRange = 42.0f / std::max(0.25f, m_config.minimapZoom);

            for (const auto& blip : m_minimapBlips)
            {
                const float dx = blip.worldPosition.x - playerPos.x;
                const float dz = blip.worldPosition.z - playerPos.z;
                // Rotate world offset into player-local frame (+X right, +Z forward -> -Y screen)
                const float localRight = dx * cosYaw - dz * sinYaw;
                const float localForward = dx * sinYaw + dz * cosYaw;
                float normX = localRight / worldRange;
                float normY = -localForward / worldRange;
                const float normLen = std::sqrt(normX * normX + normY * normY);
                if (normLen > 0.94f)
                {
                    normX *= (0.94f / normLen);
                    normY *= (0.94f / normLen);
                }

                const ImVec2 pt(radarCenter.x + normX * radarRadius, radarCenter.y + normY * radarRadius);
                ImU32 blipCol = colInfo;
                float blipR = px(3.0f);
                switch (blip.type)
                {
                case MinimapBlipType::Enemy:
                    blipCol = colError;
                    blipR = px(blip.isPulsing ? 4.4f : 3.2f);
                    break;
                case MinimapBlipType::Hazard:
                    blipCol = colWarning;
                    blipR = px(4.6f);
                    break;
                case MinimapBlipType::Pickup:
                    blipCol = colSuccess;
                    blipR = px(2.6f);
                    break;
                case MinimapBlipType::Ally:
                    blipCol = colInfo;
                    blipR = px(3.2f);
                    break;
                case MinimapBlipType::Objective:
                    blipCol = colAccent;
                    blipR = px(3.8f);
                    break;
                default:
                    break;
                }
                dl->AddCircleFilled(pt, blipR, blipCol);
            }

            // Player center chevron
            dl->AddTriangleFilled(ImVec2(radarCenter.x, radarCenter.y - px(5.0f)),
                                  ImVec2(radarCenter.x - px(4.0f), radarCenter.y + px(4.0f)),
                                  ImVec2(radarCenter.x + px(4.0f), radarCenter.y + px(4.0f)), colText);

            rightColumnTopY = radarMax.y + px(8.0f);
        }

        // Kill Feed & Notifications below Radar
        if (m_config.showKillFeed && !m_killFeed.empty())
        {
            float feedY = rightColumnTopY;
            for (const auto& entry : m_killFeed)
            {
                const float fade = std::clamp(entry.timeRemaining, 0.0f, 1.0f);
                char line[128];
                if (entry.killerName.empty())
                {
                    std::snprintf(line, sizeof(line), "[%s] %s", entry.victimName.c_str(), entry.weaponName.c_str());
                }
                else
                {
                    std::snprintf(line, sizeof(line), "%s  [%s%s]  %s", entry.killerName.c_str(),
                                  entry.weaponName.c_str(), entry.isHeadshot ? " CRIT" : "", entry.victimName.c_str());
                }
                const ImVec2 textSz = fontBody->CalcTextSizeA(px(12.0f), 1.0e9f, 0.0f, line);
                const float rowW = textSz.x + px(18.0f);
                const float rowH = px(21.0f);
                const ImVec2 rMin(screenMax.x - margin - rowW, feedY);
                const ImVec2 rMax(screenMax.x - margin, feedY + rowH);
                dl->AddRectFilled(rMin, rMax, ModAlpha(colPanel, fade * 0.88f), px(4.0f));
                const ImU32 tagCol = entry.isHeadshot ? colWarning : (entry.killerName.empty() ? colAccent : colText);
                DrawShadowText(dl, fontBody, px(12.0f), ImVec2(rMin.x + px(9.0f), rMin.y + px(3.5f)),
                               ModAlpha(tagCol, fade), line, shadowOff);
                feedY += rowH + px(4.0f);
            }
        }

        // =====================================================================
        // 5. BOTTOM-LEFT VITALITY CLUSTER (SHIELD / ARMOR / HP + CLASS & BUFFS)
        // =====================================================================
        if (m_config.showHealthBar)
        {
            const float cardW = px(246.0f);
            const float cardH = px(106.0f);
            const ImVec2 vitMin(screenMin.x + margin, screenMax.y - margin - cardH);
            const ImVec2 vitMax(vitMin.x + cardW, vitMin.y + cardH);

            // Active power-up buff pills above vitality card
            if (lootSystem && !lootSystem->GetActiveBuffs().empty())
            {
                float buffY = vitMin.y - px(24.0f);
                for (const auto& buff : lootSystem->GetActiveBuffs())
                {
                    char buffText[64];
                    std::snprintf(buffText, sizeof(buffText), "%s  %.0fs", LootSystem::GetPowerUpName(buff.type),
                                  std::max(0.0f, buff.remaining));
                    const ImVec2 bSz = fontBold->CalcTextSizeA(px(11.0f), 1.0e9f, 0.0f, buffText);
                    const ImVec2 bMin(vitMin.x, buffY);
                    const ImVec2 bMax(vitMin.x + bSz.x + px(16.0f), buffY + px(20.0f));
                    dl->AddRectFilled(bMin, bMax, colPanel, px(10.0f));
                    dl->AddRect(bMin, bMax, colSuccess, px(10.0f));
                    DrawShadowText(dl, fontBold, px(11.0f), ImVec2(bMin.x + px(8.0f), bMin.y + px(3.0f)), colSuccess,
                                   buffText, shadowOff);
                    buffY -= px(23.0f);
                }
            }

            dl->AddRectFilled(vitMin, vitMax, colPanel, cardRound);
            dl->AddRect(vitMin, vitMax, flashAlpha > 0.1f ? colError : colBorder, cardRound);

            // Class badge & tactical status tag
            char headerBuf[80];
            ImU32 statusCol = colAccent;
            if (!m_player->IsAlive())
            {
                const float respLeft = respawnSystem ? respawnSystem->GetRespawnTimeRemaining() : 0.0f;
                std::snprintf(headerBuf, sizeof(headerBuf), "%s  •  RESPAWN %.1fs", m_player->GetClassName(), respLeft);
                statusCol = colError;
            }
            else if (m_player->IsSpawnProtected())
            {
                std::snprintf(headerBuf, sizeof(headerBuf), "%s  •  SPAWN SHIELD", m_player->GetClassName());
                statusCol = colInfo;
            }
            else if (m_player->IsCloaked())
            {
                std::snprintf(headerBuf, sizeof(headerBuf), "%s  •  CLOAKED", m_player->GetClassName());
                statusCol = colInfo;
            }
            else
            {
                std::snprintf(headerBuf, sizeof(headerBuf), "CLASS: %s", m_player->GetClassName());
            }
            DrawShadowText(dl, fontBold, px(12.5f), ImVec2(vitMin.x + px(12.0f), vitMin.y + px(8.0f)), statusCol,
                           headerBuf, shadowOff);

            const float hpRatio =
                (m_player->GetMaxHealth() > 0.0f) ? (m_player->GetHealth() / m_player->GetMaxHealth()) : 0.0f;
            const float shieldRatio =
                (m_player->GetMaxShield() > 0.0f) ? (m_player->GetShield() / m_player->GetMaxShield()) : 0.0f;
            const float armorRatio =
                (m_player->GetMaxArmor() > 0.0f) ? (m_player->GetArmor() / m_player->GetMaxArmor()) : 0.0f;

            const ImU32 hpCol = (hpRatio <= 0.25f) ? colError : ((hpRatio <= 0.55f) ? colWarning : colSuccess);

            const float barLeft = vitMin.x + px(12.0f);
            const float barRight = vitMax.x - px(54.0f);

            // Shield bar
            if (m_config.showShieldBar)
            {
                DrawMeterBar(dl, ImVec2(barLeft, vitMin.y + px(30.0f)), ImVec2(barRight, vitMin.y + px(39.0f)),
                             shieldRatio, colInfo, colTrack, ModAlpha(colInfo, 0.35f), px(3.0f));
                char shBuf[24];
                std::snprintf(shBuf, sizeof(shBuf), "SH %.0f", m_player->GetShield());
                DrawShadowText(dl, fontBody, px(11.0f), ImVec2(barRight + px(6.0f), vitMin.y + px(28.0f)), colInfo,
                               shBuf, shadowOff);
            }

            // Armor bar
            if (m_config.showArmorBar)
            {
                DrawMeterBar(dl, ImVec2(barLeft, vitMin.y + px(46.0f)), ImVec2(barRight, vitMin.y + px(54.0f)),
                             armorRatio, PackCol(78, 154, 246, static_cast<int>(235 * opacity)), colTrack,
                             ModAlpha(colMuted, 0.3f), px(3.0f));
                char arBuf[24];
                std::snprintf(arBuf, sizeof(arBuf), "AR %.0f", m_player->GetArmor());
                DrawShadowText(dl, fontBody, px(11.0f), ImVec2(barRight + px(6.0f), vitMin.y + px(44.0f)), colMuted,
                               arBuf, shadowOff);
            }

            // Main Health bar
            DrawMeterBar(dl, ImVec2(barLeft, vitMin.y + px(62.0f)), ImVec2(barRight, vitMin.y + px(78.0f)), hpRatio,
                         hpCol, colTrack, ModAlpha(hpCol, 0.55f), px(4.0f));
            char hpBuf[24];
            std::snprintf(hpBuf, sizeof(hpBuf), "%.0f", m_player->GetHealth());
            DrawShadowText(dl, fontBold, px(15.0f), ImVec2(barRight + px(6.0f), vitMin.y + px(61.0f)), hpCol, hpBuf,
                           shadowOff);

            // Stamina / Jetpack / Vanguard Energy Shield micro-meter
            if (m_config.showStaminaBar)
            {
                float auxRatio =
                    (m_player->GetMaxStamina() > 0.0f) ? (m_player->GetStamina() / m_player->GetMaxStamina()) : 0.0f;
                ImU32 auxCol = colMuted;
                const char* auxTag = "STM";
                if (m_player->GetClass() == SparkEditor::PlayerClass::SCOUT &&
                    m_player->GetPrimaryAbilityState().isActive)
                {
                    auxRatio = m_player->GetJetpackFuel() / std::max(1.0f, m_player->GetJetpackMaxFuel());
                    auxCol = colWarning;
                    auxTag = "JET";
                }
                else if (m_player->GetEnergyShieldHP() > 0.0f)
                {
                    auxRatio = m_player->GetEnergyShieldHP() / std::max(1.0f, m_player->GetEnergyShieldMaxHP());
                    auxCol = colInfo;
                    auxTag = "BAR";
                }
                DrawMeterBar(dl, ImVec2(barLeft, vitMin.y + px(87.0f)), ImVec2(barRight, vitMin.y + px(93.0f)),
                             auxRatio, auxCol, colTrack, ModAlpha(colMuted, 0.25f), px(2.0f));
                DrawShadowText(dl, fontBody, px(10.0f), ImVec2(barRight + px(6.0f), vitMin.y + px(84.0f)), auxCol,
                               auxTag, shadowOff);
            }
        }

        // =====================================================================
        // 6. BOTTOM-RIGHT WEAPON, AMMO/RELOAD, [1-4] LOADOUT & [F]/[G] ABILITIES
        // =====================================================================
        if (m_config.showAmmoCounter)
        {
            const float cardW = px(256.0f);
            const float cardH = px(114.0f);
            const ImVec2 weapMin(screenMax.x - margin - cardW, screenMax.y - margin - cardH);
            const ImVec2 weapMax(weapMin.x + cardW, weapMin.y + cardH);

            dl->AddRectFilled(weapMin, weapMax, colPanel, cardRound);
            dl->AddRect(weapMin, weapMax, colBorder, cardRound);

            const char* weapName = WeaponTypeToString(m_player->GetCurrentWeaponType());
            DrawShadowText(dl, fontBold, px(12.5f), ImVec2(weapMin.x + px(12.0f), weapMin.y + px(8.0f)), colAccent,
                           weapName, shadowOff);

            const int curAmmo = m_player->GetCurrentAmmo();
            const int magSize = std::max(1, m_player->GetMagazineSize());
            const float ammoRatio = std::clamp(static_cast<float>(curAmmo) / static_cast<float>(magSize), 0.0f, 1.0f);
            const ImU32 ammoCol = (curAmmo <= 0) ? colError : ((ammoRatio <= 0.25f) ? colWarning : colText);

            char ammoText[48];
            if (m_player->GetMagazineSize() <= 0)
                std::snprintf(ammoText, sizeof(ammoText), "MELEE");
            else
                std::snprintf(ammoText, sizeof(ammoText), "%d / %d", curAmmo, magSize);
            DrawShadowText(dl, fontBold, px(21.0f), ImVec2(weapMin.x + px(12.0f), weapMin.y + px(24.0f)), ammoCol,
                           ammoText, shadowOff);

            // Reload progress or magazine bar
            const float barY = weapMin.y + px(50.0f);
            if (m_player->IsReloading())
            {
                DrawMeterBar(dl, ImVec2(weapMin.x + px(12.0f), barY), ImVec2(weapMax.x - px(12.0f), barY + px(7.0f)),
                             m_player->GetReloadProgress(), colWarning, colTrack, ModAlpha(colWarning, 0.5f), px(3.0f));
                char relBuf[40];
                std::snprintf(relBuf, sizeof(relBuf), "RELOADING %.1fs", m_player->GetReloadTimeRemaining());
                const ImVec2 relSz = fontBold->CalcTextSizeA(px(11.0f), 1.0e9f, 0.0f, relBuf);
                DrawShadowText(dl, fontBold, px(11.0f), ImVec2(weapMax.x - relSz.x - px(12.0f), weapMin.y + px(29.0f)),
                               colWarning, relBuf, shadowOff);
            }
            else
            {
                DrawMeterBar(dl, ImVec2(weapMin.x + px(12.0f), barY), ImVec2(weapMax.x - px(12.0f), barY + px(6.0f)),
                             ammoRatio, ammoCol, colTrack, ModAlpha(colMuted, 0.3f), px(3.0f));
            }

            // [1-4] Loadout slot strip
            if (m_config.showLoadoutSlots)
            {
                static constexpr const char* kSlotLabels[4] = {"1 PRI", "2 SEC", "3 SIDE", "4 TOOL"};
                const int activeSlot = m_player->GetActiveLoadoutSlot();
                const float slotGap = px(4.0f);
                const float slotW = (cardW - px(24.0f) - slotGap * 3.0f) * 0.25f;
                const float slotY = weapMin.y + px(63.0f);
                const float slotH = px(18.0f);
                for (int s = 0; s < 4; ++s)
                {
                    const ImVec2 sMin(weapMin.x + px(12.0f) + static_cast<float>(s) * (slotW + slotGap), slotY);
                    const ImVec2 sMax(sMin.x + slotW, slotY + slotH);
                    const bool selected = (s == activeSlot);
                    dl->AddRectFilled(sMin, sMax, selected ? ModAlpha(colAccent, 0.28f) : colTrack, px(3.0f));
                    dl->AddRect(sMin, sMax, selected ? colAccent : ModAlpha(colMuted, 0.28f), px(3.0f));
                    DrawShadowTextCentered(dl, selected ? fontBold : fontBody, px(10.0f),
                                           ImVec2(sMin.x + slotW * 0.5f, sMin.y + slotH * 0.5f),
                                           selected ? colText : colMuted, kSlotLabels[s], shadowOff);
                }
            }

            // [F] Primary & [G] Secondary Ability cooldown pills
            if (m_config.showAbilityBar)
            {
                const auto drawAbilityPill = [&](const AbilityState& ab, const char* keyTag, ImVec2 pMin, ImVec2 pMax)
                {
                    float readyFrac = 1.0f;
                    ImU32 pillBorder = colInfo;
                    char abLabel[48];
                    const char* abName = ClassSystem::GetAbilityName(ab.type);
                    if (ab.isActive)
                    {
                        readyFrac = (ab.durationMax > 0.0f) ? (ab.durationRemaining / ab.durationMax) : 1.0f;
                        pillBorder = colSuccess;
                        std::snprintf(abLabel, sizeof(abLabel), "%s %s %.0fs", keyTag, abName, ab.durationRemaining);
                    }
                    else if (ab.cooldownRemaining > 0.0f)
                    {
                        readyFrac = ab.GetCooldownProgress();
                        pillBorder = colWarning;
                        std::snprintf(abLabel, sizeof(abLabel), "%s %.1fs", keyTag, ab.cooldownRemaining);
                    }
                    else
                    {
                        std::snprintf(abLabel, sizeof(abLabel), "%s %s", keyTag, abName);
                    }
                    DrawMeterBar(dl, pMin, pMax, readyFrac, ModAlpha(pillBorder, 0.30f), colTrack, pillBorder,
                                 px(4.0f));
                    DrawShadowTextCentered(dl, fontBold, px(10.0f),
                                           ImVec2((pMin.x + pMax.x) * 0.5f, (pMin.y + pMax.y) * 0.5f), colText, abLabel,
                                           shadowOff);
                };

                const float abY = weapMin.y + px(87.0f);
                const float abH = px(20.0f);
                const float halfW = (cardW - px(28.0f)) * 0.5f;
                drawAbilityPill(m_player->GetPrimaryAbilityState(), "[F]", ImVec2(weapMin.x + px(12.0f), abY),
                                ImVec2(weapMin.x + px(12.0f) + halfW, abY + abH));
                drawAbilityPill(m_player->GetSecondaryAbilityState(), "[G]", ImVec2(weapMin.x + px(16.0f) + halfW, abY),
                                ImVec2(weapMax.x - px(12.0f), abY + abH));
            }
        }

        // =====================================================================
        // 7. INTERACTION PROMPT & TRANSIENT CLASS / ABILITY TOASTS
        // =====================================================================
        if (m_config.showInteractionPrompt && m_interactionPrompt.isVisible)
        {
            char promptBuf[128];
            std::snprintf(promptBuf, sizeof(promptBuf), "[%s]  %s %s", m_interactionPrompt.keyHint.c_str(),
                          m_interactionPrompt.actionText.c_str(), m_interactionPrompt.objectName.c_str());
            const ImVec2 pSz = fontBold->CalcTextSizeA(px(13.0f), 1.0e9f, 0.0f, promptBuf);
            const float pW = pSz.x + px(24.0f);
            const float pH = px(28.0f);
            const ImVec2 pMin(center.x - pW * 0.5f, screenMin.y + screenSize.y * 0.72f);
            const ImVec2 pMax(pMin.x + pW, pMin.y + pH);
            dl->AddRectFilled(pMin, pMax, colPanel, px(6.0f));
            dl->AddRect(pMin, pMax, colAccent, px(6.0f));
            DrawShadowTextCentered(dl, fontBold, px(13.0f), ImVec2(center.x, pMin.y + pH * 0.5f), colText, promptBuf,
                                   shadowOff);
        }

        if (IsAbilityNotifVisible() || IsClassChangeVisible())
        {
            const std::string& toast =
                IsClassChangeVisible() ? ("DEPLOYED AS " + m_classChangeName) : m_abilityNotifText;
            const float toastAlpha = IsClassChangeVisible() ? GetClassChangeAlpha() : 1.0f;
            DrawShadowTextCentered(dl, fontBold, px(13.5f), ImVec2(center.x, screenMax.y - px(42.0f)),
                                   ModAlpha(colAccent, toastAlpha), toast.c_str(), shadowOff);
        }

        // =====================================================================
        // 8. CLEAN PAUSE / LOADOUT & TACTICAL SCOREBOARD SUMMARY MODAL
        // =====================================================================
        if (isPaused || m_config.showScoreboard)
        {
            dl->AddRectFilled(screenMin, screenMax, ModAlpha(PackCol(6, 8, 12, 180), opacity));

            const float modalW = std::min(px(520.0f), screenSize.x - px(40.0f));
            const ImVec2 modalPos(center.x - modalW * 0.5f, center.y - px(175.0f));
            ImGui::SetNextWindowPos(modalPos, ImGuiCond_Always);
            const ImVec2 modalSize(modalW, 0.0f);
            ImGui::SetNextWindowSize(modalSize, ImGuiCond_Always);

            constexpr ImGuiWindowFlags kModalFlags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
                                                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings;
            const char* title = isPaused ? "SPARK ARENA  —  PAUSED & LOADOUT" : "SPARK ARENA  —  TACTICAL SUMMARY";
            if (ImGui::Begin(title, nullptr, kModalFlags))
            {
                ImGui::Text("Class: %s", m_player->GetClassName());
                if (classSystem)
                {
                    ImGui::TextDisabled("%s", ClassSystem::GetClassDescription(m_player->GetClass()));
                }
                ImGui::Separator();

                const auto& loadout = m_player->GetLoadout();
                ImGui::Text("Loadout: [1] %s  |  [2] %s", WeaponTypeToString(loadout.primary.weapon),
                            WeaponTypeToString(loadout.secondary.weapon));
                ImGui::Text("Support: [3] %s  |  [4] %s", WeaponTypeToString(loadout.sidearm.weapon),
                            WeaponTypeToString(loadout.tool.weapon));
                ImGui::Text("Abilities: [F] %s  |  [G] %s",
                            ClassSystem::GetAbilityName(m_player->GetPrimaryAbilityState().type),
                            ClassSystem::GetAbilityName(m_player->GetSecondaryAbilityState().type));

                if (progression)
                {
                    ImGui::Separator();
                    ImGui::Text("Progression: Level %d  (%d / %d XP to next)", progression->GetLevel(),
                                progression->GetCurrentXP(), progression->GetXPToNextLevel());
                }

                if (gameMode)
                {
                    ImGui::Separator();
                    for (const auto& ps : gameMode->GetScoreboard())
                    {
                        ImGui::Text("%s  —  Kills: %d   Deaths: %d   Score: %d   Best Combo: x%d",
                                    ps.playerName.c_str(), ps.kills, ps.deaths, ps.totalScore, m_bestCombo);
                    }
                }

                if (isPaused && game)
                {
                    ImGui::Separator();
                    const float btnGap = px(8.0f);
                    Spark::Ui::Sdk::PushSuccessButton();
                    if (ImGui::Button("Resume Match"))
                    {
                        game->Resume();
                    }
                    Spark::Ui::Sdk::PopSuccessButton();

                    ImGui::SameLine(0.0f, btnGap);
                    if (ImGui::Button("Restart Survival (F11)"))
                    {
                        game->StartWaves();
                        game->Resume();
                    }

                    ImGui::SameLine(0.0f, btnGap);
                    if (ImGui::Button("Prev Class ([)"))
                    {
                        game->CyclePrevClass();
                    }

                    ImGui::SameLine(0.0f, btnGap);
                    if (ImGui::Button("Next Class (])"))
                    {
                        game->CycleNextClass();
                    }
                }
            }
            ImGui::End();
        }
#else
        (void)game;
        (void)waveSpawner;
        (void)gameMode;
        (void)progression;
        (void)lootSystem;
        (void)respawnSystem;
        (void)classSystem;
        (void)isPaused;
#endif // SPARK_HAS_IMGUI
    }

} // namespace Spark
