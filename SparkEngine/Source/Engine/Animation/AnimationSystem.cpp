/**
 * @file AnimationSystem.cpp
 * @brief AnimationManager (asset cache) and AnimationInstance (per-entity runtime update)
 *
 * Low-level evaluation code lives in:
 *   - SkeletalAnimation.cpp   — keyframe interpolation, clip sampling, blending, skinning
 *   - InverseKinematics.cpp   — TwoBoneIK, LookAtIK solvers
 *   - InverseKinematicsFABRIK.cpp — FABRIK solver
 *   - AnimationStateMachine.cpp — state machine transitions and crossfade
 */
#include "AnimationSystem.h"
#include "AnimationBinaryFormat.h"
#include "../../Core/Platform.h"
#include "../../Core/FaultIsolation.h"
#include "../../Utils/Validate.h"
#include "../../Graphics/GLTFAnimationLoader.h"
#include "../../Graphics/GLTFSkinnedMeshLoader.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <sstream>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>

using namespace DirectX;
namespace Spark::Animation
{

    namespace
    {
        /// Largest .skel or .sanim file the binary loaders will read. Far above any real skeleton
        /// or clip set; the decoders bound every allocation by the bytes actually read.
        constexpr std::uintmax_t kMaxAnimationAssetBytes = std::uintmax_t{256} * 1024u * 1024u;

        /// Read an animation asset whole. The stat is only a fast reject: the file can be replaced or
        /// keep growing after it, so the read itself is capped at the size stat reported plus one byte,
        /// and seeing that extra byte rejects the file.
        bool ReadAnimationAssetFile(const std::filesystem::path& path, const std::string& displayPath,
                                    std::vector<std::uint8_t>& bytes)
        {
            std::error_code ec;
            const std::uintmax_t fileSize = std::filesystem::file_size(path, ec);
            if (ec)
            {
                SPARK_LOG_WARN(LogCategory::Animation, "cannot stat '%s' (%s)", displayPath.c_str(),
                               ec.message().c_str());
                return false;
            }
            if (fileSize > kMaxAnimationAssetBytes)
            {
                SPARK_LOG_WARN(LogCategory::Animation, "'%s' is %llu bytes, above the %llu byte limit",
                               displayPath.c_str(), static_cast<unsigned long long>(fileSize),
                               static_cast<unsigned long long>(kMaxAnimationAssetBytes));
                return false;
            }
            std::ifstream file(path, std::ios::binary);
            if (!file.is_open())
            {
                SPARK_LOG_WARN(LogCategory::Animation, "cannot open '%s' (errno=%d)", displayPath.c_str(), errno);
                return false;
            }
            bytes.assign(static_cast<std::size_t>(fileSize) + 1u, 0u);
            file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            const auto bytesRead = static_cast<std::size_t>(file.gcount());
            if (bytesRead > fileSize)
            {
                SPARK_LOG_WARN(LogCategory::Animation, "'%s' grew while it was being read", displayPath.c_str());
                return false;
            }
            bytes.resize(bytesRead);
            return true;
        }

        /// Asset paths are UTF-8. Constructing a path from a narrow std::string would decode it with
        /// the Windows ANSI code page, so non-ASCII file names would not be found there.
        std::filesystem::path PathFromUtf8(const std::string& utf8)
        {
            return {std::u8string(utf8.begin(), utf8.end())};
        }

        /// .gltf and .glb go through the fail-closed glTF importers instead of the engine binary readers.
        bool IsGLTFPath(const std::filesystem::path& path)
        {
            const std::u8string utf8Extension = path.extension().u8string();
            std::string extension(utf8Extension.begin(), utf8Extension.end());
            std::transform(extension.begin(), extension.end(), extension.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return extension == ".gltf" || extension == ".glb";
        }
    } // namespace

    // ============================================================================
    // AnimationManager
    // ============================================================================

    AnimationManager& AnimationManager::GetInstance()
    {
        static AnimationManager instance;
        return instance;
    }

