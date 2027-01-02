#pragma once

#include <Spark/TemplateSceneBindings.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <string>

// Cosmetic choreography only. The module retains movement, collision and match clocks.
class IonCourtMotion
{
  public:
    // Arc around the original lens's ground target. The final 1.5 seconds of the
    // countdown are already on the gameplay axis, before the first movement input.
    static Spark::TemplateTransform BroadcastCamera(Spark::TemplateTransform eye, float countdown, float aspect)
    {
        if (eye.rotX < 35.0f || eye.rotX > 85.0f || eye.posY <= 0.0f)
        {
            return eye;
        }

        constexpr float rad = std::numbers::pi_v<float> / 180.0f;
        const float remaining = std::clamp((countdown - 1.5f) / 3.5f, 0.0f, 1.0f);
        const float arc = remaining * remaining;
        const float distance = eye.posY / std::sin(eye.rotX * rad);
        // Allow for the near corners on narrow displays with the court's 58-degree lens.
        const float fit = 5.5f + (10.5f + 2.8f * arc) / (0.53f * std::max(0.20f, aspect));
        const float range = std::max(distance + 2.6f * arc, fit);
        if (arc == 0.0f && range == distance)
        {
            return eye;
        }

        const float ground = distance * std::cos(eye.rotX * rad);
        const float centerX = eye.posX + ground * std::sin(eye.rotY * rad);
        const float centerZ = eye.posZ + ground * std::cos(eye.rotY * rad);
        eye.rotX -= 19.0f * arc;
        eye.rotY += 24.0f * arc;
        const float reach = range * std::cos(eye.rotX * rad);
        eye.posX = centerX - reach * std::sin(eye.rotY * rad);
        eye.posY = range * std::sin(eye.rotX * rad);
        eye.posZ = centerZ - reach * std::cos(eye.rotY * rad);
        return eye;
    }

    [[nodiscard]] bool Active() const { return m_scene != nullptr; }

    void Bind(Spark::ITemplateSceneService& scene, Spark::TemplateSceneSessionId session,
              Spark::TemplateEntityId shield, const std::filesystem::path& root)
    {
        // An older Startup scene can satisfy the gameplay contract without the Ion Court kit.
        constexpr auto relay = "Assets/Models/IonCourt/relay.obj";
        const auto present = [](const std::filesystem::path& file)
        {
            std::error_code ec;
            return std::filesystem::is_regular_file(file, ec) && std::filesystem::file_size(file, ec) > 0 && !ec;
        };
        m_anchors.Begin(scene, session);
        if (root.empty() || !present(root / relay) || !present(root / "Assets/Models/IonCourt/relay.mtl") ||
            !m_anchors.Read(shield, m_shield.pose))
        {
            return;
        }
        m_shield.id = shield;
        constexpr std::array corners{"Northwest Energy Node", "Northeast Energy Node", "Southeast Energy Node",
                                     "Southwest Energy Node"};
        for (std::size_t i = 0; i < corners.size(); ++i)
        {
            const auto id = scene.FindEntity(session, corners[i]);
            if (id == Spark::InvalidTemplateEntity || !scene.HasMeshRenderer(session, id) ||
                !m_anchors.Read(id, m_nodes[i].pose))
            {
                return;
            }
            m_nodes[i].id = id;
        }

        // Session-owned, reused for both countdown trails and every knockout.
        m_sparks.fill(Spark::InvalidTemplateEntity);
        for (std::size_t i = 0; i < m_sparks.size(); ++i)
        {
            auto& id = m_sparks[i];
            id = scene.CreateMeshProp(session, "Ion spark " + std::to_string(i), relay, {0, 0, 0, 0, 0, 0, 1, 1, 1});
            const auto color = i % 2 == 0 ? Spark::TemplateColorRgba{0.15f, 0.96f, 1, 1}
                                          : Spark::TemplateColorRgba{1, 0.16f, 0.58f, 1};
            if (id == Spark::InvalidTemplateEntity || !scene.SetEntityVisible(session, id, false) ||
                !scene.SetEntityColorTint(session, id, color) || !scene.SetEntityEmissive(session, id, 0.65f))
            {
                for (const auto created : m_sparks)
                {
                    if (created != Spark::InvalidTemplateEntity)
                    {
                        scene.DestroyOwnedEntity(session, created);
                    }
                }
                return;
            }
        }
        m_scene = &scene;
        m_session = session;
    }

    void Reset()
    {
        m_seconds = 0.0f;
        m_hitRemaining = 0.0f;
    }

    void Advance(float seconds)
    {
        m_seconds = std::fmod(m_seconds + seconds, 8.0f);
        m_hitRemaining = std::max(0.0f, m_hitRemaining - seconds);
    }

    void Strike(Spark::TemplateEntityId victim)
    {
        if (m_scene && m_scene->IsSessionActive(m_session) && m_scene->GetTransform(m_session, victim, m_hit))
        {
            m_hitRemaining = kBlastSeconds;
        }
    }

