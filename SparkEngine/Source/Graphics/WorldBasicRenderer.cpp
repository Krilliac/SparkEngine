#include "Graphics/WorldBasicRenderer.h"
#include "Engine/ECS/Components.h"
#include "Engine/ECS/Components/CoreComponents.h"
#include "Game/PlaceholderMesh.h"
#include "Graphics/GraphicsEngine.h"
#include "Graphics/Mesh.h"
#include "Graphics/RenderPipeline.h"
#include "Graphics/ProjectAssetPath.h"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <type_traits>
#include <vector>

using namespace DirectX;

namespace Spark
{
    namespace
    {
        std::string MeshFileSignature(const std::filesystem::path& path)
        {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(path, ec) || ec)
            {
                return "missing";
            }

            const auto size = std::filesystem::file_size(path, ec);
            if (ec)
            {
                return "unreadable";
            }
            const auto modified = std::filesystem::last_write_time(path, ec);
            if (ec)
            {
                return "unreadable";
            }
            return std::to_string(size) + ":" +
                   std::to_string(static_cast<long long>(modified.time_since_epoch().count()));
        }
        bool ValidTransform(const Transform& transform)
        {
            const auto finite = [](const XMFLOAT3& v)
            { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
            return finite(transform.position) && finite(transform.rotation) && finite(transform.scale);
        }

        bool ValidTransformHierarchy(const entt::registry& registry, const Transform& transform)
        {
            if (!ValidTransform(transform))
            {
                return false;
            }
            constexpr int kMaxHierarchyDepth = 64;
            EntityID seen[kMaxHierarchyDepth]{};
            int depth = 0;
            EntityID current = transform.parent;
            while (current != entt::null && depth < kMaxHierarchyDepth)
            {
                if (!registry.valid(current))
                {
                    break;
                }
                for (int i = 0; i < depth; ++i)
                {
                    if (seen[i] == current)
                    {
                        return true;
                    }
                }
                const auto* parentTransform = registry.try_get<Transform>(current);
                if (!parentTransform || parentTransform == &transform)
                {
                    break;
                }
                if (!ValidTransform(*parentTransform))
                {
                    return false;
                }
                seen[depth++] = current;
                current = parentTransform->parent;
            }
            return true;
        }

        XMFLOAT4 FiniteColor(const XMFLOAT4& color)
        {
            if (std::isfinite(color.x) && std::isfinite(color.y) && std::isfinite(color.z) && std::isfinite(color.w))
            {
                return color;
            }
            return {1.0f, 1.0f, 1.0f, 1.0f};
        }
    } // namespace

    struct ResolvedSpriteDraw
    {
        EntityID entity = entt::null;
        const Transform* transform = nullptr;
        const SpriteRenderer* sprite = nullptr;
        XMFLOAT2 uvScale{1.0f, 1.0f};
        XMFLOAT2 uvOffset{0.0f, 0.0f};
        XMFLOAT2 size{1.0f, 1.0f};
        XMFLOAT2 pivot{0.5f, 0.5f};
    };

