/**
 * SSAO.glsl - Screen Space Ambient Occlusion
 * Spark Engine - Cross-platform shader (GLSL equivalent of HLSL SSAO)
 *
 * GLSL 460 Core - 16-sample kernel SSAO pass.
 */
#version 460 core

// Fragment input (fullscreen quad)
layout(location = 0) in vec2 fragTexCoord;

// Fragment output
layout(location = 0) out vec4 outColor;

// Uniform buffer (matches HLSL register(b1))
layout(std140, binding = 1) uniform SSAOConstants
{
    mat4 u_InvProjection;
    vec2 u_ScreenSize;
    float u_Radius;
    float u_Bias;
};

// Depth texture
layout(binding = 0) uniform sampler2D u_DepthTexture;

// SSAO kernel samples
const vec2 samples[16] = vec2[16](
    vec2( 1.0,  0.0),   vec2(-1.0,  0.0),
    vec2( 0.0,  1.0),   vec2( 0.0, -1.0),
    vec2( 0.707,  0.707), vec2(-0.707,  0.707),
    vec2( 0.707, -0.707), vec2(-0.707, -0.707),
    vec2( 1.0,  1.0),   vec2(-1.0,  1.0),
    vec2( 1.0, -1.0),   vec2(-1.0, -1.0),
    vec2( 0.5,  0.0),   vec2(-0.5,  0.0),
    vec2( 0.0,  0.5),   vec2( 0.0, -0.5)
);

bool ViewDepth(vec2 uv, out float viewZ)
{
    float depth = textureLod(u_DepthTexture, uv, 0.0).r;
    vec4 v = u_InvProjection * vec4(uv * 2.0 - 1.0, depth, 1.0);
    viewZ = 0.0;
    if (abs(v.w) < 1e-6 || any(isnan(v)) || any(isinf(v)))
        return false;
    viewZ = v.z / v.w;
    return !isnan(viewZ) && !isinf(viewZ);
}

void main()
{
    outColor = vec4(1.0);
    float center;
    if (!ViewDepth(fragTexCoord, center) || !all(greaterThanEqual(u_ScreenSize, vec2(1.0))) ||
        any(isinf(u_ScreenSize)) || !(u_Radius > 0.0 && u_Radius <= 1e6) || !(u_Bias >= 0.0))
        return;

    float occlusion = 0.0;
    for (int i = 0; i < 16; i++)
    {
        vec2 offset = samples[i] / u_ScreenSize * u_Radius;
        float neighbor;
        if (ViewDepth(fragTexCoord + offset, neighbor) && center - neighbor > u_Bias)
            occlusion += 1.0;
    }
    outColor = vec4(vec3(1.0 - occlusion / 16.0), 1.0);
}
