/**
 * @file StudioViewportShaders.h
 * @brief Supplies shader source for scene shading in the Windows studio viewport.
 */
#pragma once

#ifdef _WIN32
#include <DirectXMath.h>
#include <string>
#include <string_view>

namespace SparkEditor
{
    namespace SceneShading
    {
        struct alignas(16) StudioFrameConstants
        {
            DirectX::XMFLOAT4X4 ViewProj;
            DirectX::XMFLOAT4X4 InvViewProj;
            DirectX::XMFLOAT4 CameraPosAndMode;
            DirectX::XMFLOAT4 SunDirAndGrid;
            DirectX::XMFLOAT4 SkyZenith;
            DirectX::XMFLOAT4 SkyHorizon;
            DirectX::XMFLOAT4 GroundAbyss;
            DirectX::XMFLOAT4 GridParams;
            DirectX::XMFLOAT4 ShadowCasterPosType[16];
            DirectX::XMFLOAT4 ShadowCasterHalfExtentsYaw[16];
        };

        struct alignas(16) StudioObjectConstants
        {
            DirectX::XMFLOAT4X4 World;
            DirectX::XMFLOAT4X4 WorldInvTranspose;
            DirectX::XMFLOAT4 BaseColor;
            DirectX::XMFLOAT4 MaterialParams; // x: metallic, y: roughness, z: hasTexture, w: surfaceStyle
            DirectX::XMFLOAT4 UVScaleOffset;
            DirectX::XMFLOAT4
                ExtraMaterialFlags; // x: hasNormalMap, y: hasRoughnessMap, z: isSprite, w: authored surface
        };

        // Keep each raw literal below the MSVC C2026 limit of 16,380 bytes.
        inline constexpr std::string_view kStudioViewportHlslPartA = R"(
            cbuffer StudioFrameCB : register(b0)
            {
                matrix ViewProj;
                matrix InvViewProj;
                float4 CameraPosAndMode;
                float4 SunDirAndGrid;
                float4 SkyZenith;
                float4 SkyHorizon;
                float4 GroundAbyss;
                float4 GridParams; // x: centerX, y: centerZ, z: casterCount, w: platformTopY
                float4 ShadowCasterPosType[16]; // xyz: worldCenter, w: shape (0=box, 1=sphere, 2=cylinder)
                float4 ShadowCasterHalfExtentsYaw[16]; // xyz: worldHalfExtents, w: yawRadians
            };

            cbuffer StudioObjectCB : register(b1)
            {
                matrix World;
                matrix WorldInvTranspose;
                float4 BaseColor;
                float4 MaterialParams; // x: metallic, y: roughness, z: hasTexture, w: style (0=prop, 1=floor, 2=sphere, 3=selectedProp, 4=sprite)
                float4 UVScaleOffset;
                float4 ExtraMaterialFlags; // x: hasNormalMap, y: hasRoughnessMap, z: isSprite, w: authored surface
            };

            Texture2D MainTex : register(t0);
            Texture2D NormalTex : register(t1);
            Texture2D RoughnessTex : register(t2);
            SamplerState MainSamp : register(s0);

            float3 ACESFilmic(float3 x)
            {
                const float a = 2.51f;
                const float b = 0.03f;
                const float c = 2.43f;
                const float d = 0.59f;
                const float e = 0.14f;
                return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
            }

            float ComputeContactShadow(float3 worldPos)
            {
                int count = (int)GridParams.z;
                float occ = 0.0f;
                [loop]
                for (int i = 0; i < count; ++i)
                {
                    float3 center = ShadowCasterPosType[i].xyz;
                    float3 halfExt = ShadowCasterHalfExtentsYaw[i].xyz;
                    float bottomY = center.y - halfExt.y;
                    float footprint = max(halfExt.x, halfExt.z) * 1.24f;
                    float dy = worldPos.y - bottomY;
                    if (dy > -0.30f && dy < 0.22f)
                    {
                        float2 dXZ = worldPos.xz - center.xz;
                        float heightSpread = 1.0f + max(0.0f, -dy) * 0.9f;
                        float r = max(0.22f, footprint * heightSpread);
                        float falloff = exp(-dot(dXZ, dXZ) / (r * r * 0.62f));
                        occ = max(occ, falloff * 0.34f);
                    }
                }
                return occ;
            }

