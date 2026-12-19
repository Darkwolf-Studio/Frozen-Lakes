#ifndef __FROZEN_WATER_WATER_ICE_HLSLI__
#define __FROZEN_WATER_WATER_ICE_HLSLI__

// A build without Open Shaders' common shaders defines these four itself first
#ifndef ICE_WORKING_COLOR
#	define ICE_WORKING_COLOR(color) (ENABLE_LL ? Color::GamutTransform(color) : (color))
#endif
#ifndef ICE_CAMERA_POSITION
#	define ICE_CAMERA_POSITION(eyeIndex) FrameBuffer::CameraPosAdjust[eyeIndex].xyz
#endif
#ifndef ICE_SUN_DIRECTION
#	define ICE_SUN_DIRECTION SharedData::DirLightDirection.xyz
#endif
// The land's snow texel as the ice's linear base color; kind 2 is a PBR texture, which is linear
#ifndef ICE_GROUND_SNOW_COLOR
#	define ICE_GROUND_SNOW_COLOR(ground, kind) Color::IrradianceToLinear((kind) == 2 ? (ENABLE_LL ? Color::Albedo(Color::DiffuseToWorking(ground, true)) : Color::Diffuse(Color::LinearToSrgb(ground)) * Color::PBRLightingScale) : Color::Diffuse(ground))
#endif
// Against Open Shaders' exposure; the game's own gamma lighting takes the light as it is
#ifndef ICE_SCATTER
#	define ICE_SCATTER 0.63
#endif
#include "FrozenWater/Ice.hlsli"

Texture2D<float4> FrozenWaterCracks : register(t80);
Texture2D<float4> FrozenWaterBubbles : register(t81);
Texture2D<float4> FrozenWaterSkin : register(t82);
Texture2D<float4> FrozenWaterFloes : register(t83);
Texture2DArray<float4> FrozenWaterState : register(t84);
Texture2D<float4> FrozenWaterDrift : register(t85);
Texture2D<float4> FrozenWaterGroundSnow : register(t86);
SamplerState FrozenWaterSampler : register(s15);

cbuffer FrozenWaterField : register(b9)
{
	float2 FrozenWaterCenter;    // world units
	float FrozenWaterInvExtent;  // one over the field's width in world units
	float FrozenWaterActive;
	uint FrozenWaterGroundSnowKind;  // 0 none, 1 gamma, 2 PBR base color
	float FrozenWaterHalfTexel;
	float FrozenWaterCurrent;  // below 0 where the state texture tells the kind of water
	float FrozenWaterMarsh;
	uint FrozenWaterHasShore;
	uint FrozenWaterSpellIceCount;
	uint2 FrozenWaterPad;
	float4 FrozenWaterSpellIce[24];  // xyz: the middle of a patch a frost spell froze, w: its radius now, in world units
};

namespace FrozenWater
{
	static const float UnitsPerMetre = 70.0;
	static const float ThicknessRange = 1.28;
	static const float SnowRange = 0.5;
	static const float GroundSnowTile = 512.0;
	static const float NoShore = 1e6;
	static const float ClearFog = 600.0;  // world units of view a clear lake's water allows
	static const float EdgeFade = 5.0;    // world units of water over which the sheet gives way to the land
	static const float SpellIceReach = 60.0;      // world units a patch may lie over or under the water it closes
	static const float SpellIceFray = 36.0;       // world units its edge wanders
	static const float SpellIceThickness = 0.16;  // metres

	State LoadState(float2 worldPosition)
	{
		float2 uv = clamp((worldPosition - FrozenWaterCenter) * FrozenWaterInvExtent + 0.5, FrozenWaterHalfTexel, 1.0 - FrozenWaterHalfTexel);
		float4 body = FrozenWaterState.SampleLevel(FrozenWaterSampler, float3(uv, 0), 0);
		float4 top = FrozenWaterState.SampleLevel(FrozenWaterSampler, float3(uv, 1), 0);
		State state;
		state.thickness = body.x * ThicknessRange;
		state.white = body.y;
		state.snow = body.z * SnowRange;
		state.cover = body.w * FrozenWaterActive;
		state.wet = top.x;
		state.floes = top.y;
		state.shore = 0.0;
		float2 kind = FrozenWaterCurrent < 0.0 ? top.zw : float2(FrozenWaterCurrent, FrozenWaterMarsh);
		state.current = kind.x;
		state.marsh = kind.y;
		state.lead = 0.0;
		state.murk = 1.0;
		state.waterHue = 1.0;
		return state;
	}

	// The least of a value over the pixel's 2x2 quad, the same in all four: a branch on it keeps the quad together for the derivatives inside
	float QuadMin(float value, float2 pixel)
	{
		const uint2 odd = uint2(pixel) & 1;
		const float dx = ddx_fine(value);
		const float row = min(value, odd.x ? value - dx : value + dx);
		const float dy = ddy_fine(row);
		return min(row, odd.y ? row - dy : row + dy);
	}

