#pragma once
#include <vulkan/vulkan.h>
#include <GLFW/glfw3.h>
#include <vector>
#include <stdexcept>
#include <string>
#include <functional>

inline void check(VkResult r) {
    if (r != VK_SUCCESS)
        throw std::runtime_error("Vulkan error " + std::to_string(r));
}

struct Image {
    VkImage handle{};
    VkImageView view{};
    VkFormat format{};
    VkExtent3D size{};
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    unsigned levels = 1;
    VkImageSubresourceRange range() const {
        return {format == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, 0,
                levels, 0, 1};
    }
};
struct Buffer {
    VkBuffer handle{};
    void *mapped{};
};

// Separate lifetimes for uploads, scene data, resizable targets and device objects.
struct Resources {
    std::vector<std::function<void()>> actions;
    void clear() {
        for (auto it = actions.rbegin(); it != actions.rend(); ++it)
            (*it)();
        actions.clear();
    }
    ~Resources() { clear(); }
    Resources() = default;
    Resources(const Resources &) = delete;
};

struct Device {
    VkInstance instance{};
    VkPhysicalDevice gpu{};
    VkDevice device{};
    VkSurfaceKHR surface{};
    VkSwapchainKHR chain{};
    VkQueue queue{};
    uint32_t family{}, timestampBits{};
    float timestampPeriod{};
    VkCommandPool pool{};
    VkCommandBuffer cmd{};
    VkFence fence{};
    VkSemaphore acquired{};
    std::vector<VkSemaphore> finished;
    std::vector<Image> targets;
    unsigned index = 0;
    VkExtent2D extent{};
    VkFormat outputFormat = VK_FORMAT_R8G8B8A8_UNORM;
    Resources lifetime, presentation;

    void init(GLFWwindow *window);
    ~Device();
    void resize(uint32_t w, uint32_t h);
    bool acquire();
    void wait();
    void begin();
    bool submit(bool present = false);
    VkDeviceMemory allocate(Resources &, VkMemoryRequirements, VkMemoryPropertyFlags);
    Buffer buffer(Resources &, VkDeviceSize, VkBufferUsageFlags, bool host);
    Image image(Resources &, VkFormat, VkExtent3D, VkImageUsageFlags, unsigned levels = 1);
    void makeView(Resources &, Image &);
    void transition(Image &, VkImageLayout);
    void barrier(VkPipelineStageFlags from, VkPipelineStageFlags to);
    VkShaderModule shader(const std::string &);
};
