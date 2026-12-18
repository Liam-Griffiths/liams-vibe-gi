# Vibe-GI · World-space radiance cascades

An OpenGL 4.3 demo of one-bounce diffuse global illumination in a bounded 3D scene. Opaque surfaces contribute even when they are behind the camera. The field is deterministic and stays fixed while you walk around. You can switch off temporal anti-aliasing to inspect the raw lighting.

![Sponza atrium with world-space GI](docs/captures/sponza.jpg)

[Same view with GI off](docs/captures/direct.jpg) · [Cornell Box](docs/captures/cornell.jpg) · [Indirect lighting alone](docs/captures/indirect.jpg) · [Chess set](docs/captures/chess.jpg)

## Build and run

Use a C++17 compiler, CMake, OpenGL 4.3 core, GLFW and GLM. GLAD, Dear ImGui, cgltf and stb_image are included in the source tree or submodules. On Debian or Ubuntu the build dependencies are available as `build-essential cmake libglfw3-dev libglm-dev libgl1-mesa-dev`. Apple's native OpenGL implementation lacks compute shaders.

```sh
git submodule update --init --recursive
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j4
./build/vibe-gi
```

Run from the repository root so the shaders and models are on the relative asset paths. Windows multi-configuration builds can use `cmake --build build --config Release`. The glTF scenes use the files under `models/Sponza` and `models/ABeautifulGame`. The fetch scripts under `scripts/` can restore those assets.

## Inspect the lighting

Press **/** to isolate incident diffuse lighting. Press **H** to hide the panel. Move around Sponza and watch the build counter stay fixed. Move the light with the arrow keys to force new lighting. The panel reports the last completed GPU time for voxelization and the cascade solve. It excludes shadow rendering and the final composite. A cached frame reuses that value.

| Keys | Action |
| --- | --- |
| WASD, mouse | Move and look |
| Space, Esc | Release or capture the cursor, exit |
| 1, 2, 3, 4 | Cornell Box, teapot lightbox, stone floor, shadow test |
| 5, 6, 7, 8 | Default lightbox, legacy OBJ Sponza, glTF Sponza (default), A Beautiful Game |
| G, /, Z | Toggle GI, isolate indirect light, cycle probe resolution |
| Arrow keys, K/L | Move the light horizontally and vertically |
| O/P, I/U | Change intensity and radius |
| V, M, T, F | Toggle key light, ambient, SSAO and reflections |
| C, R | Cycle AA modes, reset TAA history |
| H, J, X | Toggle controls, toggle camera culling, print CPU profiling data |

The Cornell Box enables screen-space reflections on entry. Its mirror floor reflects visible opaque geometry. The glass teapot samples the opaque scene after reflections. Overlapping glass layers and recursive reflections are unsupported.

## How the solver works

The design adapts sections 2.1–2.4 of C. M. J. Osborne and A. Sannikov, [*Radiance Cascades: A Novel High-Resolution Formal Solution for Multidimensional Non-LTE Radiative Transfer*](https://arxiv.org/abs/2408.14425v1). The demo uses RGB radiance, opaque voxel intersections and a sky boundary. It does not implement the paper's non-LTE solver.

1. **Inject surface radiance.** Fit a padded cube around transformed scene bounds. Rasterize each triangle along its dominant axis at twice the voxel resolution. The fragment shader evaluates shadowed diffuse reflection and material emission. An atomic maximum selects a deterministic HDR sample per occupied cell. Black surfaces still block light.
2. **Trace contiguous shells.** A 3D grid traversal visits cells in ray order. Equation 12 motivates doubling spatial spacing and angular resolution per axis at each level. The four ranges in base probe spacings are [0, 2), [2, 4), [4, 8) and [8, volume exit). They trace 24, 96, 384 and 1,536 directions per probe respectively.
3. **Merge far to near.** The opaque form of equation 11 is `L = L_near + T_near * L_far`. A hit terminates transport. A clear interval reads the corresponding angular bin from the next level with trilinear spatial interpolation. Each bin stores four solid-angle-weighted children. Clamp coordinates within each tile to prevent unrelated directions from mixing.
4. **Filter and gather.** The finest level integrates into six cosine-weighted lobes. Three separable passes smooth neighboring probes while testing for intervening solid voxels. The deferred composite offsets a surface sample toward free space, normalizes valid probe weights and blends three signed-axis lobes using the squared world normal.
5. **Reuse stable results.** Camera movement and resize leave the grid and shadow cache intact. Changes to opaque transforms, material parameters, texture handles, light, shadow projection, sky or quality trigger a new solve. Scene switches explicitly invalidate both caches. When modifying texture or vertex contents in place, invalidate the affected caches and refresh mesh bounds as needed.

The GI implementation lives in `src/RadianceCascades.cpp`, `shaders/voxel.*`, `shaders/cascade.comp` and `shaders/filter_probes.comp`. Screen-sized deferred buffers, SSAO, SSR and anti-aliasing are in `src/ScreenPasses.cpp`.

## Cost and limitations

| Preset | Finest probes | Voxels | GI textures |
| --- | ---: | ---: | ---: |
| Low | 16³ | 48³ | 0.80 MiB |
| Performance | 24³ | 72³ | 2.69 MiB |
| Balanced (default) | 32³ | 96³ | 6.38 MiB |
| High | 40³ | 120³ | 12.45 MiB |
| Ultra | 48³ | 144³ | 21.52 MiB |

The allocations are one R32UI voxel grid and two RGBA16F directional atlases, totaling 204 bytes per finest-level probe. This excludes the shadow map, screen buffers, assets and driver overhead.

The grid fits one bounded scene. Thin walls may leak, small emitters can be missed, and probes near an occluder can show bands. Animated opaque geometry and moving lights currently rebuild the entire volume. The grid can shift when geometry leaves the padded bounds. The solver handles one primary light plus emissive surfaces. It omits glass, caustics, specular transport and additional diffuse bounces. Measure moving-light and animated-object costs on the target GPU separately from cached frames.

## Regression test

`ctest --test-dir build --output-on-failure` runs a hidden OpenGL test. On a headless Linux machine with Mesa and GLFW 3.4 or newer, run

```sh
GI_HEADLESS=1 EGL_PLATFORM=surfaceless ctest --test-dir build --output-on-failure
```

The test reads the GPU field directly. It checks vacuum, directional sky, emitter transport, occlusion, camera independence, deterministic rebuilds, mesh motion, material edits, light injection and finite results at all five resolutions.

## Vulkan portability check

With glslang and SPIRV-Tools installed, run `bash scripts/check_gi_spirv.sh` to compile and validate the three voxelization stages and three compute stages as individual Vulkan SPIR-V modules. The script remaps storage images and assigns a default uniform block. The runtime uses OpenGL. A Vulkan port still needs shared pipeline layouts, resource and synchronization code, presentation and GPU testing.
