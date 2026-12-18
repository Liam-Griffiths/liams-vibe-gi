#version 430 core
layout (location = 0) out vec3 gPosition;
layout (location = 1) out vec2 gNormal; // Octahedral-encoded normal
layout (location = 2) out vec4 gAlbedo;
layout (location = 3) out vec2 gVelocity; // New: motion vector output
layout (location = 4) out vec3 gEmission; // New: emission output
layout (location = 5) out float gMetallic; // Metallic (own R8 target; roughness stays in gAlbedo.a)

in vec3 FragPos;
in vec3 Normal;
in vec3 ViewPos;
in vec3 ViewNormal;
in vec2 TexCoords;
in vec3 ViewTangent;
in vec3 ViewBitangent;
in vec4 PreviousClip;
in vec4 CurrentClip;

// Material uniforms
uniform vec3 objectColor;
uniform bool hasMaterial;
uniform vec3 materialBaseColor;
uniform float materialRoughness;
uniform float materialMetallic;
uniform float materialAO;
uniform vec3 materialEmission;

// Texture mapping uniforms
uniform vec2 materialTiling;
uniform float heightScale;

// Texture uniforms
uniform bool hasAlbedoMap;
uniform float alphaCutoff;
uniform bool hasNormalMap;
uniform bool hasRoughnessMap;
uniform bool hasMetallicMap;
uniform bool hasAOMap;
uniform bool hasHeightMap;
uniform bool hasEmissionMap;

uniform sampler2D albedoMap;
uniform sampler2D normalMap;
uniform sampler2D roughnessMap;
uniform sampler2D metallicMap;
uniform sampler2D aoMap;
uniform sampler2D heightMap;
uniform sampler2D emissionMap;

vec3 getNormalFromMap(vec2 texCoords) {
    vec3 tangentNormal = texture(normalMap, texCoords).xyz * 2.0 - 1.0;
    
    vec3 N = normalize(ViewNormal);
    vec3 T = normalize(ViewTangent);
    vec3 B = normalize(ViewBitangent);
    mat3 TBN = mat3(T, B, N);
    
    return normalize(TBN * tangentNormal);
}

vec2 parallaxOcclusionMapping(vec2 texCoords, vec3 viewDir) {
    if (!hasHeightMap) {
        return texCoords; // No height map, return original coordinates
    }
    
    // Number of layers for parallax occlusion mapping
    const float minLayers = 8.0;
    const float maxLayers = 32.0;
    float numLayers = mix(maxLayers, minLayers, abs(dot(vec3(0.0, 0.0, 1.0), viewDir)));
    
    // Calculate the size of each layer
    float layerDepth = 1.0 / numLayers;
    float currentLayerDepth = 0.0;
    
    // The amount to shift the texture coordinates per layer (from vector P)
    vec2 P = viewDir.xy / viewDir.z * heightScale;
    vec2 deltaTexCoords = P / numLayers;
    
    // Get initial values
    vec2 currentTexCoords = texCoords;
    float currentDepthMapValue = texture(heightMap, currentTexCoords).r;
    
    while(currentLayerDepth < currentDepthMapValue) {
        // Shift texture coordinates along direction of P
        currentTexCoords -= deltaTexCoords;
        // Get depthmap value at current texture coordinates
        currentDepthMapValue = texture(heightMap, currentTexCoords).r;
        // Get depth of next layer
        currentLayerDepth += layerDepth;
    }
    
    // Get texture coordinates before collision (reverse operations)
    vec2 prevTexCoords = currentTexCoords + deltaTexCoords;
    
    // Get depth after and before collision for linear interpolation
    float afterDepth = currentDepthMapValue - currentLayerDepth;
    float beforeDepth = texture(heightMap, prevTexCoords).r - currentLayerDepth + layerDepth;
    
    // Interpolation of texture coordinates
    float weight = afterDepth / (afterDepth - beforeDepth);
    vec2 finalTexCoords = prevTexCoords * weight + currentTexCoords * (1.0 - weight);
    
    return finalTexCoords;
}

// Octahedral encoding/decoding utilities
vec2 octEncode(vec3 n) {
    n /= (abs(n.x) + abs(n.y) + abs(n.z));
    vec2 enc = n.xy;
    if (n.z < 0.0) {
        enc = (1.0 - abs(enc.yx)) * mix(vec2(-1.0), vec2(1.0), greaterThanEqual(enc, vec2(0.0)));
    }
    // Map from [-1,1] to [0,1]
    return enc * 0.5 + 0.5;
}

void main()
{    
    // Store the fragment position in view space (more suitable for SSGI)
    gPosition = ViewPos;
    
    // Apply texture coordinate tiling
    vec2 tiledTexCoords = TexCoords * materialTiling;
    
    // Calculate view direction for parallax mapping
    vec3 viewDir = vec3(0.0, 0.0, 1.0); // Default tangent space view direction
    if (hasMaterial && hasHeightMap) {
        // Convert view direction to tangent space for parallax mapping
        vec3 viewDirWorld = normalize(-ViewPos); // View direction in view space
        vec3 N = normalize(ViewNormal);
        vec3 T = normalize(ViewTangent);
        vec3 B = normalize(ViewBitangent);
        mat3 TBN = mat3(T, B, N);
        viewDir = normalize(transpose(TBN) * viewDirWorld);
    }
    
    // Apply parallax occlusion mapping
    vec2 finalTexCoords = parallaxOcclusionMapping(tiledTexCoords, viewDir);
    
    // Calculate normal (either from normal map or vertex normal)
    vec3 normal;
    if (hasMaterial && hasNormalMap) {
        normal = getNormalFromMap(finalTexCoords);
    } else {
        normal = normalize(ViewNormal);
    }
    // Store octahedral-encoded normal in RG16F
    gNormal = octEncode(normal);
    
    // Calculate albedo (either from texture or material/object color)
    vec3 albedo;
    if (hasMaterial && hasAlbedoMap) {
        vec4 texel = texture(albedoMap, finalTexCoords);
        if (texel.a < alphaCutoff) discard;
        albedo = texel.rgb * materialBaseColor;
    } else if (hasMaterial) {
        albedo = materialBaseColor;
    } else {
        albedo = objectColor;
    }
    gAlbedo.rgb = albedo;
    
    // Store material properties in alpha channel (we'll need to expand this later)
    // For now, we'll use a simple encoding: roughness in alpha
    float roughness = hasMaterial ? materialRoughness : 0.5;
    if (hasMaterial && hasRoughnessMap) {
        roughness *= texture(roughnessMap, finalTexCoords).r;
    }
    gAlbedo.a = roughness;

    // Metallic drives F0 in the composite's Cook-Torrance BRDF; without it metals were
    // shaded as grey dielectric plastic. Default to fully dielectric for untextured geometry.
    float metallic = hasMaterial ? materialMetallic : 0.0;
    if (hasMaterial && hasMetallicMap) {
        metallic *= texture(metallicMap, finalTexCoords).r;
    }
    gMetallic = metallic;

    
    // Store velocity for TAA
    gVelocity = PreviousClip.w > 0.0
        ? 0.5 * (CurrentClip.xy / CurrentClip.w - PreviousClip.xy / PreviousClip.w)
        : vec2(2.0);
    
    // Calculate emission (either from texture or material emission)
    vec3 emission = vec3(0.0);
    if (hasMaterial) {
        emission = materialEmission;
        if (hasEmissionMap) {
            emission *= texture(emissionMap, finalTexCoords).rgb;
        }
    }
    gEmission = emission;
} 