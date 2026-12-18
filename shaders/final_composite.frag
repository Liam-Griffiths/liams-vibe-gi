#version 430 core
uniform bool directionalSun;
uniform float haze, hazePhase;
out vec4 FragColor;

in vec2 TexCoords;

uniform sampler2D gPosition;
uniform sampler2D gNormal;
uniform sampler2D gAlbedo;
uniform sampler2D gEmission; // New: emission texture for emissive materials
uniform sampler2D gMetallic; // Metallic channel (R8) for PBR F0
uniform sampler2DShadow shadowMap;
layout(binding=4) uniform sampler3D irradiance;
uniform vec3 giOrigin;
uniform float giExtent, giStrength;
uniform bool indirectOnly;
uniform sampler2D ssaoTexture; // New: SSAO texture

// Lighting uniforms
uniform vec3 lightPos;
uniform vec3 lightColor;
uniform vec3 viewPos;
uniform mat4 lightSpaceMatrix;
uniform mat4 view;
uniform mat4 invView; // Precomputed inverse view from CPU
uniform mat4 invProjection; // For reconstructing world view-rays (skybox)
uniform float lightRadius; // New: light size parameter
uniform bool enableSkybox;  // Procedural sky for background pixels

// Shadow quality controls (driven by the GUI)
uniform float shadowBias;          // Slope-scaled depth bias; raise to kill acne/streaks
uniform float shadowSoftnessScale; // PCF radius multiplier; raise to soften jagged edges

uniform float ambientStrength;
uniform float ssaoStrength; // New: SSAO strength

// Canonical octahedral normal decode - exact inverse of octEncode() in gbuffer.frag. This is
// the single shared decode every consumer must use; ssr.frag previously rolled its own
// (hemisphere sqrt) decode that disagreed with this fold/remap and read wrong normals.
vec3 octDecode(vec2 f) {
    f = f * 2.0 - 1.0;
    vec3 n = vec3(f.x, f.y, 1.0 - abs(f.x) - abs(f.y));
    float t = max(-n.z, 0.0);
    n.x += (n.x >= 0.0) ? -t : t;
    n.y += (n.y >= 0.0) ? -t : t;
    return normalize(n);
}

const float PI = 3.14159265359;

// --- Cook-Torrance GGX BRDF terms ---
// GGX/Trowbridge-Reitz normal distribution: concentrates highlights as roughness drops.
float DistributionGGX(vec3 N, vec3 H, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / max(PI * d * d, 1e-6);
}

// Smith geometry (Schlick-GGX) with the direct-lighting k remapping.
float GeometrySchlickGGX(float NdotX, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return NdotX / (NdotX * (1.0 - k) + k);
}
float GeometrySmith(vec3 N, vec3 V, vec3 L, float roughness) {
    return GeometrySchlickGGX(max(dot(N, V), 0.0), roughness)
         * GeometrySchlickGGX(max(dot(N, L), 0.0), roughness);
}

// Schlick Fresnel: reflectance grows toward grazing angles, tinted by F0.
vec3 FresnelSchlick(float cosTheta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

// Enhanced shadow calculation with distance-based softness and Poisson disk sampling
float ShadowCalculation(vec4 fragPosLightSpace, vec3 normal, vec3 lightDir, float lightDistance)
{
    vec3 projCoords = fragPosLightSpace.xyz / fragPosLightSpace.w;
    projCoords = projCoords * 0.5 + 0.5;
    
    // Follow the receiver plane across the filter, especially on walls
    // nearly parallel to the shadow rays. Bound derivatives at silhouettes.
    vec3 dx = dFdx(projCoords);
    vec3 dy = dFdy(projCoords);
    float det = dx.x * dy.y - dx.y * dy.x;
    vec2 slope = vec2(dx.z * dy.y - dy.z * dx.y, dx.x * dy.z - dy.x * dx.z);
    slope = abs(det) > 1e-12 ? clamp(slope / det, -12.0, 12.0) : vec2(0.0);
    if (any(lessThan(projCoords, vec3(0.0))) || any(greaterThan(projCoords, vec3(1.0))))
        return 0.0;

    // Hardware PCF filters four depth comparisons per lookup. A separable
    // tent kernel avoids rotating the pattern independently for each pixel.
    float bias = shadowBias * max(1.0 - dot(normal, lightDir), 0.2);
    float radius = clamp(lightDistance / lightRadius * 0.6, 1.5, 6.0) * shadowSoftnessScale;
    vec2 stride = radius / vec2(textureSize(shadowMap, 0));
    bias += dot(abs(slope), 0.65 / vec2(textureSize(shadowMap, 0)));
    float visibility = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            float w = float((2 - abs(x)) * (2 - abs(y)));
            vec2 uv = projCoords.xy + vec2(x, y) * stride;
            visibility += w * texture(shadowMap, vec3(uv, projCoords.z + dot(slope, uv - projCoords.xy) - bias));
        }
    }
    float shadow = 1.0 - visibility / 16.0;

    // Smooth transition at shadow map edges
    vec2 fadeDistance = smoothstep(0.0, 0.05, projCoords.xy) * (1.0 - smoothstep(0.95, 1.0, projCoords.xy));
    shadow *= fadeDistance.x * fadeDistance.y;
        
    return shadow;
}

