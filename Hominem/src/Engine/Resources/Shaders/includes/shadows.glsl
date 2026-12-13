// Sun shadow lookup. Needs includes/scene_ubo.glsl first. Shared with the fog pass later
// Binding must match ClusteredRenderer::kShadowMapSlot
layout(binding = 10) uniform sampler2D u_ShadowMap;

// 1 = lit, 0 = shadowed. geomNormal is the interpolated vertex normal, not the normal-mapped
// one: the offset pushes the lookup off the surface it sits on, which fights shadow acne
// without the Peter Panning a large depth bias causes
float ShadowVisibility(vec3 worldPos, vec3 geomNormal)
{
    if (u_ShadowParams.x < 0.5)
        return 1.0;

    // Bias grows as the surface turns away from the light: at a grazing angle one shadow-map
    // texel spans a long stretch of surface, and a fixed bias leaves acne there
    float NdotL = clamp(dot(geomNormal, -normalize(u_LightDirection.xyz)), 0.0, 1.0);
    float slope = 1.0 - NdotL;

    vec3 offsetPos = worldPos + geomNormal * u_ShadowParams.z * max(slope, 0.2);
    vec4 lightClip = u_LightViewProj * vec4(offsetPos, 1.0);
    vec3 ndc       = lightClip.xyz / lightClip.w * 0.5 + 0.5;

    // Outside the light's box nothing was rendered, so treat it as lit
    if (any(lessThan(ndc, vec3(0.0))) || any(greaterThan(ndc, vec3(1.0))))
        return 1.0;

    float current = ndc.z - u_ShadowParams.y * (1.0 + 3.0 * slope);
    float texel   = u_ShadowParams.w;

    // 3x3 PCF. The map is NEAREST filtered, so each tap is a hard compare
    float lit = 0.0;
    for (int y = -1; y <= 1; y++)
        for (int x = -1; x <= 1; x++)
        {
            float closest = texture(u_ShadowMap, ndc.xy + vec2(x, y) * texel).r;
            lit += current > closest ? 0.0 : 1.0;
        }
    return lit / 9.0;
}

// One hard tap, no normal offset: for points inside a medium, which have no surface to push
// off of. The fog pass calls this many times per pixel, so PCF would cost too much
float ShadowVisibility(vec3 p)
{
    if (u_ShadowParams.x < 0.5)
        return 1.0;

    vec4 ls  = u_LightViewProj * vec4(p, 1.0);
    vec3 ndc = ls.xyz / ls.w * 0.5 + 0.5;
    if (any(lessThan(ndc, vec3(0.0))) || any(greaterThan(ndc, vec3(1.0))))
        return 1.0;

    float closest = texture(u_ShadowMap, ndc.xy).r;
    return (ndc.z - u_ShadowParams.y > closest) ? 0.0 : 1.0;
}
