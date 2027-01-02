/**
 * @file SceneMeshPass.h
 * @brief Mesh shading shared by the D3D11 Scene View and its headless projection test.
 */
#pragma once

#ifdef _WIN32
#include "StudioViewportShaders.h"
#include "Engine/ECS/Components/CoreComponents.h"
#include "Graphics/GraphicsEngine.h"
#include "Graphics/Mesh.h"
#include "Graphics/WorldBasicRenderer.h"

#include <cmath>
#include <cstring>
#include <string_view>

namespace SparkEditor::SceneShading
{
    inline DirectX::XMFLOAT4 FiniteTint(const DirectX::XMFLOAT4& color)
    {
        if (std::isfinite(color.x) && std::isfinite(color.y) && std::isfinite(color.z) && std::isfinite(color.w))
        {
            return color;
        }
        return {1, 1, 1, 1};
    }

    // A material override replaces the imported ranges, even when its path is rejected.
    // Texture pointers are borrowed only until the current draw finishes.
    struct Surface
    {
        explicit Surface(const ::MeshRenderer& renderer)
            : tint(FiniteTint(renderer.baseColorTint)), hasOverride(!renderer.materialPath.empty())
        {
            emissive = std::isfinite(renderer.emissive) && renderer.emissive > 0 ? renderer.emissive : 0.0f;
            authored = hasOverride || emissive > 0 || tint.x != 1 || tint.y != 1 || tint.z != 1 || tint.w != 1 ||
                       !renderer.meshPath.starts_with("__spark_primitive_");
        }

        void Resolve(const ::MeshRenderer& renderer, GraphicsEngine& graphics, Spark::WorldMeshCache& cache,
                     std::string_view projectRoot, Spark::WorldBasicRenderStats& stats)
        {
            if (!hasOverride)
            {
                return;
            }
            const auto& path = cache.ResolveAsset(projectRoot, renderer.materialPath);
            if (!path)
            {
                ++stats.rejected;
                cache.WarnRejectedAssetOnce("material asset", renderer.materialPath);
            }
            else if (path->nativePath.extension() == ".json")
            {
                if (const auto* material = graphics.GetOrLoadBasicMaterial(renderer.materialPath, projectRoot))
                {
                    albedo = material->srv.Get();
                    normal = material->normalSrv.Get();
                    roughness = material->roughnessSrv.Get();
                    if (std::isfinite(material->tiling.x) && std::isfinite(material->tiling.y))
                    {
                        tiling = material->tiling;
                    }
                }
            }
            else
            {
                albedo = graphics.GetOrLoadTextureSRV(path->cacheKey);
            }
        }

        DirectX::XMFLOAT4 RangeColor(const DirectX::XMFLOAT4& kd) const
        {
            return FiniteTint({kd.x * tint.x, kd.y * tint.y, kd.z * tint.z, kd.w * tint.w});
        }

        DirectX::XMFLOAT4 tint;
        bool hasOverride;
        bool authored;
        float emissive;
        DirectX::XMFLOAT2 tiling{1, 1};
        ID3D11ShaderResourceView* albedo = nullptr;
        ID3D11ShaderResourceView* normal = nullptr;
        ID3D11ShaderResourceView* roughness = nullptr;
    };

    struct StudioBindings
    {
        ID3D11VertexShader* vs;
        ID3D11PixelShader* ps;
        ID3D11InputLayout* layout;
        ID3D11SamplerState* sampler;
        ID3D11Buffer* frame;
        ID3D11Buffer* object;
        ID3D11ShaderResourceView* white;
    };

    // The viewport owns its target, depth, rasterizer (including MSAA) and blending throughout.
    // Only shader bindings change. The editor owns both pairs of CBs: restoring a binding alone
    // cannot restore an engine buffer overwritten by WRITE_DISCARD.
    class MeshPass
    {
      public:
        MeshPass(GraphicsEngine& graphics, const StudioBindings& studio, ID3D11Buffer* basicFrame,
                 ID3D11Buffer* basicObject, const DirectX::XMMATRIX& view, const DirectX::XMMATRIX& projection,
                 const DirectX::XMFLOAT3& camera, bool shaded)
            : m_graphics(graphics), m_context(graphics.GetContext()), m_studio(studio), m_basicFrame(basicFrame),
              m_basicObject(basicObject), m_view(view), m_projection(projection), m_camera(camera), m_shaded(shaded)
        {
            BindStudio();
        }

        MeshPass(const MeshPass&) = delete;
        MeshPass& operator=(const MeshPass&) = delete;
        ~MeshPass()
        {
            if (m_basicBound)
            {
                FinishMeshes();
            }
        }

        bool UsesBasic(const Surface& surface) const { return m_shaded && surface.authored; }