	// Closes the water where a frost spell froze it. A sheet that is there already stays as it is.
	void AddSpellIce(float3 worldPosition, inout State state)
	{
		float inside = -1e6;  // world units to the edge of the widest patch here
		[loop] for (uint i = 0; i < FrozenWaterSpellIceCount; ++i)
		{
			float4 patch = FrozenWaterSpellIce[i];
			[flatten] if (abs(worldPosition.z - patch.z) < SpellIceReach)
				inside = max(inside, patch.w - length(worldPosition.xy - patch.xy));
		}
		[branch] if (inside > -SpellIceFray)
		{
			float fray = ValueNoise(worldPosition.xy / 85.0) * 0.62 + ValueNoise(worldPosition.xy / 27.0 + 31.0) * 0.38;
			float closed = saturate((inside + (fray - 0.5) * SpellIceFray) / 24.0 + 0.5);
			float fresh = closed * (1.0 - state.cover);
			state.thickness = max(state.thickness, SpellIceThickness * closed);
			state.white = lerp(state.white, 0.35, fresh);
			state.wet *= 1.0 - fresh;
			state.floes *= 1.0 - closed;
			state.lead *= 1.0 - closed;
			state.cover = max(state.cover, closed);
		}
	}

	// The land's own snow texture at a place. snowUv: world units over GroundSnowTile, its derivatives taken before any branch
	float3 SampleGroundSnow(float2 snowUv, float2 snowUvDx, float2 snowUvDy)
	{
		return FrozenWaterGroundSnow.SampleGrad(FrozenWaterSampler, snowUv, snowUvDx, snowUvDy).rgb;
	}

	// The land's own snow under the snow on the water's ice, so the two read as one ground
	void PaintGroundSnow(inout Surface surface, float2 snowUv, float2 snowUvDx, float2 snowUvDy)
	{
		[branch] if (surface.snow > 0.0 && FrozenWaterGroundSnowKind != 0)
			surface.snowColor = ICE_GROUND_SNOW_COLOR(SampleGroundSnow(snowUv, snowUvDx, snowUvDy), FrozenWaterGroundSnowKind);
	}

	// depth: world units of water straight below the pixel, NoShore where the draw cannot tell. fogFar, waterColor: how far the water's record lets
	// the view into it, and its linear color, so that the ice goes with the water of any mod
	Surface GetWaterSurface(float3 cameraRelativePosition, float3 view, float depth, float fogFar, float3 waterColor, uint eyeIndex)
	{
		float2 worldPosition = cameraRelativePosition.xy + ICE_CAMERA_POSITION(eyeIndex).xy;
		float2 position = worldPosition / UnitsPerMetre;
		float2 snowUv = frac(worldPosition / GroundSnowTile);
		float2 snowUvDx = ddx(cameraRelativePosition.xy) / GroundSnowTile, snowUvDy = ddy(cameraRelativePosition.xy) / GroundSnowTile;
		// Taken before any branch: a neighbour that skips one leaves its derivatives undefined
		const float2 positionDx = ddx(position), positionDy = ddy(position);
		float2 across = float2(length(positionDx), length(positionDy));
		State state = LoadState(worldPosition);
		state.lead = state.current * (depth < NoShore ? smoothstep(0.3, 1.1, depth / UnitsPerMetre) : 0.5);
		state.murk = clamp(ClearFog / max(fogFar, 1.0), 0.8, 6.0);
		state.waterHue = (waterColor + 1e-3) / (dot(waterColor, float3(0.2126, 0.7152, 0.0722)) + 1e-3);
		[flatten] if (FrozenWaterHasShore == 0)
			depth = NoShore;
		state.shore = saturate(1.0 - depth / (UnitsPerMetre * (0.15 + 0.35 * saturate(state.thickness * 3.0)))) * saturate(state.cover * 4.0);
		[branch] if (FrozenWaterSpellIceCount > 0)
			AddSpellIce(float3(worldPosition, cameraRelativePosition.z + ICE_CAMERA_POSITION(eyeIndex).z), state);

		Surface surface = (Surface)0;
		surface.normal = float3(0, 0, 1);
		surface.interior.transmittance = 1.0;
		[branch] if (state.cover > 0.0)
			surface = Evaluate(position, positionDx, positionDy, view, min(across.x, across.y), ICE_SUN_DIRECTION.xy, state, FrozenWaterCracks, FrozenWaterBubbles, FrozenWaterSkin, FrozenWaterFloes, FrozenWaterDrift, FrozenWaterSampler, FrozenWaterSampler);
		PaintGroundSnow(surface, snowUv, snowUvDx, snowUvDy);
		return surface;
	}
}

#endif
