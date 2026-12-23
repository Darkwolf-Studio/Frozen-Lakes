// The game's own point lights on a surface drawn after its Lighting pass set them, falling off as there: (1 - (d / r)^2) in gamma.
// The game hands an unskinned shape its lights in the shape's own space, each radius over the shape's scale. The normal stays the world's:
// the lake's pieces and the land are never turned.
float3 PointLights(float3 modelPosition, float3 normal, float4 shadowMask)
{
    float3 points = 0.0;
    const uint lights = min(7u, uint(NumLightNumShadowLight.x));
    const uint shadowLights = min(4u, uint(NumLightNumShadowLight.y));
    [loop] for (uint light = 0; light < lights; ++light)
    {
        const float3 toLight = PointLightPosition[light].xyz - modelPosition;
        const float reach = saturate(length(toLight) / PointLightPosition[light].w);
        const float shadow = light < shadowLights ? shadowMask[uint(ShadowLightMaskSelect[light])] : 1.0;
        points += ToLinear(PointLightColor[light].rgb * (1.0 - reach * reach)) * saturate(dot(normal, normalize(toLight))) * shadow;
    }
    return points;
}