        // Assumes an imported mesh or an explicitly styled primitive. Compute the inverse
        // transpose once per world matrix even when the OBJ has dozens of material ranges.
        bool DrawBasic(Mesh& mesh, const DirectX::XMMATRIX& world, const Surface& surface)
        {
            if (!m_uploadedFrame)
            {
                if (!Upload(m_basicFrame, m_graphics.MakeBasicFrameConstants(m_view, m_projection, m_camera)))
                {
                    return false;
                }
                m_uploadedFrame = true;
            }
            if (!m_basicBound)
            {
                m_graphics.SetBasicShaders();
                ID3D11Buffer* buffers[] = {m_basicObject, m_basicFrame};
                m_context->VSSetConstantBuffers(0, 2, buffers);
                m_context->PSSetConstantBuffers(0, 2, buffers);
                // SetBasicShaders installs default white, flat normal and fully rough textures.
                m_albedo = m_normal = m_roughness = nullptr;
                m_basicBound = true;
            }
            if (m_albedo != surface.albedo)
            {
                m_graphics.SetBasicTexture(surface.albedo);
                m_albedo = surface.albedo;
            }
            if (m_normal != surface.normal || m_roughness != surface.roughness)
            {
                m_graphics.SetBasicMaterialTextures(surface.normal, surface.roughness);
                m_normal = surface.normal;
                m_roughness = surface.roughness;
            }

            auto constants = GraphicsEngine::MakeBasicObjectConstants(world, m_view, m_projection, surface.tint,
                                                                      surface.tiling, surface.emissive, 1, {0, 0});
            return DrawRanges(mesh, surface, surface.tint,
                              [&](const DirectX::XMFLOAT4& color)
                              {
                                  constants.ObjectColor = color;
                                  return Upload(m_basicObject, constants);
                              });
        }

        // Unlit uses the same Kd and tint as Shaded, without lighting or procedural blockout grids.
        // Normals, depth and wireframe continue through the Studio diagnostic shader.
        bool DrawStudio(Mesh& mesh, const Surface& surface, StudioObjectConstants& constants)
        {
            PrepareStudio(surface, constants);
            const auto fallback = surface.authored ? surface.tint : constants.BaseColor;
            return DrawRanges(mesh, surface, fallback,
                              [&](const DirectX::XMFLOAT4& color)
                              {
                                  constants.BaseColor = color;
                                  return Upload(m_studio.object, constants);
                              });
        }

        bool BindSmoothSphere(const Surface& surface, StudioObjectConstants& constants)
        {
            PrepareStudio(surface, constants);
            return Upload(m_studio.object, constants);
        }

        // The grid reads Studio frame b0, and the following sprite batch also needs b1 and s0.
        void FinishMeshes()
        {
            if (m_basicBound)
            {
                BindStudio();
                m_basicBound = false;
            }
            ID3D11ShaderResourceView* empty[3]{};
            m_context->PSSetShaderResources(0, 3, empty);
        }

      private:
        void BindStudio()
        {
            m_context->IASetInputLayout(m_studio.layout);
            m_context->VSSetShader(m_studio.vs, nullptr, 0);
            m_context->PSSetShader(m_studio.ps, nullptr, 0);
            ID3D11Buffer* buffers[] = {m_studio.frame, m_studio.object};
            m_context->VSSetConstantBuffers(0, 2, buffers);
            m_context->PSSetConstantBuffers(0, 2, buffers);
            m_context->PSSetSamplers(0, 1, &m_studio.sampler);
        }

        void PrepareStudio(const Surface& surface, StudioObjectConstants& constants)
        {
            if (m_basicBound)
            {
                BindStudio();
                m_basicBound = false;
            }
            constants.MaterialParams.z = surface.albedo ? 1.0f : 0.0f;
            constants.UVScaleOffset = {surface.tiling.x, surface.tiling.y, 0, 0};
            constants.ExtraMaterialFlags = {surface.normal ? 1.0f : 0.0f, surface.roughness ? 1.0f : 0.0f, 0.0f,
                                            surface.authored ? 1.0f : 0.0f};
            ID3D11ShaderResourceView* views[] = {surface.albedo ? surface.albedo : m_studio.white,
                                                 surface.normal ? surface.normal : m_studio.white,
                                                 surface.roughness ? surface.roughness : m_studio.white};
            m_context->PSSetShaderResources(0, 3, views);
        }

        template <class T> bool Upload(ID3D11Buffer* buffer, const T& constants)
        {
            static_assert(sizeof(T) % 16 == 0);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (!buffer || FAILED(m_context->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            {
                return false;
            }
            std::memcpy(mapped.pData, &constants, sizeof(T));
            m_context->Unmap(buffer, 0);
            return true;
        }

        template <class Update>
        bool DrawRanges(Mesh& mesh, const Surface& surface, const DirectX::XMFLOAT4& fallback, Update update)
        {
            const auto& ranges = mesh.GetSubmeshes();
            if (!surface.hasOverride && !ranges.empty())
            {
                for (const auto& range : ranges)
                {
                    if (!update(surface.RangeColor(range.diffuseColor)))
                    {
                        return false;
                    }
                    mesh.RenderRange(m_context, range.indexStart, range.indexCount);
                }
            }
            else
            {
                if (!update(fallback))
                {
                    return false;
                }
                mesh.Render(m_context);
            }
            return true;
        }

        GraphicsEngine& m_graphics;
        ID3D11DeviceContext* m_context;
        StudioBindings m_studio;
        ID3D11Buffer* m_basicFrame;
        ID3D11Buffer* m_basicObject;
        DirectX::XMMATRIX m_view;
        DirectX::XMMATRIX m_projection;
        DirectX::XMFLOAT3 m_camera;
        bool m_shaded;
        bool m_basicBound = false;
        bool m_uploadedFrame = false;
        ID3D11ShaderResourceView* m_albedo = nullptr;
        ID3D11ShaderResourceView* m_normal = nullptr;
        ID3D11ShaderResourceView* m_roughness = nullptr;
    };
} // namespace SparkEditor::SceneShading
#endif
