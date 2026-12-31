#include "Fracture.h"

#include <Jolt/Jolt.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <numbers>
#include <random>
#include <stdexcept>
#include <string>

namespace
{
    using namespace JPH;
    constexpr unsigned Hz = 120, Steps = 8 * Hz;
    constexpr float Impact = 16.f, WaveSpeed = 24.f, Pi = std::numbers::pi_v<float>;
    constexpr float HitLead = .005f, HitLifetime = 1.6f;
    constexpr ObjectLayer Fixed = 0, Moving = 1;

    float SplashSize(float mass, float speed)
    {
        return std::min(1.65f, .09f + .34f * std::pow(.0005f * mass * speed * speed, .33f));
    }

    // The standalone renderer normally initializes only Spark's graphics backend.
    struct JoltScope
    {
        bool owner = Factory::sInstance == nullptr;
        JoltScope()
        {
            if (!JPH::VerifyJoltVersionID())
                throw std::runtime_error("Cinderfall headers and linked Jolt library have incompatible build options");
            if (owner)
            {
                RegisterDefaultAllocator();
                Factory::sInstance = new Factory;
                RegisterTypes();
            }
        }
        ~JoltScope()
        {
            if (owner)
            {
                UnregisterTypes();
                delete Factory::sInstance;
                Factory::sInstance = nullptr;
            }
        }
    };

    struct Contacts final : ContactListener
    {
        unsigned floor = 0, pillars = 0, pairs = 0;

        struct Hit
        {
            unsigned tick;
            RVec3 point;
            float speed, mass;
        };
        unsigned tick = 0;
        std::filesystem::path path;
        std::vector<Hit> hits;

        Contacts()
        {
#ifdef _WIN32
            size_t length = 0;
            if (_wgetenv_s(&length, nullptr, 0, L"CINDER_CONTACTS"))
                throw std::runtime_error("Cannot read CINDER_CONTACTS");
            if (length > 1)
            {
                std::wstring name(length, L'\0');
                if (_wgetenv_s(&length, name.data(), name.size(), L"CINDER_CONTACTS"))
                    throw std::runtime_error("Cannot read CINDER_CONTACTS");
                path = name.c_str();
            }
#else
            if (const char* name = std::getenv("CINDER_CONTACTS"))
                path = name;
#endif
            hits.reserve(Fracture::Count * 4);
        }

        void OnContactAdded(const Body& a, const Body& b, const ContactManifold& contact, ContactSettings&) override
        {
            if (!a.IsStatic() && !b.IsStatic())
                ++pairs;
            else if ((a.IsStatic() ? a : b).GetUserData() == 1)
                ++pillars;
            else
            {
                ++floor;

                // Keep the strongest closing point per manifold above 5 m/s for
                // both spray and CSV. Ignore sliding and quiet settling.
                constexpr float minSpeed = 5.f;
                float speed = minSpeed;
                RVec3 point = RVec3::sZero();
                for (unsigned i = 0; i < contact.mRelativeContactPointsOn1.size(); ++i)
                {
                    const auto pa = contact.GetWorldSpaceContactPointOn1(i);
                    const auto pb = contact.GetWorldSpaceContactPointOn2(i);
                    const Vec3 relative = a.GetPointVelocity(pa) - b.GetPointVelocity(pb);
                    const float closing = relative.Dot(contact.mWorldSpaceNormal);
                    if (closing > speed)
                    {
                        speed = closing;
                        point = a.IsStatic() ? pa : pb;
                    }
                }
                if (speed > minSpeed)
                {
                    const Body& shard = a.IsStatic() ? b : a;
                    hits.push_back({tick, point, speed, 1.f / shard.GetMotionProperties()->GetInverseMass()});
                }
            }
        }