    std::shared_ptr<Skeleton> AnimationManager::LoadSkeleton(const std::string& filepath)
    {
        auto it = m_skeletons.find(filepath);
        if (it != m_skeletons.end())
            return it->second;

        auto skeleton = std::make_shared<Skeleton>();
        skeleton->name = filepath;

        const std::filesystem::path path = PathFromUtf8(filepath);
        if (IsGLTFPath(path))
        {
            // The skin is read through the same validation as the skinned mesh, so a skeleton is
            // only accepted from a file whose geometry and weights would also import.
            Spark::Graphics::Detail::GLTFSkinnedMeshData imported;
            std::string error;
            if (!Spark::Graphics::Detail::LoadGLTFSkinnedMesh(path, imported, error))
            {
                SPARK_LOG_ERROR(LogCategory::Animation, "Failed to load glTF skeleton '%s': %s; result is not cached",
                                filepath.c_str(), error.c_str());
                return skeleton;
            }
            *skeleton = std::move(imported.skeleton);
            skeleton->name = filepath;
            m_skeletons[filepath] = skeleton;
            SPARK_LOG_INFO(LogCategory::Animation, "Loaded glTF skeleton '%s' (%zu bones)", filepath.c_str(),
                           skeleton->bones.size());
            return skeleton;
        }

        // A failed load is reported as a failure and not memoised: caching it would make a later
        // repaired asset unreachable for the lifetime of the process.
        std::vector<std::uint8_t> bytes;
        if (!ReadAnimationAssetFile(path, filepath, bytes))
        {
            SPARK_LOG_ERROR(LogCategory::Animation, "Failed to load skeleton '%s'; result is not cached",
                            filepath.c_str());
            return skeleton;
        }
        std::string error;
        if (!DecodeSkeletonBinary(bytes, *skeleton, error))
        {
            SPARK_LOG_ERROR(LogCategory::Animation, "Failed to load skeleton '%s': %s; result is not cached",
                            filepath.c_str(), error.c_str());
            return skeleton;
        }

        // If no bones were loaded from file, the skeleton remains empty but valid.
        // Downstream code (AnimationInstance) handles empty skeletons gracefully.
        m_skeletons[filepath] = skeleton;
        SPARK_LOG_INFO(LogCategory::Animation, "Loaded skeleton '%s' (%zu bones)", filepath.c_str(),
                       skeleton->bones.size());
        return skeleton;
    }

    std::vector<std::shared_ptr<AnimationClip>> AnimationManager::LoadAnimations(const std::string& filepath)
    {
        std::vector<std::shared_ptr<AnimationClip>> clips;

        const std::filesystem::path path = PathFromUtf8(filepath);
        if (IsGLTFPath(path))
        {
            std::vector<AnimationClip> imported;
            std::string error;
            if (!Spark::Graphics::Detail::LoadGLTFAnimationClips(path, imported, error))
            {
                SPARK_LOG_ERROR(LogCategory::Animation,
                                "Failed to load glTF animations from '%s': %s; no clips returned", filepath.c_str(),
                                error.c_str());
                return clips;
            }
            clips.reserve(imported.size());
            for (AnimationClip& clip : imported)
            {
                clips.push_back(std::make_shared<AnimationClip>(std::move(clip)));
            }
            SPARK_LOG_INFO(LogCategory::Animation, "Loaded %zu glTF animation clips from '%s'", clips.size(),
                           filepath.c_str());
            return clips;
        }

        // Binary .sanim; the layout and its validation live in AnimationBinaryFormat.h.
        std::vector<std::uint8_t> bytes;
        std::vector<AnimationClip> decoded;
        std::string error;
        if (!ReadAnimationAssetFile(path, filepath, bytes) || !DecodeAnimationClipsBinary(bytes, decoded, error))
        {
            SPARK_LOG_ERROR(LogCategory::Animation, "Failed to load animations from '%s'%s%s; no clips returned",
                            filepath.c_str(), error.empty() ? "" : ": ", error.c_str());
            return clips;
        }
        clips.reserve(decoded.size());
        for (AnimationClip& clip : decoded)
        {
            clips.push_back(std::make_shared<AnimationClip>(std::move(clip)));
        }

        SPARK_LOG_INFO(LogCategory::Animation, "Loaded %zu animation clips from '%s'", clips.size(), filepath.c_str());
        return clips;
    }

    void AnimationManager::RegisterClip(const std::string& name, std::shared_ptr<AnimationClip> clip)
    {
        SPARK_LOG_INFO(LogCategory::Animation, "Registered clip '%s' (duration=%.2fs, %zu channels)", name.c_str(),
                       clip ? clip->duration : 0.0f, clip ? clip->channels.size() : 0);
        m_clips[name] = std::move(clip);
    }

    std::shared_ptr<AnimationClip> AnimationManager::GetClip(const std::string& name) const
    {
        auto it = m_clips.find(name);
        return (it != m_clips.end()) ? it->second : nullptr;
    }

    std::shared_ptr<Skeleton> AnimationManager::GetSkeleton(const std::string& name) const
    {
        auto it = m_skeletons.find(name);
        return (it != m_skeletons.end()) ? it->second : nullptr;
    }

    void AnimationManager::Clear()
    {
        m_clips.clear();
        m_skeletons.clear();
    }

    std::string AnimationManager::Console_ListAnimations() const
    {
        std::ostringstream ss;
        ss << "=== Loaded Animations (" << m_clips.size() << ") ===\n";
        for (const auto& [name, clip] : m_clips)
        {
            ss << "  " << name << " [" << clip->duration << "s, " << clip->channels.size() << " channels]\n";
        }
        return ss.str();
    }

