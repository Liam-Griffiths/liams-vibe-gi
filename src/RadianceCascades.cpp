#include "RadianceCascades.h"
#include "GLHeaders.h"
#include "Scene.h"
#include "MaterialComponent.h"
#include "MeshComponent.h"
#include "TransformComponent.h"
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace {
constexpr int sizes[] = {16, 24, 32, 40, 48};
constexpr int cellsPerProbe = 3;
constexpr int levels = 4;
constexpr int groups(int n) { return (n + 3) / 4; }

void volume(unsigned texture, GLenum format, int x, int y, int z, GLint filter) {
    glBindTexture(GL_TEXTURE_3D, texture);
    glTexStorage3D(GL_TEXTURE_3D, 1, format, x, y, z);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, filter);
    for (auto axis : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R})
        glTexParameteri(GL_TEXTURE_3D, axis, GL_CLAMP_TO_EDGE);
}
}

RadianceCascades::RadianceCascades() {
    glGenFramebuffers(1, &rasterFBO);
    glGenQueries(1, &timer);
}

RadianceCascades::~RadianceCascades() {
    glDeleteFramebuffers(1, &rasterFBO);
    glDeleteQueries(1, &timer);
    glDeleteTextures(1, &voxels);
    glDeleteTextures(2, atlas);
}

bool RadianceCascades::Surface::operator==(const Surface& s) const {
    return mesh == s.mesh && model == s.model && albedo == s.albedo &&
           emission == s.emission && tiling == s.tiling && metallic == s.metallic &&
           alphaCutoff == s.alphaCutoff && colorMap == s.colorMap && metalMap == s.metalMap && emissionMap == s.emissionMap;
}

void RadianceCascades::update(const Scene& scene, int quality, glm::vec3 light, glm::vec3 color,
                              float radius, float sky, const glm::mat4& lightSpace, unsigned shadow) {
    // Never wait for GPU results on the game thread. Sample another rebuild
    // only after the previous query has completed.
    if (timerPending) {
        GLint available;
        glGetQueryObjectiv(timer, GL_QUERY_RESULT_AVAILABLE, &available);
        if (available) {
            GLuint64 ns;
            glGetQueryObjectui64v(timer, GL_QUERY_RESULT, &ns);
            solveMs = float(ns) * 1e-6f;
            timerPending = false;
        }
    }
    pending.clear();
    for (const auto& e : scene.entities) {
        auto* mesh = e->getComponent<MeshComponent>();
        auto* transform = e->getComponent<TransformComponent>();
        if (!mesh || !mesh->mesh || !transform) continue;
        auto* component = e->getComponent<MaterialComponent>();
        auto* m = component ? component->material.get() : nullptr;
        if (m && m->isTransparent()) continue;
        pending.push_back({mesh->mesh, transform->getModelMatrix(),
            m ? m->baseColor : mesh->color, m ? m->emission : glm::vec3(0),
            m ? m->tiling : glm::vec2(1), m ? m->metallic : 0.0f,
            m ? m->alphaCutoff : 0.0f,
            m && m->albedoMap ? m->albedoMap->id : 0,
            m && m->metallicMap ? m->metallicMap->id : 0,
            m && m->emissionMap ? m->emissionMap->id : 0});
    }
    int count = sizes[std::clamp(quality, 0, 4)];
    if (valid && directionalSun == scene.hasSun() && probes == count && light == lightPos && color == lightColor &&
        radius == lightRadius && sky == skyStrength && lightSpace == shadowMatrix &&
        surfaces == pending) return;

    surfaces.swap(pending);
    directionalSun = scene.hasSun();
    lightPos = light;
    lightColor = color;
    lightRadius = radius;
    skyStrength = sky;
    shadowMatrix = lightSpace;
    if (count != probes) allocate(count);
    fitScene();
    if (!timerPending) glBeginQuery(GL_TIME_ELAPSED, timer);
    voxelize(shadow);
    solve();
    if (!timerPending) {
        glEndQuery(GL_TIME_ELAPSED);
        timerPending = true;
    }
    ++builds;
    valid = true;
}

