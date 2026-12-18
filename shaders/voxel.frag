#version 430 core
uniform bool directionalSun;
layout(r32ui, binding=0) uniform uimage3D field;
layout(binding=0) uniform sampler2D colorMap;
layout(binding=1) uniform sampler2D metalMap;
layout(binding=2) uniform sampler2D glowMap;
layout(binding=3) uniform sampler2DShadow shadowMap;
in vec3 volumePosition;
in vec3 surfaceNormal;
in vec2 texCoord;
uniform int maps;
uniform float alphaCutoff;
uniform mat4 lightSpace;
uniform vec3 origin, lightPos, lightColor, albedo, emission;
uniform float extent, lightRadius, metallic;

void main() {
    ivec3 cell = ivec3(volumePosition * vec3(imageSize(field)));
    vec3 world = origin + extent * volumePosition;
    vec3 n = normalize(surfaceNormal);
    vec3 toLight = directionalSun ? lightPos : lightPos - world;
    float dist = max(length(toLight), 1e-4);
    float cosine = max(dot(n, toLight / dist), 0.0);
    vec4 clip = lightSpace * vec4(world, 1);
    vec3 shadowUV = clip.xyz / clip.w * 0.5 + 0.5;
    shadowUV.z -= 0.0008;
    float visibility = texture(shadowMap, shadowUV);
    float r = directionalSun ? 0.0 : dist / max(lightRadius, 0.01);
    float falloff = (1.0 - smoothstep(2.1, 3.0, r)) / (1.0 + 0.25 * r * r);
    vec3 base = albedo;
    float metal = metallic;
    vec3 glow = emission;
    if ((maps & 1) != 0) {
        vec4 texel = texture(colorMap, texCoord);
        if (texel.a < alphaCutoff) discard;
        base *= texel.rgb;
    }
    if ((maps & 2) != 0) metal *= texture(metalMap, texCoord).r;
    if ((maps & 4) != 0) glow *= texture(glowMap, texCoord).rgb;
    vec3 outgoing = glow + lightColor * base * (1.0 - metal) * cosine * visibility * falloff / 3.141593;

    // Zero means vacuum. A shared logarithmic scale in the high byte lets
    // concurrent fragments select a bright sample deterministically, even for HDR.
    float peak = max(max(outgoing.r, outgoing.g), outgoing.b);
    float exponent = clamp(ceil(log2(max(peak, 1e-6)) * 8.0) + 161.0, 1.0, 255.0);
    float scale = exp2((exponent - 161.0) / 8.0);
    uint value = packUnorm4x8(vec4(outgoing / scale, exponent / 255.0));
    imageAtomicMax(field, cell, value);
}
