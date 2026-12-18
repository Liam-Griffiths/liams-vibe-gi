#include "Scene.h"
#include "LightComponent.h"
#include "MaterialComponent.h"
#include "MeshComponent.h"
#include "TransformComponent.h"
#include <glm/gtc/constants.hpp>
#include <iostream>

namespace {
using glm::vec3;
const vec3 plaster(.78, .76, .71), graphite(.055, .064, .085), brass(.91, .54, .16);

// A unit-radius tube loop in the XY plane, shared by the portal and orrery.
std::unique_ptr<Mesh> makeRing() {
    constexpr int arcs = 112, sides = 16;
    auto vertex = [](int i, int j) {
        float a = glm::two_pi<float>() * i / arcs, b = glm::two_pi<float>() * j / sides;
        vec3 radial(cos(a), sin(a), 0), tangent(-sin(a), cos(a), 0);
        vec3 n = radial * std::cos(b) + vec3(0, 0, std::sin(b));
        return Vertex{
            radial + .035f * n, n, {float(i) / arcs, float(j) / sides}, tangent, glm::cross(n, tangent)};
    };
    std::vector<Vertex> verts;
    for (int i = 0; i < arcs; i++)
        for (int j = 0; j < sides; j++) {
            auto a = vertex(i, j), b = vertex(i + 1, j), c = vertex(i + 1, j + 1), d = vertex(i, j + 1);
            verts.insert(verts.end(), {a, b, c, a, c, d});
        }
    return std::make_unique<Mesh>(std::move(verts));
}

struct Finish {
    vec3 color;
    float roughness = .8f, metal = 0;
    vec3 glow{0};
    float transmission = 0;
};
Finish luminous(vec3 radiance) { return {vec3(.03), .8f, 0, radiance}; }
} // namespace

Scene::Scene(SceneType initial) : camera(vec3(0, 0, 5)) { loadScene(initial); }

void Scene::loadScene(SceneType type) {
    entities.clear();
    currentScene = type;
    if (type == GLTF_SPONZA) {
        loadGLTFScene("models/Sponza/Sponza.gltf");
    } else if (type == FIREPLACE_ROOM) {
        loadGLTFScene("models/FireplaceRoom/room.gltf");
    } else if (type == BISTRO) {
        loadGLTFScene("models/Bistro/scene.gltf");
    } else {
        gltfModel = {};
        loadCornell();
    }
}

