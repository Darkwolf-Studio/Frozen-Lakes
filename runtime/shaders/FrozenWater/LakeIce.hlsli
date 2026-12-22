#ifndef __FROZEN_WATER_LAKE_ICE_HLSLI__
#define __FROZEN_WATER_LAKE_ICE_HLSLI__

// A build without Open Shaders' common shaders defines where each piece's five values come from itself first
#ifndef ICE_PIECE_DATA
#	include "Common/Permutation.hlsli"
#	define ICE_PIECE_DATA(index) Permutation::PerDrawFeatureData[index]
#	define ICE_LIGHTING_COLORS
#endif
#include "FrozenWater/WaterIce.hlsli"

#if defined(ICE_LIGHTING_COLORS) && !defined(DEFERRED)
Texture2D<float4> FrozenWaterSceneBehind : register(t87);
#endif

// The pieces another mod builds a frozen lake from (Frozen Lakes' tiles, rims and fronts), drawn with this feature's ice in world space,
// so the lake reads as one sheet whatever tiles it is made of. Permutation::PerDrawFeatureData[0]: x 1 on a piece its mod draws as cracked,
// yz the piece's middle in world units. [1] to [4]: holes that froze over round the piece, each its centre xy and radius z in world units
// and w the game hours since (negative: none).
namespace FrozenWater
{
	static const float LakeIceThinnest = 0.30;   // metres: a sheet a mod holds frozen where the climate has none
	static const float LakeBehindPath = 6.0;     // metres of water the view meets under an opaque piece
	static const float StarReach = 150.0;        // world units a hit's cracks run from its middle, before the noise
	static const float StarRays = 9.0;
	static const float SnowRelief = 2.6;          // the drifts' slope as the water's Shade weighs it against the sun (snowShade x 2.6)
	static const float3 IceSide = float3(0.40, 0.53, 0.58);  // a hole's wall: between the side's pale top and its blue-green foot in Shade
	static const float NewIceHours = 48.0;       // game hours a refrozen hole takes to thicken like the sheet round it
	static const float NewIceThickness = 0.04;   // metres: the black ice that first closes a hole

	// x is the thin sheet growing inward, y the cloudy fragments trapped near its edge.
	// Both fade completely before the host drops the marker at 48 hours.
	float2 NewIce(float2 worldPosition, float4 hole)
	{
		const float hoursSince = hole.w;
		if (hoursSince < 0.0 || hole.z <= 0.0)
			return 0.0;
		const float grown = saturate(hoursSince / NewIceHours);
		const float fresh = 1.0 - smoothstep(0.0, 1.0, grown);
		const float grain = ValueNoise(worldPosition / 13.0);
		const float rim = hole.z * (0.82 + 0.36 * ValueNoise(worldPosition / 35.0));
		const float margin = length(worldPosition - hole.xy) - rim + (grain - 0.5) * 12.0;
		const float young = 1.0 - smoothstep(-22.0, 15.0, margin + 0.40 * grown * hole.z);
		const float debris = smoothstep(0.48, 0.82, grain) * (1.0 - smoothstep(0.0, 18.0, abs(margin + 6.0)));
		return float2(young, debris) * fresh;
	}

	struct LakeIce
	{
		float3 color;  // linear, the ice without its snow
		float roughness;
		float3 normal;
		float up;           // 1 on a top face, 0 on a wall
		float snow;         // share of the face under snow
		float3 snowColor;   // linear, the snow where the land's own snow texture was not found
		float3 snowTexel;   // the land's snow texture as sampled (FrozenWaterGroundSnowKind tells which), for the caller to take as the land does
		float3 through;     // the share of the scene behind the piece (the bed, already lit) that reaches the eye, for a caller that has it
	};

	// A hit's star of cracks: rays from the middle and a ring or two, their reach broken by noise so the edge is ragged, never the tile's square
	float HitCracks(float2 worldPosition, float2 middle)
	{
		float2 offset = worldPosition - middle;
		float distance = length(offset);
		float bend = ValueNoise(worldPosition / 40.0) - 0.5;
		float reach = StarReach * (0.65 + 0.70 * ValueNoise(normalize(offset + 1e-3) * 3.0 + middle / 97.0));
		float fade = 1.0 - smoothstep(reach * 0.55, reach, distance);
		float angle = atan2(offset.y, offset.x) / 6.2831853 * StarRays + bend * 0.35 + ValueNoise(middle / 53.0) * StarRays;
		float ray = 1.0 - smoothstep(0.0, 0.045 + 0.02 * distance / StarReach, abs(frac(angle) - 0.5) * 2.0 - 0.94);
		ray *= smoothstep(4.0, 12.0, distance);
		float ring = 1.0 - smoothstep(0.0, 2.2, abs(distance - reach * (0.42 + 0.10 * bend)));
		return saturate(max(ray, ring * 0.8)) * fade;
	}

