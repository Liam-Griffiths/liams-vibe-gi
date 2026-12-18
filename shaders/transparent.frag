#version 430 core
uniform bool directionalSun;
// Screen-space refraction for glass / alpha-blended materials. Samples the already-rendered
// opaque scene (backgroundTex) behind the fragment, offset along the refracted view ray, and
// tints/blurs it by the material. Output is opaque (alpha 1) - the "see-through" is faked by
// reading the background, so hardware depth sorts glass against glass correctly.
out vec4 FragColor;

in vec3 ViewPos;
in vec3 ViewNormal;

uniform sampler2D backgroundTex; // opaque scene color (frozen copy)
uniform sampler2D gPosition;     // opaque view-space positions, for occlusion test
uniform vec2 invResolution;

uniform mat4 view;
uniform mat4 projection;
uniform vec3 lightPos;           // world space
uniform vec3 lightColor;

// Material
uniform vec3 baseColor;
uniform float roughness;
uniform float transmission;
uniform float opacity;
uniform float ior;
uniform float refractScale;      // GUI: strength of the background distortion

void main()
{
    vec2 uv = gl_FragCoord.xy * invResolution;

    // Occlusion against opaque geometry: gPosition stores opaque view-space position (z<0).
    // If this fragment is farther than the opaque surface in front of it, it's hidden.
    // sceneZ ~ 0 means background/sky (no geometry) - never occlude there.
    float sceneZ = texture(gPosition, uv).z;
    if (sceneZ < 0.0 && ViewPos.z < sceneZ - 0.01) discard;

    vec3 I = normalize(ViewPos);              // camera->fragment (view space, eye at origin)
    vec3 N = normalize(ViewNormal);
    if (dot(N, I) > 0.0) N = -N;              // face the normal against the incident ray

    // --- Refraction offset: bend the view ray and sample the opaque scene behind ---
    float eta = 1.0 / max(ior, 1.0001);
    vec3 R = refract(I, N, eta);
    // Project a point along the transmitted ray. With IOR 1 the projected
    // incident ray stays exactly at uv, including at the edges of the screen.
    vec4 clip = projection * vec4(ViewPos + R * refractScale, 1.0);
    vec2 target = clamp(clip.xy / clip.w * 0.5 + 0.5, invResolution, 1.0 - invResolution);
    float targetZ = texture(gPosition, target).z;
    if (targetZ < 0.0 && targetZ > ViewPos.z) target = uv;

    vec3 bg = texture(backgroundTex, target).rgb;
    if (roughness > 0.06) {
        vec2 radius = roughness * roughness * 10.0 * invResolution;
        bg = (bg * 2.0 + texture(backgroundTex, target + radius.xy).rgb
                       + texture(backgroundTex, target - radius.xy).rgb
                       + texture(backgroundTex, target + vec2(radius.x, -radius.y)).rgb
                       + texture(backgroundTex, target - vec2(radius.x, -radius.y)).rgb) / 6.0;
    }

    vec3 L = directionalSun ? normalize(mat3(view) * lightPos) : normalize((view * vec4(lightPos, 1.0)).xyz - ViewPos);
    vec3 key = lightColor / (1.0 + lightColor);
    float seeThrough = clamp(max(transmission, 1.0 - opacity), 0.0, 1.0);
    vec3 surface = baseColor * (0.15 + max(dot(N, L), 0.0) * key);
    vec3 col = mix(surface, pow(bg, vec3(2.2)) * baseColor, seeThrough);

    float f0 = (1.0 - eta) / (1.0 + eta);
    float fresnel = mix(f0 * f0, 1.0, pow(clamp(1.0 + dot(N, I), 0.0, 1.0), 5.0));
    vec3 reflected = transpose(mat3(view)) * reflect(I, N);
    vec3 sky = mix(vec3(0.09), vec3(0.64, 0.78, 1.0), reflected.y * 0.5 + 0.5);
    float spec = pow(max(dot(N, normalize(L - I)), 0.0), mix(256.0, 8.0, roughness));
    col = mix(col, sky, fresnel) + spec * key * (1.0 - roughness);
    FragColor = vec4(pow(max(col, vec3(0.0)), vec3(1.0 / 2.2)), 1.0);
}
