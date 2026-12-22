// Frozen Water on Vanilla and ENB: Frozen Lakes' ice pieces drawn as the water's ice. After the game draws a piece, the plugin draws it once
// more with the game's own vertex shader and this pixel shader, so the lake reads as one sheet in world space, never tile by tile.
// FrozenWater/LakeIce.hlsli is the same file Open Shaders' Frozen Water uses for these pieces.
//
// Variants by the game vertex shader's outputs: TEXCOORD5 (the view vector) comes with SPEC (the descriptor's Specular, Rim or Ambient
// Specular bit). The game's Lighting pixel shaders read the same signature (all 1,428 of technique 0 without skinning, model space
// normals, projected UV or the world map).
//
// Drawn just before the scene's decals (InputBehind), a piece shows the bed through its clear ice: the opaque scene copied then holds the
// bed where the piece stands, as the piece was left out of the depth pass and the opaque pass.

cbuffer PerGeometry : register(b2)
{
    float3 DirLightDirection : packoffset(c0);  // toward the light the game lights this draw with, world space
    float3 DirLightColor : packoffset(c1);      // its colour, gamma, as the game (or ENB) set it for this draw
    float4 ShadowLightMaskSelect : packoffset(c2);  // which shadow mask channel each shadowed point light reads
    float4 MaterialData : packoffset(c3);           // the material's alpha in z
    float4 PointLightPosition[7] : packoffset(c15);  // from the camera, the radius in w
    float4 PointLightColor[7] : packoffset(c22);
    float2 NumLightNumShadowLight : packoffset(c29);
    row_major float3x4 DirectionalAmbient : packoffset(c11);  // the sky's light by direction, gamma
}

cbuffer AlphaTest : register(b11)
{
    float4 AlphaTestRef : packoffset(c0);
}

cbuffer PerFrame : register(b12)
{
    row_major float4x4 CameraViewInverse : packoffset(c28);
    row_major float4x4 CameraViewProjInverse : packoffset(c32);
    float4 CameraPosAdjust : packoffset(c40);
}

cbuffer FrozenWaterFrame : register(b13)
{
    float4 FrameSunDirection;  // towards the light that lights the land: the sun, or the moon at night
    float4 FrameSunLight;      // its colour, linear, matched to the game's gamma sum with the sky
    float4 FrameAmbient;       // the directional ambient's +Z, the same way
    uint FrameInputs;  // 16: the game tests this piece's alpha; 32: the scene behind is bound; 64: the game's shadow mask is bound
    float3 FrameTint;  // Frozen Lakes' own colour for its ice, gamma
    float4 FrameScreen;  // the viewport's corner in xy, one over its size in zw
    float4 FrameCamera;  // the place the game's positions are taken from, from the renderer
}

static const uint InputAlphaTest = 16;
static const uint InputBehind = 32;
static const uint InputShadowMask = 64;
static const uint InputPrepassDepth = 512;
static const uint InputEnb = 1024;

SamplerState DiffuseSampler : register(s0);
Texture2D<float4> DiffuseTex : register(t0);
// The sun's shadow in x and the shadowed point lights' in the channels ShadowLightMaskSelect names, as the game's own pass reads it
Texture2D<float4> ShadowMaskTex : register(t14);
// The opaque scene and its depth, copied just before the held pieces are drawn
Texture2D<float4> BehindTex : register(t87);
Texture2D<float> BehindDepth : register(t88);
// The game's copy of its depth prepass: the land, where the depth above lacks it (ENB)
Texture2D<float> PrepassDepth : register(t89);

// x 1 on a piece its mod draws as cracked, yz its middle; then up to four holes that froze over round it
cbuffer FrozenWaterPiece : register(b10)
{
    float4 PieceData[5];
}

#define ICE_CAMERA_POSITION(eyeIndex) FrameCamera.xyz
#define ICE_SCATTER 1.0  // the game's gamma lighting: the light as the land takes it
#define ICE_SUN_DIRECTION normalize(DirLightDirection)
#define ICE_WORKING_COLOR(color) (color)
#define ICE_GROUND_SNOW_COLOR(ground, kind) ToLinear(ground)
#define ICE_PIECE_DATA(index) PieceData[index]
#define ICE_FIXED_PLATES ((FrameInputs & InputEnb) != 0)

float3 ToLinear(float3 color) { return pow(abs(color), 2.2); }
float3 ToGamma(float3 color) { return pow(abs(color), 1.0 / 2.2); }

#include "FrozenWater/LakeIce.hlsli"
#include "FrozenWater/LakeSnow.hlsli"

