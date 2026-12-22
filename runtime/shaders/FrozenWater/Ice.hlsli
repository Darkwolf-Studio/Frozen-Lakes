#ifndef __FROZEN_WATER_HLSLI__
#define __FROZEN_WATER_HLSLI__

// Lake, river and sea ice for one water pixel. Metres throughout; Z up; the sheet's top is the water plane.
#ifndef ICE_WORKING_COLOR
#	define ICE_WORKING_COLOR(color) color
#endif
#ifndef ICE_SCATTER
#	define ICE_SCATTER 1.0
#endif

namespace FrozenWater
{
	static const float IndexOfRefraction = 1.31;
	static const float FresnelF0 = 0.01802;
	static const float TileSize = 16.0;
	static const float CrackReach = 1.0;
	static const float SlopeRange = 0.10;
	static const float FloeReach = 1.5;
	static const float DriftSlope = 0.8;
	static const float FloeHeight = 0.11;
	static const float SheetFreeboard = 0.03;
	static const float MaxAirDrift = 7.0;
	static const float EdgeReach = 0.12;  // the cover field changes less than this over the longest reach of the edge
	static const float3 WaterAbsorption = float3(0.45, 0.10, 0.075);  // a clear winter lake: red goes first, the bed shows through metres of it
	static const float3 WaterInscatter = float3(0.0002, 0.0024, 0.0038);
	static const float3 MarshAbsorption = float3(0.26, 0.40, 0.95);  // peat takes the blue first
	static const float3 MarshInscatter = float3(0.0480, 0.0370, 0.0165);
	static const float SheetTransmission = 0.80;  // clear ice keeps about this much of the light on the way down and back up
	static const float3 SnowTint = float3(0.675, 0.730, 0.800);  // below white, so the drifts still show in full sun
	static const float4 GasDepth = float4(0.02, 0.07, 0.13, 0.21);
	static const float GasTexels = 4096.0;
	static const float InteriorFadeLod = 3.5;
	static const float MaxWallDepth = 0.60;
	static const float PlateSize = 24.0;
	static const float QuietDistance = 45.0;  // metres of view over which the inside of the ice calms down

	struct State
	{
		float thickness;  // metres
		float white;      // share of snow ice and frost, 0..1
		float snow;       // mean depth lying on the sheet, metres
		float wet;        // melt water on top, 0..1
		float cover;      // share of the water the sheet has closed over, 0..1
		float floes;      // 1 = broken by waves into pancakes, 0 = one sheet
		float shore;      // 1 at the water line, 0 away from the bank
		float marsh;      // 1 = still water over peat and mud
		float current;    // 1 = a river's current
		float lead;       // current where the water is deep, which stays open longest
		float murk;       // how much sooner than in a clear lake the view ends in the water, 1 = a clear lake
		float3 waterHue;  // the water's own color at a luminance of 1
	};

	struct Interior
	{
		float3 color;         // light coming back from crack walls and bubbles, for unit light inside the sheet
		float transmittance;  // what is left of the view behind them
	};

	struct Surface
	{
		float3 normal;
		float roughness;
		float fresnel;
		float whiteIce;
		float veil;
		float seam;
		float snow;
		float snowShade;
		float snowOpen;    // share of the sky a drift's side still sees
		float2 snowSlope;  // the drifts' rise per unit across the sheet
		float3 snowColor;
		float cover;
		float slush;
		float pool;
		float floeSide;
		float sideDrop;  // 0 at the top edge of a side, 1 at the water
		float sideSun;
		float sunlit;
		float3 absorption;  // of the water below, for each metre
		float3 inscatter;
		Interior interior;
	};

	// Anisotropic taps follow the footprint's length over its width, so a wider footprint costs fewer and only blurs along the view
	void CapTaps(inout float2 uvDx, inout float2 uvDy, float taps)
	{
		float lengthX = length(uvDx), lengthY = length(uvDy);
		float shortest = max(lengthX, lengthY) / taps;
		uvDx *= max(shortest / max(lengthX, 1e-9), 1.0);
		uvDy *= max(shortest / max(lengthY, 1e-9), 1.0);
	}