    std::string AnimationManager::Console_ListSkeletons() const
    {
        std::ostringstream ss;
        ss << "=== Loaded Skeletons (" << m_skeletons.size() << ") ===\n";
        for (const auto& [name, skel] : m_skeletons)
        {
            ss << "  " << name << " [" << skel->bones.size() << " bones]\n";
        }
        return ss.str();
    }

    // ============================================================================
    // AnimationInstance — per-entity runtime update
    // ============================================================================

    namespace
    {
        constexpr float kMinActiveLayerWeight = 1.0e-6f;

        XMVECTOR SafeNormalizeQuat(XMVECTOR q) noexcept
        {
            XMFLOAT4 f{};
            XMStoreFloat4(&f, q);
            if (!std::isfinite(f.x) || !std::isfinite(f.y) || !std::isfinite(f.z) || !std::isfinite(f.w))
            {
                return XMQuaternionIdentity();
            }
            const double lenSq = static_cast<double>(f.x) * f.x + static_cast<double>(f.y) * f.y +
                                 static_cast<double>(f.z) * f.z + static_cast<double>(f.w) * f.w;
            if (!std::isfinite(lenSq) || lenSq <= 1.0e-12)
            {
                return XMQuaternionIdentity();
            }
            const float invLen = static_cast<float>(1.0 / std::sqrt(lenSq));
            return XMVectorSet(f.x * invLen, f.y * invLen, f.z * invLen, f.w * invLen);
        }

        double ForwardWrapCount(float unwrappedPrev, float unwrappedCurr, float dur) noexcept
        {
            const double durD = static_cast<double>(dur);
            if (!std::isfinite(durD) || durD <= 0.0 || !std::isfinite(unwrappedPrev) || !std::isfinite(unwrappedCurr) ||
                unwrappedCurr <= unwrappedPrev)
            {
                return 0.0;
            }
            const double prevWrapD = std::floor(static_cast<double>(unwrappedPrev) / durD);
            const double currWrapD = std::floor(static_cast<double>(unwrappedCurr) / durD);
            if (!std::isfinite(prevWrapD) || !std::isfinite(currWrapD) || currWrapD <= prevWrapD)
            {
                return 0.0;
            }
            const double wrapDiffD = currWrapD - prevWrapD;
            return std::isfinite(wrapDiffD) && wrapDiffD >= 1.0 ? wrapDiffD : 0.0;
        }

        XMVECTOR AccumulateLoopRotation(XMVECTOR tail, XMVECTOR loop, double extraLoopsD) noexcept
        {
            XMVECTOR accum = SafeNormalizeQuat(tail);
            // Use an exclusive power-of-two limit: converting INT64_MAX to double rounds up to 2^63.
            if (extraLoopsD >= 0x1p63)
            {
                return accum;
            }
            XMVECTOR base = SafeNormalizeQuat(loop);
            for (uint64_t n = static_cast<uint64_t>(extraLoopsD); n != 0; n >>= 1)
            {
                if (n & 1u)
                {
                    accum = SafeNormalizeQuat(XMQuaternionMultiply(accum, base));
                }
                base = SafeNormalizeQuat(XMQuaternionMultiply(base, base));
            }
            return accum;
        }

        XMVECTOR AccumulateLoopPosition(XMVECTOR partial, XMVECTOR loop, double extraLoopsD) noexcept
        {
            XMFLOAT3 p{}, step{};
            XMStoreFloat3(&p, partial);
            XMStoreFloat3(&step, loop);
            const double x = p.x + step.x * extraLoopsD;
            const double y = p.y + step.y * extraLoopsD;
            const double z = p.z + step.z * extraLoopsD;
            constexpr double limit = (std::numeric_limits<float>::max)();
            if (std::abs(x) <= limit && std::abs(y) <= limit && std::abs(z) <= limit)
            {
                return XMVectorSet(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z), 0.0f);
            }
            return partial;
        }

        XMVECTOR UnitQuatInverse(XMVECTOR q)
        {
            XMFLOAT4 f{};
            XMStoreFloat4(&f, SafeNormalizeQuat(q));
            f.x = -f.x;
            f.y = -f.y;
            f.z = -f.z;
            return XMLoadFloat4(&f);
        }

