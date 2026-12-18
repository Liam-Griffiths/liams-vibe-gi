#version 430 core
out vec4 FragColor;

in vec2 TexCoords;

uniform sampler2D gPosition;
uniform sampler2D gNormal;  
uniform sampler2D gAlbedo;
uniform sampler2D colorTexture; // Current frame color for reflection sampling
uniform sampler2D gMetallic;
uniform mat4 projection;

// Canonical octahedral normal decode - must match octEncode() in gbuffer.frag and octDecode()
// in final_composite.frag. The old hemisphere sqrt reconstruction here disagreed with the
// encoder's fold/remap, so reflections traced against wrong normals.
vec3 octDecode(vec2 f) {
    f = f * 2.0 - 1.0;
    vec3 n = vec3(f.x, f.y, 1.0 - abs(f.x) - abs(f.y));
    float t = max(-n.z, 0.0);
    n.x += (n.x >= 0.0) ? -t : t;
    n.y += (n.y >= 0.0) ? -t : t;
    return normalize(n);
}

// Project the segment once. Reciprocal view depth is linear along the screen
// segment, whereas the G-buffer stores signed, unprojected view-space Z.
bool trace(vec3 origin, vec3 direction, out vec2 hitUV) {
    float distanceLimit = 50.0;
    if (direction.z > 0.0)
        distanceLimit = min(distanceLimit, (-0.1 - origin.z) / direction.z);
    if (distanceLimit <= 0.0) return false;

    vec4 a = projection * vec4(origin, 1.0);
    vec4 b = projection * vec4(origin + direction * distanceLimit, 1.0);
    vec3 start = vec3(0.5 * a.xy / a.w + 0.5, 1.0 / a.w);
    vec3 delta = vec3(0.5 * b.xy / b.w + 0.5, 1.0 / b.w) - start;
    vec2 edge = step(vec2(0.0), delta.xy);
    vec2 limit = abs(edge - start.xy) / max(abs(delta.xy), vec2(1e-6));
    delta *= min(1.0, min(limit.x, limit.y));

    ivec2 size = textureSize(gPosition, 0);
    float pixels = length(delta.xy * vec2(size));
    if (pixels < 2.0) return false;
    int count = int(clamp(ceil(pixels / 2.0), 2.0, 64.0));
    float low = 0.0;
    for (int i = 1; i <= count; ++i) {
        float high = float(i) / float(count);
        vec3 point = start + delta * high;
        float depth = -texelFetch(gPosition, clamp(ivec2(point.xy * size), ivec2(0), size - 1), 0).z;
        if (depth > 0.0 && 1.0 / point.z > depth) {
            // Bisect the first crossing, rejecting jumps over foreground silhouettes.
            for (int j = 0; j < 6; ++j) {
                float mid = (low + high) * 0.5;
                vec3 q = start + delta * mid;
                float z = -texelFetch(gPosition, clamp(ivec2(q.xy * size), ivec2(0), size - 1), 0).z;
                if (z > 0.0 && 1.0 / q.z > z) {
                    high = mid;
                    depth = z;
                } else low = mid;
            }
            point = start + delta * high;
            hitUV = point.xy;
            return high * pixels > 1.5 && 1.0 / point.z - depth < max(0.04, depth * 0.015);
        }
        low = high;
    }
    return false;
}

void main() {
    FragColor = vec4(0.0);
    vec4 material = texture(gAlbedo, TexCoords);
    float gloss = 1.0 - smoothstep(0.05, 0.48, material.a);
    if (gloss <= 0.0) return;
    vec3 pos = texture(gPosition, TexCoords).xyz;
    if (pos.z >= -0.1) return;
    vec3 n = octDecode(texture(gNormal, TexCoords).rg);
    vec3 incident = normalize(pos);
    if (dot(n, incident) > 0.0) n = -n;
    vec2 uv;
    if (!trace(pos + n * max(0.01, -pos.z * 0.002), reflect(incident, n), uv)) return;

    vec2 border = min(uv, 1.0 - uv);
    float fade = gloss * smoothstep(0.0, 0.055, min(border.x, border.y));
    float metal = texture(gMetallic, TexCoords).r;
    vec3 f0 = mix(vec3(0.04), material.rgb, metal);
    vec3 fresnel = mix(f0, vec3(1.0), pow(clamp(1.0 + dot(n, incident), 0.0, 1.0), 5.0));
    // Composite is already display encoded. Blend in linear light, then
    // premultiply by confidence for the existing GL_ONE blend pass.
    vec3 base = pow(texture(colorTexture, TexCoords).rgb, vec3(2.2));
    vec3 reflected = pow(texture(colorTexture, uv).rgb, vec3(2.2));
    vec3 result = base * (1.0 - fresnel) + reflected * fresnel;
    FragColor = vec4(pow(result, vec3(1.0 / 2.2)) * fade, fade);
}