	float Schlick(float cosTheta)
	{
		float m = 1.0 - cosTheta;
		float m2 = m * m;
		return FresnelF0 + (1.0 - FresnelF0) * m2 * m2 * m;
	}

	void Over(inout Interior interior, float3 color, float alpha)
	{
		interior.color += interior.transmittance * alpha * color;
		interior.transmittance *= 1.0 - alpha;
	}

	// Between two features the filtered vectors cancel to zero, which would draw a crack that is not there; the stored distance does not
	float Coherence(float4 field, float reach)
	{
		return saturate(1.0 - ((field.w - length(field.xy)) * reach - 0.007) * 80.0);
	}

	// 0 in a floe's middle, 1 at its rim
	float FloeRadius(float4 floe, float wobble)
	{
		float distance = length(floe.xy);
		float2 bearing = floe.xy / max(distance, 1e-4);
		float2 shape = frac(floe.z * float2(57.3, 91.7)) - 0.5;
		float lobes = bearing.x * (4.0 * bearing.x * bearing.x - 3.0) * shape.x + bearing.x * bearing.y * shape.y * 2.0;
		return Coherence(floe, FloeReach) > 0.5 ? distance / max(floe.z, 1e-3) * (1.09 + 0.10 * lobes) + wobble : 2.0;
	}

	struct Plate
	{
		float2 toCrack;  // metres to the nearest point of the long crack round this plate
		float2 turn;     // cosine and sine
		float2 offset;   // in tiles
	};

	// Integer hash by Dave Hoskins, MIT: https://www.shadertoy.com/view/XdGfRR
	// Each column and row shares its product. uint wrap also holds for
	// negative cells. Order is (0,0), (1,0), (0,1), (1,1).
	uint4 CornerHashes(int2 cell)
	{
		const uint2 scale = uint2(1597334673u, 3812015801u);
		const uint2 q = uint2(cell) * scale;
		const uint2 next = q + scale;
		return (uint4(q.x, next.x, q.x, next.x) ^ uint4(q.y, q.y, next.y, next.y)) * 1597334673u;
	}

	float3 UnpackHash(uint n)
	{
		return float3(n & 0x7ffu, (n >> 11) & 0x7ffu, n >> 22) * float3(1.0 / 2047.0, 1.0 / 2047.0, 1.0 / 1023.0);
	}

	// Smooth noise between the hashes of the four nearest whole places, 0 to 1
	float ValueNoise(float2 position)
	{
		const int2 cell = int2(floor(position));
		const float2 inside = position - cell;
		const float2 weight = inside * inside * (3.0 - 2.0 * inside);
		const float4 h = float4(CornerHashes(cell) & 0x7ffu) * (1.0 / 2047.0);
		return lerp(lerp(h.x, h.y, weight.x), lerp(h.z, h.w, weight.x), weight.y);
	}

	// Distance to the border between two points after Inigo Quilez: https://iquilezles.org/articles/voronoilines/
	// A long crack lies halfway between the nearest two points; they keep to their cells' middles, so both are in the four cells round the place.
	Plate FindPlate(float2 position)
	{
		float2 place = position / PlateSize - 0.5;
		int2 cell = int2(floor(place));
		float2 inside = place - cell + 0.5;
		const uint4 h = CornerHashes(cell);
		float3 random00 = UnpackHash(h.x), random10 = UnpackHash(h.y), random01 = UnpackHash(h.z), random11 = UnpackHash(h.w);
		float4 toX = 0.22 + 0.56 * float4(random00.x, random10.x, random01.x, random11.x) + float4(0, 1, 0, 1) - inside.x;
		float4 toY = 0.22 + 0.56 * float4(random00.y, random10.y, random01.y, random11.y) + float4(0, 0, 1, 1) - inside.y;
		float4 square = toX * toX + toY * toY;
		float nearestSquare = min(min(square.x, square.y), min(square.z, square.w));
		float4 isNearest = square == nearestSquare ? 1.0 : 0.0;
		float4 others = square + isNearest * 64.0;
		float secondSquare = min(min(others.x, others.y), min(others.z, others.w));
		float4 isSecond = others == secondSquare ? 1.0 : 0.0;
		float2 nearest = float2(dot(toX, isNearest), dot(toY, isNearest));
		float2 second = float2(dot(toX, isSecond), dot(toY, isSecond));
		float3 seed = random00 * isNearest.x + random10 * isNearest.y + random01 * isNearest.z + random11 * isNearest.w;
		Plate plate;
		float2 across = normalize(second - nearest);
		plate.toCrack = across * (dot(0.5 * (nearest + second), across) * PlateSize);
		plate.turn = normalize(frac(seed.zx * float2(7.31, 5.17)) - 0.5 + 1e-3);
		plate.offset = seed.yz;
		return plate;
	}

