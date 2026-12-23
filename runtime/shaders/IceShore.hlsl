// Frozen Water on Vanilla and ENB: the land's half of the ice along a frozen shore, the snow collar that climbs the bank. After the game
// draws a piece of landscape near frozen water, the plugin draws it once more with the game's own vertex shader and this pixel shader,
// blended by the collar. FrozenWater/ShoreIce.hlsli is the same file Open Shaders' Frozen Water uses on its land.
//
// Variants by the game vertex shader's outputs (landscape techniques 8 and 19): TEXCOORD5 comes with SPEC (the descriptor's Specular,
// Rim or Ambient Specular bit), read off all 36 of the game's landscape pixel shaders.

cbuffer PerFrame : register(b12)
{
    row_major float4x4 CameraViewInverse : packoffset(c28);
    float4 CameraPosAdjust : packoffset(c40);
}

// The light the game set for this draw of the land (ENB's changes included), as IcePiece.hlsl takes it
cbuffer PerGeometry : register(b2)
{
    float3 DirLightDirection : packoffset(c0);
    float3 DirLightColor : packoffset(c1);
    float4 ShadowLightMaskSelect : packoffset(c2);  // which shadow mask channel each shadowed point light reads
    float4 PointLightPosition[7] : packoffset(c15);  // in the shape's own space, the radius in w too
    float4 PointLightColor[7] : packoffset(c22);
    float2 NumLightNumShadowLight : packoffset(c29);
    row_major float3x4 DirectionalAmbient : packoffset(c11);
}

cbuffer FrozenWaterFrame : register(b13)
{
    float4 FrameSunDirection;
    float4 FrameSunLight;
    float4 FrameAmbient;
    uint FrameInputs;
    float3 FrameTint;
    float4 FrameScreen;
    float4 FrameCamera;  // the place the game's positions are taken from, from the renderer
}

// The 5 x 5 cells round the camera's: the shore state of each (ShoreIce.hlsli), and its water's height, packed four to a row; after
// them the middle cell they were filled round, in ShoreHeights[6].yz
cbuffer FrozenWaterShore : register(b8)
{
    float4 ShoreCells[25];
    float4 ShoreHeights[7];
}

// The cells are read round the cell the buffer was filled for, whatever cell this frame's camera stands in
#define ICE_CAMERA_POSITION(eyeIndex) float3((ShoreHeights[6].yz + 0.5) * 4096.0, 0.0)
#define ICE_SCATTER 1.0  // the game's gamma lighting: the light as the land takes it
#define ICE_SHORE_CELL(index) ShoreCells[index]
#define ICE_LOCAL_SHORE_COVER
#define ICE_NOISE(position) FrozenWater::ValueNoise(position)

float3 ToLinear(float3 color) { return pow(abs(color), 2.2); }
float3 ToGamma(float3 color) { return pow(abs(color), 1.0 / 2.2); }

#define ICE_SUN_DIRECTION normalize(DirLightDirection)
#define ICE_WORKING_COLOR(color) (color)
#define ICE_GROUND_SNOW_COLOR(ground, kind) ToLinear(ground)
#include "FrozenWater/WaterIce.hlsli"
#include "FrozenWater/ShoreIce.hlsli"

static const float NoWater = -1e9;
static const uint InputShadowMask = 64;
static const uint InputEnb = 1024;
Texture2D<float4> ShadowMaskTex : register(t14);
#include "FrozenWater/LakeSnow.hlsli"
#include "FrozenWater/PointLights.hlsli"

struct PS_INPUT
{
    float4 Position : SV_POSITION0;
    float4 TexCoord0 : TEXCOORD0;
    float3 ModelPosition : TEXCOORD4;
    float3 TBN0 : TEXCOORD1;
    float3 TBN1 : TEXCOORD2;
    float3 TBN2 : TEXCOORD3;
#if defined(SPEC)
    float3 ViewVector : TEXCOORD5;
#endif
    float4 LandBlendWeights1 : TEXCOORD6;
    float4 LandBlendWeights2 : TEXCOORD7;
    float3 ViewTBN0 : TEXCOORD8;  // tangent space to view space, for the game's normal target
    float3 ViewTBN1 : TEXCOORD9;
    float3 ViewTBN2 : TEXCOORD10;
    float4 WorldPosition : POSITION1;  // from the camera
    float4 PreviousWorldPosition : POSITION2;
    float4 Color : COLOR0;
    float4 FogParam : COLOR1;  // fog colour, and its share in w
};

