// Frozen Water on Vanilla and ENB: the ice laid over the game's own water. After the game draws a water shape, the plugin draws it once
// more with the game's own vertex shader and this pixel shader, blended by the share of the water the ice covers. The inputs are the
// game's own water constants, textures and vertex outputs; FrozenWater/WaterIce.hlsli is the same file Open Shaders' Frozen Water uses.
//
// Variants by the game vertex shader's outputs (its water technique): none for the plain specular and simple ones, TEXCOORD3 with
// TEX3 (flowmap, wading, vertex alpha depth with vertex colours), TEXCOORD4 too with TEX4 (flowmap), and LOD with no model position.

cbuffer PerTechnique : register(b0)
{
    float4 VPOSOffset : packoffset(c0);  // inverse render target size in xy
    float4 PosAdjust : packoffset(c1);   // the framebuffer range in w
    float4 CameraDataWater : packoffset(c2);
    float4 SunDir : packoffset(c3);
    float4 SunColor : packoffset(c4);
}

cbuffer PerMaterial : register(b1)
{
    float4 ShallowColor : packoffset(c0);
    float4 DeepColor : packoffset(c1);
    float4 ReflectionColor : packoffset(c2);
    float4 VarAmounts : packoffset(c5);   // reflection amount in y
    float4 WaterParams : packoffset(c7);  // the framebuffer range in w
    float4 FogParam : packoffset(c10);    // how far the view reaches into the water in z
}

cbuffer PerGeometry : register(b2)
{
    row_major float4x4 TextureProj : packoffset(c0);
    float4 ProjData : packoffset(c5);
}

cbuffer PerFrame : register(b12)
{
    float4 CameraPosAdjust : packoffset(c40);
    float4 DynamicResolutionParams1 : packoffset(c43);
    float4 DynamicResolutionParams2 : packoffset(c44);
}

// What the game's water constants do not hold, filled by the plugin
cbuffer FrozenWaterFrame : register(b13)
{
    float4 FrameSunDirection;  // towards the light that lights the land: the sun, or the moon at night
    float4 FrameSunLight;      // its colour, linear, matched to the game's gamma sum with the sky
    float4 FrameAmbient;       // the directional ambient's +Z, the same way
    uint FrameInputs;          // which of the game's textures this draw has bound
    float3 FrameTint;
}

static const uint InputReflections = 1, InputRefractions = 2, InputDepth = 4, InputCubemap = 8;

SamplerState ReflectionSampler : register(s0);
SamplerState RefractionSampler : register(s1);
SamplerState CubeMapSampler : register(s3);
Texture2D<float4> ReflectionTex : register(t0);
Texture2D<float4> RefractionTex : register(t1);
TextureCube<float4> CubeMapTex : register(t3);
Texture2D<float4> DepthTex : register(t7);

#define ICE_CAMERA_POSITION(eyeIndex) CameraPosAdjust.xyz
#define ICE_SCATTER 1.0  // the game's gamma lighting: the light as the land takes it
#define ICE_SUN_DIRECTION FrameSunDirection.xyz
#define ICE_WORKING_COLOR(color) (color)
#define ICE_GROUND_SNOW_COLOR(ground, kind) ToLinear(ground)

float3 ToLinear(float3 color) { return pow(abs(color), 2.2); }
float3 ToGamma(float3 color) { return pow(abs(color), 1.0 / 2.2); }

#include "FrozenWater/WaterIce.hlsli"

struct PS_INPUT
{
    float4 HPosition : SV_POSITION0;
    float4 FogParam : COLOR0;    // fog colour, and its share in w
    float4 WPosition : TEXCOORD0;  // from the camera; its length in w
#if !defined(LOD)
    float4 TexCoord1 : TEXCOORD1;
    float4 TexCoord2 : TEXCOORD2;
#	if defined(TEX3)
    float4 TexCoord3 : TEXCOORD3;
#	endif
#	if defined(TEX4)
    float TexCoord4 : TEXCOORD4;
#	endif
    float4 MPosition : TEXCOORD5;
#endif
};

float4 main(PS_INPUT input) : SV_Target0
{
    const float3 view = normalize(input.WPosition.xyz);
    const float2 pixel = input.HPosition.xy * DynamicResolutionParams2.xy;
    const float2 screenUV = pixel * VPOSOffset.xy + VPOSOffset.zw;

    // The bed: how far the view runs through the water to reach it, and straight down from the surface
    float path = FogParam.z;
    float depth = FrozenWater::NoShore;
    [branch] if (FrameInputs & InputDepth)
    {
        const float native = DepthTex.Load(int3(pixel * DynamicResolutionParams1.xy, 0)).x;
        const float viewDepth = CameraDataWater.w / (CameraDataWater.x - native * CameraDataWater.z);
        const float bed = length(float3((screenUV * 2.0 - 1.0) * viewDepth / ProjData.xy, viewDepth));
        path = clamp(bed - input.WPosition.w, 0.0, FogParam.z);
        depth = path * saturate(-view.z);
    }

    FrozenWater::Surface ice = FrozenWater::GetWaterSurface(input.WPosition.xyz, view, depth, FogParam.z, ToLinear(DeepColor.rgb), 0);
    clip(ice.cover - 1e-3);

    float3 reflection = ReflectionColor.rgb;
#if !defined(LOD)
    [branch] if (FrameInputs & InputReflections)
    {
        const float4 projected = mul(TextureProj, float4(input.MPosition.xyz, 1.0));
        reflection = lerp(ReflectionColor.rgb, ReflectionTex.Sample(ReflectionSampler, projected.xy / projected.w).rgb * WaterParams.w, VarAmounts.y);
    }
    else
#endif
    [branch] if (FrameInputs & InputCubemap)
        reflection = CubeMapTex.Sample(CubeMapSampler, reflect(view, ice.normal)).rgb;

    float3 behind = DeepColor.rgb;
    [branch] if (FrameInputs & InputRefractions)
        behind = RefractionTex.Sample(RefractionSampler, min(screenUV * DynamicResolutionParams1.xy, float2(DynamicResolutionParams2.z, DynamicResolutionParams1.y))).rgb * WaterParams.w;

    float3 color = FrozenWater::Shade(ice, view, FrameSunDirection.xyz, FrameSunLight.rgb, FrameAmbient.rgb, ToLinear(reflection), ToLinear(behind), path / FrozenWater::UnitsPerMetre);
    color = lerp(ToGamma(color), input.FogParam.rgb, input.FogParam.w) * PosAdjust.w;
    return float4(saturate(color), ice.cover * saturate(depth / FrozenWater::EdgeFade));
}
