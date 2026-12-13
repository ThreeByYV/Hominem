#type vertex
#version 460 core

void main()
{
    const vec2 pos[3] = vec2[3](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));
    gl_Position = vec4(pos[gl_VertexID], 0.0, 1.0);
}

#type fragment
#version 460 core

// finalColor = sceneColor * T + scattered. The blend state (BlendMode::Transmittance) does the
// multiply-add against the scene already in the target: dst * src.a + src.rgb

layout(location = 0) out vec4 FragColor;

layout(binding = 0) uniform sampler2D u_Fog; // Slot::Color0, fog.color: rgb = radiance, a = transmittance

void main()
{
    FragColor = texelFetch(u_Fog, ivec2(gl_FragCoord.xy), 0);
}
