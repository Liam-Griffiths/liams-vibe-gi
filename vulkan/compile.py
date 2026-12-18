"""Build Vulkan variants from the shared GLSL, with an explicit host-side ABI."""
import pathlib
import re
import subprocess
import sys

compiler, source, output = sys.argv[1:]
path = pathlib.Path(source)
text = path.read_text().replace("#version 430 core", "#version 450")
# Binding order matches the image lists in Renderer::record.
params = {
    "model": "draw.model", "materialBaseColor": "draw.base.rgb", "objectColor": "draw.base.rgb",
    "baseColor": "draw.base.rgb", "albedo": "draw.base.rgb",
    "materialRoughness": "draw.base.w", "roughness": "draw.base.w",
    "materialMetallic": "draw.glow.w", "metallic": "draw.glow.w",
    "materialEmission": "draw.glow.rgb", "emission": "draw.glow.rgb",
    "heightScale": "draw.uv.z", "materialTiling": "draw.uv.xy", "tiling": "draw.uv.xy",
    "maps": "int(draw.uv.w)", "transmission": "draw.glass.x",
    "opacity": "draw.glass.y", "ior": "draw.glass.z", "alphaCutoff": "draw.glass.w",
    "hasMaterial": "true", "materialAO": "1.0",
    "view": "scene.view", "projection": "scene.projection",
    "previousView": "scene.previousView", "previousProjection": "scene.previousProjection",
    "invView": "scene.invView", "invProjection": "scene.invProjection",
    "currentViewProj": "scene.projection * scene.view",
    "previousViewProj": "scene.previousProjection * scene.previousView",
    "lightSpace": "scene.shadow", "lightSpaceMatrix": "scene.shadow",
    "directionalSun": "scene.sun.x > 0", "haze": "scene.sun.y", "hazePhase": "scene.sun.z",
    "lightPos": "scene.light.xyz", "lightRadius": "scene.light.w",
    "lightColor": "scene.color.xyz", "giStrength": "scene.color.w",
    "viewPos": "scene.eye.xyz", "skyStrength": "scene.eye.w",
    "origin": "scene.volume.xyz", "giOrigin": "scene.volume.xyz",
    "extent": "scene.volume.w", "giExtent": "scene.volume.w",
    "indirectOnly": "scene.options.x > 0", "enableSkybox": "scene.options.y > 0",
    "ssaoStrength": "scene.options.z", "ambientStrength": "scene.options.w",
    "invResolution": "scene.screen.xy", "refractScale": "scene.screen.z",
    "frameCounter": "scene.screen.w", "samples": "scene.samples",
    "shadowBias": "0.0006", "shadowSoftnessScale": "1.0",
    "grid": "dispatch.x", "level": "dispatch.y", "outermost": "dispatch.z != 0", "axis": "dispatch.x"
}
for i, name in enumerate(["Albedo", "Metallic", "Emission", "Normal", "Roughness", "Height", "AO"]):
    params["has" + name + "Map"] = f"(int(draw.uv.w) & {1 << i}) != 0"

header = """
layout(std140,binding=8) uniform Frame {
    mat4 view, projection, previousView, previousProjection, invView, invProjection, shadow;
    vec4 light, color, eye, volume, options, screen, sun;
    vec3 samples[32];
} scene;
"""
if path.suffix == ".comp":
    header += "layout(push_constant) uniform Dispatch { ivec4 dispatch; };\n"
else:
    header += """layout(push_constant) uniform Draw {
        mat4 model;
        vec4 base, glow, uv, glass;
    } draw;
"""
bindings = iter(range(8))


def uniform(match):
    layout, access, kind, names = match.groups()
    if "sampler" in kind:
        return f"layout(binding={next(bindings)}) uniform {kind} {names};"
    if "image" in kind:
        return re.sub(r"binding\s*=\s*\d+", "binding=9", match[0])
    keys = [n.strip().split("[")[0] for n in names.split(",")]
    return "\n".join(f"#define {key} ({params[key]})" for key in keys)


text = re.sub(r"^(layout\(.*?\)\s*)?(writeonly\s+)?uniform (\w+) ([^;]+);",
              uniform, text, flags=re.M)
# Preserve the GL projection used for reconstruction and motion. Only raster
# depth changes convention. The presentation pass flips Y exactly once.
if path.name in ("shadow_depth.vert", "gbuffer.vert", "transparent.vert"):
    text = text.rstrip()[:-1] + "    gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5;\n}\n"
if path.name == "fullscreen.vert":
    text = """#version 450
layout(location=0) out vec2 TexCoords;
void main() {
    TexCoords = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(TexCoords * 2.0 - 1.0, 0, 1);
}
"""
text = text.replace("#version 450", "#version 450\n" + header, 1)
generated = output + path.suffix
pathlib.Path(generated).write_text(text)
subprocess.run([compiler, "-V", "--target-env", "vulkan1.3", "--auto-map-locations",
                "-o", output, generated], check=True)
