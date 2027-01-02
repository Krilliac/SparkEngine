/// @file MaterialPreviewShading.h
/// Linear-space CPU preview of authored PBR parameters. Borrows the panel's material and thumbnail for one draw.
#pragma once

#include <cmath>
#include "MaterialEditorParameters.h"
#include "MaterialPreviewTypes.h"

namespace SparkEditor::MaterialPreview
{
    inline const TextureSlot* AlbedoSlot(const MaterialDefinition& material) noexcept
    {
        for (const auto& slot : material.textureSlots)
        {
            if (slot.name == "Albedo")
            {
                return &slot;
            }
        }
        return nullptr;
    }

    namespace Detail
    {
        using Color = std::array<float, 4>;
        struct Vec
        {
            float x, y, z;
        };

        inline float Unit(float value) noexcept
        {
            return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
        }

        inline float Dot(Vec a, Vec b) noexcept
        {
            return a.x * b.x + a.y * b.y + a.z * b.z;
        }

        inline Vec Normalize(Vec a) noexcept
        {
            const float scale = 1.0f / std::sqrt(std::max(1e-8f, Dot(a, a)));
            return {a.x * scale, a.y * scale, a.z * scale};
        }

        inline int Address(int index, int size, TextureSlot::WrapMode mode) noexcept
        {
            using Wrap = TextureSlot::WrapMode;
            switch (mode)
            {
            case Wrap::Clamp:
                return std::clamp(index, 0, size - 1);
            case Wrap::Border:
                return index < 0 || index >= size ? -1 : index;
            case Wrap::Mirror:
                index = (index % (2 * size) + 2 * size) % (2 * size);
                return index < size ? index : 2 * size - 1 - index;
            default:
                return (index % size + size) % size;
            }
        }

        inline Color Texel(const Image& image, const TextureSlot& slot, int x, int y) noexcept
        {
            x = Address(x, image.width, slot.wrapU);
            y = Address(y, image.height, slot.wrapV);
            if (x < 0 || y < 0)
            {
                return {};
            }
            static const auto linear = []
            {
                std::array<float, 256> lookup{};
                for (std::size_t i = 0; i < lookup.size(); ++i)
                {
                    const float c = static_cast<float>(i) / 255.0f;
                    lookup[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
                }
                return lookup;
            }();
            const auto* p = image.rgba.data() + (static_cast<std::size_t>(y) * image.width + x) * 4;
            return {linear[p[0]], linear[p[1]], linear[p[2]], p[3] / 255.0f};
        }

        inline Color Sample(const Image& image, const TextureSlot& slot, float u, float v) noexcept
        {
            const float x = (u * slot.tilingU + slot.offsetU) * image.width;
            const float y = (v * slot.tilingV + slot.offsetV) * image.height;
            if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x) > 1e9f || std::abs(y) > 1e9f)
            {
                return {1, 1, 1, 1};
            }
            if (slot.filter == TextureSlot::FilterMode::Point)
            {
                return Texel(image, slot, static_cast<int>(std::floor(x)), static_cast<int>(std::floor(y)));
            }

            // One filtered thumbnail level: higher order GPU modes use bilinear interpolation here.
            const int left = static_cast<int>(std::floor(x - 0.5f));
            const int top = static_cast<int>(std::floor(y - 0.5f));
            const float dx = x - 0.5f - left, dy = y - 0.5f - top;
            const Color a = Texel(image, slot, left, top), b = Texel(image, slot, left + 1, top);
            const Color c = Texel(image, slot, left, top + 1), d = Texel(image, slot, left + 1, top + 1);
            Color result{};
            for (std::size_t i = 0; i < result.size(); ++i)
            {
                result[i] = std::lerp(std::lerp(a[i], b[i], dx), std::lerp(c[i], d[i], dx), dy);
            }
            return result;
        }

        inline float Pow5(float x) noexcept
        {
            return x * x * x * x * x;
        }

        inline std::uint8_t Byte(float value) noexcept
        {
            return static_cast<std::uint8_t>(std::lround(Unit(value) * 255.0f));
        }

        inline float Display(float x, bool lit) noexcept
        {
            // Compress HDR lighting, preserving exact base colors when inspecting unlit albedo.
            if (lit)
            {
                x = x * (2.51f * x + 0.03f) / (x * (2.43f * x + 0.59f) + 0.14f);
            }
            x = Unit(x);
            return x <= 0.0031308f ? 12.92f * x : 1.055f * std::pow(x, 1.0f / 2.4f) - 0.055f;
        }

