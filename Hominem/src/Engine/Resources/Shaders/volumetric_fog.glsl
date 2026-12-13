#type vertex
#version 460 core

void main()
{
    const vec2 pos[3] = vec2[3](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));
    gl_Position = vec4(pos[gl_VertexID], 0.0, 1.0);
}

#type fragment
#version 460 core

// God rays: a thin uniform medium lit by the sun through the shadow map. Per pixel, march the
// camera ray to the scene depth; steps the sun reaches add light, shadowed steps don't, and
// that on/off pattern is the shafts. Output is (radiance, transmittance) for volumetric_composite

#include "includes/scene_ubo.glsl"
#include "includes/shadows.glsl"

layout(location = 0) out vec4 FragFog;

layout(binding = 5) uniform sampler2D s_DepthBuffer; // Slot::Depth, hdr.depth

uniform mat4  u_InvViewProj;   // jittered, to match the depth it unprojects
uniform vec4  u_ViewRect;      // xy = viewport origin, zw = size, in pixels
uniform float u_SigmaA;        // absorption: how much light gets eaten
uniform float u_SigmaS;        // scattering: how likely light is to scatter at all
uniform float u_G;
uniform float u_Intensity;
uniform float u_MaxDistance;
uniform int   u_Steps;
uniform int   u_FrameIndex;

const float PI = 3.14159265359;

// Share of the scattered light that heads toward the camera. cosTheta = 1 looks straight at the light
float HenyeyGreenstein(float cosTheta, float g)
{
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * PI * pow(1.0 + g2 - 2.0 * g * cosTheta, 1.5));
}

// Per-pixel offset in [0, 1), changing every frame so TAA averages the banding away
float InterleavedGradientNoise(vec2 pixel, int frame)
{
    pixel += 5.588238 * float(frame & 63);
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

void main()
{
    // 1. Set up the ray: camera to the surface this pixel sees, capped so it can't run forever
    vec2  uv        = gl_FragCoord.xy / vec2(textureSize(s_DepthBuffer, 0));
    float z         = texture(s_DepthBuffer, uv).r;
    vec2  ndc       = (gl_FragCoord.xy - u_ViewRect.xy) / u_ViewRect.zw * 2.0 - 1.0;
    vec4  world     = u_InvViewProj * vec4(ndc, z * 2.0 - 1.0, 1.0);
    vec3  frag_pos  = world.xyz / world.w;

    vec3  ray_origin   = u_CameraWorldPos.xyz;
    vec3  ray_dir      = normalize(frag_pos - ray_origin);
    float ray_distance = min(length(frag_pos - ray_origin), u_MaxDistance);

    // The medium: uniform, so the same everywhere along the ray
    float sigma_s = u_SigmaS;
    float sigma_t = u_SigmaA + u_SigmaS;  // absorption + out-scattering, lumped by Beer-Lambert

    // The sun: parallel rays, so the phase is the same at every step
    vec3  light_dir   = normalize(u_LightDirection.xyz);  // direction the light travels
    vec3  light_color = u_LightColor.xyz * u_DiffuseIntensity;
    float phase       = HenyeyGreenstein(dot(light_dir, -ray_dir), u_G);

    // 2. March and sum: the Riemann sum of the integral along the camera ray
    float dx     = ray_distance / float(u_Steps);
    float jitter = InterleavedGradientNoise(gl_FragCoord.xy, u_FrameIndex);

    vec3  scattered = vec3(0.0);
    float T         = 1.0;
    float step_T    = exp(-sigma_t * dx);  // one step of Beer-Lambert, the same every step

    for (int i = 0; i < u_Steps; i++)
    {
        vec3  p  = ray_origin + ray_dir * (float(i) + jitter) * dx;  // sample point on the camera ray
        float V  = ShadowVisibility(p);                               // shadow map: lit (1) or shadowed (0)
        vec3  Li = light_color * V;                                   // light ARRIVING at p
        scattered += T * Li * sigma_s * phase * dx;                   // in-scattering: ADD toward the camera
        T         *= step_T;                                          // absorption + out-scattering: DIM T
    }

    // The sun skips the notes' exp(-sigma_t * d_light): in a medium that fills the world its
    // path has no end, so that term would be 0

    FragFog = vec4(scattered * u_Intensity, T);  // 4. composite later: sceneColor * T + scattered
}