	float2 ToTile(float2 direction, float2 turn)
	{
		return float2(turn.x * direction.x - turn.y * direction.y, turn.y * direction.x + turn.x * direction.y);
	}

	float2 FromTile(float2 direction, float2 turn)
	{
		return ToTile(direction, float2(turn.x, -turn.y));
	}

	// The baked crack nearest to a place, or the long one round the plate when that is nearer
	float4 NearestCrack(float4 baked, Plate plate, float2 moved, out bool isLong)
	{
		baked.xy = FromTile(baked.xy, plate.turn);
		float2 across = normalize(plate.toCrack);
		float2 toLong = (plate.toCrack - across * dot(moved, across)) / CrackReach;
		float distance = length(toLong);
		isLong = distance < baked.w;
		return isLong ? float4(toLong, 1.0, distance) : baked;
	}

	// A crack is stored as the vector to its nearest point, so the view ray meets its wall after one division.
	// drift: metres the ray moves sideways for each metre it sinks. Returns the wall's opacity, depth in hitDepth.
	float CrackWall(float4 crack, float lean, float2 origin, float originDepth, float2 drift, float thickness, float pixel, Texture2D<float4> skinTex, SamplerState noiseSampler, out float hitDepth)
	{
		float2 toCrack = crack.xy * CrackReach;
		float distance = max(length(toCrack), 1e-5);
		float2 crackNormal = toCrack / distance;
		float closing = dot(drift, crackNormal) - lean;
		float invClosing = abs(closing) > 1e-3 ? rcp(closing) : 1e3;
		hitDepth = clamp((distance + dot(drift, crackNormal) * originDepth) * invClosing, 0.0, 2.0);

		float wallDepth = max(min(thickness, MaxWallDepth) * crack.z, 1e-3);
		float v = hitDepth * rcp(wallDepth);
		float opacity = 0.0;
		[branch] if (hitDepth > 0.0 && v < 1.0)
		{
			float2 hit = origin + drift * hitDepth;
			// Far from the origin the smallest turn of the crack would slide the bands, so the place is taken inside its tile
			float along = dot(hit - round(origin / TileSize) * TileSize, float2(-crackNormal.y, crackNormal.x));
			float lod = log2(max(pixel * 60.0, 1.0));
			float2 band = skinTex.SampleLevel(noiseSampler, float2(along * 0.035, v * 0.11 + along * 0.006), lod).zw;
			float foot = 0.42 + 0.58 * smoothstep(0.30, 0.70, band.y);
			float fade = saturate(1.0 - v / foot);
			opacity = fade * (0.30 + 0.70 * fade) * lerp(0.22, 0.95, smoothstep(0.34, 0.66, band.x)) * saturate(crack.z * 14.0 - 0.5);
		}
		return opacity;
	}

