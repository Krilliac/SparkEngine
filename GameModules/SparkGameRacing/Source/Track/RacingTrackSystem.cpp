/**
 * @file RacingTrackSystem.cpp
 * @brief Track layout, checkpoints, and surface zone management
 */

#include "RacingTrackSystem.h"
#include <Spark/ModuleLog.h>
#include <Spark/NativeDiagnostics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#ifdef SPARK_HAS_IMGUI
#include <imgui.h>
#endif

namespace Racing
{

    RacingTrackSystem::~RacingTrackSystem()
    {
        RemoveTrackKit();
        RemoveTrackColliders();
    }

    bool RacingTrackSystem::Initialize(Spark::IEngineContext* context)
    {
        m_context = context;

        BuildDemoTracks();

        // Load the first track by default
        if (!m_tracks.empty())
        {
            LoadDemoTrack(0);
        }

        m_initialized = true;

        Spark::ModuleLog::Info(m_context, "Racing track system initialized with {} tracks", m_tracks.size());
        Spark::ModuleLog::Info(m_context, "{}",
                               "[Racing Track] Track system initialized (" + std::to_string(m_tracks.size()) +
                                   " tracks)");
        return true;
    }

    void RacingTrackSystem::Update(float deltaTime)
    {
        (void)deltaTime;
        auto* world = m_context && !m_context->IsHeadless() ? m_context->GetWorld() : nullptr;
        if (m_initialized && (world != m_kitWorld || (m_kitAlive && !*m_kitAlive)))
        {
            PlaceTrackKit();
        }
    }

    void RacingTrackSystem::Shutdown()
    {
        RemoveTrackColliders();
        RemoveTrackKit();
        m_tracks.clear();
        m_currentTrack = {};
        m_initialized = false;
    }

    void RacingTrackSystem::LoadDemoTrack(uint32_t index)
    {
        if (index < m_tracks.size())
        {
            m_currentTrack = m_tracks[index];
            BuildTrackColliders();
            PlaceTrackKit();
            Spark::ModuleLog::Info(m_context, "Racing track loaded: {}", m_currentTrack.name.c_str());
            Spark::ModuleLog::Info(m_context, "{}",
                                   "[Racing Track] Loaded track: " + m_currentTrack.name + " (" +
                                       std::to_string(m_currentTrack.waypoints.size()) + " waypoints, " +
                                       std::to_string(m_currentTrack.checkpoints.size()) + " checkpoints)");
        }
    }

    SurfaceType RacingTrackSystem::GetSurfaceAt(float x, float z) const
    {
        if (m_currentTrack.waypoints.empty())
        {
            return SurfaceType::Asphalt;
        }

        // Measure against the centerline segment, not the nearest waypoint vertex: waypoints are tens of
        // meters apart, so a car on the centerline between two of them is still on the track.
        const TrackProjection projection = ProjectOntoTrack(x, z);
        const TrackWaypoint& from = m_currentTrack.waypoints[projection.segment];
        const TrackWaypoint& to = GetWaypoint(projection.segment + 1);
        const float width = from.width + (to.width - from.width) * projection.t;
        if (projection.lateralDistance > width)
        {
            return SurfaceType::Grass; // Off-track
        }

        return projection.t < 0.5f ? from.surface : to.surface;
    }

