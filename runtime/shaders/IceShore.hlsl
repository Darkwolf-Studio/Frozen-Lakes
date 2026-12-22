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
#define ICE_NOISE(position) FrozenWater::ValueNoise(position)

float3 ToLinear(float3 color) { return pow(abs(color), 2.2); }
float3 ToGamma(float3 color) { return pow(abs(color), 1.0 / 2.2); }

#include "FrozenWater/Ice.hlsli"
#include "FrozenWater/ShoreIce.hlsli"

static const float NoWater = -1e9;
static const uint InputShadowMask = 64;
static const uint InputEnb = 1024;
Texture2D<float4> ShadowMaskTex : register(t14);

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

float4 main(PS_INPUT input) : SV_Target0
{
    const float3 world = input.WorldPosition.xyz + FrameCamera.xyz;
    const int2 cell = int2(floor(world.xy / 4096.0 - ShoreHeights[6].yz + 2.0));
    clip(min(min(cell.x, cell.y), 4 - max(cell.x, cell.y)));
    const uint index = cell.x + cell.y * 5;
    const float waterHeight = ShoreHeights[index / 4][index % 4];
    clip(waterHeight - NoWater * 0.5);

    const float3 vertexNormal = normalize(mul((float3x3)CameraViewInverse, float3(input.ViewTBN0.z, input.ViewTBN1.z, input.ViewTBN2.z)));
    float3 snowNormal;
    float grain;
    const float collar = FrozenWater::GetShoreIce(world.xy, world.z - waterHeight, vertexNormal, snowNormal, grain);
    clip(collar - 0.004);

    const float3 sunGamma = max(DirLightColor, 0.0);
    const float3 skyGamma = max(mul(DirectionalAmbient, float4(0.0, 0.0, 1.0, 1.0)), 0.0);
    const float3 match = pow(sunGamma + skyGamma, 2.2) / max(pow(sunGamma, 2.2) + pow(skyGamma, 2.2), 1e-6);
    const float3 sun = pow(sunGamma, 2.2) * match * ICE_SCATTER;
    const float3 sky = pow(skyGamma, 2.2) * match * ICE_SCATTER;
    float shadow = 1.0;
    [branch] if (FrameInputs & InputShadowMask)
        shadow = ShadowMaskTex.Load(int3(input.Position.xy, 0)).x;
    // Follow the slope of the bank instead of lighting every mound as flat, exposed snow.
    const float3 normal = normalize(lerp(snowNormal, vertexNormal, 0.55));
    // A shaded drift still receives light scattered off the surrounding ice.
    const float diffuse = lerp(0.16, 1.0, shadow);
    const float3 light = sky + sun * diffuse * saturate(dot(normal, normalize(DirLightDirection)));
    float3 snow = ToGamma(FrozenWater::ShoreSnow * grain * light);
    if (!(FrameInputs & InputEnb))
    {
        // Lift shaded daylight snow clear of blue ice. Leave deep night tones alone
        // and roll off bright sun before vanilla bloom, preserving the hue.
        const float peak = max(snow.r, max(snow.g, snow.b));
        const float lift = 1.0 + 0.48 * smoothstep(0.12, 0.39, peak);
        const float x = lift * peak / 0.74;
        snow *= lift * rsqrt(sqrt(1.0 + x * x * x * x));
    }
    return float4(max(lerp(snow, input.FogParam.rgb, input.FogParam.w), 0.0), collar * 0.90);
}