    namespace
    {
        bool ResolveSpriteDraw(EntityID entity, const Transform& transform, const SpriteRenderer& sprite,
                               ResolvedSpriteDraw& out)
        {
            const XMFLOAT4& input = sprite.sourceRect;
            if (!std::isfinite(input.x) || !std::isfinite(input.y) || !std::isfinite(input.z) ||
                !std::isfinite(input.w))
            {
                return false;
            }

            const float u0 = std::clamp(input.x, 0.0f, 1.0f);
            const float v0 = std::clamp(input.y, 0.0f, 1.0f);
            const float u1 = std::clamp(input.z, 0.0f, 1.0f);
            const float v1 = std::clamp(input.w, 0.0f, 1.0f);
            if (u1 <= u0 || v1 <= v0)
            {
                return false;
            }

            const float uvWidth = u1 - u0;
            const float uvHeight = v1 - v0;
            out.entity = entity;
            out.transform = &transform;
            out.sprite = &sprite;
            // CreatePlane's +Z edge carries v=0 and becomes the sprite's top
            // after the +90 degree X rotation below. The unflipped draw must
            // therefore walk V from v1 at the bottom to v0 at the top.
            out.uvScale = {sprite.flipX ? -uvWidth : uvWidth, sprite.flipY ? uvHeight : -uvHeight};
            out.uvOffset = {sprite.flipX ? u1 : u0, sprite.flipY ? v0 : v1};

            // Unknown source dimensions are common while an editor asset is
            // still importing. Preserve the historical one-unit preview in
            // that case, but use the clamped source rectangle whenever enough
            // information is available to compute the real world size.
            if (sprite.pixelsPerUnit > 0.0f && std::isfinite(sprite.pixelsPerUnit))
            {
                if (sprite.textureWidth > 0)
                {
                    out.size.x = static_cast<float>(sprite.textureWidth) * uvWidth / sprite.pixelsPerUnit;
                }
                if (sprite.textureHeight > 0)
                {
                    out.size.y = static_cast<float>(sprite.textureHeight) * uvHeight / sprite.pixelsPerUnit;
                }
            }
            if (!std::isfinite(out.size.x) || out.size.x <= 0.0f)
            {
                out.size.x = 1.0f;
            }
            if (!std::isfinite(out.size.y) || out.size.y <= 0.0f)
            {
                out.size.y = 1.0f;
            }

            out.pivot.x = std::isfinite(sprite.pivot.x) ? std::clamp(sprite.pivot.x, 0.0f, 1.0f) : 0.5f;
            out.pivot.y = std::isfinite(sprite.pivot.y) ? std::clamp(sprite.pivot.y, 0.0f, 1.0f) : 0.5f;
            return true;
        }

        auto EntitySortKey(EntityID entity)
        {
            return entt::to_entity(entity);
        }

#ifdef SPARK_PLATFORM_WINDOWS
        class ScopedSpriteOutputMergerState
        {
          public:
            explicit ScopedSpriteOutputMergerState(ID3D11DeviceContext* context) : m_context(context)
            {
                if (!m_context)
                {
                    return;
                }
                m_context->OMGetBlendState(m_blendState.GetAddressOf(), m_blendFactor, &m_sampleMask);
                m_context->OMGetDepthStencilState(m_depthState.GetAddressOf(), &m_stencilRef);
            }

            ~ScopedSpriteOutputMergerState()
            {
                if (!m_context)
                {
                    return;
                }
                m_context->OMSetBlendState(m_blendState.Get(), m_blendFactor, m_sampleMask);
                m_context->OMSetDepthStencilState(m_depthState.Get(), m_stencilRef);
            }

            ScopedSpriteOutputMergerState(const ScopedSpriteOutputMergerState&) = delete;
            ScopedSpriteOutputMergerState& operator=(const ScopedSpriteOutputMergerState&) = delete;

          private:
            ID3D11DeviceContext* m_context = nullptr;
            Microsoft::WRL::ComPtr<ID3D11BlendState> m_blendState;
            Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_depthState;
            float m_blendFactor[4]{};
            UINT m_sampleMask = 0xffffffff;
            UINT m_stencilRef = 0;
        };
#endif

