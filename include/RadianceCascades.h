#pragma once

#include "Shader.h"
#include <vector>

class Scene;
class Mesh;

// Single diffuse bounce over an opaque, world-space voxel field.
// No camera matrices, frame noise or screen history participate in the solve.
class RadianceCascades {
public:
    RadianceCascades();
    ~RadianceCascades();
    void update(const Scene&, int quality, glm::vec3 light, glm::vec3 color,
                float radius, float sky, const glm::mat4& lightSpace, unsigned shadow);
    void bind(Shader& composite, float strength) const;
    void invalidate() { valid = false; }
    unsigned updates() const { return builds; }
    float lastSolveMs() const { return solveMs; }
    int resolution() const { return probes; }

private:
    struct Surface {
        Mesh* mesh;
        glm::mat4 model;
        glm::vec3 albedo, emission;
        glm::vec2 tiling;
        float metallic, alphaCutoff;
        unsigned colorMap, metalMap, emissionMap;
        bool operator==(const Surface&) const;
    };
    std::vector<Surface> surfaces, pending;
    glm::vec3 origin{}, lightPos{}, lightColor{};
    glm::mat4 shadowMatrix{1};
    float extent = 1, lightRadius = 0, skyStrength = 0;
    int probes = 0;
    unsigned builds = 0, timer = 0;
    bool timerPending = false;
    float solveMs = 0;
    bool directionalSun = false;
    bool valid = false;
    unsigned rasterFBO = 0, voxels = 0, atlas[2]{};
    Shader clearGrid{"shaders/clear_grid.comp"};
    Shader inject{"shaders/voxel.vert", "shaders/voxel.frag", "shaders/voxel.geom"};
    Shader filter{"shaders/filter_probes.comp"};
    Shader cascade{"shaders/cascade.comp"};

    void allocate(int count);
    void fitScene();
    void voxelize(unsigned shadow);
    void solve();
};
