#ifndef __FROZEN_WATER_SHORE_ICE_HLSLI__
#define __FROZEN_WATER_SHORE_ICE_HLSLI__

// A build without Open Shaders' common shaders defines these three itself first
#ifndef ICE_NOISE
#	include "Common/Random.hlsli"
#	define ICE_NOISE(position) Random::ValueNoise2D(position)
#endif
#ifndef ICE_SHORE_CELL
#	define ICE_SHORE_CELL(index) SharedData::frozenWaterShore.Cells[index]
#endif
#ifndef ICE_CAMERA_POSITION
#	define ICE_CAMERA_POSITION(eyeIndex) FrameBuffer::CameraPosAdjust[eyeIndex].xyz
#endif

// The land's half of the ice along a shore: the water's half is State::shore in Ice.hlsli. Both are opaque snow where they meet, so the
// straight edges of the land's triangles in the water plane do not show.
namespace FrozenWater
{
	static const float ShoreAbove = 75.0;  // world units over the water no collar passes
	static const float ShoreBelow = 45.0;
	static const float ShoreWidth = 5.0;                          // of its climb, how far the collar reaches over flat land
	static const float3 ShoreSnow = float3(0.366, 0.414, 0.480);  // the snow of Ice.hlsli: its color times SnowTint

	// x: how far the cell's water has closed, y: snow on it, z: melt, w: how high the collar climbs in world units
	float4 LoadShoreState(float2 absolutePosition)
	{
		float2 place = absolutePosition / 4096.0 - floor(ICE_CAMERA_POSITION(0).xy / 4096.0) + 1.5;
		int2 cell = clamp(int2(floor(place)), 0, 3);
		float2 share = saturate(place - cell);
		uint first = cell.x + cell.y * 5;
		return lerp(lerp(ICE_SHORE_CELL(first), ICE_SHORE_CELL(first + 1), share.x), lerp(ICE_SHORE_CELL(first + 5), ICE_SHORE_CELL(first + 6), share.x), share.y);
	}

	// Returns how much of the surface the collar covers, its normal in snowNormal and its shade in grain.
	float GetShoreIce(float2 position, float above, float3 worldNormal, out float3 snowNormal, out float grain)
	{
		snowNormal = worldNormal;
		grain = 1.0;
		float collar = 0.0;
		[branch] if (above < ShoreAbove && above > -ShoreBelow)
		{
			float4 state = LoadShoreState(position);
			[branch] if (state.x > 0.0)
			{
				float broad = ICE_NOISE(position / 110.0);
				float middle = ICE_NOISE(position / 31.0 + 17.0);
				float2 fine = float2(ICE_NOISE(position / 8.0 + 5.0), ICE_NOISE(position / 8.0 + 71.0));
				// Snow lies on what faces up; a rock's side only gets a rim of ice
				float climb = state.w * lerp(0.40, 1.0, smoothstep(0.25, 0.80, worldNormal.z)) * (0.35 + 1.30 * broad);
				// A flat beach would carry the climb far inland, so the way to the water line counts as well
				// (height over slope, the idea of Bottle's lake ice in Bottled Shaders, GPL-3.0)
				float slope = sqrt(max(1.0 - worldNormal.z * worldNormal.z, 0.0)) / max(worldNormal.z, 0.05);
				float away = max(above, 0.0) / max(slope, 0.02);
				float inside = 1.0 - max(max(above, 0.0) / max(climb, 1.0), away / max(climb * ShoreWidth, 1.0));
				// The physical top is above the water plane. Bury the intersection
				// with a continuous foot before breaking up the outer edge.
				float foot = 19.0 + 6.0 * middle + 4.0 * fine.y;
				float fade = smoothstep(foot, foot + 8.0, above);
				float rim = inside - (0.41 * middle + 0.34 * (fine.x - 0.5) + 0.21 * (fine.y - 0.5)) * fade;
				collar = max(1.0 - fade, smoothstep(-0.12, 0.24, rim));
				float lip = smoothstep(-0.14, 0.28, rim) * (1.0 - smoothstep(0.28, 0.68, rim));
				collar *= saturate((above + ShoreBelow) / 20.0);
#ifndef ICE_LOCAL_SHORE_COVER
				collar *= state.x;
#endif
				snowNormal = normalize(float3(((fine - 0.5) * 0.16 + (middle - 0.5) * 0.22 + (broad - 0.5) * 0.15 + worldNormal.xy * lip * 0.44) * fade, 1.0));
				grain = lerp(1.0, 0.93 + 0.11 * middle + 0.03 * fine.y + 0.10 * lip, fade);
			}
		}
		return collar;
	}
}

#endif