        HRESULT CreateCylinderMesh(Mesh& mesh)
        {
            constexpr unsigned int segments = 24;
            constexpr float radius = 0.5f;
            constexpr float halfHeight = 0.5f;
            constexpr float twoPi = 6.28318530717958647692f;

            std::vector<Vertex> vertices;
            std::vector<unsigned int> indices;
            vertices.reserve(segments * 2 + 2);
            indices.reserve(segments * 12);

            for (unsigned int i = 0; i < segments; ++i)
            {
                const float angle = twoPi * static_cast<float>(i) / static_cast<float>(segments);
                const float x = radius * std::cos(angle);
                const float z = radius * std::sin(angle);
                const float u = static_cast<float>(i) / static_cast<float>(segments);
                vertices.emplace_back(XMFLOAT3{x, -halfHeight, z}, XMFLOAT3{x / radius, 0.0f, z / radius},
                                      XMFLOAT2{u, 1.0f});
                vertices.emplace_back(XMFLOAT3{x, halfHeight, z}, XMFLOAT3{x / radius, 0.0f, z / radius},
                                      XMFLOAT2{u, 0.0f});
            }
            const unsigned int bottomCenter = static_cast<unsigned int>(vertices.size());
            vertices.emplace_back(XMFLOAT3{0.0f, -halfHeight, 0.0f}, XMFLOAT3{0.0f, -1.0f, 0.0f}, XMFLOAT2{0.5f, 0.5f});
            const unsigned int topCenter = static_cast<unsigned int>(vertices.size());
            vertices.emplace_back(XMFLOAT3{0.0f, halfHeight, 0.0f}, XMFLOAT3{0.0f, 1.0f, 0.0f}, XMFLOAT2{0.5f, 0.5f});

            for (unsigned int i = 0; i < segments; ++i)
            {
                const unsigned int next = (i + 1) % segments;
                const unsigned int b0 = i * 2;
                const unsigned int t0 = b0 + 1;
                const unsigned int b1 = next * 2;
                const unsigned int t1 = b1 + 1;

                indices.insert(indices.end(), {b0, t0, t1, b0, t1, b1});
                indices.insert(indices.end(), {bottomCenter, b1, b0});
                indices.insert(indices.end(), {topCenter, t0, t1});
            }
            return mesh.CreateFromVertices(vertices, indices);
        }

        bool CreateReservedPrimitive(Mesh& mesh, GraphicsEngine& graphics, const std::string& path)
        {
            const bool isCube = path == "__spark_primitive_Cube.obj";
            const bool isSphere = path == "__spark_primitive_Sphere.obj";
            const bool isCylinder = path == "__spark_primitive_Cylinder.obj";
            const bool isGround = path == "__spark_primitive_Plane.obj" || path == "__spark_primitive_ground__.obj";
            const bool isSprite = path == "__spark_primitive_sprite__.obj";
            if (!isCube && !isSphere && !isCylinder && !isGround && !isSprite)
            {
                return false;
            }

            const HRESULT initialized = mesh.Initialize(graphics.GetDevice(), graphics.GetContext());
            if (FAILED(initialized))
            {
                return true;
            }

            HRESULT result = E_INVALIDARG;
            if (isCube)
            {
                result = mesh.CreateCube(1.0f);
            }
            else if (isSphere)
            {
                result = mesh.CreateSphere(0.5f, 24, 16);
            }
            else if (isCylinder)
            {
                result = CreateCylinderMesh(mesh);
            }
            else if (isGround)
            {
                // Reserved ground faces +Y. CalculateNormals derives normals from
                // winding, so authored +Y normals alone cannot fix back-face culling.
                const std::vector<Vertex> vertices = {
                    {{-0.5f, 0.0f, -0.5f}, {0.0f, 1.0f, 0.0f}, {0.0f, 1.0f}},
                    {{0.5f, 0.0f, -0.5f}, {0.0f, 1.0f, 0.0f}, {1.0f, 1.0f}},
                    {{0.5f, 0.0f, 0.5f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f}},
                    {{-0.5f, 0.0f, 0.5f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}},
                };
                const std::vector<unsigned int> indices = {0, 2, 1, 0, 3, 2};
                result = mesh.CreateFromVertices(vertices, indices);
            }
            else if (isSprite)
            {
                // Preserve CreatePlane's -Y winding: the sprite's +90-degree X
                // rotation turns it toward -Z. A global winding change breaks it.
                result = mesh.CreatePlane(1.0f, 1.0f);
            }

            if (FAILED(result))
            {
                SPARK_LOG_WARN(Spark::LogCategory::Graphics,
                               "Reserved primitive '%s' failed to generate; using cube fallback", path.c_str());
                mesh.CreateCube(1.0f);
                mesh.SetPlaceholder(true);
            }
            return true;
        }
    } // namespace