struct PS_INPUT
{
    float4 Position : SV_POSITION0;
    float2 TexCoord0 : TEXCOORD0;
    float3 ModelPosition : TEXCOORD4;
    float3 TBN0 : TEXCOORD1;
    float3 TBN1 : TEXCOORD2;
    float3 TBN2 : TEXCOORD3;
#if defined(SPEC)
    float3 ViewVector : TEXCOORD5;
#endif
    float3 ViewTBN0 : TEXCOORD8;  // tangent space to view space: unread, kept so the inputs line up with the game's vertex outputs
    float3 ViewTBN1 : TEXCOORD9;
    float3 ViewTBN2 : TEXCOORD10;
    float4 WorldPosition : POSITION1;  // from the camera
    float4 PreviousWorldPosition : POSITION2;
    float4 Color : COLOR0;
    float4 FogParam : COLOR1;  // fog colour, and its share in w
};

// The game's normal target: its xy hold the view-space normal the way the game's Lighting packs it, its w how much screen-space
// reflection the frame adds. The ice reflects the sky and the sun itself, so it asks for none: else the game, and ENB more so, lays a
// second sky over the clear ice and washes it out.
struct PS_OUTPUT
{
    float4 Color : SV_Target0;
    float4 NormalReflection : SV_Target2;
};

float4 PackNormal(float3 viewNormal)
{
    const float scale = max(0.001, sqrt(8.0 - 8.0 * viewNormal.z));
    return float4(viewNormal.xy / scale + 0.5, 0.0, 0.0);
}

