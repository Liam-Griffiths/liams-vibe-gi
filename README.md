# Vibe-GI · World-space radiance cascades

A Vulkan 1.3 demo of one-bounce diffuse global illumination in a bounded 3D scene. Opaque surfaces contribute even when they are behind the camera. The field is deterministic and stays fixed while you walk around. You can switch off temporal anti-aliasing to inspect the raw lighting.

![Cornell box gallery, scenes 1 through 6 and 8](docs/captures/cornell-gallery.jpg)

## Scene gallery

Press a number key or choose a scene in the panel. Each Cornell room uses the same dimensions and starting camera, with the sky disabled. The rooms are generated from shared cube, sphere and ring meshes. To launch a specific scene, run `./build/vibe-gi-vk --scene 4` with the corresponding number.

| Key | Scene | What to look for |
| --- | --- | --- |
| 1 | Classic | Red and green walls bounce light onto two matte blocks. |
| 2 | Glass | A glass sphere bends the striped backdrop beside polished brass and a mirror floor. |
| 3 | Terraces | A glowing sun and terracotta walls frame white steps and a teal sphere. |
| 4 | Split Light | Magenta and cyan panels illuminate a white sphere. Press **G** to see it go dark. |
| 5 | Louvers | Side lighting casts striped shadows through vertical fins. |
| 6 | Portal | Concentric emissive rings light a stepped walkway. |
| 7 | [Sponza](docs/captures/vulkan-sponza.jpg) | The default glTF atrium with daylight and textured surfaces. |
| 8 | Orrery | Brass orbits and small planets surround a glowing sphere. |
| 9 | Fireplace Room | Directional sunlight, window shadows and shafts of light in the air. |
| 0 | [Bistro](docs/captures/bistro.jpg) | Amazon Lumberyard restaurant interior with wine and emissive lighting. |

![Fireplace Room in Vulkan](docs/captures/fireplace-room.jpg)

Run `./build/vibe-gi-vk --scene 9` to open Fireplace Room directly. Press **V** to toggle the sun, or use the arrow keys and **K/L** to change its direction. Set **Haze** to zero to keep direct and bounced sunlight without the visible beams. The two emissive window backdrops still supply diffuse daylight when the sun is off.

The directional light uses the same shadow map for direct illumination, voxel injection and the shafts. The composite samples visibility at 32 points along the camera ray, with eight interleaved offsets when TAA is enabled. This approximates single scattering in uniform haze. Use `--no-haze` or `--no-light` for comparison captures.

Fireplace Room assets live in `models/FireplaceRoom`. Bistro is based on the Amazon Lumberyard BistroInterior_Wine scene. Its FBX was converted to glTF, with referenced textures resized to 1024 pixels. Material maps for specular were dropped during conversion. Glass transmission and emissive strength received demo-friendly settings. The included [Bistro license](models/Bistro/LICENSE.txt) is CC BY 4.0. Credit Amazon Lumberyard.

## Build and run

Use a C++17 compiler, CMake 3.12+, GLFW, GLM, Python 3, Vulkan development headers and loader, and glslangValidator. The GPU needs Vulkan 1.3, dynamic rendering, maintenance4, shader demotion, geometry shaders, fragment atomics and six color attachments. The default build also includes the OpenGL 4.3 reference. On Arch Linux the Vulkan development packages include `vulkan-headers vulkan-icd-loader glslang`. Install the Vulkan driver for your GPU.

```sh
git submodule update --init --recursive
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j4
./build/vibe-gi-vk
```

The shortcut `./build.sh release run` launches Vulkan. Run from the repository root for relative model paths. CMake compiles the shared GLSL into SPIR-V under the build directory. Rebuild after editing shaders. Use `-DBUILD_OPENGL=OFF` for Vulkan alone, or `-DBUILD_VULKAN=OFF` to build only the OpenGL reference executable `./build/vibe-gi`. Windows multi-configuration builds can use `cmake --build build --config Release`. Sponza uses the files under `models/Sponza`. Run `./scripts/fetch_sponza.sh` to restore them if missing.

## Inspect the lighting

