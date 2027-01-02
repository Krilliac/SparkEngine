/**
 * @file BloomEffect.cpp
 * @brief HDR bloom implementation with progressive downsample/upsample
 */

#include "BloomEffect.h"

#ifdef SPARK_PLATFORM_WINDOWS

#include "../Utils/LogMacros.h"
#include <algorithm>
#include <cmath>

namespace Spark::Graphics
{

    // =========================================================================
    // Fullscreen vertex shader (shared with PostProcessingPipeline)
    // =========================================================================

    static const char* kBloomFullscreenVS = R"(
struct VSOutput {
    float4 position : SV_Position;
    float2 texCoord : TEXCOORD0;
};
VSOutput main(uint vertexId : SV_VertexID) {
    VSOutput o;
    o.texCoord = float2((vertexId << 1) & 2, vertexId & 2);
    o.position = float4(o.texCoord * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
)";

    // =========================================================================
    // Prefilter: extract bright pixels with soft knee
    // =========================================================================

    static const char* kPrefilterPS = R"(
cbuffer BloomCB : register(b0) {
    float4 thresholdParams; // x=threshold, y=knee, z=2*knee, w=0.25/knee
    float4 texelSize;       // x=1/w, y=1/h, z=scatter, w=intensity
    float4 params;          // x=clampMax
};
Texture2D<float4> inputTex : register(t0);
SamplerState linearSampler : register(s0);

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float4 color = inputTex.Sample(linearSampler, uv);

    // Clamp to prevent fireflies
    color = min(color, params.x);

    // Luminance (Rec. 709)
    float luma = dot(color.rgb, float3(0.2126, 0.7152, 0.0722));

    // Soft knee threshold curve
    float knee = thresholdParams.y;
    float soft = luma - thresholdParams.x + knee;
    soft = clamp(soft, 0.0, thresholdParams.z);
    soft = soft * soft * thresholdParams.w;

    float contribution = max(soft, luma - thresholdParams.x);
    contribution /= max(luma, 0.00001);

    return float4(color.rgb * contribution, 1.0);
}
)";

    // =========================================================================
    // Downsample: 13-tap bilinear filter (reduces aliasing and fireflies)
    // =========================================================================

    static const char* kDownsamplePS = R"(
cbuffer BloomCB : register(b0) {
    float4 thresholdParams;
    float4 texelSize;
    float4 params;
};
Texture2D<float4> inputTex : register(t0);
SamplerState linearSampler : register(s0);

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float2 ts = texelSize.xy;

    // 13-tap energy-conserving downsample (Jimenez 2014, CoD: Advanced Warfare):
    // Outer 3x3 grid at +-2 texels (4 overlapping boxes, total weight 0.5):
    //   corners (a,c,g,i) = 0.03125 each (sum 0.125)
    //   edges   (b,d,f,h) = 0.0625  each (sum 0.250)
    //   center  (e)       = 0.125        (sum 0.125)
    // Inner 2x2 box at +-1 texel (j,k,l,m) = 0.125 each (sum 0.500)
    // Total weight = 0.125 + 0.250 + 0.125 + 0.500 = 1.000 (exact energy conservation).
    float4 a = inputTex.Sample(linearSampler, uv + float2(-2.0 * ts.x, -2.0 * ts.y));
    float4 b = inputTex.Sample(linearSampler, uv + float2( 0.0,        -2.0 * ts.y));
    float4 c = inputTex.Sample(linearSampler, uv + float2( 2.0 * ts.x, -2.0 * ts.y));
    float4 d = inputTex.Sample(linearSampler, uv + float2(-2.0 * ts.x,  0.0));
    float4 e = inputTex.Sample(linearSampler, uv);
    float4 f = inputTex.Sample(linearSampler, uv + float2( 2.0 * ts.x,  0.0));
    float4 g = inputTex.Sample(linearSampler, uv + float2(-2.0 * ts.x,  2.0 * ts.y));
    float4 h = inputTex.Sample(linearSampler, uv + float2( 0.0,         2.0 * ts.y));
    float4 i = inputTex.Sample(linearSampler, uv + float2( 2.0 * ts.x,  2.0 * ts.y));

    float4 j = inputTex.Sample(linearSampler, uv + float2(-ts.x, -ts.y));
    float4 k = inputTex.Sample(linearSampler, uv + float2( ts.x, -ts.y));
    float4 l = inputTex.Sample(linearSampler, uv + float2(-ts.x,  ts.y));
    float4 m = inputTex.Sample(linearSampler, uv + float2( ts.x,  ts.y));

    float4 result = e * 0.125;
    result += (a + c + g + i) * 0.03125;
    result += (b + d + f + h) * 0.0625;
    result += (j + k + l + m) * 0.125;

    return result;
}
)";

    // =========================================================================
    // Upsample: 9-tap tent filter with scatter blend
    // =========================================================================

    static const char* kUpsamplePS = R"(