	// Evaluate snow coverage and relief before the caller decides whether it needs a bed depth.
	Surface SampleLakeSheet(float3 cameraRelative, float3 view, uint eyeIndex, out float2 newIce)
	{
		float2 worldPosition = cameraRelative.xy + ICE_CAMERA_POSITION(eyeIndex).xy;
		float2 position = worldPosition / UnitsPerMetre;
		const float2 positionDx = ddx(position), positionDy = ddy(position);
		float2 across = float2(length(positionDx), length(positionDy));

		State state = LoadState(worldPosition);
		state.cover = 1.0;
		state.thickness = max(state.thickness, LakeIceThinnest);
		state.floes = 0.0;
		state.wet *= 0.5;
		newIce = 0.0;
		[unroll] for (uint hole = 1; hole <= 4; ++hole)
			newIce = max(newIce, NewIce(worldPosition, ICE_PIECE_DATA(hole)));
		state.thickness = lerp(state.thickness, NewIceThickness, newIce.x);
		state.white *= 1.0 - newIce.x;
		state.snow *= 1.0 - newIce.x;
		return Evaluate(position, positionDx, positionDy, view, min(across.x, across.y), ICE_SUN_DIRECTION.xy, state, FrozenWaterCracks, FrozenWaterBubbles, FrozenWaterSkin, FrozenWaterFloes, FrozenWaterDrift, FrozenWaterSampler, FrozenWaterSampler);
	}

	// behindPath is the distance through water in metres. Derivatives here need the full quad.
	LakeIce FinishLakeSheet(float3 cameraRelative, float3 view, float3 worldNormal, uint eyeIndex, float behindPath, Surface surface, float2 newIce)
	{
		float2 worldPosition = cameraRelative.xy + ICE_CAMERA_POSITION(eyeIndex).xy;
		const float2 snowUv = frac(worldPosition / GroundSnowTile);
		const float2 snowUvDx = ddx(cameraRelative.xy) / GroundSnowTile, snowUvDy = ddy(cameraRelative.xy) / GroundSnowTile;

		// The old cracks and deep bubbles end at the break. Slush is lit with the ice
		// beneath it and only clouds a small part of the light coming through.
		surface.seam *= 1.0 - newIce.x;
		surface.interior.color *= 1.0 - 0.72 * newIce.x;
		surface.interior.transmittance = lerp(surface.interior.transmittance, 1.0, 0.72 * newIce.x);
		Over(surface.interior, float3(0.17, 0.24, 0.29), newIce.y * 0.11);

		// What the clear sheet shows: the water below it as Shade lights it (near black over deep water), and the light the crack walls and
		// bubbles send back
		float3 seen = exp(-surface.absorption * behindPath);
		float3 clear = ICE_WORKING_COLOR(surface.inscatter) * (1.0 - seen) * surface.interior.transmittance + surface.interior.color * 0.5;
		float3 color = lerp(clear, float3(0.62, 0.73, 0.80), surface.whiteIce * 0.90);
		color = lerp(color, float3(0.80, 0.88, 0.93), surface.seam);
		// The crack flag is constant for this draw. A ternary evaluates the
		// entire impact pattern even on an intact sheet with FXC.
		float hit = 0.0;
		[branch] if (ICE_PIECE_DATA(0).x > 0.5)
			hit = HitCracks(worldPosition, ICE_PIECE_DATA(0).yz);
		color = lerp(color, float3(0.82, 0.90, 0.95), hit * 0.85);

		LakeIce ice;
		ice.up = smoothstep(0.55, 0.85, worldNormal.z);
		ice.color = color;
		[branch] if (ice.up < 1.0)
		{
			// Exposed facets contain streaks of trapped air. Anchor them in the wall,
			// with uninterrupted shading across adjacent faces of a single break.
			float height = cameraRelative.z + ICE_CAMERA_POSITION(eyeIndex).z;
			float flecks = ValueNoise(worldPosition / 11.0 + height * float2(0.09, -0.05));
			float cloud = smoothstep(0.24, 0.81, flecks);
			float3 side = lerp(float3(0.12, 0.22, 0.27), IceSide, cloud);
			ice.color = lerp(side, color, ice.up);
		}
		ice.roughness = lerp(0.55, lerp(lerp(surface.roughness, 0.45, hit), 0.85, surface.snow), ice.up);
		// The drifts' relief in the normal, so the game's own sun and sky shade them and a snowed sheet is never flat white
		float3 snowNormal = normalize(float3(-surface.snowSlope * SnowRelief, 1.0));
		ice.normal = normalize(lerp(worldNormal, lerp(surface.normal, snowNormal, surface.snow), ice.up));
		ice.snow = surface.snow * ice.up;
		ice.snowColor = surface.snowColor * SnowTint;
		ice.snowTexel = 0.0;
		[branch] if (ice.snow > 0.0 && FrozenWaterGroundSnowKind != 0)
			ice.snowTexel = SampleGroundSnow(snowUv, snowUvDx, snowUvDy);
		// Shade's own weights for the bed under the sheet, kept off white ice, seams, a hit's cracks and snow
		ice.through = SheetTransmission * seen * exp(-surface.absorption * behindPath * max(-view.z, 0.15)) * surface.interior.transmittance *
		              (1.0 - surface.whiteIce * 0.90) * (1.0 - surface.seam) * (1.0 - hit * 0.85) * ice.up * (1.0 - ice.snow);
		return ice;
	}

