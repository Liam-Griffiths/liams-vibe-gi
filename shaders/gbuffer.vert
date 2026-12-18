#version 430 core
layout (location = 0) in vec3 aPos;
layout (location = 1) in vec3 aNormal;
layout (location = 2) in vec2 aTexCoords;
layout (location = 3) in vec3 aTangent;
layout (location = 4) in vec3 aBitangent;

out vec3 FragPos;
out vec3 Normal;
out vec3 ViewPos;
out vec3 ViewNormal;
out vec2 TexCoords;
out vec3 ViewTangent;
out vec3 ViewBitangent;
out vec4 PreviousClip;
out vec4 CurrentClip;

uniform mat4 model;
uniform mat4 view;
uniform mat4 projection;
uniform mat4 previousView;
uniform mat4 previousProjection;

void main()
{
    FragPos = vec3(model * vec4(aPos, 1.0));
    Normal = mat3(transpose(inverse(model))) * aNormal;
    
    // Compute view-space positions
    vec4 viewPos = view * vec4(FragPos, 1.0);
    ViewPos = viewPos.xyz;
    ViewNormal = mat3(transpose(inverse(view * model))) * aNormal;
    
    // Pass texture coordinates and compute view-space tangent vectors
    TexCoords = aTexCoords;
    ViewTangent = mat3(transpose(inverse(view * model))) * aTangent;
    ViewBitangent = mat3(transpose(inverse(view * model))) * aBitangent;
    
    // Divide after interpolation so long triangles and near-plane crossings
    // reproject the actual fragment instead of interpolating vertex velocities.
    CurrentClip = projection * viewPos;
    PreviousClip = previousProjection * previousView * vec4(FragPos, 1.0);
    gl_Position = CurrentClip;
}