void Scene::loadCornell() {
    // All rooms have the same four-unit interior and camera for direct comparisons.
    camera.position = {0, 0, 7.05};
    camera.yaw = -90;
    camera.pitch = 0;
    camera.updateCameraVectors();
    if (!cubeMesh)
        cubeMesh = Mesh::createCube();
    auto place = [&](Mesh *mesh, vec3 p, vec3 size, Finish f, vec3 angles) {
        auto e = std::make_unique<Entity>();
        e->addComponent(std::make_unique<TransformComponent>(p, angles, size));
        e->addComponent(std::make_unique<MeshComponent>(mesh, f.color));
        auto m = std::make_unique<Material>(f.color, f.roughness, f.metal, f.glow);
        m->transmission = f.transmission;
        e->addComponent(std::make_unique<MaterialComponent>(std::move(m)));
        entities.push_back(std::move(e));
    };
    auto box = [&](vec3 p, vec3 size, Finish f, float yaw = 0) {
        place(cubeMesh.get(), p, size, f, {0, yaw, 0});
    };
    auto ball = [&](vec3 p, float radius, Finish f) {
        if (!sphereMesh)
            sphereMesh = Mesh::createSphere(1, 72, 48);
        place(sphereMesh.get(), p, vec3(radius), f, vec3(0));
    };
    auto ring = [&](vec3 p, float radius, Finish f, vec3 angles = vec3(0)) {
        if (!ringMesh)
            ringMesh = makeRing();
        place(ringMesh.get(), p, vec3(radius), f, angles);
    };
    Finish left{plaster}, right{plaster}, floor{plaster}, back{plaster}, ceiling{plaster};
    vec3 key(0, 1.78, .2), tint(1, .96, .89);
    float power = 13;
    switch (currentScene) {
    case CORNELL_BOX:
        left = {{.74, .035, .025}};
        right = {{.035, .53, .095}};
        box({0, 1.97, .2}, {1.25, .06, 1.05}, luminous({6, 5.7, 5.3}));
        box({-.76, -.81, -.58}, {1.16, 2.38, 1.16}, {plaster}, -17);
        box({.74, -1.41, .68}, {1.18, 1.18, 1.18}, {plaster}, 19);
        break;
    case GLASS:
        floor = {vec3(.86), .045f, 1};
        left = {{.04, .23, .35}};
        right = {{.66, .21, .08}};
        back = {graphite};
        for (int i = -3; i <= 3; i++)
            box({i * .5f, 0, -1.93}, {.09, 3.66, .12}, luminous(i < 0 ? vec3(1, 6, 9) : vec3(10, 4, 1)));
        box({-.78, -1.53, -.48}, {1.18, .94, 1.18}, {plaster}, -12);
        ball({-.78, -.27, -.48}, .79, {brass, .19f, .88f});
        ball({.65, -1.05, .66}, .95, {{.8, .96, 1}, .04f, 0, {}, .97f});
        break;
    case TERRACES:
        left = back = {{.69, .18, .085}};
        right = {{.035, .38, .37}};
        key = {0, 1.76, .38};
        for (int i = 0; i < 6; i++) {
            float h = .38f * (i + 1);
            box({-1.65f + i * .66f, -2 + h / 2, -.85}, {.66, h, 2.3}, {plaster});
        }
        ball({.99, .46, -.68}, .56, {{.018, .16, .19}, .28f});
        ball({-.81, -1.5, 1.06}, .5, {plaster});
        ball({-1.08, 1.05, -1.7}, .57, luminous({11, 4, 1}));
        break;
    case SPLIT_LIGHT:
        // No direct light or sky. The two panels illuminate the room entirely through GI.
        power = 0;
        box({-1.94, 0, 0}, {.12, 3.4, 2.8}, luminous({10, .13, 1.65}));
        box({1.94, 0, 0}, {.12, 3.4, 2.8}, luminous({.05, 5, 10}));
        box({0, -1.6, 0}, {1.55, .8, 1.55}, {plaster}, 26);
        ball({0, -.25, 0}, .95, {plaster});
        break;
    case LOUVERS:
        key = {-1.83, .47, 0};
        tint = {1, .73, .42};
        power = 22;
        right = {{.43, .55, .68}};
        box({-1.97, .48, 0}, {.06, 2.72, 3.25}, luminous({7, 4, 1}));
        for (int i = 0; i < 7; i++)
            box({-1.16, .52, -1.65f + .55f * i}, {.36, 2.96, .16}, {graphite}, -18);
        box({.45, -1.54, -.62}, {1.13, .92, 1.13}, {plaster}, -22);
        ball({.45, -.49, -.62}, .59, {plaster});
        ball({-.38, -1.55, 1.03}, .45, {{.19, .26, .34}, .23f});
        break;
    case PORTAL:
        left = right = ceiling = back = {graphite};
        floor = {{.24, .27, .32}};
        power = 3;
        for (int i = 0; i < 4; ++i)
            ring({0, .12, -1.81f + i * .81f}, .58f + i * .34f, luminous({12, 1.4f + i * 1.3f, .29}));
        for (int i = 0; i < 5; ++i)
            box({0, -1.9f + i * .17f, 1.56f - i * .65f}, {1.35, .2f + i * .34f, .65}, {plaster});
        break;
    case ORRERY:
        left = right = back = ceiling = {{.038, .067, .14}};
        floor = {graphite, .21f, .58f};
        key = {0, 1.73, .27};
        ball({0, 0, 0}, .62, luminous({14, 6, 1.4}));
        ring({0, 0, 0}, 1.17, {brass, .22f, .72f}, {61, 0, -18});
        ring({0, 0, 0}, 1.64, {brass, .22f, .72f}, {-44, 28, 0});
        ball({-1.113, .17, .32}, .28, {{.06, .48, .66}, .26f});
        ball({1.45, -.535, -.555}, .36, {plaster});
        ball({0, .57, 1.02}, .18, {brass, .2f, .7f});
        break;
    default:
        break;
    }
    box({-2.06, 0, 0}, {.12, 4, 4}, left);
    box({2.06, 0, 0}, {.12, 4, 4}, right);
    box({0, -2.06, 0}, {4.24, .12, 4}, floor);
    box({0, 2.06, 0}, {4.24, .12, 4}, ceiling);
    box({0, 0, -2.06}, {4.24, 4.24, .12}, back);
    auto lamp = std::make_unique<Entity>();
    lamp->addComponent(std::make_unique<TransformComponent>(key));
    lamp->addComponent(std::make_unique<LightComponent>(tint, power, 5));
    entities.push_back(std::move(lamp));
}

