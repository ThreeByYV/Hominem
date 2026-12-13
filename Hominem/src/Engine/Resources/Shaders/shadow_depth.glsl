#type vertex
#version 460 core

// Scene geometry seen through u_DepthViewProj (the sun for the shadow map). Only depth is written, so no outputs
// u_DepthViewProj is a plain uniform because the scene UBO is uploaded later, in the scene pass
uniform mat4 u_DepthViewProj;

#ifdef SKINNED
    // Written by the skinning compute pass, which runs before this one
    layout(std430, binding = 4) readonly buffer SkinnedPositions { vec4 u_SkinnedPos[]; };
    uniform mat4 u_Model;
#else
    layout(std430, binding = 5) readonly buffer ModelMatrices { mat4 b_Models[]; };
    uniform int u_BaseModelIndex;

    layout(location = 0) in vec3 a_Position;
#endif

void main()
{
#ifdef SKINNED
    vec4 worldPos = u_Model * u_SkinnedPos[gl_VertexID];
#else
    vec4 worldPos = b_Models[uint(u_BaseModelIndex) + uint(gl_DrawID)] * vec4(a_Position, 1.0);
#endif
    gl_Position = u_DepthViewProj * worldPos;
}


#type fragment
#version 460 core

void main() {}