        // Keep the complete energy-ordered list. The shader can reject dry
        // hits without losing a weaker molten contact in the same cluster.
        void GroupImpacts(std::vector<ImpactGroup>& groups) const
        {
            if (hits.empty() || !(SplashSize(20.f, 10.f) > SplashSize(10.f, 10.f)) ||
                !(SplashSize(10.f, 20.f) > SplashSize(10.f, 10.f)))
                throw std::runtime_error("Missing Jolt hits or invalid mass/speed response");
            std::vector<const Hit*> ranked;
            ranked.reserve(hits.size());
            for (const auto& hit : hits)
                ranked.push_back(&hit);
            std::stable_sort(ranked.begin(), ranked.end(), [](const Hit* a, const Hit* b) {
                return a->mass * a->speed * a->speed > b->mass * b->speed * b->speed;
            });

            struct Anchor
            {
                size_t group;
                float radiusSquared;
            };
            constexpr unsigned gap = Hz / 4;
            std::vector<std::vector<Anchor>> byTick(Steps + 1);
            for (const Hit* hit : ranked)
            {
                const float x = hit->point.GetX(), z = hit->point.GetZ();
                const unsigned first = hit->tick - std::min(gap, hit->tick);
                const unsigned last = std::min(hit->tick + gap, Steps);
                size_t index = groups.size();
                for (unsigned t = first; t <= last && index == groups.size(); ++t)
                {
                    for (const auto& anchor : byTick[t])
                    {
                        const auto& center = groups[anchor.group].members.front().center;
                        const float dx = x - center[0], dz = z - center[2];
                        if (dx * dx + dz * dz < anchor.radiusSquared)
                        {
                            index = anchor.group;
                            break;
                        }
                    }
                }
                if (index == groups.size())
                {
                    // Keep more detail near the late camera orbit around (-4,-14).
                    const float radius = std::min(4.2f, .6f + .08f * std::hypot(x + 4.f, z + 14.f));
                    byTick[hit->tick].push_back({index, radius * radius});
                    groups.push_back({hit->tick, hit->tick, 0, {}});
                }
                auto& group = groups[index];
                group.firstTick = std::min(group.firstTick, hit->tick);
                group.lastTick = std::max(group.lastTick, hit->tick);
                const float time = static_cast<float>(Impact + double(hit->tick) / Hz);
                const unsigned key = static_cast<unsigned>(hit - hits.data()) * 2654435761u;
                const float seed = float(key >> 8) / 16777216.f;
                group.members.push_back({{x, hit->point.GetY(), z}, SplashSize(hit->mass, hit->speed),
                                         {time, hit->mass, hit->speed, seed}, 0, 0, 0, 0});
            }
        }

        void WriteHits() const
        {
            if (path.empty())
                return;
            if (hits.empty())
                throw std::runtime_error("No audible Jolt floor impacts for CINDER_CONTACTS");
            std::ofstream file(path);
            file << "time,x,y,z,speed,mass\n";
            for (const auto& hit : hits)
                file << std::format("{:.6f},{},{},{},{},{}\n", Impact + double(hit.tick) / Hz,
                                    hit.point.GetX(), hit.point.GetY(), hit.point.GetZ(), hit.speed, hit.mass);
            file.close();
            if (!file)
                throw std::runtime_error("Cannot write CINDER_CONTACTS output");
            std::cout << std::format("Jolt exported floor impacts={}\n", hits.size()) << std::flush;
        }
    };

    // Each live slot owns its full list from the earliest possible shutter
    // sample through the last plume. Never switch winners as members age out.
    struct HitPeak
    {
        unsigned tick, slots, members;
    };