	LakeIce GetLakeIce(float3 cameraRelative, float3 view, float3 worldNormal, uint eyeIndex, float behindPath)
	{
		float2 newIce;
		Surface surface = SampleLakeSheet(cameraRelative, view, eyeIndex, newIce);
		return FinishLakeSheet(cameraRelative, view, worldNormal, eyeIndex, behindPath, surface, newIce);
	}

	// A piece whose bed is out of reach, seen as over LakeBehindPath of dark water
	LakeIce GetLakeIce(float3 cameraRelative, float3 view, float3 worldNormal, uint eyeIndex)
	{
		return GetLakeIce(cameraRelative, view, worldNormal, eyeIndex, LakeBehindPath);
	}

#	if defined(ICE_LIGHTING_COLORS) && !defined(DEFERRED)
	// For a piece drawn over the composited scene (PerDrawFeatureData[0].w 1): that scene behind the pixel, linear, and the metres of water
	// to the bed in the scene depth. A 3 x 3 box, so a lone bright texel of the bed's own shading never reads as a fleck on the ice.
	float3 LakeSceneBehind(float4 screenPosition, float3 cameraRelative, bool gammaScene, out float behindPath)
	{
		behindPath = LakeBehindPath;
		const int3 pixel = int3(screenPosition.xy, 0);
		const float here = max(SharedData::GetScreenDepth(screenPosition.z), 1e-3);
		const float beyond = length(cameraRelative) * (SharedData::GetScreenDepth(SharedData::DepthTexture.Load(pixel).x) / here - 1.0);
		[branch] if (beyond <= 0.0)
			return 0.0;
		behindPath = beyond / UnitsPerMetre;
		float3 behind = 0.0;
		[unroll] for (int y = -1; y <= 1; ++y)
			[unroll] for (int x = -1; x <= 1; ++x)
				behind += FrozenWaterSceneBehind.Load(pixel + int3(x, y, 0)).rgb;
		behind /= 9.0;
		behind = gammaScene ? Color::SceneGammaToLinear(behind) : behind;
		return lerp(dot(behind, float3(0.2126, 0.7152, 0.0722)), behind, 0.82);
	}
#	endif

#	if defined(ICE_LIGHTING_COLORS)
	// The snow's base colour as the land's own shader makes it from the same texture, toned by SnowTint as the water's ice tones it, so
	// the snow on a piece, on the water's ice and on the bank read as one
	float3 LakeSnowBase(LakeIce ice)
	{
		const float3 gammaTint = Color::LinearToSrgb(SnowTint);
		float3 base;
#	if defined(TRUE_PBR)
		[branch] if (FrozenWaterGroundSnowKind == 2)
			base = Color::Diffuse(ice.snowTexel * SnowTint);
		else if (FrozenWaterGroundSnowKind == 1)
		{
			[branch] if (ENABLE_LL)
				base = Color::Albedo(Color::DiffuseToWorking(ice.snowTexel * gammaTint));
			else
				base = Color::Diffuse(Color::SrgbToLinear(ice.snowTexel * gammaTint)) / Color::PBRLightingScale;
		}
		else
			base = Color::Diffuse(ice.snowColor);
#	else
		[branch] if (FrozenWaterGroundSnowKind == 2)
		{
			[branch] if (ENABLE_LL)
				base = Color::Albedo(Color::DiffuseToWorking(ice.snowTexel * SnowTint, true));
			else
				base = Color::Diffuse(Color::LinearToSrgb(ice.snowTexel * SnowTint)) * Color::PBRLightingScale;
		}
		else if (FrozenWaterGroundSnowKind == 1)
			base = Color::Diffuse(ice.snowTexel * gammaTint);
		else
			base = Color::Diffuse(Color::LinearToSrgb(ice.snowColor)) * Color::PBRLightingScale;
#	endif
		return base;
	}
#	endif
}

#endif