    int RacingTrackSystem::CheckHazard(float x, float z) const
    {
        for (size_t i = 0; i < m_currentTrack.hazards.size(); ++i)
        {
            const auto& h = m_currentTrack.hazards[i];
            float dx = x - h.x;
            float dz = z - h.z;
            float distSq = dx * dx + dz * dz;
            if (distSq < h.radius * h.radius)
            {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    uint32_t RacingTrackSystem::GetNearestWaypoint(float x, float z) const
    {
        uint32_t nearest = 0;
        float bestDistSq = std::numeric_limits<float>::max();

        for (uint32_t i = 0; i < static_cast<uint32_t>(m_currentTrack.waypoints.size()); ++i)
        {
            const auto& wp = m_currentTrack.waypoints[i];
            float dx = x - wp.x;
            float dz = z - wp.z;
            float distSq = dx * dx + dz * dz;
            if (distSq < bestDistSq)
            {
                bestDistSq = distSq;
                nearest = i;
            }
        }
        return nearest;
    }

    const TrackWaypoint& RacingTrackSystem::GetWaypoint(uint32_t index) const
    {
        static const TrackWaypoint empty{};
        if (m_currentTrack.waypoints.empty())
        {
            return empty;
        }
        return m_currentTrack.waypoints[index % m_currentTrack.waypoints.size()];
    }

    uint32_t RacingTrackSystem::GetSegmentCount() const
    {
        const auto waypointCount = static_cast<uint32_t>(m_currentTrack.waypoints.size());
        if (waypointCount < 2)
        {
            return 0;
        }
        return m_currentTrack.layout == TrackLayout::PointToPoint ? waypointCount - 1 : waypointCount;
    }

    TrackProjection RacingTrackSystem::ProjectOntoTrack(float x, float z, std::optional<float> heading) const
    {
        TrackProjection best{};
        const uint32_t segmentCount = GetSegmentCount();
        if (segmentCount == 0)
        {
            if (!m_currentTrack.waypoints.empty())
            {
                best.lateralDistance = std::hypot(x - m_currentTrack.waypoints[0].x, z - m_currentTrack.waypoints[0].z);
            }
            return best;
        }

        // Where segments overlap (a figure-8 crossing), prefer the one running the way the car is facing.
        constexpr float kHeadingTieBreakMeters = 10.0f;
        const float headingX = heading ? std::sin(*heading) : 0.0f;
        const float headingZ = heading ? std::cos(*heading) : 0.0f;
        float bestScore = std::numeric_limits<float>::max();

        for (uint32_t segment = 0; segment < segmentCount; ++segment)
        {
            const TrackWaypoint& from = m_currentTrack.waypoints[segment];
            const TrackWaypoint& to = GetWaypoint(segment + 1);
            const float segX = to.x - from.x;
            const float segZ = to.z - from.z;
            const float lengthSq = segX * segX + segZ * segZ;
            if (lengthSq <= 0.0f)
            {
                continue;
            }

            const float t = std::clamp(((x - from.x) * segX + (z - from.z) * segZ) / lengthSq, 0.0f, 1.0f);
            const float lateral = std::hypot(x - (from.x + segX * t), z - (from.z + segZ * t));
            const float alignment = heading ? (segX * headingX + segZ * headingZ) / std::sqrt(lengthSq) : 1.0f;
            const float score = lateral + (1.0f - alignment) * kHeadingTieBreakMeters;
            if (score < bestScore)
            {
                bestScore = score;
                best.segment = segment;
                best.t = t;
                best.lateralDistance = lateral;
            }
        }
        return best;
    }

    void RacingTrackSystem::GetPointAhead(const TrackProjection& from, float distance, float& outX, float& outZ) const
    {
        const uint32_t segmentCount = GetSegmentCount();
        if (segmentCount == 0)
        {
            const TrackWaypoint& only = GetWaypoint(0);
            outX = only.x;
            outZ = only.z;
            return;
        }

        uint32_t segment = std::min(from.segment, segmentCount - 1);
        float t = std::clamp(from.t, 0.0f, 1.0f);
        float remaining = std::max(distance, 0.0f);

        // Walk at most one full lap so degenerate zero-length tracks cannot loop forever.
        for (uint32_t walked = 0; walked <= segmentCount; ++walked)
        {
            const TrackWaypoint& a = m_currentTrack.waypoints[segment];
            const TrackWaypoint& b = GetWaypoint(segment + 1);
            const float length = std::hypot(b.x - a.x, b.z - a.z);
            const float left = length * (1.0f - t);
            if (remaining <= left && length > 0.0f)
            {
                const float endT = t + remaining / length;
                outX = a.x + (b.x - a.x) * endT;
                outZ = a.z + (b.z - a.z) * endT;
                return;
            }

            remaining -= left;
            t = 0.0f;
            if (segment + 1 >= segmentCount && m_currentTrack.layout == TrackLayout::PointToPoint)
            {
                break; // Hold the target on the finish rather than wrapping back to the start.
            }
            segment = (segment + 1) % segmentCount;
        }

        const TrackWaypoint& end = GetWaypoint(segment + 1);
        outX = end.x;
        outZ = end.z;
    }

    float RacingTrackSystem::GetCenterlineHeight(const TrackProjection& projection) const
    {
        if (m_currentTrack.waypoints.empty())
        {
            return 0.0f;
        }
        const TrackWaypoint& from = GetWaypoint(projection.segment);
        const TrackWaypoint& to = GetWaypoint(projection.segment + 1);
        return from.y + (to.y - from.y) * std::clamp(projection.t, 0.0f, 1.0f);
    }

    float RacingTrackSystem::GetCenterlineHeading(const TrackProjection& projection) const
    {
        if (m_currentTrack.waypoints.size() < 2)
        {
            return 0.0f;
        }
        const TrackWaypoint& from = GetWaypoint(projection.segment);
        const TrackWaypoint& to = GetWaypoint(projection.segment + 1);
        return std::atan2(to.x - from.x, to.z - from.z);
    }

    // =========================================================================
    // Trackside kit — Blender-authored props (tools/blender/author_racing_kit.py)
    // =========================================================================

    void RacingTrackSystem::PlaceTrackKit()
    {
        RemoveTrackKit();
        auto* world = m_context ? m_context->GetWorld() : nullptr;
        if (!world || m_context->IsHeadless() || m_currentTrack.waypoints.empty())
        {
            return;
        }
        m_kitWorld = world;
        m_kitAlive = std::make_shared<bool>(true);
        const auto lifetime = Spark::NativeDiagnostics::WorldCreateLifetimeToken(m_kitAlive);

        using Point = std::array<float, 3>;
        auto addMesh = [&](const char* name, const char* path, Point position, Point rotation, Point scale,
                           Spark::TemplateColorRgba tint = {1, 1, 1, 1}, float emissive = 0.0f, bool castShadows = true,
                           const char* material = "")
        {
            const uint32_t entity = Spark::NativeDiagnostics::WorldCreateEntity(*world, name);
            Spark::NativeDiagnostics::WorldAttachOwnerProbe(*world, entity, reinterpret_cast<uintptr_t>(this),
                                                            lifetime);
            Spark::NativeDiagnostics::WorldSetTransform(*world, entity, position.data(), rotation.data(), scale.data());
            const float rgba[] = {tint.r, tint.g, tint.b, tint.a};
            Spark::NativeDiagnostics::WorldSetMeshProperties(*world, entity, path, material, rgba, emissive, true,
                                                             castShadows);
            m_kitEntities.push_back(entity);
        };

        // Lush grass run-off terrain plane beneath the entire circuit layout.
        addMesh("Track_GrassTerrain", "__spark_primitive_ground__.obj", {0.0f, -0.14f, 0.0f}, {},
                {900.0f, 1.0f, 900.0f}, {0.20f, 0.39f, 0.19f, 1.0f});

        // Sunreach is drawn on top of the original road and kerbs. Only the skyline and distant
        // forest follow the layout centre. The painted grid, hazards and landmarks are in world metres.
        const bool mountain = m_currentTrack.layout == TrackLayout::PointToPoint;
        const bool crossing = m_currentTrack.layout == TrackLayout::Figure8;
        const Point centre = mountain ? Point{175, 0, 200} : Point{};
        constexpr Point unit{1, 1, 1};
        constexpr Spark::TemplateColorRgba white{1, 1, 1, 1};
#if defined(_WIN32)
        constexpr const char* panorama = "Assets/Textures/Racing/Sunreach/daybreak.png";
#else
        // The portable Basic path has no D3D texture override. Keep the OBJ's coloured sky bands and sun.
        constexpr const char* panorama = "";
#endif
        addMesh("Track_SunreachSky", "Assets/Models/Racing/Sunreach/daybreak.obj", centre, {}, unit, white, 0.64f,
                false, panorama);
        addMesh("Track_SunreachRidge", "Assets/Models/Racing/Sunreach/ridge.obj", centre, {}, unit, white, 0.43f,
                false);
        addMesh("Track_SunreachForest", "Assets/Models/Racing/Sunreach/woodlands.obj", centre, {},
                mountain ? Point{1.22f, 1, 1.22f} : unit, white, 0.14f, false);

        const char* paint = mountain   ? "Assets/Models/Racing/Sunreach/pass.obj"
                            : crossing ? "Assets/Models/Racing/Sunreach/crossover.obj"
                                       : "Assets/Models/Racing/Sunreach/sunset.obj";
        const char* landmarks = mountain   ? "Assets/Models/Racing/Sunreach/switchback.obj"
                                : crossing ? "Assets/Models/Racing/Sunreach/festival.obj"
                                           : "Assets/Models/Racing/Sunreach/summit.obj";
        addMesh("Track_SunreachPaint", paint, {}, {}, unit, white, 0.04f, false);
        addMesh("Track_SunreachLandmarks", landmarks, {}, {}, unit, white, 0.14f, false);

        // Continuous 3D asphalt road-ribbon segments and alternating red/white outer kerb strips.
        const uint32_t segmentCount = GetSegmentCount();
        for (uint32_t seg = 0; seg < segmentCount; ++seg)
        {
            const TrackWaypoint& from = m_currentTrack.waypoints[seg];
            const TrackWaypoint& to = GetWaypoint(seg + 1);
            const float dx = to.x - from.x;
            const float dy = to.y - from.y;
            const float dz = to.z - from.z;
            const float horizLen = std::hypot(dx, dz);
            if (horizLen <= 1.0e-3f)
            {
                continue;
            }
            const float segLen3D = std::sqrt(dx * dx + dy * dy + dz * dz);
            const float yawRad = std::atan2(dx, dz);
            const float yawDeg = yawRad * 57.2957795f;
            const float pitchDeg = -std::atan2(dy, horizLen) * 57.2957795f;
            const float roadWidth = 0.5f * (from.width + to.width);
            const float midX = 0.5f * (from.x + to.x);
            const float midY = 0.5f * (from.y + to.y);
            const float midZ = 0.5f * (from.z + to.z);

            addMesh("Track_AsphaltSegment", "__spark_primitive_Cube.obj", {midX, midY - 0.05f, midZ},
                    {pitchDeg, yawDeg, 0.0f}, {roadWidth, 0.12f, segLen3D + 2.5f}, {0.19f, 0.20f, 0.22f, 1.0f});

            constexpr float kKerbWidth = 0.85f;
            const float kerbLateral = 0.5f * roadWidth + 0.5f * kKerbWidth;
            const float rightX = std::cos(yawRad);
            const float rightZ = -std::sin(yawRad);
            const float halfSegLen = 0.5f * segLen3D + 0.35f;

            for (uint32_t half = 0; half < 2; ++half)
            {
                const float t0 = (static_cast<float>(half) + 0.5f) * 0.5f;
                const float centerX = from.x + dx * t0;
                const float centerY = from.y + dy * t0 - 0.03f;
                const float centerZ = from.z + dz * t0;
                const bool redKerb = ((seg * 2u + half) % 2u) == 0u;
                const Spark::TemplateColorRgba kerbTint = redKerb ? Spark::TemplateColorRgba{0.86f, 0.22f, 0.18f, 1.0f}
                                                                  : Spark::TemplateColorRgba{0.95f, 0.95f, 0.93f, 1.0f};

                for (const float side : {-1.0f, 1.0f})
                {
                    addMesh(side < 0.0f ? "Track_Kerb_Left" : "Track_Kerb_Right", "__spark_primitive_Cube.obj",
                            {centerX + rightX * (side * kerbLateral), centerY, centerZ + rightZ * (side * kerbLateral)},
                            {pitchDeg, yawDeg, 0.0f}, {kKerbWidth, 0.16f, halfSegLen}, kerbTint);
                }
            }
        }

        // Meters, pivot at the ground-contact centre, front facing +Z (source Art/Blender/SparkGameRacing/
        // racing_kit.blend). Each prop is posed against the centerline segment under it: yaw 0 faces the driving
        // direction, yawOffset turns it from there, and localX offsets run across the prop's own width. The props
        // are set dressing only: the checkpoint sensor gates and the barrier walls are generated Jolt bodies
        // (BuildTrackColliders), and no prop carries a collider. The OBJ/MTL base colours render without a material.
        constexpr float kFaceTraffic = 3.14159265f; // gates face oncoming cars
        constexpr float kAlongTraffic = kFaceTraffic / 2.0f;
        auto place = [&](const char* name, const char* meshPath, float x, float z, float localX, float yawOffset)
        {
            const TrackProjection projection = ProjectOntoTrack(x, z);
            const TrackWaypoint& from = m_currentTrack.waypoints[projection.segment];
            const TrackWaypoint& to = GetWaypoint(projection.segment + 1);
            const float yaw = std::atan2(to.x - from.x, to.z - from.z) + yawOffset; // driving heading, 0 = +Z
            const float groundY = from.y + (to.y - from.y) * projection.t;

            addMesh(name, meshPath, {x + localX * std::cos(yaw), groundY, z - localX * std::sin(yaw)},
                    {0.0f, yaw * 57.2957795f, 0.0f}, {1, 1, 1});
        };

        for (const Checkpoint& cp : m_currentTrack.checkpoints)
        {
            if (cp.isFinishLine)
            {
                place("Track_StartGantry", "Assets/Models/Racing/Kit/start_gantry.obj", cp.x, cp.z, 0.0f, kFaceTraffic);
                place("Track_TyreStack_Left", "Assets/Models/Racing/Kit/tyre_stack.obj", cp.x, cp.z, -8.2f,
                      kFaceTraffic);
                place("Track_TyreStack_Right", "Assets/Models/Racing/Kit/tyre_stack.obj", cp.x, cp.z, 8.2f,
                      kFaceTraffic);
                const TrackProjection projection = ProjectOntoTrack(cp.x, cp.z);
                const TrackWaypoint& start = m_currentTrack.waypoints[projection.segment];
                const TrackWaypoint& next = GetWaypoint(projection.segment + 1);
                const float heading = std::atan2(next.x - start.x, next.z - start.z);
                const float rightX = std::cos(heading);
                const float rightZ = -std::sin(heading);
                const float forwardX = std::sin(heading);
                const float forwardZ = std::cos(heading);
                const float ground = start.y + (next.y - start.y) * projection.t;
                // Keep the timing bridge on the graded finish straight. On the point-to-point track
                // the approach ends at the finish line, so dress the incoming side of the gate.
                const float run = m_currentTrack.layout == TrackLayout::PointToPoint ? -1.0f : 1.0f;
                const float grade =
                    (next.y - start.y) / (std::max)(0.01f, std::hypot(next.x - start.x, next.z - start.z));
                const auto offset = [&](float across, float along, float lift = 0.0f) -> Point
                {
                    return {cp.x + across * rightX + run * along * forwardX, ground + run * along * grade + lift,
                            cp.z + across * rightZ + run * along * forwardZ};
                };
                const float degrees = heading * 57.2957795f;
                // The lettering faces local -Z, on the gantry's unpainted panel above its lamps.
                addMesh("Track_SunreachWordmark", "Assets/Models/Racing/Sunreach/sunreach.obj", {cp.x, ground, cp.z},
                        {0, degrees, 0}, unit, white, 0.28f, false);
                addMesh("Track_TimingBridge", "Assets/Models/Racing/Kit/racing_start_finish_timing_gantry.obj",
                        offset(0, 24), {0, degrees + 180, 0}, {1.12f, 1, 1}, {0.46f, 0.84f, 1, 1}, 0.16f);
                addMesh("Track_ServiceBay", "Assets/Models/Racing/Kit/racing_pit_lane_service_bay.obj", offset(-12, 16),
                        {0, degrees + 90, 0}, {1, 1, 1}, {0.88f, 0.94f, 1, 1});
                addMesh("Track_Prototype", "Assets/Models/Racing/Kit/racing_aero_prototype_car.obj",
                        offset(-11.5f, 16, 0.18f), {0, degrees + 154, 0}, {1, 1, 1}, {1, 0.41f, 0.15f, 1});
                addMesh("Track_SplitTimeTower", "Assets/Models/Racing/Kit/racing_split_time_tower.obj", offset(14, 28),
                        {0, degrees + 180, 0}, {1, 1, 1});
                // Track-owned presentation, created only at track load and removed through RemoveTrackKit.
                for (const float side : {-1.0f, 1.0f})
                {
                    addMesh("Track_Grandstand", "Assets/Models/Racing/Kit/grandstand.obj",
                            {cp.x + side * 18.0f * rightX + 5.0f * forwardX, ground,
                             cp.z + side * 18.0f * rightZ + 5.0f * forwardZ},
                            {0.0f, heading * 57.2957795f + side * 90.0f, 0.0f}, {1.0f, 1.0f, 1.0f});
                    for (int row = 0; row < 5; ++row)
                    {
                        const float along = static_cast<float>(row) * 1.2f - 2.4f;
                        addMesh("Track_ApexTyreWall", "Assets/Models/Racing/Kit/tyre_stack.obj",
                                {cp.x + side * 9.0f * rightX + along * forwardX, ground,
                                 cp.z + side * 9.0f * rightZ + along * forwardZ},
                                {0.0f, heading * 57.2957795f, 0.0f}, {1, 1, 1});
                    }
                }
                addMesh("Track_PitApron", "__spark_primitive_Cube.obj",
                        {cp.x + 11.8f * rightX + 15.4f * forwardX, ground - 0.065f,
                         cp.z + 11.8f * rightZ + 15.4f * forwardZ},
                        {0, heading * 57.2957795f, 0}, {5.6f, 0.12f, 20}, {0.29f, 0.33f, 0.38f, 1});
                constexpr std::array<Spark::TemplateColorRgba, 3> pitLiveries{
                    {{0.94f, 0.23f, 0.18f, 1}, {0.15f, 0.72f, 0.98f, 1}, {0.98f, 0.76f, 0.15f, 1}}};
                for (size_t car = 0; car < pitLiveries.size(); ++car)
                {
                    const float along = 10.0f + static_cast<float>(car) * 5.4f;
                    addMesh(
                        "Track_PitDisplayCar", "Assets/Models/Racing/Kit/race_car.obj",
                        {cp.x + 11.8f * rightX + along * forwardX, ground, cp.z + 11.8f * rightZ + along * forwardZ},
                        {0.0f, heading * 57.2957795f, 0.0f}, {1, 1, 1}, pitLiveries[car]);
                }
            }
            else
            {
                place("Track_CheckpointArch", "Assets/Models/Racing/Kit/checkpoint_arch.obj", cp.x, cp.z, 0.0f,
                      kFaceTraffic);
                place("Track_Cone_Left", "Assets/Models/Racing/Kit/traffic_cone.obj", cp.x, cp.z, -6.8f, kFaceTraffic);
                place("Track_Cone_Right", "Assets/Models/Racing/Kit/traffic_cone.obj", cp.x, cp.z, 6.8f, kFaceTraffic);
            }
        }
        for (const TrackHazard& hazard : m_currentTrack.hazards)
        {
            if (hazard.type == TrackHazard::Type::Barrier)
            {
                // Runs along the traffic so it reads as a wall to steer around.
                place("Track_BarrierSegment", "Assets/Models/Racing/Kit/barrier_segment.obj", hazard.x, hazard.z, 0.0f,
                      kAlongTraffic);
            }
            else if (hazard.type == TrackHazard::Type::OilSlick)
            {
                // Warning cones either side of the slick.
                place("Track_Cone_Slick", "Assets/Models/Racing/Kit/traffic_cone.obj", hazard.x, hazard.z,
                      -(hazard.radius + 1.0f), 0.0f);
                place("Track_Cone_Slick", "Assets/Models/Racing/Kit/traffic_cone.obj", hazard.x, hazard.z,
                      hazard.radius + 1.0f, 0.0f);
            }
        }

        Spark::ModuleLog::Info(m_context, "Racing track '{}': placed {} kit props from Assets/Models/Racing/Kit",
                               m_currentTrack.name.c_str(), GetLiveKitPropCount());
        Spark::ModuleLog::Info(m_context, "{}",
                               "[Racing Track] Placed " + std::to_string(GetLiveKitPropCount()) +
                                   " kit props from Assets/Models/Racing/Kit");
    }

    void RacingTrackSystem::RemoveTrackKit()
    {
        // The owner probes expire with the old world, even if the context has already switched.
        if (m_kitWorld && m_kitAlive && *m_kitAlive)
        {
            for (uint32_t entityId : m_kitEntities)
            {
                Spark::NativeDiagnostics::WorldDestroyOwnedByNonce(*m_kitWorld, entityId,
                                                                   reinterpret_cast<uintptr_t>(this));
            }
        }
        m_kitWorld = nullptr;
        m_kitAlive.reset();
        m_kitEntities.clear();
    }

    std::size_t RacingTrackSystem::GetLiveKitPropCount() const
    {
        if (!m_context || m_context->GetWorld() != m_kitWorld || !m_kitWorld || !m_kitAlive || !*m_kitAlive)
        {
            return 0;
        }
        const auto owner = reinterpret_cast<uintptr_t>(this);
        std::size_t count = 0;
        for (const auto entity : m_kitEntities)
        {
            if (Spark::NativeDiagnostics::WorldIsOwnedByNonce(*m_kitWorld, entity, owner) &&
                Spark::NativeDiagnostics::WorldHasMesh(*m_kitWorld, entity))
            {
                ++count;
            }
        }
        return count;
    }

    std::string RacingTrackSystem::GetTrackListString() const
    {
        std::string result = "Tracks (" + std::to_string(m_tracks.size()) + "):\n";
        for (const auto& t : m_tracks)
        {
            result += "  [" + std::to_string(t.id) + "] " + t.name;
            result += " | Waypoints: " + std::to_string(t.waypoints.size());
            result += " | Checkpoints: " + std::to_string(t.checkpoints.size());
            result += " | Hazards: " + std::to_string(t.hazards.size());
            result += "\n";
        }
        if (!m_currentTrack.name.empty())
        {
            result += "Active: " + m_currentTrack.name + "\n";
        }
        return result;
    }

    void RacingTrackSystem::BuildDemoTracks()
    {
        m_tracks.push_back(CreateCircuitTrack());
        m_tracks.push_back(CreatePointToPointTrack());
        m_tracks.push_back(CreateFigure8Track());
    }

    TrackData RacingTrackSystem::CreateCircuitTrack() const
    {
        TrackData track{};
        track.id = 1;
        track.name = "Sunset Circuit";
        track.layout = TrackLayout::Circuit;
        track.totalLaps = 3;

        // Oval-ish circuit defined by waypoints around an ellipse
        constexpr int numPoints = 24;
        constexpr float radiusX = 200.0f;
        constexpr float radiusZ = 120.0f;
        constexpr float pi = 3.14159265f;

        for (int i = 0; i < numPoints; ++i)
        {
            float angle = (static_cast<float>(i) / numPoints) * 2.0f * pi;
            TrackWaypoint wp{};
            wp.x = std::cos(angle) * radiusX;
            wp.z = std::sin(angle) * radiusZ;
            wp.y = 0.0f;
            wp.width = 14.0f;
            wp.surface = SurfaceType::Asphalt;
            track.waypoints.push_back(wp);
        }

        // Place checkpoints at quarter intervals
        for (int i = 0; i < 4; ++i)
        {
            int wpIdx = (i * numPoints) / 4;
            Checkpoint cp{};
            cp.index = static_cast<uint32_t>(i);
            cp.x = track.waypoints[wpIdx].x;
            cp.y = track.waypoints[wpIdx].y;
            cp.z = track.waypoints[wpIdx].z;
            cp.isFinishLine = (i == 0);
            track.checkpoints.push_back(cp);
        }

        // Add a couple of hazards
        TrackHazard oil{};
        oil.type = TrackHazard::Type::OilSlick;
        oil.x = track.waypoints[6].x + 3.0f;
        oil.z = track.waypoints[6].z;
        oil.radius = 4.0f;
        track.hazards.push_back(oil);

        TrackHazard boost{};
        boost.type = TrackHazard::Type::SpeedBoost;
        boost.x = track.waypoints[18].x;
        boost.z = track.waypoints[18].z;
        boost.radius = 3.0f;
        track.hazards.push_back(boost);

        return track;
    }

    TrackData RacingTrackSystem::CreatePointToPointTrack() const
    {
        TrackData track{};
        track.id = 2;
        track.name = "Mountain Pass";
        track.layout = TrackLayout::PointToPoint;
        track.totalLaps = 1;

        // Winding path with elevation
        const float segments[][3] = {
            {0.0f, 0.0f, 0.0f},      {50.0f, 2.0f, 30.0f},    {120.0f, 5.0f, 80.0f},   {180.0f, 10.0f, 60.0f},
            {220.0f, 15.0f, 100.0f}, {280.0f, 20.0f, 150.0f}, {320.0f, 18.0f, 200.0f}, {350.0f, 12.0f, 260.0f},
            {300.0f, 8.0f, 310.0f},  {250.0f, 5.0f, 350.0f},  {200.0f, 2.0f, 380.0f},  {150.0f, 0.0f, 400.0f},
        };

        for (const auto& seg : segments)
        {
            TrackWaypoint wp{};
            wp.x = seg[0];
            wp.y = seg[1];
            wp.z = seg[2];
            wp.width = 12.0f;
            wp.surface = SurfaceType::Asphalt;
            track.waypoints.push_back(wp);
        }

        // Dirt section in the middle
        track.waypoints[4].surface = SurfaceType::Dirt;
        track.waypoints[5].surface = SurfaceType::Dirt;
        track.waypoints[6].surface = SurfaceType::Gravel;

        // Checkpoints at the start, the midpoint, and the finish at the final waypoint
        const auto lastWaypoint = static_cast<uint32_t>(track.waypoints.size() - 1);
        for (uint32_t i = 0; i < 3; ++i)
        {
            const uint32_t wpIdx = (i * lastWaypoint) / 2;
            Checkpoint cp{};
            cp.index = i;
            cp.x = track.waypoints[wpIdx].x;
            cp.y = track.waypoints[wpIdx].y;
            cp.z = track.waypoints[wpIdx].z;
            cp.isFinishLine = (i == 2);
            track.checkpoints.push_back(cp);
        }

        return track;
    }

    TrackData RacingTrackSystem::CreateFigure8Track() const
    {
        TrackData track{};
        track.id = 3;
        track.name = "Crossover Arena";
        track.layout = TrackLayout::Figure8;
        track.totalLaps = 5;

        // Lemniscate of Gerono: one continuous line that crosses itself at the origin, so the lap runs
        // start/finish -> left lobe -> back through the crossing -> right lobe -> start/finish.
        constexpr int numPoints = 32;
        constexpr float halfLength = 160.0f;
        constexpr float pi = 3.14159265f;

        for (int i = 0; i < numPoints; ++i)
        {
            const float t = (static_cast<float>(i) / numPoints) * 2.0f * pi;
            TrackWaypoint wp{};
            wp.x = -halfLength * std::sin(t);
            wp.z = halfLength * std::sin(t) * std::cos(t);
            wp.width = 12.0f;
            wp.surface = SurfaceType::Asphalt;
            track.waypoints.push_back(wp);
        }

        // Checkpoints at the crossing (start/finish) and the far end of each lobe, in driving order
        Checkpoint cpCenter{};
        cpCenter.index = 0;
        cpCenter.x = 0.0f;
        cpCenter.z = 0.0f;
        cpCenter.isFinishLine = true;
        track.checkpoints.push_back(cpCenter);

        Checkpoint cpLeft{};
        cpLeft.index = 1;
        cpLeft.x = -halfLength;
        cpLeft.z = 0.0f;
        track.checkpoints.push_back(cpLeft);

        Checkpoint cpRight{};
        cpRight.index = 2;
        cpRight.x = halfLength;
        cpRight.z = 0.0f;
        track.checkpoints.push_back(cpRight);

        // Barrier at the crossing point
        TrackHazard barrier{};
        barrier.type = TrackHazard::Type::Barrier;
        barrier.x = 5.0f;
        barrier.z = 5.0f;
        barrier.radius = 2.0f;
        track.hazards.push_back(barrier);

        return track;
    }

    void RacingTrackSystem::RenderDebugUI()
    {
#ifdef SPARK_HAS_IMGUI
        if (!ImGui::CollapsingHeader("Racing Track"))
        {
            return;
        }

        ImGui::Text("Available Tracks: %zu", m_tracks.size());
        ImGui::Text("Current: %s", m_currentTrack.name.c_str());
        ImGui::Text("Layout: %s", m_currentTrack.layout == TrackLayout::Circuit        ? "Circuit"
                                  : m_currentTrack.layout == TrackLayout::PointToPoint ? "Point-to-Point"
                                                                                       : "Figure-8");
        ImGui::Text("Waypoints: %zu", m_currentTrack.waypoints.size());
        ImGui::Text("Checkpoints: %zu", m_currentTrack.checkpoints.size());
        ImGui::Text("Hazards: %zu", m_currentTrack.hazards.size());
        ImGui::Text("Laps: %u", m_currentTrack.totalLaps);
        ImGui::Text("Live stage meshes: %zu", GetLiveKitPropCount());

        ImGui::Separator();

        // Track selector
        for (size_t i = 0; i < m_tracks.size(); ++i)
        {
            if (ImGui::Button(m_tracks[i].name.c_str()))
            {
                LoadDemoTrack(static_cast<uint32_t>(i));
            }
            if (i < m_tracks.size() - 1)
            {
                ImGui::SameLine();
            }
        }
#endif
    }

} // namespace Racing