    HitPeak ScheduleImpacts(std::vector<ImpactGroup>& groups, size_t candidates)
    {
        std::stable_sort(groups.begin(), groups.end(), [](const ImpactGroup& a, const ImpactGroup& b) {
            return a.firstTick < b.firstTick;
        });
        constexpr unsigned overlap = static_cast<unsigned>((HitLifetime + HitLead) * Hz);
        std::vector<unsigned> available(Fracture::HitCapacity);
        std::vector<unsigned> slots(Steps + overlap + 1), payload(slots.size());
        size_t packed = 0, largest = 0;
        for (auto& group : groups)
        {
            auto slot = std::find_if(available.begin(), available.end(),
                                     [&](unsigned next) { return next <= group.firstTick; });
            if (slot == available.end())
                throw std::runtime_error("Jolt impact groups exceed shader slot capacity");
            group.slot = static_cast<unsigned>(slot - available.begin());
            *slot = group.lastTick + overlap + 1;
            packed += group.members.size();
            largest = std::max(largest, group.members.size());
            for (unsigned tick = group.firstTick; tick < *slot; ++tick)
            {
                ++slots[tick];
                payload[tick] += static_cast<unsigned>(group.members.size());
            }
        }
        const auto peak = std::max_element(slots.begin(), slots.end());
        const auto peakTick = static_cast<unsigned>(peak - slots.begin());
        const auto maxPayload = *std::max_element(payload.begin(), payload.end());
        std::cout << std::format("Jolt impact candidates={} clustered={} retained={} peak={} discarded={} "
                                 "peak_payload={} largest_group={}\n",
                                 candidates, packed - groups.size(), groups.size(), *peak, candidates - packed,
                                 maxPayload, largest) << std::flush;
        if (packed != candidates || maxPayload > Fracture::PayloadCapacity)
            throw std::runtime_error("Incomplete Jolt impact payload or shader capacity exceeded");
        return {peakTick, *peak, payload[peakTick]};
    }

    // The settled surface from basaltHeight and basaltFault in Basalt.hlsli.
    // The short-lived pressure crest is visual only.
    float BasinHeight(float x, float z)
    {
        const float distance = std::sqrt(x * x + z * z + 25.f);
        const auto smooth = [distance](float lo, float hi) {
            const float t = std::clamp((distance - lo) / (hi - lo), 0.f, 1.f);
            return t * t * (3.f - 2.f * t);
        };
        const float basin = -1.95f + 2.66f * smooth(5.f, 14.f) - .71f * smooth(14.f, 20.f);
        const float u = .94f * x + .342f * z;
        const float v = -.342f * x + .94f * z;
        const float edgeX = std::abs(std::remainder(u + .32f * std::abs(v), 5.1f));
        const float edgeZ = std::abs(std::remainder(v - .24f * std::abs(u + 1.6f), 6.2f));
        return basin - .44f * std::max(0.f, 1.f - std::min(edgeX, edgeZ));
    }

    RefConst<Shape> BasinCollider()
    {
        constexpr unsigned size = 512;
        constexpr float pitch = .25f, origin = -.5f * (size - 1) * pitch;
        std::vector<float> samples(size * size);
        for (unsigned z = 0; z < size; ++z)
            for (unsigned x = 0; x < size; ++x)
                samples[z * size + x] = BasinHeight(origin + x * pitch, origin + z * pitch);
        const auto result = HeightFieldShapeSettings(samples.data(), Vec3(origin, 0, origin),
                                                     Vec3(pitch, 1, pitch), size).Create();
        if (result.HasError())
            throw std::runtime_error(result.GetError().c_str());
        return result.Get();
    }

    // Invert relicDial's world-to-local rotations at impact. Positive XZ in HLSL
    // rotates about negative Y, unlike its XY and YZ plane conventions.
    Quat Dial(unsigned ring)
    {
        constexpr float a = Impact * .261799388f;
        const auto z = [](float angle) { return Quat::sRotation(Vec3::sAxisZ(), angle); };
        const auto x = [](float angle) { return Quat::sRotation(Vec3::sAxisX(), angle); };
        if (ring == 0)
            return z(-.32f - .25f * std::cos(a)) * x(-.41f * std::sin(a + .4f)) * z(a);
        if (ring == 1)
            return z(-.55f - a) * Quat::sRotation(Vec3::sAxisY(), 1.07f + .41f * std::sin(2 * a)) * z(-2 * a);
        return z(a - 1.2f) * x(-.94f - .39f * std::cos(a)) * z(2 * a);
    }

    struct Blast
    {
        std::mt19937 seed{0xc1de};
        float Random() { return float(seed() >> 8) / 16777216.f; }