cbuffer BloomCB : register(b0) {
    float4 thresholdParams;
    float4 texelSize;  // z = scatter
    float4 params;
};
Texture2D<float4> inputTex : register(t0);   // Lower-res mip (to upsample)
Texture2D<float4> higherTex : register(t1);  // Higher-res mip (to blend with)
SamplerState linearSampler : register(s0);

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float2 ts = texelSize.xy;

    // 9-tap tent filter for smooth upsampling
    float4 result = float4(0, 0, 0, 0);
    result += inputTex.Sample(linearSampler, uv + float2(-ts.x, -ts.y));
    result += inputTex.Sample(linearSampler, uv + float2( 0.0,  -ts.y)) * 2.0;
    result += inputTex.Sample(linearSampler, uv + float2( ts.x, -ts.y));
    result += inputTex.Sample(linearSampler, uv + float2(-ts.x,  0.0))  * 2.0;
    result += inputTex.Sample(linearSampler, uv)                         * 4.0;
    result += inputTex.Sample(linearSampler, uv + float2( ts.x,  0.0))  * 2.0;
    result += inputTex.Sample(linearSampler, uv + float2(-ts.x,  ts.y));
    result += inputTex.Sample(linearSampler, uv + float2( 0.0,   ts.y)) * 2.0;
    result += inputTex.Sample(linearSampler, uv + float2( ts.x,  ts.y));
    result *= (1.0 / 16.0);

    // Blend with higher-resolution mip using scatter factor
    float4 higher = higherTex.Sample(linearSampler, uv);
    return lerp(higher, result, texelSize.z);
}
)";

    // =========================================================================
    // Implementation
    // =========================================================================

    bool BloomEffect::Initialize(ID3D11Device* device, ID3D11DeviceContext* context, uint32_t width, uint32_t height)
    {
        if (!device || !context || width == 0 || height == 0)
        {
            return false;
        }
        ComPtr<ID3D11Device> owner;
        context->GetDevice(owner.GetAddressOf());
        if (owner.Get() != device)
        {
            return false;
        }
        Shutdown();
        m_settings.Sanitize();
        m_device = device;
        m_context = context;
        m_width = width;
        m_height = height;

        if (!CompileShaders())
        {
            Shutdown();
            return false;
        }
        if (!CreateResources())
        {
            Shutdown();
            return false;
        }
        m_initialized = true;
        return true;
    }

    void BloomEffect::ReleaseTargets()
    {
        for (auto& mip : m_mipChain)
        {
            mip = {};
        }
        for (auto& mip : m_upsampleChain)
        {
            mip = {};
        }
        m_prefilterTarget = {};
        m_linearClampSampler.Reset();
        m_initialized = false;
        m_mipCount = 0;
    }

    void BloomEffect::Shutdown()
    {
        ReleaseTargets();
        m_fullscreenVS.Reset();
        m_prefilterPS.Reset();
        m_downsamplePS.Reset();
        m_upsamplePS.Reset();
        m_device = nullptr;
        m_context = nullptr;
        m_width = 0;
        m_height = 0;
    }

    void BloomEffect::Resize(uint32_t width, uint32_t height)
    {
        m_settings.Sanitize();
        if (m_initialized && width == m_width && height == m_height &&
            m_mipCount == ComputeMipCount(width, height, m_settings.maxIterations))
        {
            return;
        }
        m_width = width;
        m_height = height;
        ReleaseTargets();
        if (m_device && width > 0 && height > 0)
        {
            m_initialized = CreateResources();
            if (!m_initialized)
            {
                ReleaseTargets();
            }
        }
    }

    bool BloomEffect::CompileShaders()
    {
        UINT flags = D3DCOMPILE_OPTIMIZATION_LEVEL3;

        // Vertex shader
        ComPtr<ID3DBlob> vsBlob;
        ComPtr<ID3DBlob> errorBlob;
        HRESULT hr = D3DCompile(kBloomFullscreenVS, strlen(kBloomFullscreenVS), "BloomVS", nullptr, nullptr, "main",
                                "vs_5_0", flags, 0, &vsBlob, &errorBlob);
        if (FAILED(hr))
        {
            return false;
        }
        hr =
            m_device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &m_fullscreenVS);
        if (FAILED(hr))
        {
            return false;
        }
        // Prefilter PS
        auto compilePS = [&](const char* src, const char* name, ComPtr<ID3D11PixelShader>& outPS) -> bool
        {
            ComPtr<ID3DBlob> blob;
            ComPtr<ID3DBlob> err;
            hr = D3DCompile(src, strlen(src), name, nullptr, nullptr, "main", "ps_5_0", flags, 0, &blob, &err);
            if (FAILED(hr))
            {
                return false;
            }
            hr = m_device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &outPS);
            return SUCCEEDED(hr);
        };

        if (!compilePS(kPrefilterPS, "BloomPrefilter", m_prefilterPS))
        {
            return false;
        }
        if (!compilePS(kDownsamplePS, "BloomDownsample", m_downsamplePS))
        {
            return false;
        }
        if (!compilePS(kUpsamplePS, "BloomUpsample", m_upsamplePS))
        {
            return false;
        }
        return true;
    }

    bool BloomEffect::CreateResources()
    {
        m_settings.Sanitize();
        m_mipCount = ComputeMipCount(m_width, m_height, m_settings.maxIterations);
        if (!m_device || m_mipCount == 0)
        {
            return false;
        }
        uint32_t w = 0;
        uint32_t h = 0;

        // Create mip chain textures
        auto createTarget = [&](MipLevel& mip, uint32_t tw, uint32_t th) -> bool
        {
            mip = {};
            mip.width = tw;
            mip.height = th;

            D3D11_TEXTURE2D_DESC desc = {};
            desc.Width = tw;
            desc.Height = th;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

            HRESULT hr = m_device->CreateTexture2D(&desc, nullptr, &mip.texture);
            if (FAILED(hr))
            {
                return false;
            }
            ComPtr<ID3D11RenderTargetView> rtv;
            hr = m_device->CreateRenderTargetView(mip.texture.Get(), nullptr, &rtv);
            if (FAILED(hr))
            {
                return false;
            }
            mip.rtv = rtv;

            ComPtr<ID3D11ShaderResourceView> srv;
            hr = m_device->CreateShaderResourceView(mip.texture.Get(), nullptr, &srv);
            if (FAILED(hr))
            {
                return false;
            }
            mip.srv = srv;

            // Keep the prefilter threshold independent of later passes even when
            // software rendering defers execution until readback.
            D3D11_BUFFER_DESC cbDesc{};
            cbDesc.ByteWidth = sizeof(BloomCB);
            cbDesc.Usage = D3D11_USAGE_DYNAMIC;
            cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            return SUCCEEDED(m_device->CreateBuffer(&cbDesc, nullptr, mip.constants.GetAddressOf()));
        };

        // Prefilter at half resolution (clamped to >= 1x1)
        const uint32_t preW = std::max(m_width / 2, 1u);
        const uint32_t preH = std::max(m_height / 2, 1u);
        if (!createTarget(m_prefilterTarget, preW, preH))
        {
            return false;
        }
        // Downsample chain
        w = preW;
        h = preH;
        for (int i = 0; i < m_mipCount; ++i)
        {
            w = std::max(w / 2, 1u);
            h = std::max(h / 2, 1u);
            if (!createTarget(m_mipChain[i], w, h))
            {
                return false;
            }
            if (i + 1 < m_mipCount && !createTarget(m_upsampleChain[i], w, h))
            {
                return false;
            }
        }

        // Linear clamp sampler
        D3D11_SAMPLER_DESC sampDesc = {};
        sampDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sampDesc.MaxAnisotropy = 1;
        sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        if (FAILED(m_device->CreateSamplerState(&sampDesc, &m_linearClampSampler)))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "BloomEffect: Failed to create sampler state");
            return false;
        }

        return true;
    }

    bool BloomEffect::WriteConstants(MipLevel& target, const BloomCB& constants)
    {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(m_context->Map(target.constants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        {
            return false;
        }
        if (mapped.pData)
        {
            memcpy(mapped.pData, &constants, sizeof(constants));
        }
        m_context->Unmap(target.constants.Get(), 0);
        if (!mapped.pData)
            return false;
        m_context->PSSetConstantBuffers(0, 1, target.constants.GetAddressOf());
        return true;
    }

    bool BloomEffect::PrefilterPass(ID3D11ShaderResourceView* input)
    {
        const auto threshold = m_settings.ThresholdParameters();

        BloomCB cb = {};
        cb.thresholdParams = {threshold[0], threshold[1], threshold[2], threshold[3]};
        cb.texelSize = {(m_prefilterTarget.width > 0) ? (1.0f / m_prefilterTarget.width) : 0.0f,
                        (m_prefilterTarget.height > 0) ? (1.0f / m_prefilterTarget.height) : 0.0f, m_settings.scatter,
                        m_settings.intensity};
        cb.params = {m_settings.clampMax, 0.0f, m_settings.anamorphicRatio, 0.0f};

        if (!WriteConstants(m_prefilterTarget, cb))
        {
            return false;
        }

        D3D11_VIEWPORT vp = {};
        vp.Width = static_cast<float>(m_prefilterTarget.width);
        vp.Height = static_cast<float>(m_prefilterTarget.height);
        vp.MaxDepth = 1.0f;

        ID3D11RenderTargetView* rtv = m_prefilterTarget.rtv.Get();
        m_context->OMSetRenderTargets(1, &rtv, nullptr);
        m_context->RSSetViewports(1, &vp);
        m_context->VSSetShader(m_fullscreenVS.Get(), nullptr, 0);
        m_context->PSSetShader(m_prefilterPS.Get(), nullptr, 0);
        m_context->PSSetShaderResources(0, 1, &input);
        ID3D11SamplerState* samplers[] = {m_linearClampSampler.Get()};
        m_context->PSSetSamplers(0, 1, samplers);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_context->Draw(3, 0);
        return true;
    }

    bool BloomEffect::DownsamplePass(int srcMip)
    {
        auto& src = (srcMip == 0) ? m_prefilterTarget : m_mipChain[srcMip - 1];
        auto& dst = m_mipChain[srcMip];

        BloomCB cb = {};
        cb.texelSize = {1.0f / src.width, 1.0f / src.height, m_settings.scatter, m_settings.intensity};
        cb.params = {m_settings.clampMax, static_cast<float>(srcMip), 0.0f, 0.0f};

        if (!WriteConstants(dst, cb))
        {
            return false;
        }

        D3D11_VIEWPORT vp = {};
        vp.Width = static_cast<float>(dst.width);
        vp.Height = static_cast<float>(dst.height);
        vp.MaxDepth = 1.0f;

        ID3D11RenderTargetView* rtv = dst.rtv.Get();
        m_context->OMSetRenderTargets(1, &rtv, nullptr);
        m_context->RSSetViewports(1, &vp);
        m_context->PSSetShader(m_downsamplePS.Get(), nullptr, 0);
        ID3D11ShaderResourceView* srv = src.srv.Get();
        m_context->PSSetShaderResources(0, 1, &srv);
        m_context->Draw(3, 0);
        return true;
    }

    bool BloomEffect::UpsamplePass(int dstMip)
    {
        // The first upsample starts at the last written downsample level.
        auto& src = (dstMip + 1 == m_mipCount - 1) ? m_mipChain[dstMip + 1] : m_upsampleChain[dstMip + 1];
        auto& higher = m_mipChain[dstMip];
        auto& dst = m_upsampleChain[dstMip];

        BloomCB cb = {};
        cb.texelSize = {1.0f / src.width, 1.0f / src.height, m_settings.scatter, m_settings.intensity};

        if (!WriteConstants(dst, cb))
        {
            return false;
        }

        D3D11_VIEWPORT vp = {};
        vp.Width = static_cast<float>(dst.width);
        vp.Height = static_cast<float>(dst.height);
        vp.MaxDepth = 1.0f;

        ID3D11RenderTargetView* rtv = dst.rtv.Get();
        m_context->OMSetRenderTargets(1, &rtv, nullptr);
        m_context->RSSetViewports(1, &vp);
        m_context->PSSetShader(m_upsamplePS.Get(), nullptr, 0);

        ID3D11ShaderResourceView* srvs[2] = {src.srv.Get(), higher.srv.Get()};
        m_context->PSSetShaderResources(0, 2, srvs);
        m_context->Draw(3, 0);
        return true;
    }

    ID3D11ShaderResourceView* BloomEffect::Execute(ID3D11ShaderResourceView* inputSRV)
    {
        m_settings.Sanitize();
        if (!inputSRV || !m_initialized || !m_settings.enabled || m_mipCount < 1)
        {
            return nullptr;
        }
        ComPtr<ID3D11Device> owner;
        inputSRV->GetDevice(owner.GetAddressOf());
        if (owner.Get() != m_device)
        {
            return nullptr;
        }
        ComPtr<ID3D11ShaderResourceView> retainedInput;
        if (m_mipCount != ComputeMipCount(m_width, m_height, m_settings.maxIterations))
        {
            // The input may be the borrowed result of a previous execution.
            retainedInput = inputSRV;
            Resize(m_width, m_height);
            if (!m_initialized)
            {
                return nullptr;
            }
        }

        // A failed constant update must never publish the preceding frame's bloom.
        bool complete = PrefilterPass(inputSRV);
        // Unbind SRVs between passes
        ID3D11ShaderResourceView* nullSRVs[2] = {nullptr, nullptr};

        // 2. Progressive downsample
        for (int i = 0; complete && i < m_mipCount; ++i)
        {
            m_context->PSSetShaderResources(0, 2, nullSRVs);
            complete = DownsamplePass(i);
        }

        // 3. Progressive upsample (bottom to top)
        for (int i = m_mipCount - 2; complete && i >= 0; --i)
        {
            m_context->PSSetShaderResources(0, 2, nullSRVs);
            complete = UpsamplePass(i);
        }

        // Unbind SRVs cleanly after the final pass
        m_context->PSSetShaderResources(0, 2, nullSRVs);
        m_context->OMSetRenderTargets(0, nullptr, nullptr);
        if (!complete)
        {
            return nullptr;
        }
        // When m_mipCount == 1, no upsample pass runs; return m_mipChain[0] rather than uninitialized m_upsampleChain[0].
        return (m_mipCount > 1) ? m_upsampleChain[0].srv.Get() : m_mipChain[0].srv.Get();
    }

} // namespace Spark::Graphics

#endif // SPARK_PLATFORM_WINDOWS