void RadianceCascades::allocate(int count) {
    probes = count;
    int n = probes * cellsPerProbe;
    glDeleteTextures(1, &voxels);
    glDeleteTextures(2, atlas);
    glGenTextures(1, &voxels);
    glGenTextures(2, atlas);
    glActiveTexture(GL_TEXTURE0);
    volume(voxels, GL_R32UI, n, n, n, GL_NEAREST);
    // A level halves each spatial axis and quadruples its directional tiles.
    // Reuse the two largest allocations for all levels, alternating read/write.
    volume(atlas[0], GL_RGBA16F, 6 * probes, probes, probes, GL_LINEAR);
    volume(atlas[1], GL_RGBA16F, 6 * probes, probes, probes, GL_LINEAR);

    glBindFramebuffer(GL_FRAMEBUFFER, rasterFBO);
    glFramebufferParameteri(GL_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_WIDTH, 2 * n);
    glFramebufferParameteri(GL_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_HEIGHT, 2 * n);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("Voxel raster framebuffer incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void RadianceCascades::fitScene() {
    glm::vec3 lo(std::numeric_limits<float>::max()), hi(-lo);
    for (const auto& s : surfaces) {
        glm::vec3 center = s.model * glm::vec4(s.mesh->boundsCenter, 1);
        glm::vec3 halfSize = (s.mesh->boundsMax - s.mesh->boundsMin) * 0.5f;
        glm::vec3 radius(0);
        for (int i = 0; i < 3; ++i)
            radius += glm::abs(glm::vec3(s.model[i])) * halfSize[i];
        lo = glm::min(lo, center - radius);
        hi = glm::max(hi, center + radius);
    }
    if (surfaces.empty()) { lo = glm::vec3(-1); hi = glm::vec3(1); }
    // Keep the lattice anchored during object animation. Refit only when
    // geometry leaves the padded volume or a new scene explicitly invalidates it.
    if (valid && glm::all(glm::greaterThanEqual(lo, origin)) &&
        glm::all(glm::lessThanEqual(hi, origin + extent))) return;
    glm::vec3 size = hi - lo;
    extent = std::max({size.x, size.y, size.z, 0.01f}) * 1.14f;
    origin = (lo + hi - extent) * 0.5f;
}

void RadianceCascades::voxelize(unsigned shadow) {
    int n = probes * cellsPerProbe;
    glBindImageTexture(0, voxels, 0, GL_TRUE, 0, GL_READ_WRITE, GL_R32UI);
    clearGrid.use();
    glDispatchCompute(groups(n), groups(n), groups(n));
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

    glBindFramebuffer(GL_FRAMEBUFFER, rasterFBO);
    glViewport(0, 0, n * 2, n * 2);
    glDisable(GL_DEPTH_TEST);
    inject.use();
    inject.setVec3("origin", origin);
    inject.setFloat("extent", extent);
    inject.setMat4("lightSpace", shadowMatrix);
    inject.setBool("directionalSun", directionalSun);
    inject.setVec3("lightPos", lightPos);
    inject.setVec3("lightColor", lightColor);
    inject.setFloat("lightRadius", lightRadius);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, shadow);
    for (const auto& s : surfaces) {
        inject.setMat4("model", s.model);
        inject.setVec3("albedo", s.albedo);
        inject.setVec3("emission", s.emission);
        inject.setFloat("metallic", s.metallic);
        inject.setVec2("tiling", s.tiling);
        inject.setFloat("alphaCutoff", s.alphaCutoff);
        inject.setInt("maps", (s.colorMap ? 1 : 0) | (s.metalMap ? 2 : 0) | (s.emissionMap ? 4 : 0));
        unsigned unit = 0;
        for (auto tex : {s.colorMap, s.metalMap, s.emissionMap}) {
            glActiveTexture(GL_TEXTURE0 + unit++);
            glBindTexture(GL_TEXTURE_2D, tex);
        }
        s.mesh->Draw(inject.ID);
    }
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glEnable(GL_DEPTH_TEST);
}

void RadianceCascades::solve() {
    cascade.use();
    cascade.setFloat("skyStrength", skyStrength);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, voxels);
    glActiveTexture(GL_TEXTURE1);
    for (int i = levels - 1; i >= 0; --i) {
        int grid = probes >> i;
        cascade.setInt("grid", grid);
        cascade.setInt("level", i);
        cascade.setBool("outermost", i == levels - 1);
        glBindTexture(GL_TEXTURE_3D, atlas[1 - (i & 1)]);
        glBindImageTexture(0, atlas[i & 1], 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_RGBA16F);
        glDispatchCompute(groups(i == 0 ? grid : grid * 6), groups(probes), groups(probes));
        glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    }
    // The coarse levels are no longer needed. Reuse their storage for
    // three visibility-aware spatial passes, leaving the final field in atlas 1.
    filter.use();
    for (int axis = 0; axis < 3; ++axis) {
        filter.setInt("axis", axis);
        glBindTexture(GL_TEXTURE_3D, atlas[axis & 1]);
        glBindImageTexture(0, atlas[1 - (axis & 1)], 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_RGBA16F);
        glDispatchCompute(groups(probes), groups(probes), groups(probes));
        glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    }
}

void RadianceCascades::bind(Shader& composite, float strength) const {
    composite.setFloat("giStrength", valid ? strength : 0.0f);
    composite.setVec3("giOrigin", origin);
    composite.setFloat("giExtent", extent);
    glActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_3D, atlas[1]);
}