	// view: from the eye to the surface, normalized. footprint: metres one pixel covers across the view.
	Surface Evaluate(float2 position, float2 positionDx, float2 positionDy, float3 view, float footprint, float2 sunDirection, State state, Texture2D<float4> crackTex, Texture2D<float4> bubbleTex, Texture2D<float4> skinTex, Texture2D<float4> floeTex, Texture2D<float4> driftTex, SamplerState wrapSampler, SamplerState noiseSampler)
	{
		Surface surface = (Surface)0;
		surface.interior.transmittance = 1.0;
		surface.sunlit = 1.0;
		surface.sideDrop = 0.5;
		surface.sideSun = 0.4;
		surface.snowColor = float3(0.86, 0.90, 0.95);

		surface.absorption = lerp(WaterAbsorption, MarshAbsorption, state.marsh) * state.murk;
		surface.inscatter = lerp(WaterInscatter, MarshInscatter, state.marsh);
		surface.inscatter = lerp(surface.inscatter, dot(surface.inscatter, float3(0.2126, 0.7152, 0.0722)) * state.waterHue, 0.35);
		state.white = saturate(state.white + 0.24 * state.marsh + 0.20 * state.current);  // mud and gas cloud the one, frazil the other

		const float2 uv = position / TileSize;
		float2 fineDx = positionDx / TileSize, fineDy = positionDy / TileSize;
		float2 uvDx = fineDx, uvDy = fineDy;
		CapTaps(uvDx, uvDy, 2.0);
		CapTaps(fineDx, fineDy, 5.0);
		const float2x2 turn = float2x2(0.8, -0.6, 0.6, 0.8);
		const float skinLod = log2(max(max(length(uvDx), length(uvDy)) * 0.62 * 1024.0, 1e-4));

		float4 skin = skinTex.SampleGrad(noiseSampler, uv, uvDx, uvDy);
		float2 broadUv = mul(turn, uv) * 0.137;
#if defined(ICE_LAKE_SHEET)
		// Lake pieces supply their own broken edges. With full cover, no
		// lead or floes and UNORM skin, margin >= 0.25, beyond EdgeReach.
		surface.cover = 1.0;
#else
		float4 broad = skinTex.SampleLevel(noiseSampler, broadUv, skinLod - 2.87);

		// A place is sheet or floes, never half of each
		state.floes = saturate((state.floes * 1.5 - 0.25 - broad.z - state.shore * 1.5) * 24.0);
#endif

		[branch] if (state.snow + state.shore > 0.0)
		{
			float lie = driftTex.SampleLevel(noiseSampler, broadUv * 1.9, skinLod - 1.94).w;
			float body = lie * 0.68 + skin.z * 0.10 - (0.74 - 0.58 * saturate(state.snow * 9.0)) + state.shore * 0.80;
			[branch] if (body > -0.26 && body < 0.074)
				body += 0.30 * driftTex.SampleGrad(noiseSampler, mul(turn, uv) * 4.3, mul(turn, uvDx) * 4.3, mul(turn, uvDy) * 4.3).w - 0.04;
			surface.snow = smoothstep(-0.019, 0.052, body);
		}

		float floeShade = 0.0;
		float2 slope = (skin.xy * 2.0 - 1.0) * SlopeRange;
		float cosView = saturate(-view.z);
		slope *= 0.26 * saturate(cosView * 9.0);
#if !defined(ICE_LAKE_SHEET)
		const float2 airDrift = view.xy * min(rcp(cosView + 1e-3), MaxAirDrift);
		// The bank freezes first, the middle of a current last
		const float closing = state.cover * 1.5 - 0.25 + state.shore * 1.2 - 0.8 * state.lead * (1.0 - smoothstep(0.35, 0.80, state.thickness));
		float margin = closing - (broad.w * 0.86 + skin.w * 0.14);
		surface.cover = saturate(margin * 90.0);

		// The view ray meets the top of a broken edge first, or the side below it, or open water
		[branch] if (state.cover > 0.0 && state.floes < 1.0 && abs(margin) < EdgeReach)
		{
			float edgeHeight = SheetFreeboard + 0.10 * state.thickness;
			float2 topUv = uv - airDrift * edgeHeight / TileSize;
			float2 sunUv = uv + sunDirection * 2.2 * edgeHeight / TileSize;
			float topField = skinTex.SampleGrad(noiseSampler, mul(turn, topUv) * 0.137, mul(turn, uvDx) * 0.137, mul(turn, uvDy) * 0.137).w * 0.86 + skinTex.SampleGrad(noiseSampler, topUv, uvDx, uvDy).w * 0.14;
			float sunField = skinTex.SampleGrad(noiseSampler, mul(turn, sunUv) * 0.137, mul(turn, uvDx) * 0.137, mul(turn, uvDy) * 0.137).w * 0.86 + skinTex.SampleGrad(noiseSampler, sunUv, uvDx, uvDy).w * 0.14;
			float top = saturate((closing - topField) * 90.0);
			surface.floeSide = surface.cover * (1.0 - top) * (1.0 - state.floes);
			surface.sideDrop = saturate((topField - closing) / max(margin + topField - closing, 1e-4)) * 0.65 + 0.35;
			surface.sunlit = 1.0 - 0.6 * saturate((closing - sunField) * 60.0) * (1.0 - state.floes);
			surface.cover = max(top, surface.cover);
		}
		[branch] if (state.floes > 0.0)
		{
			float wobble = (skin.z - 0.5) * 0.02;
			float4 base = floeTex.SampleGrad(wrapSampler, uv, uvDx, uvDy);
			float4 floe = floeTex.SampleGrad(wrapSampler, uv - airDrift * FloeHeight / TileSize, uvDx, uvDy);
			float2 outward = -floe.xy / max(length(floe.xy), 1e-4);
			float q = FloeRadius(floe, wobble);
			float qWater = FloeRadius(base, wobble);
			float2 baseOutward = -base.xy / max(length(base.xy), 1e-4);
			float run = length(airDrift) * FloeHeight * max(-dot(normalize(airDrift + 1e-5), baseOutward), 0.25);
			surface.sideDrop = lerp(surface.sideDrop, 1.0 - saturate((1.0 - qWater) * base.z * FloeReach / run), state.floes);
			surface.sideSun = lerp(0.4, saturate(0.35 + 0.65 * dot(baseOutward, sunDirection)), state.floes);
			float4 towardSun = floeTex.SampleGrad(wrapSampler, uv + sunDirection * 2.2 * FloeHeight / TileSize, uvDx, uvDy);
			surface.sunlit = 1.0 - 0.75 * saturate((1.0 - FloeRadius(towardSun, wobble)) * 12.0) * state.floes;
			float soft = max(footprint / (floe.z * FloeReach + 1e-3), 0.02);
			float rim = (q - 0.87) * 9.0;
			floeShade = dot(outward, sunDirection) * (2.0 * rim * exp(-rim * rim)) * 0.42;
			float disc = saturate((1.0 - q) / soft);
			float standing = saturate((1.0 - qWater) * 40.0);
			float crowd = smoothstep(0.10, 0.75, max(length(positionDx), length(positionDy)));
			disc = lerp(disc, 0.70, crowd);
			standing = lerp(standing, 0.80, crowd);
			surface.floeSide = standing * (1.0 - disc) * state.floes;
			surface.cover = lerp(surface.cover, max(disc, standing) * surface.cover, state.floes);
			surface.slush = (1.0 - max(disc, standing)) * state.floes;
			surface.snow = max(surface.snow, state.floes * max(disc, standing));
			slope *= lerp(1.0, 0.15, surface.slush);
		}
#endif
		surface.normal = normalize(float3(-slope, 1.0));

		[branch] if (surface.snow > 0.0)
		{
			// The same drifts twice, the second smaller and turned, so the tile does not show
			float2 farUv = mul(turn, uv) * 0.43;
			float2 snowSlope = mul(driftTex.SampleGrad(noiseSampler, mul(turn, uv), mul(turn, uvDx), mul(turn, uvDy)).xy * 2.0 - 1.0, turn);
			snowSlope += 0.8 * mul(driftTex.SampleLevel(noiseSampler, farUv, skinLod - 1.22).xy * 2.0 - 1.0, turn);
			snowSlope *= 1.0 - 0.80 * state.shore;  // the snow on the land beside it has no drifts
			surface.snowSlope = snowSlope * DriftSlope * 0.42 * saturate(0.30 + state.snow * 5.0);
			surface.snowShade = dot(-surface.snowSlope, sunDirection) + floeShade;
			surface.snowOpen = rcp(1.0 + 1.6 * dot(snowSlope, snowSlope));
		}

		surface.roughness = 0.05;
		surface.fresnel = Schlick(saturate(dot(surface.normal, -view)));
		[branch] if (surface.snow < 0.998)
		{
#if defined(ICE_LAKE_SHEET)
			float4 broad = skinTex.SampleLevel(noiseSampler, broadUv, skinLod - 2.87);
#endif
			surface.whiteIce += smoothstep(0.84 - 0.50 * state.white, 0.96 - 0.40 * state.white, broad.w * 0.62 + skin.w * 0.38 + state.shore * 0.70);
			surface.whiteIce = saturate(surface.whiteIce);
			float low = 1.0 - (broad.w * 0.60 + broad.z * 0.25 + skin.w * 0.15);
			surface.pool = smoothstep(0.66 - 0.34 * state.wet, 0.69 - 0.32 * state.wet, low) * saturate(state.wet * 6.0) * (1.0 - surface.snow);
			surface.normal = normalize(lerp(surface.normal, float3(0, 0, 1), surface.pool * 0.85));
			float frostBase = skin.z * 0.42 + broad.z * 0.40 + state.white * 0.22;
			const float veilShare = saturate(state.white * 1.8 - 0.14);
			float crystal = 0.5;
			[branch] if (frostBase > 0.42 && veilShare > 0.06)
				crystal = skinTex.SampleGrad(noiseSampler, mul(turn, uv) * 4.7, mul(turn, uvDx) * 4.7, mul(turn, uvDy) * 4.7).z;
			float frost = smoothstep(0.60, 0.76, frostBase + crystal * 0.18);
			surface.veil = frost * (0.16 + 0.34 * crystal) * veilShare;
			surface.roughness = lerp(0.045 + 0.28 * frost, 0.02, state.wet);
			surface.fresnel = Schlick(saturate(dot(surface.normal, -view)));

			float interiorFade = saturate(1.0 - log2(max(footprint * (1024.0 / TileSize), 1e-4)) / InteriorFadeLod) * (1.0 - surface.snow) * saturate(1.0 - surface.whiteIce * 1.02) * surface.cover * (1.0 - state.floes);
			interiorFade *= 0.55 + 0.45 * exp(-footprint * (1024.0 / TileSize) * (6.0 / QuietDistance));
			[branch] if (interiorFade > 0.004)
			{
				float2 sideways = (view.xy - slope * 0.31) / IndexOfRefraction;
				float2 drift = sideways * rsqrt(max(1.0 - dot(sideways, sideways), 0.05));

				// Bent by slow waves, or the long cracks would run dead straight; the noise textures would fray them
				Plate plate;
#if defined(ICE_FIXED_PLATES)
				// Under ENB the per-plate mapping scatters cracks and bubbles into bright 2x2 blocks.
				// Sample both fields in continuous world UVs and use their baked cracks alone.
				[branch] if (ICE_FIXED_PLATES)
				{
					plate.turn = float2(1.0, 0.0);
					plate.offset = 0.0;
					plate.toCrack = float2(PlateSize, 0.0);
				}
				else
#endif
					plate = FindPlate(position + 1.8 * sin(position.yx * float2(0.29, 0.34) + float2(0.4, 2.1)));
				const float2 plateUv = ToTile(uv, plate.turn) + plate.offset;
				const float2 plateDx = ToTile(uvDx, plate.turn), plateDy = ToTile(uvDy, plate.turn);
				const float2 plateFineDx = ToTile(fineDx, plate.turn), plateFineDy = ToTile(fineDy, plate.turn);
				bool isLong, isLongBelow;
				float4 crack = NearestCrack(crackTex.SampleGrad(wrapSampler, plateUv, plateFineDx, plateFineDy), plate, 0.0, isLong);
				float distance = length(crack.xy) * CrackReach;
				float halfWidth = (0.0012 + 0.0058 * crack.z * crack.z) * lerp(0.35, 1.5, smoothstep(0.28, 0.72, skin.w * 0.5 + skin.z * 0.5));
				halfWidth *= isLong ? 1.5 : 1.0;
				float spread = max(footprint, 0.0008);
				surface.seam = saturate((halfWidth - distance) / spread + 0.5) * saturate(halfWidth * 2.0 / spread) * lerp(0.30, 1.0, smoothstep(0.25, 0.75, skin.z)) * interiorFade;
				float coherent = Coherence(crack, CrackReach);
				surface.seam *= coherent;

				float reach = min(state.thickness, MaxWallDepth) * 0.45;
				float lean = (broad.w - 0.5) * 1.6;
				float nearDepth, farDepth = 0.0, farWall = 0.0;
				const float run = length(drift);
				float nearWall = CrackWall(crack, lean, position, 0.0, drift, state.thickness, footprint, skinTex, noiseSampler, nearDepth) * coherent;
				[branch] if (crack.w * CrackReach < (run + abs(lean)) * min(state.thickness, MaxWallDepth))
				{
					float4 crackBelow = NearestCrack(crackTex.SampleGrad(wrapSampler, plateUv + ToTile(drift * reach / TileSize, plate.turn), plateDx, plateDy), plate, drift * reach, isLongBelow);
					farWall = CrackWall(crackBelow, lean, position, reach, drift, state.thickness, footprint, skinTex, noiseSampler, farDepth) * Coherence(crackBelow, CrackReach);
					farWall *= saturate(length(crackBelow.xy) * CrackReach * 90.0 - 0.6);
					farWall *= saturate(abs(farDepth - nearDepth) * 60.0 + (nearWall <= 0.0 ? 1.0 : 0.0));
				}

				const float3 wallColor = float3(0.90, 0.955, 0.99);
				[branch] if (nearWall > 0.0)
					Over(surface.interior, wallColor - nearDepth * float3(0.80, 0.30, 0.23), nearWall * interiorFade);

				const float2 sink = ToTile(drift / TileSize, plate.turn);
				const float4 under = saturate((state.thickness - GasDepth) * 60.0 + 0.5) * interiorFade;
				float4 gas;
				const float gasLod = log2(max(max(length(uvDx), length(uvDy)) * 0.62 * GasTexels, 1.0));
				gas.x = bubbleTex.SampleGrad(noiseSampler, plateUv + sink * GasDepth.x, plateFineDx, plateFineDy).x;
				gas.y = bubbleTex.SampleLevel(noiseSampler, plateUv + sink * GasDepth.y, gasLod).y;
				gas.z = bubbleTex.SampleLevel(noiseSampler, plateUv + sink * GasDepth.z, gasLod).z;
				gas.w = bubbleTex.SampleLevel(noiseSampler, plateUv + sink * GasDepth.w, gasLod).w;
				// Close up a texel is wider than a pixel, and without the cut a bubble's edge is a blur
				gas *= saturate(gas * 5.0 - 0.5 + saturate(footprint * 250.0 - 0.5) * 1.5);
				gas *= under * lerp(0.16, 1.0, saturate(smoothstep(0.44, 0.60, broad.z * 0.7 + plate.offset.x * 0.3) + 0.45 * state.marsh));  // gas rises in places, over mud everywhere
				Over(surface.interior, float3(0.86, 0.96, 1.00), gas.x);
				Over(surface.interior, float3(0.81, 0.92, 0.96), gas.y);
				Over(surface.interior, float3(0.75, 0.88, 0.93), gas.z);
				Over(surface.interior, float3(0.69, 0.84, 0.90), gas.w);
				[branch] if (farWall > 0.0)
					Over(surface.interior, wallColor - farDepth * float3(0.80, 0.30, 0.23), farWall * interiorFade);
			}
		}
		return surface;
	}