        void BlendSingleBoneMatrix(const XMFLOAT4X4& a, const XMFLOAT4X4& b, float weight, XMFLOAT4X4& out) noexcept
        {
            XMVECTOR sA{};
            XMVECTOR rA{};
            XMVECTOR tA{};
            XMVECTOR sB{};
            XMVECTOR rB{};
            XMVECTOR tB{};
            if (!XMMatrixDecompose(&sA, &rA, &tA, XMLoadFloat4x4(&a)) ||
                !XMMatrixDecompose(&sB, &rB, &tB, XMLoadFloat4x4(&b)))
            {
                out = (weight >= 0.5f) ? b : a;
                return;
            }
            rA = SafeNormalizeQuat(rA);
            rB = SafeNormalizeQuat(rB);
            const XMVECTOR s = XMVectorLerp(sA, sB, weight);
            const XMVECTOR r = SafeNormalizeQuat(XMQuaternionSlerp(rA, Detail::AlignHemisphere(rA, rB), weight));
            const XMVECTOR t = XMVectorLerp(tA, tB, weight);
            XMStoreFloat4x4(&out, XMMatrixScalingFromVector(s) * XMMatrixRotationQuaternion(r) *
                                      XMMatrixTranslationFromVector(t));
        }

        const BoneAnimation* FindRootBoneChannel(const AnimationClip& clip, const Skeleton& skeleton)
        {
            if (skeleton.bones.empty())
            {
                return nullptr;
            }
            const std::string& rootName = skeleton.bones[0].name;
            for (const auto& ch : clip.channels)
            {
                if (ch.boneIndex == 0 || (!rootName.empty() && ch.boneName == rootName))
                {
                    return &ch;
                }
            }
            return nullptr;
        }

