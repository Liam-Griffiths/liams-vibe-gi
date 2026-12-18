// Integration test against a real OpenGL context. No screen readback or TAA.
#include "GLHeaders.h"
#include <GLFW/glfw3.h>
#include "MaterialComponent.h"
#include "MeshComponent.h"
#include "RadianceCascades.h"
#include "Scene.h"
#include "ShadowMap.h"
#include "TransformComponent.h"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

static void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

static void check() {
    Scene scene(Scene::DEFAULT_LIGHTBOX);
    scene.entities.clear();
    RadianceCascades gi;
    ShadowMap shadows;
    Shader depth("shaders/shadow_depth.vert", "shaders/shadow_depth.frag");
    Shader composite("shaders/fullscreen.vert", "shaders/final_composite.frag");
    glm::vec3 light(0, 3, 1);
    glm::vec3 color(0);
    float sky = 0;
    int quality = 0;
    auto solve = [&]() {
        auto matrix = shadows.getLightSpaceMatrix(light, 5, 4);
        shadows.update(scene, depth, matrix);
        gi.update(scene, quality, light, color, 5, sky, matrix, shadows.depthMap);
        composite.use();
        gi.bind(composite, 1);
        int n = gi.resolution();
        std::vector<glm::vec4> data(6 * n * n * n);
        glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
        glGetTexImage(GL_TEXTURE_3D, 0, GL_RGBA, GL_FLOAT, data.data());
        require(glGetError() == GL_NO_ERROR, "OpenGL error during solve");
        for (auto v : data)
            for (int i = 0; i < 4; ++i)
                require(std::isfinite(v[i]) && v[i] >= 0, "Invalid probe value");
        return data;
    };
    auto box = [&](glm::vec3 p, glm::vec3 scale, glm::vec3 glow) {
        auto e = std::make_unique<Entity>();
        e->addComponent(std::make_unique<TransformComponent>(p, glm::vec3(0), scale));
        e->addComponent(std::make_unique<MeshComponent>(scene.cubeMesh.get()));
        e->addComponent(MaterialComponent::createEmissive(glm::vec3(1), glow));
        scene.entities.push_back(std::move(e));
    };
    auto dark = solve();
    for (auto v : dark) require(v == glm::vec4(0,0,0,1), "Vacuum must be dark without sky");
    sky = 1;
    auto skyField = solve();
    require(skyField[0].x > 0 && skyField[32].b > skyField[48].b, "Sky direction lost");
    sky = 0;
    box({1,0,0}, {0.1f,3,3}, {4,0,0});
    gi.invalidate();
    auto red = solve();
    int n = gi.resolution();
    // Probe facing +X at a quarter of the grid, on the dark side of the future blocker.
    int index = ((n / 2) * n + n / 2) * (6 * n) + n / 4;
    require(red[index].r > 0.5f && red[index].g == 0, "Emitter did not transfer red light");
    auto builds = gi.updates();
    scene.camera.position += glm::vec3(30);
    require(solve() == red && gi.updates() == builds, "Camera motion changed world GI");
    gi.invalidate();
    require(solve() == red, "Repeated solve was not deterministic");
    box({0.45f,0,0}, {0.08f,3,3}, {0,0,0});
    auto blocked = solve();
    require(blocked[index].r < 0.3f * red[index].r, "Occluder failed to block emitter");
    scene.entities.back()->getComponent<TransformComponent>()->position.y = 0.01f;
    builds = gi.updates();
    solve();
    require(gi.updates() == builds + 1, "Moving a mesh did not refresh GI");
    scene.entities.front()->getComponent<MaterialComponent>()->material->emission = glm::vec3(0);
    for (auto v : solve()) require(glm::vec3(v) == glm::vec3(0), "Stale emission after edit");
    color = glm::vec3(10);
    light = glm::vec3(-2,1,0);
    auto lit = solve();
    double sum = 0;
    for (auto v : lit) sum += v.r;
    require(sum > 1, "Direct lighting was not injected");
    for (quality = 1; quality <= 4; ++quality) {
        solve();
        require(gi.resolution() == 16 + quality * 8, "Unexpected probe grid");
    }
}

int main() {
#ifdef GLFW_PLATFORM_NULL
    if (std::getenv("GI_HEADLESS")) glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_NULL);
#endif
    if (!glfwInit()) return 1;
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    if (std::getenv("GI_HEADLESS")) glfwWindowHint(GLFW_CONTEXT_CREATION_API, GLFW_EGL_CONTEXT_API);
    auto* window = glfwCreateWindow(64, 64, "GI check", nullptr, nullptr);
    if (!window) { glfwTerminate(); return 1; }
    glfwMakeContextCurrent(window);
    int status = 0;
    try {
        require(gladLoadGLLoader((GLADloadproc)glfwGetProcAddress), "Failed to load OpenGL");
        glEnable(GL_DEPTH_TEST);
        check();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        status = 1;
    }
    glfwDestroyWindow(window);
    glfwTerminate();
    return status;
}
