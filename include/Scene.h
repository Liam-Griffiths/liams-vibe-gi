#pragma once

#include "Camera.h"
#include "Entity.h"
#include "GLTFLoader.h"

class Scene {
  public:
    // Order is shared by both scene menus, number keys and --scene (one-based).
    enum SceneType {
        CORNELL_BOX,
        GLASS,
        TERRACES,
        SPLIT_LIGHT,
        LOUVERS,
        PORTAL,
        GLTF_SPONZA,
        ORRERY,
        FIREPLACE_ROOM,
        BISTRO,
        COUNT
    };
    static constexpr const char *names[COUNT] = {"Cornell / Classic",
                                                 "Cornell / Glass",
                                                 "Cornell / Terraces",
                                                 "Cornell / Split light",
                                                 "Cornell / Louvers",
                                                 "Cornell / Portal",
                                                 "Sponza",
                                                 "Cornell / Orrery",
                                                 "Fireplace Room",
                                                 "Bistro"};

    explicit Scene(SceneType initial = GLTF_SPONZA);
    void loadScene(SceneType type);
    bool hasSun() const { return currentScene == FIREPLACE_ROOM; }
    // Keep the orthographic shadow camera outside the room when changing the sun angle.
    glm::vec3 lightPosition(glm::vec3 p) const {
        if (!hasSun())
            return p;
        return glm::length(p) > .001f ? glm::normalize(p) * 8.f : glm::vec3(0, 8, 0);
    }
    float haze = .016f;
    bool hasSky() const { return currentScene == GLTF_SPONZA; }
    bool reflections() const {
        return currentScene == GLASS || currentScene == ORRERY || currentScene == FIREPLACE_ROOM;
    }
    float shadowWidth() const { return hasSky() ? 18.f : 4.f; }

    SceneType currentScene;
    Camera camera;
    std::unique_ptr<Mesh> cubeMesh, sphereMesh, ringMesh;
    GLTFModel gltfModel;
    std::vector<std::unique_ptr<Entity>> entities;

  private:
    void loadCornell();
    void loadGLTFScene(const std::string &path);
};