        template <typename Emit>
        void Rings(Emit emit)
        {
            constexpr float radius[] = {3.04f * .88f, 2.57f * .85f, 2.10f * .82f};
            for (unsigned ring = 0; ring < 3; ++ring)
            {
                const Quat dial = Dial(ring);
                for (unsigned i = 0; i < 16; ++i)
                {
                    const Quat sector = dial * Quat::sRotation(Vec3::sAxisZ(), i * Pi / 8);
                    const Vec3 radial = sector * Vec3::sAxisX();
                    const Vec3 tangent = sector * Vec3::sAxisY();
                    const float speed = 7.2f + 3.1f * Random();
                    const float lift = 1.5f + 3.f * Random();
                    const Vec3 velocity = speed * radial + lift * Vec3::sAxisY() + (ring == 1 ? -2.f : 2.f) * tangent;
                    // Trim the chord ends to leave a gap even on the inner edge.
                    emit(Vec3(0, 5, 0) + radius[ring] * radial, sector * Quat::sRotation(Vec3::sAxisZ(), Pi / 2),
                         Vec3(.175f * radius[ring], .112f, .072f), velocity, true);
                }
            }
        }

        // Pressure comes from the relic, not from the axis of the shaft. Use
        // the surface normal for dispersion, keeping the whole fan outbound.
        Vec3 Launch(Vec3 center, Vec3 normal, float scatter)
        {
            const Vec3 radius(center.GetX(), 0, center.GetZ());
            const float distance = radius.Length();
            const Vec3 outward = radius / distance;
            const Vec3 crosswind = Vec3::sAxisY().Cross(outward);
            const float speed = 16.f - .22f * (distance - 7.65f) + (Random() - .5f) * 5.f;
            const float lift = 4.f + .27f * center.GetY() + (Random() - .5f) * (4.f + scatter);
            const float spread = (Random() - .5f) * (5.f + scatter) + scatter * normal.Dot(crosswind);
            const float drive = speed + scatter * (.32f + normal.Dot(outward));
            return drive * outward + spread * crosswind + lift * Vec3::sAxisY();
        }

        // Chips shear off the jacket. Offset successive rows to avoid regular
        // radial spokes and give small splinters a wider cone than the blocks.
        template <typename Emit>
        void Spall(Vec3 base, Emit emit)
        {
            for (unsigned row = 0; row < 16; ++row)
            {
                const float phase = Random();
                for (unsigned j = 0; j < 32; ++j)
                {
                    const float angle = (j + phase) * Pi / 16;
                    const Quat rotation = Quat::sRotation(Vec3::sAxisY(), angle);
                    const Vec3 normal = rotation * Vec3::sAxisZ();
                    const Vec3 center = base + (.88f + .09f * Random()) * normal +
                                        (1.88f + .68f * row + .27f * Random()) * Vec3::sAxisY();
                    const Vec3 extent{.032f + .044f * Random(), .05f + .065f * Random(), .032f + .036f * Random()};
                    emit(center, rotation, extent, Launch(center, normal, 9.f), false);
                }
            }
        }

        template <typename Emit>
        void Masonry(Vec3 base, Emit emit)
        {
            // Sixteen full drums, each with eight facing stones. The renderer
            // bevels the YZ corners, so point the long local X axis up the pier.
            for (unsigned row = 0; row < 16; ++row)
            {
                const Vec3 center = base + (2.02f + .68f * row) * Vec3::sAxisY();
                const float phase = Random() * Pi / 2;
                const Quat yaw = Quat::sRotation(Vec3::sAxisY(), phase);
                const float radius = .37f + .045f * Random();
                emit(center, yaw * Quat::sRotation(Vec3::sAxisZ(), Pi / 2), Vec3(.32f, radius, radius),
                     Launch(center, Vec3::sZero(), 0.f), false);
                for (unsigned j = 0; j < 8; ++j)
                {
                    const Quat facing = Quat::sRotation(Vec3::sAxisY(), phase + j * Pi / 4);
                    const Vec3 normal = facing * Vec3::sAxisZ();
                    const float depth = .094f + .037f * Random();
                    const float inner = radius * (j % 2 ? 1.415f : 1.f) + .018f;
                    const Vec3 stone = center + (inner + depth) * normal;
                    const Vec3 extent{.151f + .046f * Random(), .2f + .104f * Random(), depth};
                    emit(stone, facing, extent, Launch(stone, normal, 5.f), false);
                }
            }
        }