Press **/** to isolate incident diffuse lighting. Press **H** to hide the panel. Move around Sponza and watch the build counter stay fixed. Move the light with the arrow keys to force new lighting. The panel reports the last completed GPU time for voxelization and the cascade solve. It excludes shadow rendering and the final composite. A cached frame reuses that value.

| Keys | Action |
| --- | --- |
| WASD, mouse | Move and look |
| Space, Esc | Release or capture the cursor, exit |
| G, /, Z | Toggle GI, isolate indirect light, cycle probe resolution |
| Arrow keys, K/L | Move the light horizontally and vertically |
| O/P, I/U | Change intensity and radius |
| V, T, F | Toggle key light, SSAO and reflections |
| C | Cycle AA modes |
| H | Toggle controls |

Glass, Orrery and Fireplace Room enable screen-space reflections on entry. Mirrors reflect visible opaque geometry. The glass sphere samples the opaque scene after reflections. Overlapping glass layers and recursive reflections are unsupported.

## How the solver works

The design adapts sections 2.1–2.4 of C. M. J. Osborne and A. Sannikov, [*Radiance Cascades: A Novel High-Resolution Formal Solution for Multidimensional Non-LTE Radiative Transfer*](https://arxiv.org/abs/2408.14425v1). The demo uses RGB radiance, opaque voxel intersections and a sky boundary. It does not implement the paper's non-LTE solver.

1. **Inject surface radiance.** Fit a padded cube around transformed scene bounds. Rasterize each triangle along its dominant axis at twice the voxel resolution. The fragment shader evaluates shadowed diffuse reflection and material emission. An atomic maximum selects a deterministic HDR sample per occupied cell. Black surfaces still block light.
2. **Trace contiguous shells.** A 3D grid traversal visits cells in ray order. Equation 12 motivates doubling spatial spacing and angular resolution per axis at each level. The four ranges in base probe spacings are [0, 2), [2, 4), [4, 8) and [8, volume exit). They trace 24, 96, 384 and 1,536 directions per probe respectively.
3. **Merge far to near.** The opaque form of equation 11 is `L = L_near + T_near * L_far`. A hit terminates transport. A clear interval reads the corresponding angular bin from the next level with trilinear spatial interpolation. Each bin stores four solid-angle-weighted children. Clamp coordinates within each tile to prevent unrelated directions from mixing.
4. **Filter and gather.** The finest level integrates into six cosine-weighted lobes. Three separable passes smooth neighboring probes while testing for intervening solid voxels. The deferred composite offsets a surface sample toward free space, normalizes valid probe weights and blends three signed-axis lobes using the squared world normal.
5. **Reuse stable results.** Camera movement and resize leave the grid and shadow cache intact. Moving opaque objects, changing the light or sky illumination, switching scenes or resizing the probe grid triggers a rebuild. Vulkan uploads material data and meshes at scene load. Reload the scene after editing those assets.

The Vulkan frame graph is in `vulkan/renderer.cpp`. Device setup, resource management and presentation live in `vulkan/device.cpp`. The two renderers share `shaders/voxel.*`, `shaders/cascade.comp`, `shaders/filter_probes.comp` and the screen shaders. `vulkan/compile.py` maps uniforms to Vulkan bindings and adjusts clip depth.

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

## Vulkan GPU timings

Sponza at 1280×800 on an AMD Radeon 780M with RADV, Release build. Each run recorded 120 frames after five warm-up frames. GPU timestamps exclude presentation, CPU work and capture readback. The GI column excludes shadow rendering.

| Lighting | Median frame | p95 frame | Median GI rebuild |
| --- | ---: | ---: | ---: |
| Balanced, fixed | 3.42 ms | 4.40 ms | Cached |
| Balanced, moving | 7.67 ms | 8.27 ms | 2.70 ms |
| Performance, moving | 6.37 ms | 7.12 ms | 1.36 ms |
| GI off, moving | 4.93 ms | 5.71 ms | Disabled |

The fixed run built GI once in 125 frames. Moving the light also invalidates shadows. The renderer uses one graphics and compute queue with one frame in flight. These timings measure GPU work only. Interactive frame rates also depend on CPU submission, synchronization and display refresh.

```sh
./build/vibe-gi-vk --headless sponza.ppm --scene 7 --quality 2 --frames 125 --move-light
```

Omit `--move-light` for cached lighting. Quality indices 0–4 follow the table above. Use `--no-gi`, `--indirect` or `--ssao` to inspect individual effects. Set the capture dimensions with `--width` and `--height`.

## Regression tests

`ctest --test-dir build -R vulkan_gi --output-on-failure` renders all seven Cornell rooms and Fireplace Room without a window, verifies the sphere in Split Light depends on GI, checks the GI build counters and compares captures with fixed and moving lights, GI disabled and indirect lighting isolated. With Khronos validation layers installed, enable them with `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`.

The OpenGL test reads the GPU field directly. It checks vacuum, directional sky, emitter transport, occlusion, camera independence, deterministic rebuilds, mesh motion, material edits, light injection and finite results at all five resolutions. On headless Linux with Mesa and GLFW 3.4 or newer, run both tests with

```sh
GI_HEADLESS=1 EGL_PLATFORM=surfaceless ctest --test-dir build --output-on-failure
```
