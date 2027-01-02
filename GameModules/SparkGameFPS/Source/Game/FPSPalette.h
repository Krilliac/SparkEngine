/**
 * @file FPSPalette.h
 * @brief Native Basic draw path for the module's opaque OBJ palettes.
 */
#pragma once

#include "FPSAssetPaths.h"
#include <Spark/Mesh.h>
#include <Spark/NativeGraphics.h>
#include <filesystem>
#include <memory>
#include <string_view>

namespace SparkFPS::Palette
{
    inline constexpr const wchar_t* Range = L"Models/FPS/Volt/range.obj";

    constexpr bool IsKit(std::wstring_view path)
    {
        return path.starts_with(L"Models/FPS/Kit/");
    }

    // Project packages can supply their own scene and omit the optional Volt assets.
    inline std::unique_ptr<Mesh> LoadOptional(const wchar_t* relative, ID3D11Device* device,
                                              ID3D11DeviceContext* context)
    {
        if (!device || !context)
        {
            return {};
        }
        const auto path = Spark::FPSAssets::Resolve(relative);
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec))
        {
            return {};
        }
        auto mesh = std::make_unique<Mesh>();
        if (FAILED(mesh->Initialize(device, context)) || !mesh->LoadFromFile(path) || mesh->GetIndexCount() == 0)
        {
            return {};
        }
        return mesh;
    }

#ifdef _WIN32
    // RenderScene may resolve deferred lighting and may finish with only the color target bound.
    // Hold the frame's actual attachments and viewport just across that call. The subsequent
    // Basic passes test against the original opaque depth and never write into the G-buffer.
    class SceneTargets
    {
      public:
        explicit SceneTargets(ID3D11DeviceContext* context) : m_context(context)
        {
            if (!m_context)
            {
                return;
            }
            m_context->OMGetRenderTargets(1, m_color.GetAddressOf(), m_depth.GetAddressOf());
            m_context->RSGetState(m_raster.GetAddressOf());
            m_context->RSGetViewports(&m_count, m_views);
        }

        ~SceneTargets()
        {
            if (!m_context || !m_color || !m_depth)
            {
                return;
            }
            // The post-process inputs are no longer read. Release both SRVs before writing depth.
            ID3D11ShaderResourceView* empty[2]{};
            m_context->PSSetShaderResources(0, 2, empty);
            m_context->OMSetRenderTargets(1, m_color.GetAddressOf(), m_depth.Get());
            m_context->RSSetState(m_raster.Get());
            if (m_count)
            {
                m_context->RSSetViewports(m_count, m_views);
            }
        }

        SceneTargets(const SceneTargets&) = delete;
        SceneTargets& operator=(const SceneTargets&) = delete;

      private:
        ID3D11DeviceContext* m_context;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_color;
        Microsoft::WRL::ComPtr<ID3D11DepthStencilView> m_depth;
        Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_raster;
        UINT m_count{D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE};
        D3D11_VIEWPORT m_views[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
    };
#endif

    inline void Draw(Spark::NativeGraphics& renderer, Mesh& mesh, ID3D11DeviceContext* context,
                     const DirectX::XMMATRIX& world, const DirectX::XMMATRIX& view, const DirectX::XMMATRIX& projection,
                     float emissive = 0.0f)
    {
        // Start each batch with the default textures, even after a textured JSON material.
        renderer.SetBasicShaders();
        renderer.SetBasicBlendMode(Spark::NativeBasicBlendMode::Opaque);
        renderer.SetBasicDepthMode(Spark::NativeBasicDepthMode::Default);
        const auto& groups = mesh.GetSubmeshes();
        if (groups.empty())
        {
            renderer.UpdateBasicConstants(world, view, projection, DirectX::XMFLOAT4{1, 1, 1, 1},
                                          DirectX::XMFLOAT2{1, 1}, emissive);
            mesh.Render(context);
            return;
        }

        for (const auto& group : groups)
        {
            renderer.UpdateBasicConstants(world, view, projection, group.diffuseColor, DirectX::XMFLOAT2{1, 1},
                                          emissive);
            mesh.RenderRange(context, group.indexStart, group.indexCount);
        }
    }
} // namespace SparkFPS::Palette
