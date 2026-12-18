#!/usr/bin/env bash
# Validate the GI shader stages independently of the OpenGL application.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/spirv
for shader in shaders/*.comp shaders/voxel.{vert,geom,frag}; do
    output="build/spirv/${shader##*/}.spv"
    glslangValidator -V -R --auto-map-locations --set-default-uniform-block Params 0 8 \
        --shift-image-binding 4 "$shader" -o "$output"
    spirv-val --target-env vulkan1.0 "$output"
done