            float ComputeDirectionalSunShadow(float3 worldPos, float3 L)
            {
                if (L.y <= 0.05f)
                {
                    return 0.0f;
                }
                int count = (int)GridParams.z;
                float3 rayStart = worldPos + float3(0.0f, 0.005f, 0.0f);
                float shadow = 0.0f;

                [loop]
                for (int i = 0; i < count; ++i)
                {
                    float4 posType = ShadowCasterPosType[i];
                    float4 extYaw = ShadowCasterHalfExtentsYaw[i];
                    float3 H = max(extYaw.xyz, float3(0.02f, 0.02f, 0.02f));
                    float yaw = extYaw.w;
                    float cy = cos(yaw);
                    float sy = sin(yaw);

                    float3 rel = rayStart - posType.xyz;
                    float3 O = float3(rel.x * cy - rel.z * sy, rel.y, rel.x * sy + rel.z * cy);
                    float3 D = float3(L.x * cy - L.z * sy, L.y, L.x * sy + L.z * cy);

                    float shape = posType.w;
                    float signedDist = 10.0f;
                    float tBest = 0.0f;

                    if (shape > 0.5f && shape < 1.5f)
                    {
                        float3 Os = O / H;
                        float3 Ds = D / H;
                        float d2 = max(dot(Ds, Ds), 1e-6f);
                        tBest = -dot(Os, Ds) / d2;
                        if (tBest > 0.005f)
                        {
                            float3 Qs = Os + tBest * Ds;
                            float rMean = (H.x + H.y + H.z) * 0.3333333f;
                            signedDist = (length(Qs) - 1.0f) * rMean;
                        }
                    }
                    else if (shape >= 1.5f)
                    {
                        float rXZ = 0.5f * (H.x + H.z);
                        float a = dot(D.xz, D.xz);
                        float b = dot(O.xz, D.xz);
                        float c = dot(O.xz, O.xz) - rXZ * rXZ;
                        float safeDy = (D.y >= 0.0f ? 1.0f : -1.0f) * max(abs(D.y), 1e-5f);
                        float ty0 = (-H.y - O.y) / safeDy;
                        float ty1 = ( H.y - O.y) / safeDy;
                        float tEnter = min(ty0, ty1);
                        float tExit = max(ty0, ty1);
                        bool hitCyl = false;
                        if (a > 1e-6f)
                        {
                            float disc = b * b - a * c;
                            if (disc >= 0.0f)
                            {
                                float sDisc = sqrt(disc);
                                float tc0 = (-b - sDisc) / a;
                                float tc1 = (-b + sDisc) / a;
                                tEnter = max(tEnter, min(tc0, tc1));
                                tExit = min(tExit, max(tc0, tc1));
                                hitCyl = (tExit > max(tEnter, 0.0f));
                            }
                        }
                        else if (c <= 0.0f)
                        {
                            hitCyl = (tExit > max(tEnter, 0.0f));
                        }

                        if (hitCyl)
                        {
                            tBest = 0.5f * (max(tEnter, 0.0f) + tExit);
                        }
                        else
                        {
                            tBest = max(0.0f, -dot(O, D));
                            [unroll]
                            for (int k = 0; k < 4; ++k)
                            {
                                float3 pRay = O + tBest * D;
                                float rLen = length(pRay.xz);
                                float2 clampedXZ = (rLen > rXZ && rLen > 1e-6f) ? (pRay.xz * (rXZ / rLen)) : pRay.xz;
                                float3 closestPt = float3(clampedXZ.x, clamp(pRay.y, -H.y, H.y), clampedXZ.y);
                                tBest = max(0.0f, dot(closestPt - O, D));
                            }
                        }

                        if (tBest > 0.005f)
                        {
                            float3 Q = O + tBest * D;
                            float2 dCyl = float2(length(Q.xz) - rXZ, abs(Q.y) - H.y);
                            signedDist = min(max(dCyl.x, dCyl.y), 0.0f) + length(max(dCyl, float2(0.0f, 0.0f)));
                        }
                    }
                    else
                    {
                        float3 signD = float3(D.x >= 0.0f ? 1.0f : -1.0f,
                                              D.y >= 0.0f ? 1.0f : -1.0f,
                                              D.z >= 0.0f ? 1.0f : -1.0f);
                        float3 safeD = signD * max(abs(D), float3(1e-5f, 1e-5f, 1e-5f));
                        float3 t0 = (-H - O) / safeD;
                        float3 t1 = ( H - O) / safeD;
                        float3 tMin3 = min(t0, t1);
                        float3 tMax3 = max(t0, t1);
                        float tEnter = max(max(tMin3.x, tMin3.y), tMin3.z);
                        float tExit = min(min(tMax3.x, tMax3.y), tMax3.z);

                        if (tExit > max(tEnter, 0.0f))
                        {
                            tBest = 0.5f * (max(tEnter, 0.0f) + tExit);
                            float3 q = abs(O + tBest * D) - H;
                            signedDist = max(q.x, max(q.y, q.z));
                        }
                        else
                        {
                            tBest = max(0.0f, -dot(O, D));
                            [unroll]
                            for (int k = 0; k < 4; ++k)
                            {
                                float3 closestPt = clamp(O + tBest * D, -H, H);
                                tBest = max(0.0f, dot(closestPt - O, D));
                            }
                            if (tBest > 0.005f)
                            {
                                float3 q = abs(O + tBest * D) - H;
                                signedDist = length(max(q, float3(0.0f, 0.0f, 0.0f)));
                            }
                        }
                    }

                    if (tBest > 0.005f)
                    {
                        float penumbra = 0.018f + 0.044f * clamp(tBest, 0.0f, 14.0f);
                        float casterShadow = 1.0f - smoothstep(-penumbra, penumbra, signedDist);
                        casterShadow *= saturate(tBest * 20.0f);
                        shadow = max(shadow, casterShadow);
                    }
                }
                return saturate(shadow);
            }
        )";