        void EvaluateLayersOnSeed(const Skeleton& skeleton, std::vector<AnimationLayer>& layers, float deltaTime,
                                  const std::vector<XMFLOAT4X4>* baseTransforms, BlendResult& blendResult,
                                  std::vector<XMFLOAT4X4>& scratchLayerTransforms)
        {
            const size_t boneCount = skeleton.GetBoneCount();
            auto& mgr = AnimationManager::GetInstance();
            const float safeDt = (std::isfinite(deltaTime) && deltaTime > 0.0f) ? deltaTime : 0.0f;

            // Seed blendResult from state-machine baseTransforms when provided, else bind pose
            blendResult.localTransforms.resize(boneCount);
            if (baseTransforms && baseTransforms->size() == boneCount)
            {
                std::copy(baseTransforms->begin(), baseTransforms->end(), blendResult.localTransforms.begin());
            }
            else
            {
                for (size_t i = 0; i < boneCount; ++i)
                {
                    blendResult.localTransforms[i] = skeleton.bones[i].localBindPose;
                }
            }

            // Process layers bottom-to-top (index 0 = base layer)
            for (auto& layer : layers)
            {
                if (!std::isfinite(layer.currentTime))
                {
                    layer.currentTime = 0.0f;
                }
                const float safeSpeed = std::isfinite(layer.speed) ? layer.speed : 0.0f;
                auto clipPtr = mgr.GetClip(layer.clipName);

                // Advance playback time if the layer is playing
                if (layer.playing && safeDt > 0.0f)
                {
                    const float advanced = layer.currentTime + safeDt * safeSpeed;
                    if (std::isfinite(advanced))
                    {
                        layer.currentTime = advanced;
                    }

                    // Handle looping / clamping
                    if (clipPtr && std::isfinite(clipPtr->duration) && clipPtr->duration > 0.0f)
                    {
                        if (layer.loop)
                        {
                            layer.currentTime = std::fmod(layer.currentTime, clipPtr->duration);
                            if (!std::isfinite(layer.currentTime))
                            {
                                layer.currentTime = 0.0f;
                            }
                            else if (layer.currentTime < 0.0f)
                            {
                                layer.currentTime += clipPtr->duration;
                            }
                        }
                        else
                        {
                            layer.currentTime = std::clamp(layer.currentTime, 0.0f, clipPtr->duration);
                        }
                    }
                }

                const float weight = std::isfinite(layer.weight) ? std::clamp(layer.weight, 0.0f, 1.0f) : 0.0f;
                if (!clipPtr || weight <= kMinActiveLayerWeight)
                {
                    continue;
                }

                AnimationEvaluator::SampleClip(*clipPtr, skeleton, layer.currentTime, scratchLayerTransforms);

                // A mask is a set. As with skinning scratch, grow only when a
                // worker first sees a larger rig. Duplicates must not compound weights.
                thread_local std::vector<uint8_t> visited;
                if (!layer.boneMask.empty())
                {
                    visited.assign(boneCount, 0);
                }
                auto firstVisit = [boneCount](int32_t index)
                {
                    if (index < 0 || static_cast<size_t>(index) >= boneCount || visited[index] != 0)
                    {
                        return false;
                    }
                    visited[index] = 1;
                    return true;
                };

                // Apply blend mode
                switch (layer.blendMode)
                {
                case BlendMode::Override:
                {
                    if (layer.boneMask.empty())
                    {
                        if (weight >= 1.0f - kMinActiveLayerWeight)
                        {
                            std::copy(scratchLayerTransforms.begin(), scratchLayerTransforms.end(),
                                      blendResult.localTransforms.begin());
                        }
                        else
                        {
                            AnimationEvaluator::BlendTransforms(blendResult.localTransforms, scratchLayerTransforms,
                                                                weight, blendResult.localTransforms);
                        }
                    }
                    else
                    {
                        // Masked override: only affect bones in the mask; unmasked bones retain base pose
                        for (int32_t boneIdx : layer.boneMask)
                        {
                            if (firstVisit(boneIdx))
                            {
                                if (weight >= 1.0f - kMinActiveLayerWeight)
                                {
                                    blendResult.localTransforms[boneIdx] = scratchLayerTransforms[boneIdx];
                                }
                                else
                                {
                                    BlendSingleBoneMatrix(blendResult.localTransforms[boneIdx],
                                                          scratchLayerTransforms[boneIdx], weight,
                                                          blendResult.localTransforms[boneIdx]);
                                }
                            }
                        }
                    }
                    break;
                }

                case BlendMode::Additive:
                {
                    auto ApplyAdditive = [&](int32_t boneIdx)
                    {
                        if (boneIdx < 0 || static_cast<size_t>(boneIdx) >= boneCount)
                        {
                            return;
                        }

                        XMMATRIX layerMat = XMLoadFloat4x4(&scratchLayerTransforms[boneIdx]);
                        XMMATRIX bindMat = XMLoadFloat4x4(&skeleton.bones[boneIdx].localBindPose);
                        XMVECTOR det{};
                        XMMATRIX bindInv = XMMatrixInverse(&det, bindMat);
                        if (!std::isfinite(XMVectorGetX(det)) || std::fabs(XMVectorGetX(det)) < 1.0e-10f)
                        {
                            return;
                        }

                        XMMATRIX delta = bindInv * layerMat;

                        XMVECTOR sDelta{};
                        XMVECTOR rDelta{};
                        XMVECTOR tDelta{};
                        if (!XMMatrixDecompose(&sDelta, &rDelta, &tDelta, delta))
                        {
                            return;
                        }
                        rDelta = SafeNormalizeQuat(rDelta);

                        XMVECTOR identityQuat = XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f);
                        XMVECTOR identityScale = XMVectorSet(1.0f, 1.0f, 1.0f, 0.0f);
                        XMVECTOR zeroTranslation = XMVectorSet(0.0f, 0.0f, 0.0f, 0.0f);

                        XMVECTOR sWeighted = XMVectorLerp(identityScale, sDelta, weight);
                        XMVECTOR rWeighted = SafeNormalizeQuat(
                            XMQuaternionSlerp(identityQuat, Detail::AlignHemisphere(identityQuat, rDelta), weight));
                        XMVECTOR tWeighted = XMVectorLerp(zeroTranslation, tDelta, weight);

                        XMMATRIX weightedDelta = XMMatrixScalingFromVector(sWeighted) *
                                                 XMMatrixRotationQuaternion(rWeighted) *
                                                 XMMatrixTranslationFromVector(tWeighted);

                        XMMATRIX currentMat = XMLoadFloat4x4(&blendResult.localTransforms[boneIdx]);
                        XMMATRIX resultMat = currentMat * weightedDelta;
                        XMStoreFloat4x4(&blendResult.localTransforms[boneIdx], resultMat);
                    };

                    if (layer.boneMask.empty())
                    {
                        for (size_t i = 0; i < boneCount; ++i)
                        {
                            ApplyAdditive(static_cast<int32_t>(i));
                        }
                    }
                    else
                    {
                        for (int32_t boneIdx : layer.boneMask)
                        {
                            if (firstVisit(boneIdx))
                            {
                                ApplyAdditive(boneIdx);
                            }
                        }
                    }
                    break;
                }

                case BlendMode::Layered:
                {
                    if (layer.boneMask.empty())
                    {
                        AnimationEvaluator::BlendTransforms(blendResult.localTransforms, scratchLayerTransforms, weight,
                                                            blendResult.localTransforms);
                    }
                    else
                    {
                        for (int32_t boneIdx : layer.boneMask)
                        {
                            if (firstVisit(boneIdx))
                            {
                                BlendSingleBoneMatrix(blendResult.localTransforms[boneIdx],
                                                      scratchLayerTransforms[boneIdx], weight,
                                                      blendResult.localTransforms[boneIdx]);
                            }
                        }
                    }
                    break;
                }
                } // switch
            } // for each layer
        }
    } // namespace

    void AnimationInstance::UpdateLayers(float deltaTime)
    {
        if (!skeleton || skeleton->bones.empty())
        {
            return;
        }

        EvaluateLayersOnSeed(*skeleton, layers, deltaTime, nullptr, blendResult, scratchLayerTransforms);
    }

    void AnimationInstance::UpdateLayers(float deltaTime, const std::vector<XMFLOAT4X4>& baseTransforms)
    {
        if (!skeleton || skeleton->bones.empty())
        {
            return;
        }

        EvaluateLayersOnSeed(*skeleton, layers, deltaTime, &baseTransforms, blendResult, scratchLayerTransforms);
    }

    void AnimationInstance::Update(float deltaTime)
    {
        SPARK_WARN_IF(LogCategory::Animation, !std::isfinite(deltaTime) || deltaTime < 0.0f,
                      "AnimationInstance::Update called with non-finite or negative deltaTime");

        if (!skeleton || skeleton->bones.empty())
        {
            return;
        }

        const float safeDt = (std::isfinite(deltaTime) && deltaTime >= 0.0f) ? deltaTime : 0.0f;
        const size_t boneCount = skeleton->GetBoneCount();
        auto& mgr = AnimationManager::GetInstance();

        // Snapshot pre-step clip/time for per-frame root motion delta & wrap detection
        const std::string preStateClipName = stateMachine.GetCurrentClipName();
        const float preStateTime = stateMachine.GetCurrentPlaybackTime();
        const std::string preLayer0ClipName = layers.empty() ? std::string{} : layers[0].clipName;
        const float preLayer0Time =
            (layers.empty() || !std::isfinite(layers[0].currentTime)) ? 0.0f : layers[0].currentTime;
        const float preLayer0Speed = (layers.empty() || !std::isfinite(layers[0].speed)) ? 0.0f : layers[0].speed;
        const bool preLayer0Playing = !layers.empty() && layers[0].playing;
        const bool preLayer0Loop = !layers.empty() && layers[0].loop;

        // ---- Step 1: Update the state machine (transition evaluation, crossfade) ----
        SPARK_GUARDED_UPDATE("Anim:StateMachine", "Animation", { stateMachine.Update(safeDt); });

        // ---- Step 2: Sample clips from the state machine and produce base local transforms ----
        blendResult.localTransforms.resize(boneCount);
        blendResult.finalTransforms.resize(boneCount);

        // Initialize with bind pose
        for (size_t i = 0; i < boneCount; ++i)
        {
            blendResult.localTransforms[i] = skeleton->bones[i].localBindPose;
        }

        // Sample the current state's clip
        std::string currentClipName = stateMachine.GetCurrentClipName();
        auto currentClip = mgr.GetClip(currentClipName);
        if (currentClip)
        {
            AnimationEvaluator::SampleClip(*currentClip, *skeleton, stateMachine.GetCurrentPlaybackTime(),
                                           blendResult.localTransforms);
        }

        // If transitioning, blend with the target state's clip using reusable per-instance scratch buffer
        if (stateMachine.IsTransitioning())
        {
            std::string targetClipName = stateMachine.GetTargetClipName();
            auto targetClip = mgr.GetClip(targetClipName);
            if (targetClip)
            {
                AnimationEvaluator::SampleClip(*targetClip, *skeleton, stateMachine.GetTargetTime(),
                                               scratchTargetTransforms);

                AnimationEvaluator::BlendTransforms(blendResult.localTransforms, scratchTargetTransforms,
                                                    stateMachine.GetBlendFactor(), blendResult.localTransforms);
            }
        }

        // ---- Step 3: Process animation layers (blend on top of state machine output) ----
        if (!layers.empty())
        {
            // Preserve state-machine base transforms in reusable per-instance buffer
            // so masked upper-body layers do not wipe out lower-body locomotion!
            scratchBaseTransforms.resize(boneCount);
            std::copy(blendResult.localTransforms.begin(), blendResult.localTransforms.end(),
                      scratchBaseTransforms.begin());
            UpdateLayers(safeDt, scratchBaseTransforms);
        }

        // ---- Step 4: Extract per-frame root motion delta before computing final skinning matrices ----
        if (enableRootMotion && boneCount > 0)
        {
            // Root bone is index 0 by convention
            XMMATRIX rootLocal = XMLoadFloat4x4(&blendResult.localTransforms[0]);
            XMMATRIX rootBind = XMLoadFloat4x4(&skeleton->bones[0].localBindPose);

            XMVECTOR sAnim = XMVectorSet(1.0f, 1.0f, 1.0f, 0.0f);
            XMVECTOR rAnim = XMQuaternionIdentity();
            XMVECTOR tAnim = XMVectorZero();
            XMVECTOR sBind = XMVectorSet(1.0f, 1.0f, 1.0f, 0.0f);
            XMVECTOR rBind = XMQuaternionIdentity();
            XMVECTOR tBind = XMVectorZero();
            XMMatrixDecompose(&sAnim, &rAnim, &tAnim, rootLocal);
            XMMatrixDecompose(&sBind, &rBind, &tBind, rootBind);
            rAnim = SafeNormalizeQuat(rAnim);
            rBind = SafeNormalizeQuat(rBind);

            // Identify which clip & unwrapped timeline drove the root bone this tick
            std::shared_ptr<AnimationClip> activeRootClip = currentClip;
            std::string activeClipName = currentClipName;
            float unwrappedPrev = (hasPreviousRootMotion && previousRootClipName == activeClipName)
                                      ? previousRootClipTime
                                      : (preStateClipName == activeClipName ? preStateTime : 0.0f);
            float unwrappedCurr = stateMachine.GetCurrentPlaybackTime();
            bool clipLoops = activeRootClip && activeRootClip->loop;

            if (!activeRootClip && !layers.empty())
            {
                activeClipName = layers[0].clipName;
                activeRootClip = mgr.GetClip(activeClipName);
                clipLoops = preLayer0Loop && activeRootClip && activeRootClip->loop;
                unwrappedPrev = (preLayer0ClipName == activeClipName) ? preLayer0Time : 0.0f;
                unwrappedCurr = unwrappedPrev + (preLayer0Playing ? safeDt * preLayer0Speed : 0.0f);
            }

            XMVECTOR prevPos = tBind;
            XMVECTOR prevRot = rBind;
            const bool sameClipContinuity = hasPreviousRootMotion && (previousRootClipName == activeClipName);
            if (sameClipContinuity)
            {
                prevPos = XMLoadFloat3(&previousRootPosition);
                prevRot = SafeNormalizeQuat(XMLoadFloat4(&previousRootRotation));
            }
            else if (activeRootClip)
            {
                if (const BoneAnimation* rootCh = FindRootBoneChannel(*activeRootClip, *skeleton))
                {
                    float samplePrevTime = unwrappedPrev;
                    if (std::isfinite(activeRootClip->duration) && activeRootClip->duration > 0.0f &&
                        activeRootClip->loop)
                    {
                        samplePrevTime = std::fmod(samplePrevTime, activeRootClip->duration);
                        if (samplePrevTime < 0.0f)
                        {
                            samplePrevTime += activeRootClip->duration;
                        }
                    }
                    XMFLOAT3 p0 = rootCh->InterpolatePosition(samplePrevTime);
                    XMFLOAT4 r0 = rootCh->InterpolateRotation(samplePrevTime);
                    prevPos = XMLoadFloat3(&p0);
                    prevRot = SafeNormalizeQuat(XMLoadFloat4(&r0));
                }
            }

            XMVECTOR posDelta = XMVectorSubtract(tAnim, prevPos);
            XMVECTOR rotDelta = SafeNormalizeQuat(XMQuaternionMultiply(UnitQuatInverse(prevRot), rAnim));

            // Handle forward loop wrap cleanly: (pose(duration) - pose(prevTime)) + (pose(t) - pose(0))
            if (activeRootClip && clipLoops)
            {
                const float dur = activeRootClip->duration;
                const double wraps = ForwardWrapCount(unwrappedPrev, unwrappedCurr, dur);
                if (wraps >= 1.0)
                {
                    XMVECTOR posAtStart = tBind;
                    XMVECTOR posAtEnd = tBind;
                    XMVECTOR rotAtStart = rBind;
                    XMVECTOR rotAtEnd = rBind;
                    if (const BoneAnimation* rootCh = FindRootBoneChannel(*activeRootClip, *skeleton))
                    {
                        XMFLOAT3 pStart = rootCh->InterpolatePosition(0.0f);
                        XMFLOAT3 pEnd = rootCh->InterpolatePosition(dur);
                        XMFLOAT4 rStart = rootCh->InterpolateRotation(0.0f);
                        XMFLOAT4 rEnd = rootCh->InterpolateRotation(dur);
                        posAtStart = XMLoadFloat3(&pStart);
                        posAtEnd = XMLoadFloat3(&pEnd);
                        rotAtStart = SafeNormalizeQuat(XMLoadFloat4(&rStart));
                        rotAtEnd = SafeNormalizeQuat(XMLoadFloat4(&rEnd));
                    }

                    const double extraLoopsD = wraps - 1.0;
                    XMVECTOR fullLoopPosDelta = XMVectorSubtract(posAtEnd, posAtStart);
                    XMVECTOR tailDelta = XMVectorSubtract(posAtEnd, prevPos);
                    XMVECTOR headDelta = XMVectorSubtract(tAnim, posAtStart);
                    posDelta = AccumulateLoopPosition(XMVectorAdd(tailDelta, headDelta), fullLoopPosDelta, extraLoopsD);

                    XMVECTOR qTail = XMQuaternionMultiply(UnitQuatInverse(prevRot), rotAtEnd);
                    XMVECTOR qLoop = XMQuaternionMultiply(UnitQuatInverse(rotAtStart), rotAtEnd);
                    XMVECTOR qHead = XMQuaternionMultiply(UnitQuatInverse(rotAtStart), rAnim);
                    const XMVECTOR qAccum = AccumulateLoopRotation(qTail, qLoop, extraLoopsD);
                    rotDelta = SafeNormalizeQuat(XMQuaternionMultiply(qAccum, qHead));
                }
            }

            XMStoreFloat3(&rootMotionDelta, posDelta);
            if (!std::isfinite(rootMotionDelta.x) || !std::isfinite(rootMotionDelta.y) ||
                !std::isfinite(rootMotionDelta.z))
            {
                rootMotionDelta = {0.0f, 0.0f, 0.0f};
            }
            XMStoreFloat4(&rootMotionRotationDelta, rotDelta);

            XMStoreFloat3(&previousRootPosition, tAnim);
            XMStoreFloat4(&previousRootRotation, rAnim);
            previousRootClipName = activeClipName;
            previousRootClipTime = unwrappedCurr;
            hasPreviousRootMotion = true;

            // Zero out the root bone's translation/rotation so it doesn't move the mesh
            // (the character controller applies rootMotionDelta to the entity position)
            XMMATRIX rootCleaned = XMMatrixScalingFromVector(sAnim) * XMMatrixRotationQuaternion(rBind) *
                                   XMMatrixTranslationFromVector(tBind);
            XMStoreFloat4x4(&blendResult.localTransforms[0], rootCleaned);
        }
        else
        {
            hasPreviousRootMotion = false;
            rootMotionDelta = {0.0f, 0.0f, 0.0f};
            rootMotionRotationDelta = {0.0f, 0.0f, 0.0f, 1.0f};
        }

        // ---- Step 5: Compute final skinning matrices from blended local transforms ----
        AnimationEvaluator::ComputeSkinningMatrices(*skeleton, blendResult.localTransforms,
                                                    blendResult.finalTransforms);

        // ---- Step 6: Solve IK chains as a post-processing pass ----
        bool anyIKActive = false;
        for (const auto& chain : ikChains)
        {
            if (!chain.enabled || !std::isfinite(chain.weight) || chain.weight <= kMinActiveLayerWeight)
            {
                continue;
            }

            const float clampedWeight = std::clamp(chain.weight, 0.0f, 1.0f);

            // Capture pre-IK local transforms in reusable per-instance buffer so overlapping chains compose
            // without per-frame heap reallocations.
            if (clampedWeight < 1.0f)
            {
                scratchPreIKTransforms.resize(boneCount);
                std::copy(blendResult.localTransforms.begin(), blendResult.localTransforms.end(),
                          scratchPreIKTransforms.begin());
            }

            // Solve at full weight and apply chain.weight exactly once here,
            // preventing double-weighting (weight^2) on LookAt and FABRIK.
            IKChain fullWeightChain = chain;
            fullWeightChain.weight = 1.0f;

            switch (chain.type)
            {
            case IKType::TwoBone:
                AnimationEvaluator::SolveTwoBoneIK(blendResult.localTransforms, *skeleton, fullWeightChain);
                break;
            case IKType::LookAt:
                AnimationEvaluator::SolveLookAtIK(blendResult.localTransforms, *skeleton, fullWeightChain);
                break;
            case IKType::FABRIK:
                AnimationEvaluator::SolveFABRIK(blendResult.localTransforms, *skeleton, fullWeightChain);
                break;

            default:
                SPARK_LOG_WARN(LogCategory::Animation, "Unknown IK type %d, skipping chain",
                               static_cast<int>(chain.type));
                continue;
            }

            anyIKActive = true;

            // Apply linear IK weight blending once between pre-IK and post-IK transforms
            if (clampedWeight < 1.0f)
            {
                for (int32_t boneIdx : chain.boneIndices)
                {
                    if (boneIdx >= 0 && static_cast<size_t>(boneIdx) < boneCount)
                    {
                        BlendSingleBoneMatrix(scratchPreIKTransforms[boneIdx], blendResult.localTransforms[boneIdx],
                                              clampedWeight, blendResult.localTransforms[boneIdx]);
                    }
                }
            }
        }

        // Recompute skinning matrices if any IK was applied
        if (anyIKActive)
        {
            AnimationEvaluator::ComputeSkinningMatrices(*skeleton, blendResult.localTransforms,
                                                        blendResult.finalTransforms);
        }
    }

} // namespace Spark::Animation