// This overlay tests the existing land depth with depth and stencil writes disabled.
[earlydepthstencil]
float4 main(PS_INPUT input) : SV_Target0
{
    const float3 world = input.WorldPosition.xyz + FrameCamera.xyz;
    const float2 uvDx = ddx(input.WorldPosition.xy) / FrozenWater::GroundSnowTile;
    const float2 uvDy = ddy(input.WorldPosition.xy) / FrozenWater::GroundSnowTile;
    const int2 cell = int2(floor(world.xy / 4096.0 - ShoreHeights[6].yz + 2.0));
    clip(min(min(cell.x, cell.y), 4 - max(cell.x, cell.y)));
    const uint index = cell.x + cell.y * 5;
    const float waterHeight = ShoreHeights[index / 4][index % 4];
    clip(waterHeight - NoWater * 0.5);

    const float above = world.z - waterHeight;
    // Only cells with positive cover have a water height. Below the lowest
    // possible foot of the drift both slope and noise have zero weight.
    float3 vertexNormal = float3(0.0, 0.0, 1.0);
    float3 snowNormal = vertexNormal;
    float grain = 1.0;
    float collar = saturate((above + FrozenWater::ShoreBelow) / 20.0);
    [branch] if (above > 19.0)
    {
        vertexNormal = normalize(mul((float3x3)CameraViewInverse, float3(input.ViewTBN0.z, input.ViewTBN1.z, input.ViewTBN2.z)));
        collar = FrozenWater::GetShoreIce(world.xy, above, vertexNormal, snowNormal, grain);
    }
    // All gradients are available above. Exit before the drift textures and
    // lighting for terrain that the snow does not reach.
    [branch] if (collar < 0.004)
    {
        discard;
        return 0.0;
    }

    const float3 sunGamma = max(DirLightColor, 0.0);
    const float3 skyGamma = max(mul(DirectionalAmbient, float4(0.0, 0.0, 1.0, 1.0)), 0.0);
    const float3 match = pow(sunGamma + skyGamma, 2.2) / max(pow(sunGamma, 2.2) + pow(skyGamma, 2.2), 1e-6);
    const float3 sun = pow(sunGamma, 2.2) * match * ICE_SCATTER;
    const float3 sky = pow(skyGamma, 2.2) * match * ICE_SCATTER;
    float4 shadowMask = 1.0;
    [branch] if (FrameInputs & InputShadowMask)
        shadowMask = ShadowMaskTex.Load(int3(input.Position.xy, 0));
    // Follow the slope of the bank instead of lighting every mound as flat, exposed snow.
    const float rise = smoothstep(19.0, 40.0, above);
    const float3 normal = normalize(lerp(snowNormal, vertexNormal, 0.55 * rise));
    float3 ground = 0.0;
    [branch] if (FrozenWaterGroundSnowKind != 0)
        ground = FrozenWater::SampleGroundSnow(frac(world.xy / FrozenWater::GroundSnowTile), uvDx, uvDy);
    const float3 snow = LakeSnowGamma(ground, grain, sky, sun, saturate(dot(normal, normalize(DirLightDirection))), shadowMask.x, PointLights(input.ModelPosition, normal, shadowMask));
    float2 drift = LakeSnowRelief(world.xy, uvDx * FrozenWater::GroundSnowTile, uvDy * FrozenWater::GroundSnowTile);
    const float feather = saturate(collar + (drift.x - 0.5) * 2.6 * collar * (1.0 - collar));
    // A dry neighbour can change the shape of the bank, but must not show
    // through a loaded cell's snow. Apply its own time fade after the grain.
    return float4(max(lerp(snow * drift.y, input.FogParam.rgb, input.FogParam.w), 0.0), feather * ShoreCells[index].x);
}