        inline constexpr std::string_view kStudioViewportHlslPartB = R"(
            struct SkyVSOut
            {
                float4 Position : SV_POSITION;
                float2 Ndc : TEXCOORD0;
            };

            SkyVSOut SkyVS(uint vid : SV_VertexID)
            {
                SkyVSOut o;
                float2 uv = float2((vid << 1) & 2, vid & 2);
                o.Ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
                o.Position = float4(o.Ndc, 1.0f, 1.0f);
                return o;
            }

            float4 SkyPS(SkyVSOut input) : SV_TARGET
            {
                float4 nearW = mul(float4(input.Ndc, 0.0f, 1.0f), InvViewProj);
                float4 farW  = mul(float4(input.Ndc, 1.0f, 1.0f), InvViewProj);
                float3 p0 = nearW.xyz / max(abs(nearW.w), 1e-6f);
                float3 p1 = farW.xyz  / max(abs(farW.w), 1e-6f);
                float3 ray = normalize(p1 - p0);

                float up = ray.y;
                float3 sky;
                if (up >= 0.0f)
                {
                    float t = pow(saturate(up), 0.50f);
                    sky = lerp(SkyHorizon.rgb, SkyZenith.rgb, t);
                    float sunDot = saturate(dot(ray, normalize(SunDirAndGrid.xyz)));
                    sky += float3(1.00f, 0.90f, 0.72f) * (pow(sunDot, 28.0f) * 0.18f + pow(sunDot, 320.0f) * 0.55f);
                }
                else
                {
                    float downT = 1.0f - exp(up * 9.5f);
                    sky = lerp(SkyHorizon.rgb * 0.88f, GroundAbyss.rgb, saturate(downT));
                }

                // Luminous aerial horizon mist band
                float horizonGlow = exp(-abs(up) * 18.0f);
                sky = lerp(sky, SkyHorizon.rgb * 1.10f, horizonGlow * 0.25f);
                return float4(saturate(sky), 1.0f);
            }

            struct MeshVSIn
            {
                float3 Position : POSITION;
                float3 Normal   : NORMAL;
                float2 TexCoord : TEXCOORD0;
            };

            struct MeshVSOut
            {
                float4 Position : SV_POSITION;
                float3 WorldPos : TEXCOORD0;
                float3 Normal   : TEXCOORD1;
                float2 TexCoord : TEXCOORD2;
            };

