#pragma once
#include "device.h"
#include "Scene.h"
#include <array>
#include <map>

struct Settings {
    int scene = Scene::GLTF_SPONZA, quality = 2, aa = 2;
    bool gi = true, indirect = false, ao = false, reflections = false, sky = true, light = true;
    float strength = 1, skyLight = .3f, refraction = .5f, fov = 45;
};

// std140 and push constant layouts shared with compile.py.
struct Frame {
    glm::mat4 view, projection, previousView, previousProjection, invView, invProjection, shadow;
    glm::vec4 light, color, eye, volume, options, screen, sun;
    glm::vec4 samples[32];
};
struct Draw {
    glm::mat4 model;
    glm::vec4 base, glow, uv, glass;
};
static_assert(sizeof(Draw) == 128 && sizeof(Frame) == 1072);

struct Renderer {
    Device &vk;
    Settings options;
    std::unique_ptr<Scene> scene;
    unsigned builds = 0;
    explicit Renderer(Device &vk);
    ~Renderer();
    void resize();
    void load(int id);
    bool render(float dt, bool hud, bool capture = false);
    void collectTimers();
    double gpuMs = 0, giMs = 0;
    void save(const std::string &path);

  private:
    Resources global, screen, volume, assets;
    VkDescriptorPool pool{};
    VkDescriptorSetLayout sets{};
    VkPipelineLayout layout{};
    VkSampler linear{}, nearest{}, repeat{}, comparison{};
    Buffer uniform, vertices, readback;
    Frame frame{};
    Image shadow, white, noise, field, atlas[2], g[6], depth, ao, blur, lit, background, history[2];
    std::map<std::string, VkPipeline> pipelines;
    std::map<std::array<VkImageView, 9>, VkDescriptorSet> descriptors;
    std::map<Texture *, Image> textures;
    struct Object {
        Entity *entity;
        Mesh *mesh;
        Draw push;
        std::array<Image *, 7> maps;
        bool glass;
        unsigned first;
        bool castsShadow = true;
    };
    std::vector<Object> objects;
    VkQueryPool timestamps{};
    bool pending = false, measuredGI = false;
    int grid = 0, frames = 0;
    bool dirty = true;
    Settings previous;
    void resetSets();
    void allocateGrid();
    void fitScene();
    Image upload(Resources &, const void *, unsigned, unsigned, VkFormat, unsigned bytes);
    void buildPipeline(const std::string &, std::vector<VkFormat>, bool depth = false,
                       unsigned attributes = 0, bool blend = false);
    void bind(std::initializer_list<Image *>, Image *storage = nullptr, bool compute = false);
    void begin(const char *, std::initializer_list<Image *>, Image *depth = nullptr, bool load = false,
               bool flip = false);
    void end();
    void drawObjects(const char *);
    void fullscreen(const char *, Image &, std::initializer_list<Image *>, bool load = false);
    void solve();
};