void Scene::loadGLTFScene(const std::string &path) {
    entities.clear();

    gltfModel = loadGLTF(path);
    if (!gltfModel.loaded) {
        std::cerr << "glTF scene not loaded: " << path
                  << (currentScene == FIREPLACE_ROOM ? "\nReimport with scripts/import_fireplace.py"
                                                     : "\nFetch with ./scripts/fetch_sponza.sh")
                  << std::endl;
        return;
    }

    // Build a renderable entity for every primitive.
    for (auto &inst : gltfModel.instances) {
        auto e = std::make_unique<Entity>();
        e->addComponent(std::make_unique<TransformComponent>(glm::vec3(0.0f))); // baked transform
        e->addComponent(std::make_unique<MeshComponent>(inst.mesh, glm::vec3(1.0f)));
        // Copy the (non-owning) template material so each entity owns its MaterialComponent
        // while still sharing the GLTFModel-owned textures.
        auto material = std::make_unique<Material>(*inst.material);
        // Only the two exterior window backdrops emit in this asset.
        if (hasSun() && glm::length(material->emission) > 0.f)
            material->castsShadow = false;
        e->addComponent(std::make_unique<MaterialComponent>(std::move(material)));
        entities.push_back(std::move(e));
    }

    glm::vec3 center = (gltfModel.boundsMin + gltfModel.boundsMax) * 0.5f;
    glm::vec3 size = gltfModel.boundsMax - gltfModel.boundsMin;
    float extent = std::max(0.001f, glm::length(size));
    auto light = std::make_unique<Entity>();
    if (currentScene == BISTRO) {
        light->addComponent(std::make_unique<TransformComponent>(vec3(8, 8, -3)));
        light->addComponent(std::make_unique<LightComponent>(vec3(1, .78, .57), 160.f, 16.f));
        camera.position = {9, 2.0, -15.0};
        camera.yaw = 90;
        camera.pitch = -5;
    } else if (currentScene == FIREPLACE_ROOM) {
        // Vector from the room toward the sun, above the arched windows.
        light->addComponent(std::make_unique<TransformComponent>(vec3(-7, 3.6, 2.4)));
        light->addComponent(std::make_unique<LightComponent>(vec3(1, .78, .51), 22.f, 3.f));
        camera.position = {3.08, .13, -.52};
        camera.yaw = 164;
        camera.pitch = -7;
    } else {
        vec3 keyPosition(center.x + size.x * .12f, gltfModel.boundsMax.y * .95f, center.z);
        light->addComponent(std::make_unique<TransformComponent>(keyPosition));
        light->addComponent(std::make_unique<LightComponent>(vec3(1, .96, .9), extent * 3.f, extent * .6f));
        camera.position = center + vec3(size.x * .30f, -size.y * .30f, 0);
        camera.yaw = -180;
        camera.pitch = 7;
    }
    entities.push_back(std::move(light));
    camera.updateCameraVectors();

    std::cout << "glTF scene ready: " << entities.size() << " entities, bounds extent " << extent
              << std::endl;
}