        // Follow the two circle sections in Masonry.hlsli. Split the pointed
        // arch at the crown so each half travels with its own springing pier.
        template <typename Emit>
        void Arches(Vec3 base, Emit emit)
        {
            for (float sign : {-1.f, 1.f})
            {
                if (sign * base.GetZ() >= 17.5f)
                    continue;
                for (unsigned i = 0; i < 4; ++i)
                {
                    const float angle = .67f + (i + .5f) * .158f;
                    const Vec3 stone = base + Vec3(0, 7.4f + 4.65f * std::sin(angle),
                                                   sign * 4.65f * (1.f - std::cos(angle)));
                    const Quat slope = Quat::sRotation(Vec3::sAxisX(), sign * angle);
                    emit(stone, slope, Vec3(.43f, .33f, .32f), Launch(stone, Vec3::sZero(), 0.f), false);
                }
            }

            const float side = base.GetX() < 0 ? -1.f : 1.f;
            for (unsigned i = 0; i < 16; ++i)
            {
                const float angle = .66f + (i + .5f) * .185f;
                const Vec3 stone = base + Vec3(side * (6.5f - 6.55f * std::cos(angle)),
                                               4.8f + 6.55f * std::sin(angle), 0);
                const Quat slope = Quat::sRotation(Vec3::sAxisZ(), side * (Pi / 2 - angle));
                emit(stone, slope, Vec3(.56f, .32f, .32f), Launch(stone, Vec3::sZero(), 0.f), false);
            }
        }
    };
}