            MeshVSOut StudioMeshVS(MeshVSIn input)
            {
                MeshVSOut o;
                float4 wp = mul(float4(input.Position, 1.0f), World);
                o.WorldPos = wp.xyz;
                o.Position = mul(wp, ViewProj);
                // Enforce exact analytical spherical normals when rendering studio spheres (style == 2)
                float3 objN = (abs(MaterialParams.w - 2.0f) < 0.1f && dot(input.Position, input.Position) > 1e-6f)
                                  ? normalize(input.Position)
                                  : input.Normal;
                float3 worldN = mul(objN, (float3x3)WorldInvTranspose);
                float nLen2 = dot(worldN, worldN);
                o.Normal = (nLen2 > 1e-12f) ? (worldN * rsqrt(nLen2)) : float3(0.0f, 1.0f, 0.0f);
                o.TexCoord = input.TexCoord * UVScaleOffset.xy + UVScaleOffset.zw;
                return o;
            }

            float TriplanarGridLine(float3 wp, float3 nAbs, float scale, float widthPx)
            {
                float2 cX = wp.zy * scale;
                float2 cY = wp.xz * scale;
                float2 cZ = wp.xy * scale;
                float2 gX = abs(frac(cX - 0.5f) - 0.5f) / max(fwidth(cX) * widthPx, 1e-4f);
                float2 gY = abs(frac(cY - 0.5f) - 0.5f) / max(fwidth(cY) * widthPx, 1e-4f);
                float2 gZ = abs(frac(cZ - 0.5f) - 0.5f) / max(fwidth(cZ) * widthPx, 1e-4f);
                float lX = 1.0f - saturate(min(gX.x, gX.y));
                float lY = 1.0f - saturate(min(gY.x, gY.y));
                float lZ = 1.0f - saturate(min(gZ.x, gZ.y));
                return lX * nAbs.x + lY * nAbs.y + lZ * nAbs.z;
            }

