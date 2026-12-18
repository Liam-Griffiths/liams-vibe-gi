#version 430 core
layout(location=0) in vec3 position;
layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv;
uniform mat4 model;
uniform vec3 origin;
uniform float extent;
uniform vec2 tiling;
out vec3 vertexNormal;
out vec2 vertexUV;

void main() {
    vec3 world = (model * vec4(position, 1)).xyz;
    gl_Position = vec4((world - origin) / extent, 1);
    vertexNormal = transpose(inverse(mat3(model))) * normal;
    vertexUV = uv * tiling;
}