        struct Surface
        {
            Color albedo{0.8f, 0.8f, 0.8f, 1.0f}, emission{};
            PbrParameters pbr;
            Lighting lighting;
            Vec light, halfVector;
            float alphaSquared, geometryK, keyFresnel;
            const TextureSlot* slot;
            const Image* image;

            Surface(const MaterialDefinition& material, Lighting mode, float yaw, const Image* texture) noexcept
                : lighting(mode), slot(AlbedoSlot(material)), image(texture && texture->Valid() ? texture : nullptr)
            {
                ClampPbrParameters(ExtractPbrParameters(material), pbr);
                float opacity = 1.0f;
                for (const auto& p : material.parameters)
                {
                    if (p.name == "albedoColor" || p.name == "baseColor")
                    {
                        for (int i = 0; i < 4; ++i)
                        {
                            albedo[i] = Unit(p.floatValues[i]);
                        }
                    }
                    else if (p.name == "opacity")
                    {
                        opacity = Unit(p.floatValues[0]);
                    }
                    else if (p.name == "emissionColor")
                    {
                        for (int i = 0; i < 3; ++i)
                        {
                            emission[i] =
                                std::clamp(p.floatValues[i], 0.0f, 64.0f) * std::min(pbr.emissiveIntensity, 64.0f);
                        }
                    }
                }
                albedo[3] *= opacity;
                // Orbit the softbox slightly so rotation is visible even on a bare, isotropic sphere.
                light = mode == Lighting::Daylight
                            ? Normalize({0.65f, 0.87f, 0.32f})
                            : Normalize({-0.66f + 0.35f * std::sin(yaw), 0.73f, 0.58f + 0.23f * std::cos(yaw)});
                halfVector = Normalize({light.x, light.y, light.z + 1.0f});
                keyFresnel = Pow5(1.0f - halfVector.z);
                const float alpha = std::max(0.075f, pbr.roughness * pbr.roughness);
                alphaSquared = alpha * alpha;
                geometryK = (pbr.roughness + 1.0f) * (pbr.roughness + 1.0f) / 8.0f;
            }

            Vertex Shade(Vec position, Vec normal, float u, float v) const noexcept
            {
                Color color = albedo;
                if (slot && image)
                {
                    const Color map = Sample(*image, *slot, u, v);
                    for (int i = 0; i < 4; ++i)
                    {
                        color[i] *= map[i];
                    }
                }
                if (lighting != Lighting::Unlit)
                {
                    Illuminate(color, normal);
                }
                for (int i = 0; i < 3; ++i)
                {
                    color[i] = Display(color[i] + emission[i], lighting != Lighting::Unlit || emission[i] > 0.0f);
                }
                return {position.x, position.y, Byte(color[0]), Byte(color[1]), Byte(color[2]), Byte(color[3])};
            }

            void Illuminate(Color& color, Vec n) const noexcept
            {
                // Cook-Torrance GGX with an orthographic view along +Z and a hemispherical studio environment.
                const float nl = lighting == Lighting::Environment ? 0.0f : Unit(Dot(n, light));
                const float nv = Unit(n.z), nh = Unit(Dot(n, halfVector));
                const float d = nh * nh * (alphaSquared - 1.0f) + 1.0f;
                const float visibility = 4.0f * std::lerp(geometryK, 1.0f, nl) * std::lerp(geometryK, 1.0f, nv);
                const float specular = alphaSquared / (d * d * visibility);
                const float sky = Unit(n.y * 0.5f + 0.5f);
                const float reflection = std::lerp(Unit(0.5f + n.y * nv), sky, pbr.roughness);
                const float rim = Pow5(1.0f - nv);
                constexpr Color skyTint{0.61f, 0.78f, 1.0f}, keyTint{1.0f, 0.93f, 0.81f};
                for (int i = 0; i < 3; ++i)
                {
                    const float f0 = std::lerp(0.04f, color[i], pbr.metallic);
                    const float f = std::lerp(f0, 1.0f, keyFresnel);
                    const float diffuse = color[i] * (1.0f - pbr.metallic) * (1.0f - f);
                    const float direct = nl * keyTint[i] * (diffuse + f * specular);
                    const float ambient = diffuse * (0.055f + skyTint[i] * sky * 0.29f);
                    const float reflected = std::lerp(f0, 1.0f, rim) * (0.05f + skyTint[i] * reflection * reflection) *
                                            (1.0f - pbr.roughness * 0.55f);
                    color[i] = direct + (ambient + reflected) * pbr.ambientOcclusion;
                }
            }
        };
    } // namespace Detail
} // namespace SparkEditor::MaterialPreview