            float2 EnvBRDFApprox(float roughness, float NdotV)
            {
                const float4 c0 = float4(-1.0f, -0.0275f, -0.572f, 0.022f);
                const float4 c1 = float4(1.0f, 0.0425f, 1.04f, -0.04f);
                float4 r = roughness * c0 + c1;
                float a004 = min(r.x * r.x, exp2(-9.28f * NdotV)) * r.x + r.y;
                return float2(-1.04f, 1.04f) * a004 + r.zw;
            }
        )";

        inline constexpr std::string_view kStudioViewportHlslPartC = R"(
            float4 StudioMeshPS(MeshVSOut input) : SV_TARGET
            {
                int mode = (int)(CameraPosAndMode.w + 0.5f);
                float3 toCam = CameraPosAndMode.xyz - input.WorldPos;
                float dist = length(toCam);
                float3 V = toCam / max(dist, 1e-5f);

                float nLen2 = dot(input.Normal, input.Normal);
                float3 N = (nLen2 > 1e-12f) ? (input.Normal * rsqrt(nLen2)) : float3(0.0f, 1.0f, 0.0f);
                if (dot(N, V) < 0.0f)
                {
                    N = -N;
                }

                // Evaluate screen-space derivatives in uniform control flow for cotangent normal mapping
                // and Kaplanyan geometric specular antialiasing.
                float3 dp1 = ddx(input.WorldPos);
                float3 dp2 = ddy(input.WorldPos);
                float2 duv1 = ddx(input.TexCoord);
                float2 duv2 = ddy(input.TexCoord);
                float4 mainSample = MainTex.Sample(MainSamp, input.TexCoord);
                float3 normalSample = NormalTex.Sample(MainSamp, input.TexCoord).xyz;
                float roughnessSample = RoughnessTex.Sample(MainSamp, input.TexCoord).r;

                if (ExtraMaterialFlags.x > 0.5f)
                {
                    float3 nTS = normalSample * 2.0f - 1.0f;
                    float3 dp2perp = cross(dp2, N);
                    float3 dp1perp = cross(N, dp1);
                    float3 T = dp2perp * duv1.x + dp1perp * duv2.x;
                    float3 B = dp2perp * duv1.y + dp1perp * duv2.y;
                    float maxLen2 = max(dot(T, T), dot(B, B));
                    float invMax = (maxLen2 > 1e-10f) ? rsqrt(maxLen2) : 0.0f;
                    float3x3 TBN = float3x3(T * invMax, B * invMax, N);
                    float3 perturbed = mul(nTS, TBN);
                    float pLen2 = dot(perturbed, perturbed);
                    if (pLen2 > 1e-8f)
                    {
                        N = perturbed * rsqrt(pLen2);
                    }
                }

                float3 dndu = ddx(N);
                float3 dndv = ddy(N);
                float normalVariance = 0.25f * (dot(dndu, dndu) + dot(dndv, dndv));

                if (mode == 3) // Normals
                {
                    return float4(N * 0.5f + 0.5f, 1.0f);
                }
                if (mode == 4) // Depth
                {
                    float d = 1.0f / (1.0f + dist * 0.065f);
                    return float4(d, d * 0.98f, d * 1.02f, 1.0f);
                }
                if (mode == 1) // Wireframe crisp cyan-amber line
                {
                    return float4(0.95f, 0.72f, 0.30f, 1.0f);
                }

                float3 albedo = BaseColor.rgb;
                float alpha = BaseColor.a;
                float style = MaterialParams.w;
                bool isSprite = (ExtraMaterialFlags.z > 0.5f) || (style > 3.5f);

                if (isSprite)
                {
                    if (MaterialParams.z > 0.5f)
                    {
                        albedo *= mainSample.rgb;
                        alpha *= mainSample.a;
                    }
                    return float4(saturate(albedo), saturate(alpha));
                }

                if (MaterialParams.z > 0.5f)
                {
                    albedo *= mainSample.rgb;
                    alpha *= mainSample.a;
                }
                else if (ExtraMaterialFlags.w < 0.5f)
                {
                    // UE5 WorldGridMaterial-inspired architectural triplanar blockout detail
                    float3 nW = abs(N);
                    nW /= max(nW.x + nW.y + nW.z, 1e-4f);
                    float3 cell = floor(input.WorldPos * 1.0f + 0.001f);
                    float checker = fmod(abs(cell.x + cell.y + cell.z), 2.0f);

                    if (style > 0.5f && style < 1.5f)
                    {
                        // Architectural courtyard floor slab
                        albedo *= lerp(0.95f, 1.04f, checker);
                        float subLine = TriplanarGridLine(input.WorldPos, nW, 2.0f, 1.15f);
                        float majLine = TriplanarGridLine(input.WorldPos, nW, 0.5f, 1.35f);
                        albedo = lerp(albedo, albedo * 0.80f, subLine * 0.30f);
                        albedo = lerp(albedo, albedo * 1.24f, majLine * 0.38f);
                    }
                    else if (style > 1.5f && style < 2.5f)
                    {
                        // Smooth calibration sphere — clean surface to showcase GGX specular & Fresnel
                        albedo *= 1.0f;
                    }
                    else
                    {
                        // Architectural hero/prop blockout with crisp 0.5m & 1.0m measurement ticks
                        albedo *= lerp(0.965f, 1.025f, checker);
                        float minorGrid = TriplanarGridLine(input.WorldPos, nW, 2.0f, 1.10f);
                        float majorGrid = TriplanarGridLine(input.WorldPos, nW, 1.0f, 1.30f);
                        albedo = lerp(albedo, albedo * 0.84f, minorGrid * 0.25f);
                        albedo = lerp(albedo, albedo * 0.72f, majorGrid * 0.35f);
                    }
                }

                if (mode == 2) // Unlit
                {
                    return float4(saturate(albedo), alpha);
                }

                // Physically-inspired 3-point studio PBR lighting (Filament multi-scattering GGX + Specular AA)
                float metallic = saturate(MaterialParams.x);
                float baseRoughness = (ExtraMaterialFlags.y > 0.5f) ? saturate(roughnessSample) : MaterialParams.y;
                baseRoughness = clamp(baseRoughness, 0.06f, 0.98f);
                float roughness = sqrt(saturate(baseRoughness * baseRoughness + min(2.0f * normalVariance, 0.16f)));

                float3 L = normalize(SunDirAndGrid.xyz);
                float3 H = normalize(L + V);
                float NdotL = saturate(dot(N, L));
                float NdotV = max(0.001f, saturate(dot(N, V)));
                float NdotH = saturate(dot(N, H));
                float VdotH = saturate(dot(V, H));

                float3 F0 = lerp(float3(0.04f, 0.04f, 0.04f), albedo, metallic);
                float3 F = F0 + (1.0f - F0) * pow(1.0f - VdotH, 5.0f);
                float a = roughness * roughness;
                float a2 = a * a;
                float denom = (NdotH * NdotH * (a2 - 1.0f) + 1.0f);
                float D = a2 / max(3.14159265f * denom * denom, 1e-4f);
                float k = (roughness + 1.0f) * (roughness + 1.0f) * 0.125f;
                float G1L = NdotL / (NdotL * (1.0f - k) + k);
                float G1V = NdotV / (NdotV * (1.0f - k) + k);
                float2 dfg = EnvBRDFApprox(roughness, NdotV);
                float dfgSum = max(dfg.x + dfg.y, 1e-4f);
                float3 energyCompensation = 1.0f + F0 * (1.0f / dfgSum - 1.0f);
                float3 specular = ((D * G1L * G1V * F) / max(4.0f * NdotL * NdotV, 0.001f)) * energyCompensation;

                float3 kD = (1.0f - F) * (1.0f - metallic);
                float3 sunColor = float3(1.00f, 0.95f, 0.87f) * 2.35f;
                float3 direct = (kD * albedo / 3.14159265f + specular) * sunColor * NdotL;

                // Cool sky back-fill light so shadow faces keep crisp 3D plane separation
                float3 fillDir = normalize(float3(-0.62f, 0.38f, 0.68f));
                float fillNdotL = saturate(dot(N, fillDir));
                float3 fillLight = kD * albedo * float3(0.46f, 0.62f, 0.88f) * 0.42f * fillNdotL;

                // Sky-to-ground hemisphere GI + grazing Fresnel environment reflection
                float hemi = N.y * 0.5f + 0.5f;
                float3 skyAmb = lerp(SkyHorizon.rgb, SkyZenith.rgb, 0.45f) * 1.15f + float3(0.14f, 0.17f, 0.22f);
                float3 gndAmb = GroundAbyss.rgb * 0.95f + float3(0.08f, 0.075f, 0.07f);
                float3 envIrradiance = lerp(gndAmb, skyAmb, hemi);
                float3 fresnelEnv = F0 * dfg.x + dfg.y;
                float3 envRefl = lerp(SkyHorizon.rgb, SkyZenith.rgb, saturate(reflect(-V, N).y * 0.5f + 0.5f)) *
                                 (0.35f + 0.55f * (1.0f - roughness));
                float3 ambient = kD * albedo * envIrradiance * 0.88f + fresnelEnv * envRefl;

                // Angled directional planar sun shadow + base contact ambient occlusion on floor receivers
                bool isFloorReceiver = (style > 0.5f && style < 1.5f);
                float sunShadow = isFloorReceiver ? ComputeDirectionalSunShadow(input.WorldPos, L) : 0.0f;
                float contactOcc = isFloorReceiver
                                       ? ComputeContactShadow(input.WorldPos)
                                       : (saturate(1.0f - max(0.0f, input.WorldPos.y - GridParams.w) * 1.6f) * 0.14f *
                                          saturate(1.0f - N.y));
                float ao = 1.0f - contactOcc;

                float directVis = (1.0f - sunShadow * 0.92f) * (1.0f - contactOcc * 0.35f);
                float skyVis = ao * (1.0f - sunShadow * 0.20f);
                float3 color = direct * directVis + (fillLight + ambient) * skyVis;

                // Subtle selected-entity rim warmth
                if (style > 2.5f && style < 3.5f)
                {
                    float rim = pow(1.0f - NdotV, 3.5f);
                    color += float3(0.95f, 0.62f, 0.18f) * rim * 0.22f;
                }

                // Aerial perspective distance fog into horizon
                float fog = 1.0f - exp(-max(0.0f, dist - 22.0f) * 0.014f);
                float3 mapped = pow(ACESFilmic(color), 1.0f / 2.2f);
                mapped = lerp(mapped, SkyHorizon.rgb, saturate(fog * 0.72f));
                return float4(saturate(mapped), alpha);
            }

            struct GridVSOut
            {
                float4 Position : SV_POSITION;
                float3 WorldPos : TEXCOORD0;
            };

            GridVSOut GridVS(uint vid : SV_VertexID)
            {
                static const float2 kQuad[6] = {
                    float2(-1.0f, -1.0f), float2(-1.0f,  1.0f), float2( 1.0f,  1.0f),
                    float2(-1.0f, -1.0f), float2( 1.0f,  1.0f), float2( 1.0f, -1.0f)
                };
                GridVSOut o;
                float3 wp = float3(GridParams.x + kQuad[vid].x * 160.0f, 0.0f, GridParams.y + kQuad[vid].y * 160.0f);
                o.WorldPos = wp;
                o.Position = mul(float4(wp, 1.0f), ViewProj);
                return o;
            }

            float4 GridPS(GridVSOut input) : SV_TARGET
            {
                float3 toCam = CameraPosAndMode.xyz - input.WorldPos;
                float dist = length(toCam);
                float3 V = toCam / max(dist, 1e-4f);

                float2 c1 = input.WorldPos.xz;
                float2 d1 = max(fwidth(c1), 1e-4f);
                float2 g1 = abs(frac(c1 - 0.5f) - 0.5f) / d1;
                float minorLine = 1.0f - saturate(min(g1.x, g1.y));

                float2 c5 = input.WorldPos.xz * 0.2f;
                float2 d5 = max(fwidth(c5), 1e-4f);
                float2 g5 = abs(frac(c5 - 0.5f) - 0.5f) / d5;
                float majorLine = 1.0f - saturate(min(g5.x, g5.y));

                float axisX = 1.0f - saturate(abs(input.WorldPos.z) / (d1.y * 1.55f));
                float axisZ = 1.0f - saturate(abs(input.WorldPos.x) / (d1.x * 1.55f));

                float angleFade = saturate(abs(V.y) * 2.5f + 0.10f);
                float distFade = exp(-dist * 0.030f) * smoothstep(155.0f, 45.0f, dist);
                float fade = angleFade * distFade;

                float contactShadow = ComputeContactShadow(input.WorldPos) * distFade;
                float sunShadow = ComputeDirectionalSunShadow(input.WorldPos, normalize(SunDirAndGrid.xyz)) * distFade;
                float groundShadow = max(contactShadow, sunShadow * 0.62f);

                float3 lineCol = float3(0.46f, 0.52f, 0.62f);
                float lineAlpha = minorLine * 0.24f;
                lineCol = lerp(lineCol, float3(0.68f, 0.75f, 0.86f), majorLine);
                lineAlpha = max(lineAlpha, majorLine * 0.48f);

                if (axisX > 0.01f)
                {
                    lineCol = lerp(lineCol, float3(0.94f, 0.30f, 0.30f), axisX);
                    lineAlpha = max(lineAlpha, axisX * 0.88f);
                }
                if (axisZ > 0.01f)
                {
                    lineCol = lerp(lineCol, float3(0.26f, 0.56f, 0.96f), axisZ);
                    lineAlpha = max(lineAlpha, axisZ * 0.88f);
                }

                lineAlpha *= fade * SunDirAndGrid.w;

                // Composite angled directional sun shadow + contact shadow beneath grid lines
                float outAlpha = saturate(groundShadow + lineAlpha * (1.0f - groundShadow * 0.38f));
                if (outAlpha < 0.003f)
                {
                    discard;
                }
                float3 outRgb = (lineCol * lineAlpha * (1.0f - groundShadow * 0.40f)) / max(outAlpha, 1e-4f);
                return float4(outRgb, outAlpha);
            }
        )";

        inline std::string StudioShaderSource()
        {
            std::string hlslSource;
            hlslSource.reserve(kStudioViewportHlslPartA.size() + kStudioViewportHlslPartB.size() +
                               kStudioViewportHlslPartC.size());
            hlslSource.append(kStudioViewportHlslPartA);
            hlslSource.append(kStudioViewportHlslPartB);
            hlslSource.append(kStudioViewportHlslPartC);
            return hlslSource;
        }
    } // namespace SceneShading
} // namespace SparkEditor
#endif