// Single scattering between the eye and the first opaque surface. Orthographic
// projection lets us walk the shadow map with one constant step per view ray.
vec3 sunlightInAir(vec3 surface, float distanceToEye) {
    vec3 eye = (lightSpaceMatrix * vec4(viewPos, 1.0)).xyz * 0.5 + 0.5;
    vec3 delta = surface * 0.5 + 0.5 - eye;
    const int steps = 32;
    vec3 stepUV = delta / float(steps);
    // Interleave eight substeps with TAA. Keep the pattern stationary without history.
    float jitter = fract(52.982 * fract(dot(gl_FragCoord.xy, vec2(.06711056, .00583715))));
    vec3 uv = eye + stepUV * fract(jitter + hazePhase * (5.0 / 8.0));
    float lit = 0.0;
    for (int i = 0; i < steps; ++i, uv += stepUV) {
        if (all(greaterThanEqual(uv, vec3(0))) && all(lessThanEqual(uv, vec3(1))))
            lit += textureLod(shadowMap, uv, 0.0);
    }
    return lightColor * (lit / float(steps)) * (1.0 - exp(-haze * distanceToEye));
}

// Soft area light attenuation - much more artistic and realistic
float calculateSoftAttenuation(float distance, float radius) {
    // Smooth falloff that starts gentle and becomes more pronounced
    float normalizedDist = distance / radius;
    
    // Windowing function that's very soft near the light
    float falloff = 1.0 / (1.0 + normalizedDist * normalizedDist * 0.25);
    
    // Add smooth cutoff at reasonable distance (3x radius)
    float maxRange = radius * 3.0;
    float rangeFactor = 1.0 - smoothstep(maxRange * 0.7, maxRange, distance);
    
    return falloff * rangeFactor;
}

// Three signed-axis lookups reconstruct the diffuse response. Offset the
// sample toward free space to keep a surface from gathering through its wall.
vec3 worldGI(vec3 world, vec3 n) {
    float count = float(textureSize(irradiance, 0).y);
    vec3 p = (world - giOrigin) * (count / giExtent) + 0.65 * n;
    vec3 uv = clamp(p, vec3(0.5), vec3(count - 0.5)) / count;
    vec4 total = vec4(0);
    for (int axis = 0; axis < 3; ++axis) {
        float face = float(2 * axis + int(n[axis] < 0.0));
        total += n[axis] * n[axis] * texture(irradiance, vec3((uv.x + face) / 6.0, uv.yz));
    }
    return total.rgb / max(total.a, 0.05);
}

// Procedural sky: horizon-to-zenith gradient with a sun glow, tinted by the light hue so
// it tracks the Day/Evening light presets. dir is the world-space view direction.
vec3 proceduralSky(vec3 dir) {
    // Light hue only (strip the large intensity multiplier baked into lightColor).
    float lmax = max(max(lightColor.r, lightColor.g), max(lightColor.b, 1.0));
    vec3 tint = lightColor / lmax;

    float h = clamp(dir.y, -1.0, 1.0);
    vec3 zenith  = vec3(0.18, 0.34, 0.66);
    vec3 horizon = vec3(0.72, 0.80, 0.92);
    vec3 ground  = vec3(0.20, 0.20, 0.23);
    vec3 sky = (h > 0.0) ? mix(horizon, zenith, pow(h, 0.5))
                         : mix(horizon, ground, clamp(-h * 4.0, 0.0, 1.0));
    sky = mix(sky, sky * tint, 0.35); // subtle warm/cool shift with the light

    // Sun disk + halo toward the light.
    vec3 sunDir = normalize(lightPos - viewPos);
    float d = max(dot(dir, sunDir), 0.0);
    float disk = pow(d, 2000.0);
    float glow = pow(d, 8.0) * 0.4;
    sky += tint * (disk * 6.0 + glow);
    return sky;
}