	// behind: the refracted scene under the sheet, already lit. behindPath: metres of water the view crosses to reach it.
	float3 Shade(Surface surface, float3 view, float3 sunDirection, float3 sunColor, float3 skyColor, float3 reflection, float3 behind, float behindPath)
	{
		float sunCos = saturate(dot(surface.normal, sunDirection));
		const float3 sunMirrored = sunColor;
		sunColor *= ICE_SCATTER;
		skyColor *= ICE_SCATTER;
		float3 direct = sunColor * sunCos;
		float3 light = direct + skyColor;

		// The bed arrives lit as if nothing lay over it: its light came down through the sheet and the same water first
		float3 seen = exp(-surface.absorption * behindPath);
		float3 water = behind * SheetTransmission * seen * exp(-surface.absorption * behindPath * max(-view.z, 0.15)) + ICE_WORKING_COLOR(surface.inscatter) * (1.0 - seen) * light;
		float forward = saturate(dot(view, sunDirection));
		float3 insideLight = skyColor * 0.80 + sunColor * (0.16 + 0.45 * sunCos + 0.30 * forward * forward);
		water = lerp(dot(water, float3(0.2126, 0.7152, 0.0722)), water, 0.82);
		float3 inside = water * surface.interior.transmittance + surface.interior.color * insideLight * 0.50;

		float3 pale = light * float3(0.66, 0.76, 0.82);
		inside = lerp(inside, pale, surface.veil);
		float3 halfVector = normalize(sunDirection - view);
		float alpha2 = surface.roughness * surface.roughness;
		alpha2 *= alpha2;
		float nh = saturate(dot(surface.normal, halfVector));
		float denominator = nh * nh * (alpha2 - 1.0) + 1.0;
		float lobe = alpha2 / (4.0 * 3.14159265 * denominator * denominator) * Schlick(saturate(-dot(view, halfVector)));
		float3 clear = lerp(inside, reflection, surface.fresnel) + sunMirrored * 3.14159265 * min(lobe, 60.0) * saturate(sunDirection.z * 8.0);

		float3 whiteIce = lerp(light * float3(0.62, 0.73, 0.80), reflection, surface.fresnel * 0.6);
		float3 ice = lerp(clear, whiteIce, surface.whiteIce * 0.90);
		ice = lerp(ice, light * float3(0.80, 0.88, 0.93), surface.seam);

		float snowCos = saturate(sunDirection.z + surface.snowShade * 2.6) * 0.85;
		float3 hollow = lerp(skyColor, dot(skyColor, 0.3333) * 1.15, 0.28) * surface.snowOpen + sunColor * sunDirection.z * 0.10;
		float3 snow = (sunColor * snowCos + hollow) * surface.snowColor * SnowTint;
		float3 poolBody = light * ICE_WORKING_COLOR(lerp(float3(0.006, 0.030, 0.042), float3(0.035, 0.105, 0.130), surface.whiteIce));
		ice = lerp(ice, lerp(poolBody, reflection, surface.fresnel), surface.pool);
		float3 closed = lerp(ice, snow, surface.snow);
		float3 open = lerp(lerp(water, light * float3(0.16, 0.21, 0.24), surface.slush * 0.30), reflection, surface.fresnel * (1.0 - surface.slush * 0.5));
		open *= surface.sunlit;
		float3 side = (sunColor * surface.sideSun * 0.7 + lerp(skyColor, dot(skyColor, 0.3333), 0.45)) * lerp(float3(0.66, 0.77, 0.83), float3(0.13, 0.28, 0.32), smoothstep(0.0, 1.0, surface.sideDrop));
		return lerp(lerp(open, closed, surface.cover), side, surface.floeSide);
	}
}

#endif
