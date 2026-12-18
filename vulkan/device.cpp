#include "device.h"
#include <algorithm>
#include <iostream>
#include <fstream>
#include <cstring>

void Device::init(GLFWwindow *window) {
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "Vibe GI";
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pApplicationInfo = &app;
    if (window) {
        ci.ppEnabledExtensionNames = glfwGetRequiredInstanceExtensions(&ci.enabledExtensionCount);
        if (!ci.ppEnabledExtensionNames)
            throw std::runtime_error("GLFW Vulkan surface unavailable");
    }
    check(vkCreateInstance(&ci, nullptr, &instance));
    if (window)
        check(glfwCreateWindowSurface(instance, window, nullptr, &surface));
    uint32_t n = 0;
    check(vkEnumeratePhysicalDevices(instance, &n, nullptr));
    std::vector<VkPhysicalDevice> devices(n);
    check(vkEnumeratePhysicalDevices(instance, &n, devices.data()));
    int best = -1;
    for (auto candidate : devices) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(candidate, &props);
        VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceFeatures2 f{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f13};
        vkGetPhysicalDeviceFeatures2(candidate, &f);
        if (props.apiVersion < VK_API_VERSION_1_3 || !f13.dynamicRendering || !f13.maintenance4 ||
            !f13.shaderDemoteToHelperInvocation || !f.features.geometryShader ||
            !f.features.fragmentStoresAndAtomics || props.limits.maxColorAttachments < 6)
            continue;
        uint32_t count;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, families.data());
        int score = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2
                    : props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU        ? 0
                                                                             : 1;
        for (uint32_t i = 0; i < count && score > best; ++i) {
            VkBool32 supported = true;
            if (surface)
                check(vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &supported));
            auto flags = families[i].queueFlags;
            if (supported && (flags & VK_QUEUE_GRAPHICS_BIT) && (flags & VK_QUEUE_COMPUTE_BIT)) {
                family = i;
                gpu = candidate;
                best = score;
                timestampBits = families[i].timestampValidBits;
                timestampPeriod = props.limits.timestampPeriod;
            }
        }
    }
    if (!gpu)
        throw std::runtime_error(
            "Need Vulkan 1.3 with dynamic rendering, maintenance4, geometry shaders and fragment atomics");
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    std::cout << "Vulkan: " << props.deviceName << std::endl;
    float priority = 1;
    VkDeviceQueueCreateInfo qc{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qc.queueFamilyIndex = family;
    qc.queueCount = 1;
    qc.pQueuePriorities = &priority;
    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    f13.dynamicRendering = f13.maintenance4 = f13.shaderDemoteToHelperInvocation = true;
    VkPhysicalDeviceFeatures features{};
    features.geometryShader = features.fragmentStoresAndAtomics = true;
    VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f13};
    dc.pEnabledFeatures = &features;
    dc.queueCreateInfoCount = 1;
    dc.pQueueCreateInfos = &qc;
    const char *ext = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    if (surface) {
        dc.enabledExtensionCount = 1;
        dc.ppEnabledExtensionNames = &ext;
    }
    check(vkCreateDevice(gpu, &dc, nullptr, &device));
    vkGetDeviceQueue(device, family, 0, &queue);
    VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pc.queueFamilyIndex = family;
    check(vkCreateCommandPool(device, &pc, nullptr, &pool));
    VkCommandBufferAllocateInfo ac{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ac.commandPool = pool;
    ac.commandBufferCount = 1;
    check(vkAllocateCommandBuffers(device, &ac, &cmd));
    VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fc.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    check(vkCreateFence(device, &fc, nullptr, &fence));
    VkSemaphoreCreateInfo sc{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    check(vkCreateSemaphore(device, &sc, nullptr, &acquired));
}

Device::~Device() {
    if (device) {
        vkDeviceWaitIdle(device);
        presentation.clear();
        lifetime.clear();
        vkDestroyFence(device, fence, nullptr);
        vkDestroySemaphore(device, acquired, nullptr);
        vkDestroyCommandPool(device, pool, nullptr);
        vkDestroyDevice(device, nullptr);
    }
    if (surface)
        vkDestroySurfaceKHR(instance, surface, nullptr);
    if (instance)
        vkDestroyInstance(instance, nullptr);
}

void Device::resize(uint32_t w, uint32_t h) {
    check(vkDeviceWaitIdle(device));
    presentation.clear();
    targets.clear();
    finished.clear();
    extent = {w, h};
    if (!surface) {
        targets.push_back(image(presentation, outputFormat, {w, h, 1},
                                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT));
        return;
    }
    VkSurfaceCapabilitiesKHR caps;
    check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps));
    uint32_t n;
    check(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &n, nullptr));
    std::vector<VkSurfaceFormatKHR> formats(n);
    check(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &n, formats.data()));
    auto selected = std::find_if(formats.begin(), formats.end(), [](auto f) {
        return (f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
               f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    });
    if (selected == formats.end())
        throw std::runtime_error("Need an RGBA8/BGRA8 UNORM swapchain");
    outputFormat = selected->format;
    if (caps.currentExtent.width != UINT32_MAX)
        extent = caps.currentExtent;
    else
        extent = {std::clamp(w, caps.minImageExtent.width, caps.maxImageExtent.width),
                  std::clamp(h, caps.minImageExtent.height, caps.maxImageExtent.height)};
    VkSwapchainCreateInfoKHR si{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    si.surface = surface;
    si.imageFormat = outputFormat;
    si.imageColorSpace = selected->colorSpace;
    si.imageExtent = extent;
    si.imageArrayLayers = 1;
    si.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    si.minImageCount = std::max(2u, caps.minImageCount + 1);
    if (caps.maxImageCount)
        si.minImageCount = std::min(si.minImageCount, caps.maxImageCount);
    si.preTransform = caps.currentTransform;
    si.compositeAlpha = static_cast<VkCompositeAlphaFlagBitsKHR>(caps.supportedCompositeAlpha &
                                                                 -caps.supportedCompositeAlpha);
    si.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    si.clipped = true;
    check(vkCreateSwapchainKHR(device, &si, nullptr, &chain));
    presentation.actions.push_back([this] { vkDestroySwapchainKHR(device, chain, nullptr); });
    check(vkGetSwapchainImagesKHR(device, chain, &n, nullptr));
    std::vector<VkImage> images(n);
    check(vkGetSwapchainImagesKHR(device, chain, &n, images.data()));
    for (auto handle : images) {
        Image img{handle, {}, outputFormat, {extent.width, extent.height, 1}};
        makeView(presentation, img);
        targets.push_back(img);
        // Presentation can outlive the submission fence. Reuse only after reacquiring this image.
        VkSemaphore sem;
        VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        check(vkCreateSemaphore(device, &info, nullptr, &sem));
        finished.push_back(sem);
        presentation.actions.push_back([this, sem] { vkDestroySemaphore(device, sem, nullptr); });
    }
}
bool Device::acquire() {
    if (!surface)
        return true;
    auto r = vkAcquireNextImageKHR(device, chain, UINT64_MAX, acquired, VK_NULL_HANDLE, &index);
    if (r == VK_ERROR_OUT_OF_DATE_KHR)
        return false;
    if (r != VK_SUBOPTIMAL_KHR)
        check(r);
    return true;
}
void Device::wait() { check(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX)); }
void Device::begin() {
    wait();
    check(vkResetCommandPool(device, pool, 0));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(cmd, &bi));
}
bool Device::submit(bool present) {
    check(vkEndCommandBuffer(cmd));
    check(vkResetFences(device, 1, &fence));
    VkSubmitInfo s{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    s.commandBufferCount = 1;
    s.pCommandBuffers = &cmd;
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    if (present) {
        s.waitSemaphoreCount = s.signalSemaphoreCount = 1;
        s.pWaitSemaphores = &acquired;
        s.pSignalSemaphores = &finished[index];
        s.pWaitDstStageMask = &stage;
    }
    check(vkQueueSubmit(queue, 1, &s, fence));
    if (!present)
        return true;
    VkPresentInfoKHR p{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    p.waitSemaphoreCount = 1;
    p.pWaitSemaphores = &finished[index];
    p.swapchainCount = 1;
    p.pSwapchains = &chain;
    p.pImageIndices = &index;
    auto r = vkQueuePresentKHR(queue, &p);
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR)
        return false;
    check(r);
    return true;
}
VkDeviceMemory Device::allocate(Resources &owner, VkMemoryRequirements req, VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties m;
    vkGetPhysicalDeviceMemoryProperties(gpu, &m);
    for (unsigned i = 0; i < m.memoryTypeCount; ++i) {
        if (!(req.memoryTypeBits & (1u << i)) || (m.memoryTypes[i].propertyFlags & flags) != flags)
            continue;
        VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        a.allocationSize = req.size;
        a.memoryTypeIndex = i;
        VkDeviceMemory mem;
        check(vkAllocateMemory(device, &a, nullptr, &mem));
        owner.actions.push_back([this, mem] { vkFreeMemory(device, mem, nullptr); });
        return mem;
    }
    throw std::runtime_error("No compatible memory type");
}
Buffer Device::buffer(Resources &owner, VkDeviceSize bytes, VkBufferUsageFlags usage, bool host) {
    VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    ci.size = bytes;
    ci.usage = usage;
    Buffer b;
    check(vkCreateBuffer(device, &ci, nullptr, &b.handle));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, b.handle, &req);
    auto mem = allocate(owner, req,
                        host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                             : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    owner.actions.push_back([this, h = b.handle] { vkDestroyBuffer(device, h, nullptr); });
    check(vkBindBufferMemory(device, b.handle, mem, 0));
    if (host)
        check(vkMapMemory(device, mem, 0, bytes, 0, &b.mapped));
    return b;
}
void Device::makeView(Resources &owner, Image &img) {
    VkImageViewCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    ci.image = img.handle;
    ci.viewType = img.size.depth > 1 ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
    ci.format = img.format;
    ci.subresourceRange = img.range();
    check(vkCreateImageView(device, &ci, nullptr, &img.view));
    owner.actions.push_back([this, v = img.view] { vkDestroyImageView(device, v, nullptr); });
}
Image Device::image(Resources &owner, VkFormat fmt, VkExtent3D size, VkImageUsageFlags usage,
                    unsigned levels) {
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = size.depth > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    ci.format = fmt;
    ci.extent = size;
    ci.mipLevels = levels;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = usage;
    Image img{{}, {}, fmt, size};
    img.levels = levels;
    check(vkCreateImage(device, &ci, nullptr, &img.handle));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device, img.handle, &req);
    auto mem = allocate(owner, req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    owner.actions.push_back([this, h = img.handle] { vkDestroyImage(device, h, nullptr); });
    check(vkBindImageMemory(device, img.handle, mem, 0));
    makeView(owner, img);
    return img;
}
void Device::transition(Image &img, VkImageLayout layout) {
    if (img.layout == layout)
        return;
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = img.layout;
    b.newLayout = layout;
    b.image = img.handle;
    b.subresourceRange = img.range();
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.srcAccessMask = img.layout == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &b);
    img.layout = layout;
}
void Device::barrier(VkPipelineStageFlags from, VkPipelineStageFlags to) {
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, from, to, 0, 1, &b, 0, nullptr, 0, nullptr);
}
VkShaderModule Device::shader(const std::string &file) {
    std::ifstream stream(SHADER_DIR + file + ".spv", std::ios::binary | std::ios::ate);
    if (!stream)
        throw std::runtime_error("Missing shader " + file);
    std::vector<uint32_t> data(size_t(stream.tellg()) / 4);
    stream.seekg(0);
    stream.read(reinterpret_cast<char *>(data.data()), data.size() * 4);
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = data.size() * 4;
    ci.pCode = data.data();
    VkShaderModule module;
    check(vkCreateShaderModule(device, &ci, nullptr, &module));
    return module;
}