PS_OUTPUT main(PS_INPUT input)
{
    [branch] if (FrameInputs & InputAlphaTest)
        clip(DiffuseTex.Sample(DiffuseSampler, input.TexCoord0).a * MaterialData.z * input.Color.a - AlphaTestRef.x);

    const float3 cameraRelative = input.WorldPosition.xyz;
    const float2 snowDx = ddx(cameraRelative.xy), snowDy = ddy(cameraRelative.xy);
    const float3 view = normalize(cameraRelative);
    // The pixel's own depth read back through the frame's matrices, as the bed's is: under ENB the depth is drawn with another near plane than
    // those matrices tell, so only the ratio of the two distances is true, and the piece's true distance is POSITION1's
    const float2 clipXY = float2((input.Position.x - FrameScreen.x) * FrameScreen.z * 2.0 - 1.0, 1.0 - (input.Position.y - FrameScreen.y) * FrameScreen.w * 2.0);
    const float4 here = mul(CameraViewProjInverse, float4(clipXY, input.Position.z, 1.0));
    const float hereDistance = max(length(here.xyz / here.w), 1e-3);
    // The face's own normal from how its place changes across the pixel, turned to the eye: the view-space frame in TEXCOORD8-10 is what the
    // game's own vertex shader writes, and a shader standing in for it (ENB's) may not, so a top face would read as a wall at single pixels
    float3 worldNormal = normalize(cross(ddx(cameraRelative), ddy(cameraRelative)));
    worldNormal = dot(worldNormal, view) > 0.0 ? -worldNormal : worldNormal;
    float behindPath = FrozenWater::LakeBehindPath;
    float3 behind = 0.0;
    [branch] if (FrameInputs & InputBehind)
    {
        const int3 pixel = int3(input.Position.xy, 0);
        float depth = BehindDepth.Load(pixel);
        [branch] if (FrameInputs & InputPrepassDepth)
        {
            const float prepass = PrepassDepth.Load(pixel);
            depth = prepass > 0.0 ? min(depth, prepass) : depth;
        }
        const float4 bed = mul(CameraViewProjInverse, float4(clipXY, depth, 1.0));
        const float beyond = length(cameraRelative) * (length(bed.xyz / bed.w) / hereDistance - 1.0);
        // Nothing but the bed lies behind a piece's pixel in that copy; a nearer depth there is no bed to show
        [branch] if (beyond > 0.0)
        {
            behindPath = beyond / FrozenWater::UnitsPerMetre;
            // The bed seen through ice is never sharp to the pixel, and a lone bright texel there (a sparkle of the bed's own shading) would
            // read as a fleck on the ice: a 3 x 3 box
            [unroll] for (int y = -1; y <= 1; ++y)
                [unroll] for (int x = -1; x <= 1; ++x)
                    behind += BehindTex.Load(pixel + int3(x, y, 0)).rgb;
            behind = ToLinear(behind / 9.0);
            behind = lerp(dot(behind, float3(0.2126, 0.7152, 0.0722)), behind, 0.82);
        }
    }
    const FrozenWater::LakeIce ice = FrozenWater::GetLakeIce(cameraRelative, view, worldNormal, 0, behindPath);

    // The light the game set for this very draw (ENB's changes to it included): the sun and the sky on what faces up, added in gamma by the
    // game, so taken linear here and matched to that sum
    const float3 sunDirection = normalize(DirLightDirection);
    const float3 sunGamma = max(DirLightColor, 0.0);
    const float3 skyGamma = max(mul(DirectionalAmbient, float4(0.0, 0.0, 1.0, 1.0)), 0.0);
    const float3 match = pow(sunGamma + skyGamma, 2.2) / max(pow(sunGamma, 2.2) + pow(skyGamma, 2.2), 1e-6);
    const float3 sun = pow(sunGamma, 2.2) * match * ICE_SCATTER;
    const float3 sky = pow(skyGamma, 2.2) * match * ICE_SCATTER;
    const float3 tint = ToLinear(FrameTint);
    const float3 base = ice.color * tint;
    float4 shadowMask = 1.0;
    [branch] if (FrameInputs & InputShadowMask)
        shadowMask = ShadowMaskTex.Load(int3(input.Position.xy, 0));
    // Snow is opaque and sits at the surface. Do not brighten it as the
    // underwater sight line lengthens at a grazing angle.
    const float snowShadow = shadowMask.x;
    // Fade the bed's shadow over a metre of water. The opaque fallback has no bed depth to measure, so keep the game's mask.
    if (FrameInputs & InputBehind)
        shadowMask = lerp(1.0, shadowMask, saturate(1.0 - behindPath));

    const float sunCos = saturate(dot(ice.normal, sunDirection));
    // The game's own point lights, as its Lighting pass falls them off: (1 - (d / r)^2) in gamma
    float3 points = 0.0;
    const uint lights = min(7u, uint(NumLightNumShadowLight.x));
    const uint shadowLights = min(4u, uint(NumLightNumShadowLight.y));
    [loop] for (uint light = 0; light < lights; ++light)
    {
        const float3 toLight = PointLightPosition[light].xyz - cameraRelative;
        const float reach = saturate(length(toLight) / PointLightPosition[light].w);
        const float shadow = light < shadowLights ? shadowMask[uint(ShadowLightMaskSelect[light])] : 1.0;
        points += ToLinear(PointLightColor[light].rgb * (1.0 - reach * reach)) * saturate(dot(ice.normal, normalize(toLight))) * shadow;
    }
    float3 color = base * (sky + sun * sunCos * shadowMask.x + points);
    [branch] if (ice.snow > 0.0)
    {
        const float2 drift = LakeSnowRelief(cameraRelative.xy + FrameCamera.xy, snowDx, snowDy);
        const float3 snow = LakeSnowGamma(ice.snowTexel, 1.0, sky, sun, sunCos, snowShadow, points) * drift.y;
        float3 lit = ToLinear(snow);
        // Carry snow already drawn on the bank over the join. Estimate vertical
        // separation rather than using the view-ray length at shallow angles.
        [branch] if ((FrameInputs & InputBehind) && behindPath < FrozenWater::LakeBehindPath)
        {
            const float clearance = behindPath * max(0.05, -view.z);
            const float spread = 0.22 + 0.62 * drift.x;
            const float margin = 1.0 - smoothstep(0.0, spread, clearance);
            const float bank = smoothstep(0.38, 0.82, dot(behind, 0.33333) / max(dot(lit, 0.33333), 0.0001));
            lit = lerp(lit, behind, margin * bank);
        }
        color = lerp(color, lit, ice.snow);
    }
    // The sun's glint and the sky's sheen on the clear ice, none on snow
    const float3 halfVector = normalize(sunDirection - view);
    // The sun's glint widened by how fast the normal turns across the pixel, so it never breaks into single bright pixels
    const float3 normalStep = fwidth(ice.normal);
    // and never sharper than a pixel of the ice can hold: the ice's fine relief turns faster than a pixel, so a mirror-sharp lobe lands on
    // single pixels as glitter wherever the sun stands ahead of the view (a low sun, ENB's sun path)
    float alpha2 = saturate(max(ice.roughness * ice.roughness, 0.08) + 4.0 * dot(normalStep, normalStep));
    alpha2 *= alpha2;
    const float nh = saturate(dot(ice.normal, halfVector));
    const float denominator = nh * nh * (alpha2 - 1.0) + 1.0;
    const float lobe = alpha2 / (4.0 * 3.14159265 * denominator * denominator);
    const float fresnel = FrozenWater::Schlick(saturate(-dot(view, ice.normal)));
    color += (sun * 3.14159265 * min(lobe, 60.0) * sunCos * shadowMask.x * FrozenWater::Schlick(saturate(-dot(view, halfVector))) + sky * fresnel) * (1.0 - ice.snow);
    color += behind * ice.through * tint * (1.0 - fresnel);

    PS_OUTPUT output;
    // Unclamped: the game's target is HDR and the land beside the ice goes over 1 in the sun too, so the snow keeps its relief there
    // Alpha 0: ENB reads the colour target's alpha as how much of its own screen-space reflection to lay over the surface, and the ice
    // already holds its reflection
    output.Color = float4(max(lerp(ToGamma(color), input.FogParam.rgb, input.FogParam.w), 0.0), 0.0);
    // The sheet's own smooth normal: screen-space effects that read this target (ENB's occlusion and indirect light) turn the ice's fine
    // relief into single-pixel noise
    output.NormalReflection = PackNormal(normalize(mul(worldNormal, (float3x3)CameraViewInverse)));
    return output;
}