Fracture::Fracture()
{
    using namespace JPH;
    const auto start = std::chrono::steady_clock::now();
    JoltScope scope;
    JobSystemSingleThreaded jobs(2048);
    TempAllocatorImplWithMallocFallback scratch(16 << 20);
    BroadPhaseLayerInterfaceTable layers(2, 2);
    layers.MapObjectToBroadPhaseLayer(Fixed, BroadPhaseLayer(0));
    layers.MapObjectToBroadPhaseLayer(Moving, BroadPhaseLayer(1));
    ObjectLayerPairFilterTable pairs(2);
    pairs.EnableCollision(Moving, Fixed);
    pairs.EnableCollision(Moving, Moving);
    ObjectVsBroadPhaseLayerFilterTable filter(layers, 2, pairs, 2);
    Contacts contacts;
    PhysicsSystem world;
    world.Init(Count + 32, 1, 131072, 65536, layers, filter, pairs);
    world.SetContactListener(&contacts);
    auto& bodies = world.GetBodyInterface();
    const auto anchor = [&](const Shape* shape, Vec3 center, unsigned tag) {
        BodyCreationSettings body(shape, center, Quat::sIdentity(), EMotionType::Static, Fixed);
        body.mUserData = tag;
        if (bodies.CreateAndAddBody(body, EActivation::DontActivate).IsInvalid())
            throw std::runtime_error("Cannot add fracture collider");
    };
    anchor(BasinCollider(), Vec3::sZero(), 0);
    for (float x : {-6.8f, 6.8f})
        for (float z : {-17.5f, -10.5f, -3.5f, 3.5f, 10.5f, 17.5f})
        {
            anchor(new CylinderShape(1.28f, .93f), Vec3(x, .3f, z), 1);
            anchor(new CylinderShape(1.f, .64f), Vec3(std::copysign(18.48f, x), .52f, z), 1);
        }

    Blast blast;
    std::vector<BodyID> ids;
    frames.resize((Steps + 1) * Count);
    unsigned peak = 0;
    for (unsigned tick = 0; tick <= Steps; ++tick)
    {
        const auto emit = [&](Vec3 center, Quat rotation, Vec3 extent, Vec3 velocity, bool gold) {
            if (!gold && !(center.GetX() * velocity.GetX() + center.GetZ() * velocity.GetZ() > 0.f))
                throw std::runtime_error("Masonry launched toward the relic");
            BodyCreationSettings body(new BoxShape(extent, .02f), center, rotation.Normalized(), EMotionType::Dynamic,
                                      Moving);
            body.mLinearVelocity = velocity;
            const float spin = extent.GetZ() > .3f ? 10.f : 28.f;
            body.mAngularVelocity = Vec3{blast.Random() - .5f, blast.Random() - .5f, blast.Random() - .5f} * spin;
            body.mFriction = .58f;
            body.mRestitution = gold ? .55f : .34f;
            body.mMotionQuality = EMotionQuality::LinearCast;
            const BodyID id = bodies.CreateAndAddBody(body, EActivation::Activate);
            if (id.IsInvalid() || ids.size() >= Count)
                throw std::runtime_error("Cannot add fracture shard");
            ids.push_back(id);
            pieces.push_back({tick, extent.GetX(), extent.GetY(), extent.GetZ(), gold ? 1.f : 2.f});
        };
        if (tick == 0)
            blast.Rings(emit);
        for (float z : {3.5f, 10.5f, 17.5f})
        {
            if (tick == std::ceil(std::hypot(6.8f, z) * Hz / WaveSpeed))
                for (float x : {-6.8f, 6.8f})
                    for (float depth : {-z, z})
                    {
                        const Vec3 base(x, 0, depth);
                        blast.Masonry(base, emit);
                        blast.Arches(base, emit);
                        blast.Spall(base, emit);
                    }
        }

        peak = std::max(peak, world.GetNumActiveBodies(EBodyType::RigidBody));
        for (unsigned i = 0; i < ids.size(); ++i)
        {
            RVec3 p;
            Quat q;
            world.GetBodyInterfaceNoLock().GetPositionAndRotation(ids[i], p, q);
            frames[tick * Count + i] = {p.GetX(), p.GetY(), p.GetZ(), q.GetX(), q.GetY(), q.GetZ(), q.GetW()};
        }
        // A collision during this update first appears in the next recorded pose.
        contacts.tick = tick + 1;
        if (tick < Steps && world.Update(1.f / Hz, 1, &scratch, &jobs) != EPhysicsUpdateError::None)
            throw std::runtime_error("Jolt fracture update exceeded capacity");
    }
    const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start);
    std::cout << std::format("Jolt dynamic={} peak_active={} steps={} hz={} contacts_added={} floor={} pillars={} "
                             "shard_pairs={} bake_s={:.3f}\n",
                             ids.size(), peak, Steps, Hz, contacts.floor + contacts.pillars + contacts.pairs,
                             contacts.floor, contacts.pillars, contacts.pairs, elapsed.count()) << std::flush;
    if (ids.size() != Count || !contacts.floor || !contacts.pillars || !contacts.pairs)
        throw std::runtime_error("Incomplete fracture simulation");

    // Check actual solver poses after early collisions, not just launch inputs.
    // Sixteen drums and sixteen buttress blocks per pier, plus ten arches.
    unsigned heavy = 0, outbound = 0;
    for (unsigned i = 0; i < Count; ++i)
    {
        if (pieces[i].depth <= .3f)
            continue;
        const unsigned tick = pieces[i].birth;
        const Pose& startPose = frames[tick * Count + i];
        const Pose& after = frames[(tick + Hz / 4) * Count + i];
        const float travel = std::hypot(after.x, after.z) - std::hypot(startPose.x, startPose.z);
        ++heavy;
        outbound += travel > 2.f && after.y > startPose.y;
    }
    std::cout << std::format("Jolt heavy masonry={} outward_over_2m_and_rising_at_250ms={}\n", heavy, outbound)
              << std::flush;
    if (heavy != 12 * 32 + 10 * 8 || outbound * 10 < heavy * 9)
        throw std::runtime_error("Insufficient outward masonry motion after impact");

    // Exercise the capture clock through the public sampler, including the
    // exact 60 fps frame on which the outermost columns release (tick 94).
    contacts.GroupImpacts(impacts);
    const auto [peakTick, peakHits, peakMembers] = ScheduleImpacts(impacts, contacts.hits.size());
    std::vector<Shard> proof(SampleCount);
    Sample(Impact + float(peakTick) / Hz - .002f, proof);
    unsigned sampled = 0, members = 0;
    for (unsigned i = Count; i < CullCount; ++i)
    {
        const auto& header = proof[i];
        if (header.halfLength <= 0.f)
            continue;
        ++sampled;
        const auto offset = static_cast<unsigned>(header.halfWidth);
        const auto length = static_cast<unsigned>(header.halfDepth);
        if (offset < CullCount || offset >= SampleCount || !length || length > SampleCount - offset)
            throw std::runtime_error("Invalid Jolt impact header");
        members += length;
        float previousEnergy = 0.f;
        for (unsigned j = offset; j < offset + length; ++j)
        {
            const auto& hit = proof[j];
            const float energy = hit.rotation[1] * hit.rotation[2] * hit.rotation[2];
            if (hit.halfLength != SplashSize(hit.rotation[1], hit.rotation[2]) ||
                (j > offset && energy > previousEnergy))
                throw std::runtime_error("Invalid Jolt impact payload or energy ordering");
            previousEnergy = energy;
        }
    }
    if (!peakHits || sampled != peakHits || members != peakMembers)
        throw std::runtime_error("Missing sampled floor impacts at peak occupancy");
    Sample(1006.f / 60.f, proof);
    unsigned farCount = 0;
    for (unsigned i = 0; i < Count; ++i)
    {
        const bool far = pieces[i].birth == 94;
        farCount += far;
        if (far ? proof[i].halfLength != 0.f : !(proof[i].halfLength > 0.f))
            throw std::runtime_error("Unexpected fracture visibility at frame 1006");
    }
    Sample(1007.f / 60.f, proof);
    if (!farCount || farCount == Count ||
        !std::all_of(proof.begin(), proof.begin() + Count, [](const Shard& s) { return s.halfLength > 0.f; }))
        throw std::runtime_error("Missing fracture release at frame 1007");
    std::cout << std::format("Jolt 60 fps sample active[1006]={} active[1007]={} far={}\n",
                             Count - farCount, Count, farCount) << std::flush;
    contacts.WriteHits();
}