    void HideSparks()
    {
        if (m_sparksVisible && m_scene && m_scene->IsSessionActive(m_session))
        {
            for (const auto id : m_sparks)
            {
                if (id != Spark::InvalidTemplateEntity)
                {
                    m_scene->SetEntityVisible(m_session, id, false);
                }
            }
        }
        m_sparksVisible = false;
    }

    void DrawCourt(float countdown, bool active, bool overtime, const Spark::TemplateTransform& cyan,
                   const Spark::TemplateTransform& magenta)
    {
        if (!m_scene)
        {
            return;
        }
        if (m_anchors.Poll())
        {
            m_anchors.Read(m_shield.id, m_shield.pose);
            for (auto& node : m_nodes)
            {
                m_anchors.Read(node.id, node.pose);
            }
        }
        const float beat = m_seconds * std::numbers::pi_v<float> * (overtime ? 2.0f : 1.0f);
        for (std::size_t i = 0; i < m_nodes.size(); ++i)
        {
            const auto& node = m_nodes[i];
            if (node.id == Spark::InvalidTemplateEntity)
            {
                continue;
            }
            const float pulse = 0.5f + 0.5f * std::cos(beat - static_cast<float>(i) * std::numbers::pi_v<float> / 2);
            auto pose = node.pose;
            pose.scaleX *= 1.0f + 0.48f * pulse;
            pose.scaleZ *= 1.0f + 0.48f * pulse;
            m_anchors.Write(node.id, pose);
            m_scene->SetEntityEmissive(m_session, node.id, 0.5f * pulse);
        }
        if (active && m_shield.id != Spark::InvalidTemplateEntity)
        {
            auto pose = m_shield.pose;
            pose.rotY += 33.0f * std::sin(beat);
            pose.scaleY *= 1.0f + 0.12f * std::sin(2.0f * beat);
            m_anchors.Write(m_shield.id, pose);
            m_scene->SetEntityEmissive(m_session, m_shield.id, 0.18f + 0.44f * m_hitRemaining / kBlastSeconds);
        }
        if ((countdown > 0.0f && m_shield.id != Spark::InvalidTemplateEntity) || m_hitRemaining > 0.0f)
        {
            DrawSparks(countdown, cyan, magenta);
            m_sparksVisible = true;
        }
        else
        {
            HideSparks();
        }
    }

  private:
    void DrawSparks(float countdown, const Spark::TemplateTransform& cyan,
                    const Spark::TemplateTransform& magenta) const
    {
        constexpr float pi = std::numbers::pi_v<float>;
        for (std::size_t i = 0; i < m_sparks.size(); ++i)
        {
            const auto id = m_sparks[i];
            if (id == Spark::InvalidTemplateEntity)
            {
                continue;
            }
            Spark::TemplateTransform pose{};
            if (countdown > 0.0f)
            {
                // Mirrored trails converge on midfield each beat. Stagger and taper the tails.
                const float tail = static_cast<float>(i / 2);
                const float phase = std::fmod(6.0f - countdown - 0.065f * tail, 1.0f);
                const float arc = std::sin(pi * phase);
                const auto& home = i % 2 == 0 ? cyan : magenta;
                const float size = 0.04f + (0.72f - tail * 0.13f) * arc;
                pose = {std::lerp(home.posX, m_shield.pose.posX, phase),
                        home.posY + 0.08f + 0.48f * arc,
                        std::lerp(home.posZ, m_shield.pose.posZ, phase) + (i % 2 == 0 ? 1.3f : -1.3f) * arc,
                        0,
                        0,
                        0,
                        size,
                        size,
                        size};
            }
            else
            {
                // Expand from the victim's last position and fall back to the floor.
                const float t = 1.0f - m_hitRemaining / kBlastSeconds;
                const float angle = static_cast<float>(i) * pi / 4.0f + 0.7f * t;
                const float radius = 0.32f + 1.8f * t * (2.0f - t);
                const float size = 0.7f * (1.0f - t);
                pose = {m_hit.posX + radius * std::cos(angle),
                        m_hit.posY + (0.55f + 3.6f * t) * (1.0f - t),
                        m_hit.posZ + radius * std::sin(angle),
                        0,
                        -angle * 180.0f / pi,
                        0,
                        size,
                        size,
                        size * 0.6f};
            }
            m_scene->SetTransform(m_session, id, pose);
            if (!m_sparksVisible)
            {
                m_scene->SetEntityVisible(m_session, id, true);
            }
        }
    }

    struct Anchor
    {
        Spark::TemplateEntityId id = Spark::InvalidTemplateEntity;
        Spark::TemplateTransform pose{};
    };

    static constexpr float kBlastSeconds = 0.53f;
    Spark::ITemplateSceneService* m_scene = nullptr;
    Spark::TemplateSceneSessionId m_session = Spark::InvalidTemplateSceneSession;
    std::array<Anchor, 4> m_nodes{};
    Anchor m_shield{};
    Spark::TemplateSceneBindings m_anchors;
    std::array<Spark::TemplateEntityId, 8> m_sparks{};
    Spark::TemplateTransform m_hit{};
    bool m_sparksVisible = false;
    float m_seconds = 0.0f;
    float m_hitRemaining = 0.0f;
};