void main()
{
    vec3 position = texture(gPosition, TexCoords).xyz;
    vec3 normal = octDecode(texture(gNormal, TexCoords).rg);
    vec4 albedoRough = texture(gAlbedo, TexCoords);
    vec3 albedo = albedoRough.rgb;
    float roughness = albedoRough.a;
    float metallic = texture(gMetallic, TexCoords).r;
    
    // Background pixels (no geometry): the g-buffer position is cleared to (0,0,0) there
    // (a real fragment is never exactly at the view-space origin). NB: the decoded normal
    // is always unit-length, so a normal-based test would never fire - use position.
    if (dot(position, position) < 1e-6) {
        if (enableSkybox && !indirectOnly) {
            vec4 clip = vec4(TexCoords * 2.0 - 1.0, 1.0, 1.0);
            vec4 viewH = invProjection * clip;
            vec3 viewDir = normalize(viewH.xyz / viewH.w);
            vec3 worldDir = normalize(mat3(invView) * viewDir);
            FragColor = vec4(proceduralSky(worldDir), 1.0);
        } else {
            FragColor = vec4(0.0, 0.0, 0.0, 1.0);
        }
        return;
    }
    
    vec3 fragPos = position; // Already in view space
    vec3 worldNormal = normalize(normal); // Already in view space
    
    // Transform to world space for shadow calculation using precomputed inverse view
    vec4 fragPosLightSpace = lightSpaceMatrix * invView * vec4(fragPos, 1.0);
    
    // Light direction in view space
    vec3 toLight = directionalSun ? mat3(view) * lightPos : (view * vec4(lightPos, 1.0)).xyz - fragPos;
    vec3 lightDir = normalize(toLight);
    float lightDistance = directionalSun ? 0.0 : length(toLight);
    
    // Use new soft attenuation based on light radius
    float attenuation = calculateSoftAttenuation(lightDistance, lightRadius);
    
    float shadow = ShadowCalculation(fragPosLightSpace, worldNormal, lightDir, lightDistance);
    
    // --- Direct lighting: Cook-Torrance metallic-roughness BRDF ---
    // Replaces the old Lambert + Phong approximation so metals reflect their own colour and
    // roughness actually shapes the highlight. Shadow/attenuation fold into the radiance.
    vec3 viewDir = normalize(-fragPos); // view space: camera at origin
    vec3 halfVec = normalize(viewDir + lightDir);
    float nDotL = max(dot(worldNormal, lightDir), 0.0);
    float nDotV = max(dot(worldNormal, viewDir), 0.0);
    vec3 lightRadiance = lightColor * attenuation * (1.0 - shadow);

    // F0: dielectrics reflect a flat ~4%; metals tint specular with their base colour and
    // have no diffuse lobe (metallic-roughness convention).
    vec3 F0 = mix(vec3(0.04), albedo, metallic);

    float NDF = DistributionGGX(worldNormal, halfVec, roughness);
    float G   = GeometrySmith(worldNormal, viewDir, lightDir, roughness);
    vec3  F   = FresnelSchlick(max(dot(halfVec, viewDir), 0.0), F0);

    // Specular is a surface reflection - NOT modulated by albedo (F0 already carries the tint).
    vec3 specularBRDF = (NDF * G * F) / max(4.0 * nDotV * nDotL, 1e-4);
    vec3 directSpecular = specularBRDF * lightRadiance * nDotL;

    // Energy conservation: diffuse only gets the light specular didn't reflect (1 - F), and
    // metals carry no diffuse (1 - metallic). Albedo is applied later with the indirect term.
    vec3 kD = (vec3(1.0) - F) * (1.0 - metallic);
    vec3 directDiffuse = kD * (nDotL / PI) * lightRadiance;
    
    vec3 indirectDiffuse = vec3(0);
    if (giStrength > 0.0) {
        vec3 world = (invView * vec4(fragPos, 1)).xyz;
        indirectDiffuse = worldGI(world, normalize(mat3(invView) * normal)) * giStrength;
    }
    if (indirectOnly) {
        FragColor = vec4(pow(indirectDiffuse / (1.0 + indirectDiffuse), vec3(1.0/2.2)), 1);
        return;
    }

    float ao = ssaoStrength > 0.0 ? texture(ssaoTexture, TexCoords).r : 1.0;
    vec3 bounce = indirectDiffuse * mix(1.0, ao, 0.5) + vec3(ambientStrength * 3.0 * ao);
    vec3 finalColor = (directDiffuse + bounce * (1.0 - metallic)) * albedo + directSpecular;

    // Give polished metals an environment even when a reflection leaves the screen.
    vec3 reflected = mat3(invView) * reflect(-viewDir, normal);
    vec3 environment = enableSkybox ? proceduralSky(reflected) : vec3(0.18);
    finalColor += metallic * F0 * mix(environment, bounce, roughness) * ao;

    // Add subtle direct emission contribution for surface visibility
    vec3 emission = texture(gEmission, TexCoords).rgb;
    
    if (directionalSun && haze > 0.0 && any(greaterThan(lightColor, vec3(0))))
        finalColor += sunlightInAir(fragPosLightSpace.xyz, length(fragPos));

    // Apply exposure BEFORE adding emission and tone mapping
    float exposure = 0.35; // Reduced base exposure
    finalColor *= exposure;
    
    // Add minimal direct emission to make emissive surfaces visible (prevent double-counting)
    vec3 directEmission = emission * 0.15; // Very subtle direct contribution
    finalColor += directEmission;
    
    // Simple Reinhard tone mapping for all modes (no Ultra special handling)
    finalColor = finalColor / (1.0 + finalColor);
    
    // Gamma correction
    finalColor = pow(finalColor, vec3(1.0/2.2));
    
    FragColor = vec4(finalColor, 1.0);
} 