#include "renderer.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_vulkan.h"
#include "LightComponent.h"
#include "TransformComponent.h"
#include <algorithm>
#include <iostream>

static void controls(Renderer &renderer) {
    using namespace ImGui;
    auto &s = renderer.options;
    SetNextWindowPos({16, 16}, ImGuiCond_Once);
    SetNextWindowSizeConstraints({325, 100}, {325, std::max(120.f, GetIO().DisplaySize.y - 32)});
    Begin("Vibe GI", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar);
    TextColored({.4f, .92f, .85f, 1}, "VIBE  /  VULKAN");
    SameLine(190);
    Text("%.1f fps", GetIO().Framerate);
    TextDisabled("World-space GI    |    Build %u", renderer.builds);
    if (renderer.gpuMs > 0)
        Text("GPU %.2f ms    GI rebuild %.2f ms", renderer.gpuMs, renderer.giMs);
    Separator();
    int id = s.scene;
    if (Combo("Scene", &id, Scene::names, Scene::COUNT))
        renderer.load(id);
    const char *presets[] = {"Low   16^3", "Performance   24^3", "Balanced   32^3", "High   40^3",
                             "Ultra   48^3"};
    Combo("Probes", &s.quality, presets, 5);
    Checkbox("GI", &s.gi);
    SameLine();
    Checkbox("Indirect only", &s.indirect);
    SliderFloat("Bounce", &s.strength, 0, 2);
    SliderFloat("Sky light", &s.skyLight, 0, 1);
    SeparatorText("Lighting");
    bool sun = renderer.scene->hasSun();
    Checkbox(sun ? "Sunlight" : "Key light", &s.light);
    SameLine();
    Checkbox("Skybox", &s.sky);
    for (auto &e : renderer.scene->entities)
        if (auto *l = e->getComponent<LightComponent>()) {
            auto *t = e->getComponent<TransformComponent>();
            DragFloat3(sun ? "To sun" : "Position", &t->position.x, .02f);
            ColorEdit3("Color", &l->color.x, ImGuiColorEditFlags_NoInputs);
            SliderFloat("Intensity", &l->intensity, 0, 300, "%.1f", ImGuiSliderFlags_Logarithmic);
            if (sun)
                SliderFloat("Haze", &renderer.scene->haze, 0, .06f, "%.3f");
            else
                SliderFloat("Radius", &l->radius, .1f, 120, "%.2f", ImGuiSliderFlags_Logarithmic);
            break;
        }
    SeparatorText("Camera and surfaces");
    Checkbox("Reflections", &s.reflections);
    SameLine();
    Checkbox("SSAO", &s.ao);
    const char *modes[] = {"None", "FXAA", "TAA"};
    Combo("AA", &s.aa, modes, 3);
    SliderFloat("Glass", &s.refraction, 0, 2);
    SliderFloat("FOV", &s.fov, 20, 110, "%.0f deg");
    TextDisabled("Space  cursor    H  controls");
    TextDisabled("WASD   move      /  indirect only");
    End();
}