void Fracture::Sample(float absoluteSeconds, std::span<Shard> out) const
{
    if (out.size() != SampleCount)
        throw std::invalid_argument("Incorrect Cinderfall sample capacity");
    std::fill(out.begin() + Count, out.end(), Shard{});
    if (!(absoluteSeconds >= Impact))
    {
        std::fill_n(out.begin(), Count, Shard{});
        return;
    }

    unsigned offset = CullCount;
    for (const auto& group : impacts)
    {
        if (Impact + float(group.firstTick) / Hz > absoluteSeconds + HitLead)
            break;
        if (Impact + float(group.lastTick) / Hz < absoluteSeconds - HitLifetime)
            continue;
        if (group.members.size() > SampleCount - offset)
            throw std::runtime_error("Jolt impact payload overflow");
        auto& header = out[Count + group.slot];
        header.halfLength = 1.f;
        header.halfWidth = static_cast<float>(offset);
        header.halfDepth = static_cast<float>(group.members.size());
        std::copy(group.members.begin(), group.members.end(), out.begin() + offset);
        offset += static_cast<unsigned>(group.members.size());
    }

    // Rounded absolute float seconds can miss an exact tick by up to 0.000115.
    const float raw = std::min((absoluteSeconds - Impact) * Hz, float(Steps));
    const float nearest = std::round(raw);
    const float frame = std::abs(raw - nearest) <= .00013f ? nearest : raw;
    const unsigned tick = static_cast<unsigned>(frame);
    const float blend = frame - tick;
    const Pose* a = frames.data() + tick * Count;
    const Pose* b = tick == Steps ? a : a + Count;
    for (unsigned i = 0; i < Count; ++i)
    {
        const auto& part = pieces[i];
        if (tick < part.birth)
        {
            out[i] = {};
            continue;
        }
        const JPH::Quat from(a[i].qx, a[i].qy, a[i].qz, a[i].qw);
        const JPH::Quat to(b[i].qx, b[i].qy, b[i].qz, b[i].qw);
        const auto q = from.SLERP(to, blend);
        const float heat = std::exp2(-(frame - part.birth) / (Hz * (part.material == 1.f ? 1.8f : .83f)));
        out[i] = {{std::lerp(a[i].x, b[i].x, blend), std::lerp(a[i].y, b[i].y, blend),
                   std::lerp(a[i].z, b[i].z, blend)},
                  part.length, {q.GetX(), q.GetY(), q.GetZ(), q.GetW()}, part.width, part.depth, part.material, heat};
    }
}