    WorldMeshCache::WorldMeshCache() = default;
    WorldMeshCache::~WorldMeshCache() = default;

    const std::optional<ResolvedProjectAssetPath>& WorldMeshCache::ResolveAsset(std::string_view projectRootUtf8,
                                                                                const std::string& path)
    {
        m_lookupKeyScratch.assign(projectRootUtf8).push_back('\n');
        m_lookupKeyScratch.append(path);
        if (const auto found = m_resolvedAssets.find(m_lookupKeyScratch); found != m_resolvedAssets.end())
        {
            return found->second;
        }

        auto resolved = ResolveProjectAssetPath(projectRootUtf8, path);
        if (!resolved)
        {
            static const std::optional<ResolvedProjectAssetPath> rejected;
            return rejected;
        }
        return m_resolvedAssets.emplace(m_lookupKeyScratch, std::move(resolved)).first->second;
    }

    void WorldMeshCache::WarnRejectedAssetOnce(std::string_view kind, const std::string& path)
    {
        m_lookupKeyScratch.assign(kind).push_back('\n');
        m_lookupKeyScratch.append(path);
        if (m_warnedRejectedAssets.insert(m_lookupKeyScratch).second)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Graphics, "WorldBasicRenderer rejected %.*s '%s'",
                           static_cast<int>(kind.size()), kind.data(), path.c_str());
        }
    }

    Mesh* WorldMeshCache::GetOrLoad(GraphicsEngine& g, const std::string& path, std::string_view projectRootUtf8)
    {
        if (path.empty() || !g.GetDevice())
        {
            return nullptr;
        }

        if (path.rfind("__spark_primitive_", 0) == 0)
        {
            if (auto it = m_cache.find(path); it != m_cache.end())
            {
                return it->second.get();
            }
            auto mesh = std::make_unique<Mesh>();
            if (!CreateReservedPrimitive(*mesh, g, path))
            {
                return nullptr;
            }
            Mesh* raw = mesh.get();
            m_cache.emplace(path, std::move(mesh));
            return raw;
        }

        const auto& resolved = ResolveAsset(projectRootUtf8, path);
        if (!resolved)
        {
            WarnRejectedAssetOnce("mesh asset", path);
            return nullptr;
        }
        if (auto it = m_cache.find(resolved->cacheKey); it != m_cache.end())
        {
            if (!it->second->IsPlaceholder())
            {
                return it->second.get();
            }

            // Retry a failed/missing asset only when its filesystem state
            // changes. Existence-only retrying reopened corrupt OBJ and
            // unsupported files, rebuilt GPU fallback geometry, and logged a
            // warning every frame.
            const std::string currentSignature = MeshFileSignature(resolved->nativePath);
            const auto failed = m_placeholderFileSignatures.find(resolved->cacheKey);
            if (failed != m_placeholderFileSignatures.end() && failed->second == currentSignature)
            {
                return it->second.get();
            }

            // The missing/corrupt path may have been replaced through a
            // junction or symlink since its placeholder was cached. Re-run
            // canonical confinement immediately before any retry/open.
            const auto refreshed = ResolveProjectAssetPath(projectRootUtf8, path);
            if (!refreshed)
            {
                WarnRejectedAssetOnce("mesh asset after filesystem change", path);
                return it->second.get();
            }
            m_cache.erase(it);
            m_placeholderFileSignatures.erase(resolved->cacheKey);
            // ResolveAsset left this lookup key in scratch. Update the borrowed entry in place.
            m_resolvedAssets.at(m_lookupKeyScratch) = refreshed;
            if (const auto refreshedCached = m_cache.find(resolved->cacheKey); refreshedCached != m_cache.end())
            {
                return refreshedCached->second.get();
            }
        }

        auto mesh = std::make_unique<Mesh>();
#ifdef SPARK_PLATFORM_WINDOWS
        const std::wstring nativePath = resolved->nativePath.native();
#else
        const std::string nativePathBytes = resolved->nativePath.string();
        const std::wstring nativePath(nativePathBytes.begin(), nativePathBytes.end());
#endif
        LoadOrPlaceholderMesh(*mesh, g.GetDevice(), g.GetContext(), nativePath);
        Mesh* raw = mesh.get();
        if (mesh->IsPlaceholder())
        {
            m_placeholderFileSignatures[resolved->cacheKey] = MeshFileSignature(resolved->nativePath);
        }
        else
        {
            m_placeholderFileSignatures.erase(resolved->cacheKey);
        }
        m_cache.emplace(resolved->cacheKey, std::move(mesh));
        return raw;
    }

    WorldBasicRenderStats RenderWorldBasic(::World& world, GraphicsEngine& g, WorldMeshCache& cache,
                                           const XMMATRIX& view, const XMMATRIX& proj, std::string_view projectRootUtf8)
    {
        WorldBasicRenderStats stats;
        auto& spriteDraws = cache.m_spriteDraws;
        spriteDraws.clear();
        if (!Graphics::IsUsableCameraMatrix(view) || !Graphics::IsUsableCameraMatrix(proj) ||
            !Graphics::IsFiniteMatrix(view * proj))
        {
            return stats;
        }
        // Set the per-frame lighting/camera constant buffer that the basic pixel
        // shader reads (directional + ambient + camera-facing fill). Without this,
        // callers that don't run GraphicsEngine's normal BeginFrame path (the -scene
        // runtime and the editor viewport) leave the lighting cbuffer zeroed, so
        // everything renders black. Camera position is the inverse-view translation.
        XMVECTOR det;
        const XMMATRIX invView = XMMatrixInverse(&det, view);
        const float determinant = XMVectorGetX(det);
        if (!std::isfinite(determinant) || determinant == 0.0f || !Graphics::IsFiniteMatrix(invView))
        {
            return stats;
        }
        g.SetBasicShaders();
        g.ApplyBasicRenderStates();
        XMFLOAT3 camPos;
        XMStoreFloat3(&camPos, invView.r[3]);
        g.UpdateFrameConstants(view, proj, camPos);
        bool hasBoundBasicSrvs = false;
        ID3D11ShaderResourceView* lastSrv = nullptr;
        ID3D11ShaderResourceView* lastNormalSrv = nullptr;
        ID3D11ShaderResourceView* lastRoughnessSrv = nullptr;
        auto bindMeshTextures =
            [&](ID3D11ShaderResourceView* srv, ID3D11ShaderResourceView* normal, ID3D11ShaderResourceView* roughness)
        {
            if (!hasBoundBasicSrvs || lastSrv != srv)
            {
                g.SetBasicTexture(srv);
                lastSrv = srv;
            }
            if (!hasBoundBasicSrvs || lastNormalSrv != normal || lastRoughnessSrv != roughness)
            {
                g.SetBasicMaterialTextures(normal, roughness);
                lastNormalSrv = normal;
                lastRoughnessSrv = roughness;
            }
            hasBoundBasicSrvs = true;
        };

        for (auto e : world.GetEntitiesWith<Transform, MeshRenderer>())
        {
            ++stats.candidates;
            const MeshRenderer* mr = world.GetComponent<MeshRenderer>(e);
            const ActiveComponent* active = world.GetComponent<ActiveComponent>(e);
            if (!mr->visible || (active && !active->active))
            {
                continue;
            }
            ++stats.visible;
            const Transform* t = world.GetComponent<Transform>(e);
            if (!ValidTransformHierarchy(world.GetRegistry(), *t) ||
                (std::abs(t->scale.x) <= 1.0e-6f && std::abs(t->scale.y) <= 1.0e-6f && std::abs(t->scale.z) <= 1.0e-6f))
            {
                ++stats.rejected;
                continue;
            }
            // BasicNormalMatrixForUpload handles single-axis singularities on planar geometry.
            const XMMATRIX wmat = t->GetWorldMatrix(world.GetRegistry());
            const XMMATRIX wv = wmat * view;
            if (!Graphics::IsFiniteMatrix(wmat) || !Graphics::IsFiniteMatrix(wv) ||
                !Graphics::IsFiniteMatrix(wv * proj))
            {
                ++stats.rejected;
                continue;
            }
            Mesh* mesh = cache.GetOrLoad(g, mr->meshPath, projectRootUtf8);
            if (!mesh || mesh->GetIndexCount() == 0)
            {
                ++stats.rejected;
                continue;
            }
            ID3D11ShaderResourceView* srv = nullptr;
            ID3D11ShaderResourceView* normalSrv = nullptr;
            ID3D11ShaderResourceView* roughnessSrv = nullptr;
            XMFLOAT2 tiling(1, 1);
            const bool hasExplicitMaterial = !mr->materialPath.empty();
            if (hasExplicitMaterial)
            {
                const auto& materialPath = cache.ResolveAsset(projectRootUtf8, mr->materialPath);
                if (materialPath && materialPath->nativePath.extension() == ".json")
                {
                    if (const auto* mat = g.GetOrLoadBasicMaterial(mr->materialPath, projectRootUtf8))
                    {
                        srv = mat->srv.Get();
                        normalSrv = mat->normalSrv.Get();
                        roughnessSrv = mat->roughnessSrv.Get();
                        if (std::isfinite(mat->tiling.x) && std::isfinite(mat->tiling.y))
                        {
                            tiling = mat->tiling;
                        }
                    }
                }
                else if (materialPath)
                {
                    srv = g.GetOrLoadTextureSRV(materialPath->cacheKey);
                }
                else
                {
                    ++stats.rejected;
                    cache.WarnRejectedAssetOnce("material asset", mr->materialPath);
                }
            }

            // An explicit MeshRenderer material overrides OBJ material groups.
            // Without an override, honor each OBJ/MTL Kd color range. This is
            // the live editor/runtime path, so ignoring submeshes made authored
            // multi-part models appear as a single white object even though the
            // loader had preserved their material ranges.
            const XMFLOAT4 tint = FiniteColor(mr->baseColorTint);
            const float emissive = (std::isfinite(mr->emissive) && mr->emissive > 0.0f) ? mr->emissive : 0.0f;

            const auto& submeshes = mesh->GetSubmeshes();
            if (!hasExplicitMaterial && !submeshes.empty())
            {
                bindMeshTextures(nullptr, nullptr, nullptr);
                for (const MeshSubmesh& submesh : submeshes)
                {
                    const XMFLOAT4 tinted{submesh.diffuseColor.x * tint.x, submesh.diffuseColor.y * tint.y,
                                          submesh.diffuseColor.z * tint.z, submesh.diffuseColor.w * tint.w};
                    g.UpdateBasicConstants(wmat, view, proj, FiniteColor(tinted), XMFLOAT2(1, 1), emissive);
                    // MTL image references are intentionally not opened here:
                    // explicit material JSON remains the confined texture path.
                    mesh->RenderRange(g.GetContext(), submesh.indexStart, submesh.indexCount);
                }
            }
            else
            {
                g.UpdateBasicConstants(wmat, view, proj, tint, tiling, emissive);
                bindMeshTextures(srv, normalSrv, roughnessSrv);
                mesh->Render(g.GetContext());
            }
            ++stats.drawn;
        }

        // Sprite draws use their geometric normal and fully rough default.
        // Do not leak the last mesh's normal/roughness maps into that batch.
        g.SetBasicMaterialTextures(nullptr, nullptr);

        // The editor's Create Sprite surface produces SpriteRenderer entities,
        // while both editor viewports use this lightweight World renderer.
        // Resolve and sort the full sprite batch before drawing: higher layers
        // and orders are submitted later, with entity identity as the stable
        // final tie-breaker independent of EnTT storage iteration order.
        for (auto e : world.GetEntitiesWith<Transform, SpriteRenderer>())
        {
            ++stats.candidates;
            const SpriteRenderer* sprite = world.GetComponent<SpriteRenderer>(e);
            const ActiveComponent* active = world.GetComponent<ActiveComponent>(e);
            if (!sprite->visible || (active && !active->active))
            {
                continue;
            }
            ++stats.visible;
            const Transform* transform = world.GetComponent<Transform>(e);
            if (!ValidTransformHierarchy(world.GetRegistry(), *transform))
            {
                ++stats.rejected;
                continue;
            }
            ResolvedSpriteDraw resolved;
            if (ResolveSpriteDraw(e, *transform, *sprite, resolved))
            {
                spriteDraws.push_back(resolved);
            }
            else
            {
                ++stats.rejected;
                cache.WarnRejectedAssetOnce("sprite source rectangle", std::to_string(EntitySortKey(e)));
            }
        }

        std::sort(spriteDraws.begin(), spriteDraws.end(),
                  [](const ResolvedSpriteDraw& a, const ResolvedSpriteDraw& b)
                  {
                      return std::tuple{a.sprite->sortingLayer, a.sprite->orderInLayer, EntitySortKey(a.entity)} <
                             std::tuple{b.sprite->sortingLayer, b.sprite->orderInLayer, EntitySortKey(b.entity)};
                  });

        static const std::string spritePath = "__spark_primitive_sprite__.obj";
        Mesh* quad = spriteDraws.empty() ? nullptr : cache.GetOrLoad(g, spritePath, {});
        if (quad && quad->GetIndexCount() != 0)
        {
#ifdef SPARK_PLATFORM_WINDOWS
            ScopedSpriteOutputMergerState restoreOutputMergerState(g.GetContext());
            g.SetBasicBlendMode(GraphicsEngine::BasicBlendMode::Alpha);
            g.SetBasicDepthMode(GraphicsEngine::BasicDepthMode::ReadOnly);
#endif
            bool hasBoundSpriteSrv = false;
            ID3D11ShaderResourceView* lastSpriteSrv = nullptr;
            for (const ResolvedSpriteDraw& draw : spriteDraws)
            {
                const float pivotOffsetX = (0.5f - draw.pivot.x) * draw.size.x;
                const float pivotOffsetY = (draw.pivot.y - 0.5f) * draw.size.y;
                const XMMATRIX spriteLocal = XMMatrixScaling(draw.size.x, 1.0f, draw.size.y) *
                                             XMMatrixRotationX(XM_PIDIV2) *
                                             XMMatrixTranslation(pivotOffsetX, pivotOffsetY, 0.0f);
                const XMMATRIX worldMatrix = spriteLocal * draw.transform->GetWorldMatrix(world.GetRegistry());
                const XMMATRIX spriteWv = worldMatrix * view;
                if (!Graphics::IsFiniteMatrix(worldMatrix) || !Graphics::IsFiniteMatrix(spriteWv) ||
                    !Graphics::IsFiniteMatrix(spriteWv * proj))
                {
                    ++stats.rejected;
                    continue;
                }
                const SpriteRenderer* sprite = draw.sprite;
                ID3D11ShaderResourceView* texture = nullptr;
                if (!sprite->texturePath.empty())
                {
                    if (const auto& texturePath = cache.ResolveAsset(projectRootUtf8, sprite->texturePath))
                    {
                        texture = g.GetOrLoadTextureSRV(texturePath->cacheKey);
                    }
                    else
                    {
                        ++stats.rejected;
                        cache.WarnRejectedAssetOnce("sprite texture", sprite->texturePath);
                    }
                }
                g.UpdateBasicConstants(worldMatrix, view, proj, FiniteColor(sprite->color), draw.uvScale, 0.0f, 1.0f,
                                       draw.uvOffset);
                if (!hasBoundSpriteSrv || lastSpriteSrv != texture)
                {
                    g.SetBasicTexture(texture);
                    lastSpriteSrv = texture;
                    hasBoundSpriteSrv = true;
                }
                quad->Render(g.GetContext());
                ++stats.drawn;
            }
        }
        spriteDraws.clear();
        g.SetBasicTexture(nullptr);
        return stats;
    }

} // namespace Spark