static void run(GLFWwindow *window, Device &vk, Renderer &renderer, int limit) {
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    auto &style = ImGui::GetStyle();
    style.WindowRounding = 9;
    style.FrameRounding = 4;
    style.WindowPadding = {15, 14};
    style.ItemSpacing = {9, 7};
    style.FramePadding = {6, 4};
    style.Colors[ImGuiCol_WindowBg] = {.045f, .064f, .087f, .95f};
    style.Colors[ImGuiCol_FrameBg] = {.12f, .18f, .23f, .94f};
    style.Colors[ImGuiCol_CheckMark] = style.Colors[ImGuiCol_SliderGrab] = {.4f, .92f, .85f, 1};
    ImGui_ImplGlfw_InitForVulkan(window, true);
    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = VK_API_VERSION_1_3;
    info.Instance = vk.instance;
    info.PhysicalDevice = vk.gpu;
    info.Device = vk.device;
    info.QueueFamily = vk.family;
    info.Queue = vk.queue;
    info.MinImageCount = 2;
    info.ImageCount = vk.targets.size();
    info.DescriptorPoolSize = 32;
    info.UseDynamicRendering = true;
    info.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    info.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    info.PipelineRenderingCreateInfo.pColorAttachmentFormats = &vk.outputFormat;
    if (!ImGui_ImplVulkan_Init(&info))
        throw std::runtime_error("ImGui Vulkan initialization failed");
    Resources cleanup;
    cleanup.actions.push_back([&] {
        vkDeviceWaitIdle(vk.device);
        ImGui_ImplVulkan_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
    });
    bool show = true, paused = false, recreate = false;
    auto &s = renderer.options;
    glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
    double last = glfwGetTime(), x, y;
    glfwGetCursorPos(window, &x, &y);
    for (int i = 0; !glfwWindowShouldClose(window) && (!limit || i < limit);) {
        glfwPollEvents();
        int w, h;
        glfwGetFramebufferSize(window, &w, &h);
        if (!w || !h) {
            glfwWaitEventsTimeout(.05);
            continue;
        }
        if (recreate || unsigned(w) != vk.extent.width || unsigned(h) != vk.extent.height) {
            vk.resize(w, h);
            renderer.resize();
            recreate = false;
        }
        double now = glfwGetTime();
        float dt = std::min(.1, double(now - last));
        last = now;
        ImGui_ImplVulkan_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
        auto hit = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, false); };
        auto down = [](int key, GLFWwindow *win) { return glfwGetKey(win, key) == GLFW_PRESS; };
        if (hit(ImGuiKey_Escape))
            glfwSetWindowShouldClose(window, true);
        if (hit(ImGuiKey_Space)) {
            paused = !paused;
            glfwSetInputMode(window, GLFW_CURSOR, paused ? GLFW_CURSOR_NORMAL : GLFW_CURSOR_DISABLED);
            glfwGetCursorPos(window, &x, &y);
        }
        if (!ImGui::GetIO().WantTextInput) {
            if (hit(ImGuiKey_H))
                show = !show;
            if (hit(ImGuiKey_G))
                s.gi = !s.gi;
            if (hit(ImGuiKey_Slash))
                s.indirect = !s.indirect;
            if (hit(ImGuiKey_F))
                s.reflections = !s.reflections;
            if (hit(ImGuiKey_T))
                s.ao = !s.ao;
            if (hit(ImGuiKey_V))
                s.light = !s.light;
            if (hit(ImGuiKey_Z))
                s.quality = (s.quality + 1) % 5;
            if (hit(ImGuiKey_C))
                s.aa = (s.aa + 1) % 3;
            for (int n = 0; n < Scene::COUNT; ++n)
                if (hit(n == Scene::BISTRO ? ImGuiKey_0 : ImGuiKey(ImGuiKey_1 + n)))
                    renderer.load(n);
        }
        if (!paused) {
            auto &c = renderer.scene->camera;
            double nx, ny;
            glfwGetCursorPos(window, &nx, &ny);
            c.processMouse(float(nx - x), float(y - ny));
            x = nx;
            y = ny;
            int dir = 0;
            for (int key : {GLFW_KEY_W, GLFW_KEY_S, GLFW_KEY_A, GLFW_KEY_D}) {
                if (down(key, window))
                    c.processKeyboard(dir, dt);
                ++dir;
            }
            auto axis = [&](int a, int b) { return float(down(a, window) - down(b, window)); };
            for (auto &e : renderer.scene->entities)
                if (auto *l = e->getComponent<LightComponent>()) {
                    auto *t = e->getComponent<TransformComponent>();
                    t->position += dt * 3.f *
                                   glm::vec3(axis(GLFW_KEY_RIGHT, GLFW_KEY_LEFT),
                                             axis(GLFW_KEY_K, GLFW_KEY_L), axis(GLFW_KEY_DOWN, GLFW_KEY_UP));
                    l->intensity = std::max(0.f, l->intensity + dt * 25 * axis(GLFW_KEY_O, GLFW_KEY_P));
                    if (!renderer.scene->hasSun())
                        l->radius = std::max(.1f, l->radius + dt * 5 * axis(GLFW_KEY_I, GLFW_KEY_U));
                }
        }
        if (show)
            controls(renderer);
        ImGui::Render();
        recreate = !renderer.render(paused ? 0 : dt, show);
        ++i;
    }
}

