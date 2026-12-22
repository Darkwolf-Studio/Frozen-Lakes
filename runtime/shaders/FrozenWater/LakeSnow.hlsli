// Use the same filtered drift field on both sides of the waterline.
float2 LakeSnowRelief(float2 world, float2 dx, float2 dy)
{
    float4 drift = FrozenWaterDrift.SampleGrad(FrozenWaterSampler, world / 416.0, dx / 416.0, dy / 416.0);
    const float2x2 turn = float2x2(0.8, -0.6, 0.6, 0.8) / 158.0;
    float4 pack = FrozenWaterDrift.SampleGrad(FrozenWaterSampler, mul(turn, world), mul(turn, dx), mul(turn, dy));
    float flecks = 0.64 * drift.w + 0.36 * pack.w;
    float slope = dot((drift.xy - 0.5) + (pack.xy - 0.5) * 0.48, FrameSunDirection.xy);
    return float2(flecks, 1.0 + slope * 0.18 + (flecks - 0.5) * 0.14);
}

// One diffuse response for settled snow, independent of the surface below it.
// The ground texture is sampled in world space in both passes. Use its grain,
// not its baked blue light, so the weather supplies the colour only once.
float3 LakeSnowGamma(float3 ground, float grain, float3 sky, float3 sun, float sunCos, float shadow, float3 points)
{
    float detail = 1.0;
    if (FrozenWaterGroundSnowKind != 0)
        detail += 0.65 * (dot(ground, float3(0.2126, 0.7152, 0.0722)) - 0.72);
    const float3 base = float3(0.366, 0.414, 0.480) * detail * grain;
    // Diffuse light scattered off nearby snow still reaches shaded banks.
    const float3 diffuse = sky + sun * sunCos * lerp(0.16, 1.0, shadow) + points;
    float3 snow = ToGamma(base * diffuse);
    if (!(FrameInputs & InputEnb))
    {
        // Lift shaded daylight snow clear of blue ice. Leave deep night tones alone
        // and roll off bright sun before vanilla bloom, preserving the hue.
        const float peak = max(snow.r, max(snow.g, snow.b));
        const float lift = 1.0 + 0.48 * smoothstep(0.12, 0.39, peak);
        const float x = lift * peak / 0.95;
        snow *= lift * rsqrt(sqrt(1.0 + x * x * x * x));
    }
    return snow;
}