int main(int argc, char **argv) {
    try {
        int id = Scene::GLTF_SPONZA + 1, frames = 0, width = 1280, height = 800;
        std::string file;
        bool moveLight = false, noHaze = false;
        Settings settings;
        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            auto value = [&]() {
                if (++i >= argc)
                    throw std::runtime_error("Missing value for " + arg);
                return argv[i];
            };
            if (arg == "--headless")
                file = value();
            else if (arg == "--scene")
                id = std::stoi(value());
            else if (arg == "--quality")
                settings.quality = std::stoi(value());
            else if (arg == "--frames")
                frames = std::stoi(value());
            else if (arg == "--width")
                width = std::stoi(value());
            else if (arg == "--height")
                height = std::stoi(value());
            else if (arg == "--move-light")
                moveLight = true;
            else if (arg == "--indirect")
                settings.indirect = true;
            else if (arg == "--no-haze")
                noHaze = true;
            else if (arg == "--no-light")
                settings.light = false;
            else if (arg == "--no-gi")
                settings.gi = false;
            else if (arg == "--ssao")
                settings.ao = true;
            else
                throw std::runtime_error("Unknown argument " + arg);
        }
        if (id < 1 || id > Scene::COUNT || settings.quality < 0 || settings.quality > 4 || frames < 0 ||
            width < 16 || height < 16 || width > 8192 || height > 8192)
            throw std::runtime_error("Invalid scene, quality, size or frame count");
        GLFWwindow *window = nullptr;
        if (file.empty()) {
            if (!glfwInit())
                throw std::runtime_error("GLFW initialization failed");
            glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
            window = glfwCreateWindow(width, height, "Vibe GI | Vulkan", nullptr, nullptr);
            if (!window)
                throw std::runtime_error("Window creation failed");
            glfwGetFramebufferSize(window, &width, &height);
        } else if (!frames)
            frames = 3;
        {
            Device vk;
            vk.init(window);
            vk.resize(width, height);
            Renderer renderer(vk);
            renderer.options = settings;
            renderer.load(id - 1);
            if (noHaze)
                renderer.scene->haze = 0;
            if (!window) {
                std::vector<double> samples, solves;
                for (int i = 0; i < frames; ++i) {
                    if (moveLight) {
                        for (auto &e : renderer.scene->entities)
                            if (e->getComponent<LightComponent>())
                                e->getComponent<TransformComponent>()->position.x +=
                                    .03f * std::cos(i * .05f);
                    }
                    auto old = renderer.builds;
                    renderer.render(1.f / 60, false, i == frames - 1);
                    renderer.collectTimers();
                    if (i >= 5 && renderer.gpuMs > 0) {
                        samples.push_back(renderer.gpuMs);
                        if (renderer.builds != old)
                            solves.push_back(renderer.giMs);
                    }
                }
                auto report = [](std::vector<double> &data, const char *label) {
                    if (data.empty())
                        return;
                    std::sort(data.begin(), data.end());
                    std::cout << label << " GPU ms (" << data.size() << " samples): median "
                              << data[data.size() / 2] << ", p95 " << data[(data.size() - 1) * 95 / 100]
                              << "\n";
                };
                report(samples, "Frame");
                report(solves, "GI");
                renderer.save(file);
                std::cout << frames << " frames, " << renderer.builds << " GI builds\n";
            } else {
                run(window, vk, renderer, frames);
            }
        }
        if (window) {
            glfwDestroyWindow(window);
            glfwTerminate();
        }
    } catch (std::exception &error) {
        std::cerr << error.what() << "\n";
        glfwTerminate();
        return 1;
    }
}
