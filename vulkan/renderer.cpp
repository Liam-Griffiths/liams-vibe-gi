#include "renderer.h"
#include "MaterialComponent.h"
#include "MeshComponent.h"
#include "LightComponent.h"
#include "TransformComponent.h"
#include "Behaviour.h"
#include "imgui_impl_vulkan.h"
#include <algorithm>
#include <random>
#include <cstring>
#include <fstream>

namespace {
constexpr auto hdr = VK_FORMAT_R16G16B16A16_SFLOAT, rg = VK_FORMAT_R16G16_SFLOAT,
               rgba = VK_FORMAT_R8G8B8A8_UNORM, r8 = VK_FORMAT_R8_UNORM, z32 = VK_FORMAT_D32_SFLOAT;
constexpr VkFormat formats[] = {hdr, rg, rgba, rg, hdr, r8};
constexpr auto target = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
constexpr auto depthTarget = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
constexpr auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr auto fragment = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
constexpr auto general = VK_IMAGE_LAYOUT_GENERAL;
constexpr auto readOnly = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
} // namespace

Renderer::Renderer(Device &d) : vk(d) {
    auto device = vk.device;
    if (vk.timestampBits) {
        VkQueryPoolCreateInfo q{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        q.queryType = VK_QUERY_TYPE_TIMESTAMP;
        q.queryCount = 4;
        check(vkCreateQueryPool(device, &q, nullptr, &timestamps));
        global.actions.push_back([this] { vkDestroyQueryPool(vk.device, timestamps, nullptr); });
    }
    VkDescriptorSetLayoutBinding slots[10]{};
    for (unsigned i = 0; i < 10; ++i) {
        slots[i].binding = i;
        slots[i].descriptorCount = 1;
        slots[i].stageFlags = VK_SHADER_STAGE_ALL;
        slots[i].descriptorType = i == 8   ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                  : i == 9 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                           : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    }
    VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    si.bindingCount = 10;
    si.pBindings = slots;
    check(vkCreateDescriptorSetLayout(device, &si, nullptr, &sets));
    global.actions.push_back([this] { vkDestroyDescriptorSetLayout(vk.device, sets, nullptr); });
    VkPushConstantRange range{VK_SHADER_STAGE_ALL, 0, sizeof(Draw)};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    li.setLayoutCount = 1;
    li.pSetLayouts = &sets;
    li.pushConstantRangeCount = 1;
    li.pPushConstantRanges = &range;
    check(vkCreatePipelineLayout(device, &li, nullptr, &layout));
    global.actions.push_back([this] { vkDestroyPipelineLayout(vk.device, layout, nullptr); });
    VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 512},
                                    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 512},
                                    {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4096}};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = 512;
    pi.poolSizeCount = 3;
    pi.pPoolSizes = sizes;
    check(vkCreateDescriptorPool(device, &pi, nullptr, &pool));
    global.actions.push_back([this] { vkDestroyDescriptorPool(vk.device, pool, nullptr); });
    auto sampler = [&](VkFilter filter, VkSamplerAddressMode address, bool compare = false) {
        VkSamplerCreateInfo ci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        ci.magFilter = ci.minFilter = filter;
        ci.mipmapMode =
            filter == VK_FILTER_LINEAR ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        ci.maxLod = VK_LOD_CLAMP_NONE;
        ci.addressModeU = ci.addressModeV = ci.addressModeW = address;
        ci.compareEnable = compare;
        ci.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        ci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        VkSampler result;
        check(vkCreateSampler(device, &ci, nullptr, &result));
        global.actions.push_back([device, result] { vkDestroySampler(device, result, nullptr); });
        return result;
    };
    linear = sampler(VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    nearest = sampler(VK_FILTER_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    repeat = sampler(VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_REPEAT);
    comparison = sampler(VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, true);
    uniform = vk.buffer(global, sizeof(Frame), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true);
    shadow = vk.image(global, z32, {4096, 4096, 1}, depthTarget);
    uint32_t pixel = ~0u;
    white = upload(global, &pixel, 1, 1, rgba, 4);
    std::mt19937 rng(42);
    std::uniform_real_distribution<float> random(0, 1);
    glm::vec4 directions[16];
    for (auto &v : directions) {
        float angle = random(rng) * 6.283185f;
        v = {cos(angle), sin(angle), 0, 0};
    }
    noise = upload(global, directions, 4, 4, VK_FORMAT_R32G32B32A32_SFLOAT, 16);
    for (int i = 0; i < 32; ++i) {
        glm::vec3 ray(random(rng) * 2 - 1, random(rng) * 2 - 1, random(rng));
        float t = float(i % 16) / 16;
        frame.samples[i] = glm::vec4(glm::normalize(ray) * random(rng) * (.1f + .9f * t * t), 0);
    }
    buildPipeline("shadow_depth", {}, true, 1);
    buildPipeline("voxel", {}, false, 3);
    buildPipeline("gbuffer", {std::begin(formats), std::end(formats)}, true, 5);
    buildPipeline("transparent", {hdr}, true, 2);
    buildPipeline("ssao", {r8});
    buildPipeline("ssao_blur", {r8});
    buildPipeline("final_composite", {hdr});
    buildPipeline("ssr", {hdr}, false, 0, true);
    buildPipeline("copy", {vk.outputFormat});
    buildPipeline("taa", {hdr});
    buildPipeline("fxaa", {hdr});
    for (auto name : {"clear_grid", "cascade", "filter_probes"}) {
        auto module = vk.shader(std::string(name) + ".comp");
        VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.layout = layout;
        ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                    nullptr,
                    0,
                    VK_SHADER_STAGE_COMPUTE_BIT,
                    module,
                    "main"};
        auto status = vkCreateComputePipelines(device, {}, 1, &ci, nullptr, &pipelines[name]);
        vkDestroyShaderModule(device, module, nullptr);
        check(status);
        global.actions.push_back([device, p = pipelines[name]] { vkDestroyPipeline(device, p, nullptr); });
    }
    resize();
}
Renderer::~Renderer() { vkDeviceWaitIdle(vk.device); }

void Renderer::buildPipeline(const std::string &name, std::vector<VkFormat> colors, bool useDepth,
                             unsigned attributes, bool blend) {
    std::vector<VkPipelineShaderStageCreateInfo> stages;
    Resources modules;
    auto add = [&](std::string file, VkShaderStageFlagBits type) {
        auto module = vk.shader(file);
        modules.actions.push_back([this, module] { vkDestroyShaderModule(vk.device, module, nullptr); });
        stages.push_back(
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, type, module, "main"});
    };
    add(attributes ? name + ".vert" : "fullscreen.vert", VK_SHADER_STAGE_VERTEX_BIT);
    if (name == "voxel")
        add("voxel.geom", VK_SHADER_STAGE_GEOMETRY_BIT);
    add(name + ".frag", VK_SHADER_STAGE_FRAGMENT_BIT);
    VkVertexInputBindingDescription stream{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
    constexpr auto xyz = VK_FORMAT_R32G32B32_SFLOAT;
    VkVertexInputAttributeDescription attr[] = {{0, 0, xyz, offsetof(Vertex, Position)},
                                                {1, 0, xyz, offsetof(Vertex, Normal)},
                                                {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, TexCoords)},
                                                {3, 0, xyz, offsetof(Vertex, Tangent)},
                                                {4, 0, xyz, offsetof(Vertex, Bitangent)}};
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    if (attributes) {
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &stream;
        vi.vertexAttributeDescriptionCount = attributes;
        vi.pVertexAttributeDescriptions = attr;
    }
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.scissorCount = vp.viewportCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = ds.depthWriteEnable = useDepth;
    ds.depthCompareOp = VK_COMPARE_OP_LESS;
    std::vector<VkPipelineColorBlendAttachmentState> attachments(colors.size());
    for (auto &a : attachments) {
        a.colorWriteMask = 15;
        a.blendEnable = blend;
        a.srcColorBlendFactor = a.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        a.dstColorBlendFactor = a.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    }
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = attachments.size();
    cb.pAttachments = attachments.data();
    VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = states;
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = colors.size();
    rendering.pColorAttachmentFormats = colors.data();
    if (useDepth)
        rendering.depthAttachmentFormat = z32;
    VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rendering};
    ci.stageCount = stages.size();
    ci.pStages = stages.data();
    ci.layout = layout;
    ci.pVertexInputState = &vi;
    ci.pInputAssemblyState = &ia;
    ci.pViewportState = &vp;
    ci.pRasterizationState = &rs;
    ci.pMultisampleState = &ms;
    ci.pDepthStencilState = &ds;
    ci.pColorBlendState = &cb;
    ci.pDynamicState = &dynamic;
    check(vkCreateGraphicsPipelines(vk.device, {}, 1, &ci, nullptr, &pipelines[name]));
    global.actions.push_back([this, p = pipelines[name]] { vkDestroyPipeline(vk.device, p, nullptr); });
}

void Renderer::resetSets() {
    descriptors.clear();
    check(vkResetDescriptorPool(vk.device, pool, 0));
}

void Renderer::resize() {
    vk.wait();
    resetSets();
    screen.clear();
    frames = 0;
    VkExtent3D size{vk.extent.width, vk.extent.height, 1};
    for (int i = 0; i < 6; ++i)
        g[i] = vk.image(screen, formats[i], size, target);
    depth = vk.image(screen, z32, size, depthTarget);
    ao = vk.image(screen, r8, size, target);
    blur = vk.image(screen, r8, size, target);
    lit = vk.image(screen, hdr, size, target | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    background = vk.image(screen, hdr, size, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    for (auto &h : history)
        h = vk.image(screen, hdr, size, target);
    if (!vk.surface)
        readback = vk.buffer(screen, size.width * size.height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
}

void Renderer::allocateGrid() {
    vk.wait();
    resetSets();
    volume.clear();
    dirty = true;
    frames = 0;
    grid = 16 + 8 * options.quality;
    unsigned n = grid * 3;
    auto usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    field = vk.image(volume, VK_FORMAT_R32_UINT, {n, n, n}, usage);
    for (auto &a : atlas)
        a = vk.image(volume, hdr, {2 * n, n / 3, n / 3}, usage);
}

Image Renderer::upload(Resources &owner, const void *bytes, unsigned w, unsigned h, VkFormat format,
                       unsigned bpp) {
    Resources temp;
    size_t len = size_t(w) * h * bpp;
    auto staging = vk.buffer(temp, len, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
    memcpy(staging.mapped, bytes, len);
    unsigned levels = bpp > 4 ? 1 : 1 + unsigned(std::log2(std::max(w, h)));
    auto img = vk.image(owner, format, {w, h, 1},
                        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                            VK_IMAGE_USAGE_SAMPLED_BIT,
                        levels);
    vk.begin();
    vk.transition(img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy copy{};
    copy.imageExtent = img.size;
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    vkCmdCopyBufferToImage(vk.cmd, staging.handle, img.handle, img.layout, 1, &copy);
    for (unsigned level = 1; level < levels; ++level) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = img.handle;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 1, 0, 1};
        b.oldLayout = img.layout;
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(vk.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &b);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
        blit.srcOffsets[1] = {int(w), int(h), 1};
        w = std::max(1u, w / 2);
        h = std::max(1u, h / 2);
        blit.dstOffsets[1] = {int(w), int(h), 1};
        vkCmdBlitImage(vk.cmd, img.handle, b.newLayout, img.handle, img.layout, 1, &blit, VK_FILTER_LINEAR);
        std::swap(b.oldLayout, b.newLayout);
        std::swap(b.srcAccessMask, b.dstAccessMask);
        vkCmdPipelineBarrier(vk.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &b);
    }
    vk.transition(img, readOnly);
    vk.submit();
    vk.wait();
    return img;
}

void Renderer::load(int id) {
    vk.wait();
    resetSets();
    assets.clear();
    textures.clear();
    objects.clear();
    options.scene = id;
    scene = std::make_unique<Scene>(static_cast<Scene::SceneType>(id));
    options.reflections = scene->reflections();
    options.sky = scene->hasSky();
    options.skyLight = options.sky ? .3f : 0.f;
    auto texture = [&](Texture *t) -> Image * {
        if (!t)
            return &white;
        auto [it, created] = textures.try_emplace(t);
        if (created) {
            it->second = upload(assets, t->pixels.data(), t->width, t->height, t->nrChannels == 1 ? r8 : rgba,
                                t->nrChannels);
            std::vector<unsigned char>().swap(t->pixels);
        }
        return &it->second;
    };
    std::map<Mesh *, unsigned> offsets;
    unsigned count = 0;
    for (auto &entity : scene->entities) {
        auto *mc = entity->getComponent<MeshComponent>();
        auto *transform = entity->getComponent<TransformComponent>();
        if (!mc || !mc->mesh || !transform)
            continue;
        auto [it, created] = offsets.emplace(mc->mesh, count);
        if (created)
            count += mc->mesh->vertices.size();
        Object o{entity.get(), mc->mesh, {}, {}, false, it->second};
        auto *component = entity->getComponent<MaterialComponent>();
        Material fallback(mc->color);
        auto &m = component && component->material ? *component->material : fallback;
        o.glass = m.isTransparent();
        o.castsShadow = m.castsShadow;
        o.maps = {texture(m.albedoMap), texture(m.normalMap), texture(m.roughnessMap), texture(m.metallicMap),
                  texture(m.aoMap),     texture(m.heightMap), texture(m.emissionMap)};
        int flags = (m.albedoMap ? 1 : 0) | (m.metallicMap ? 2 : 0) | (m.emissionMap ? 4 : 0) |
                    (m.normalMap ? 8 : 0) | (m.roughnessMap ? 16 : 0) | (m.heightMap ? 32 : 0) |
                    (m.aoMap ? 64 : 0);
        o.push = {transform->getModelMatrix(), glm::vec4(m.baseColor, m.roughness),
                  glm::vec4(m.emission, m.metallic), glm::vec4(m.tiling, m.heightScale, float(flags)),
                  glm::vec4(m.transmission, m.opacity, m.ior, m.alphaCutoff)};
        objects.push_back(o);
    }
    if (!count)
        throw std::runtime_error("No scene geometry. Run from the repository root.");
    Resources temp;
    auto len = count * sizeof(Vertex);
    auto staging = vk.buffer(temp, len, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
    for (auto [mesh, offset] : offsets)
        memcpy(static_cast<Vertex *>(staging.mapped) + offset, mesh->vertices.data(),
               mesh->vertices.size() * sizeof(Vertex));
    vertices =
        vk.buffer(assets, len, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
    vk.begin();
    VkBufferCopy copy{0, 0, len};
    vkCmdCopyBuffer(vk.cmd, staging.handle, vertices.handle, 1, &copy);
    vk.barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT);
    vk.submit();
    vk.wait();
    frame.volume = glm::vec4(0);
    dirty = true;
    frames = 0;
}

void Renderer::fitScene() {
    glm::vec3 lo(1e30f), hi(-1e30f);
    for (auto &o : objects) {
        if (o.glass)
            continue;
        auto &m = o.push.model;
        glm::vec3 c = m * glm::vec4(o.mesh->boundsCenter, 1);
        glm::vec3 r(0), halfSize = (o.mesh->boundsMax - o.mesh->boundsMin) * .5f;
        for (int i = 0; i < 3; ++i)
            r += glm::abs(glm::vec3(m[i])) * halfSize[i];
        lo = glm::min(lo, c - r);
        hi = glm::max(hi, c + r);
    }
    glm::vec3 start(frame.volume);
    if (frame.volume.w > 0 && glm::all(glm::greaterThanEqual(lo, start)) &&
        glm::all(glm::lessThanEqual(hi, start + frame.volume.w)))
        return;
    auto size = hi - lo;
    float span = std::max({size.x, size.y, size.z, .01f}) * 1.14f;
    frame.volume = glm::vec4((lo + hi - span) * .5f, span);
}

// Descriptors are immutable until a resource group is replaced after its fence.
void Renderer::bind(std::initializer_list<Image *> inputs, Image *storage, bool dispatch) {
    std::array<VkImageView, 9> key{};
    int i = 0;
    for (auto *img : inputs)
        key[i++] = img->view;
    if (storage)
        key[8] = storage->view;
    auto [it, created] = descriptors.try_emplace(key);
    auto &set = it->second;
    if (created) {
        VkDescriptorSetAllocateInfo a{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        a.descriptorPool = pool;
        a.descriptorSetCount = 1;
        a.pSetLayouts = &sets;
        check(vkAllocateDescriptorSets(vk.device, &a, &set));
        VkDescriptorImageInfo images[10]{};
        VkDescriptorBufferInfo globals{uniform.handle, 0, sizeof(Frame)};
        VkWriteDescriptorSet writes[10]{};
        for (unsigned slot = 0; slot < 10; ++slot) {
            auto &w = writes[slot];
            w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet = set;
            w.dstBinding = slot;
            w.descriptorCount = 1;
            if (slot == 8) {
                w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
                w.pBufferInfo = &globals;
            } else if (slot == 9) {
                w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                images[slot] = {VK_NULL_HANDLE, (storage ? storage : &field)->view, general};
                w.pImageInfo = &images[slot];
            } else {
                Image *img = slot < inputs.size() ? inputs.begin()[slot] : &white;
                auto sampler = img == &shadow                                  ? comparison
                               : img == &field || img == &g[2] || img == &g[5] ? nearest
                               : img->layout == readOnly                       ? repeat
                                                                               : linear;
                images[slot] = {sampler, img->view, img->layout};
                w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                w.pImageInfo = &images[slot];
            }
        }
        vkUpdateDescriptorSets(vk.device, 10, writes, 0, nullptr);
    }
    vkCmdBindDescriptorSets(vk.cmd,
                            dispatch ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS,
                            layout, 0, 1, &set, 0, nullptr);
}

void Renderer::begin(const char *name, std::initializer_list<Image *> colors, Image *z, bool load,
                     bool flip) {
    VkRenderingAttachmentInfo targets[6]{}, depthInfo{};
    VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
    info.layerCount = 1;
    auto &size = info.renderArea.extent;
    size = {unsigned(grid * 6), unsigned(grid * 6)};
    auto attachment = [&](VkRenderingAttachmentInfo &out, Image &img, bool preserve) {
        size = {img.size.width, img.size.height};
        vk.transition(img, flip ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : general);
        out.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        out.imageView = img.view;
        out.imageLayout = img.layout;
        out.loadOp = preserve ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
        out.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    };
    for (auto *img : colors)
        attachment(targets[info.colorAttachmentCount++], *img, load);
    info.pColorAttachments = targets;
    if (z) {
        attachment(depthInfo, *z, false);
        depthInfo.clearValue.depthStencil = {1, 0};
        info.pDepthAttachment = &depthInfo;
    }
    vkCmdBeginRendering(vk.cmd, &info);
    VkViewport viewport{
        0, flip ? float(size.height) : 0, float(size.width), float(size.height) * (flip ? -1 : 1), 0, 1};
    vkCmdSetViewport(vk.cmd, 0, 1, &viewport);
    vkCmdSetScissor(vk.cmd, 0, 1, &info.renderArea);
    vkCmdBindPipeline(vk.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines.at(name));
}
void Renderer::end() {
    vkCmdEndRendering(vk.cmd);
    vk.barrier(VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, all);
}
void Renderer::fullscreen(const char *name, Image &dst, std::initializer_list<Image *> inputs, bool load) {
    begin(name, {&dst}, nullptr, load);
    bind(inputs);
    vkCmdDraw(vk.cmd, 3, 1, 0, 0);
    end();
}
void Renderer::drawObjects(const char *name) {
    std::string pass(name);
    bool glass = pass == "transparent";
    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(vk.cmd, 0, 1, &vertices.handle, &offset);
    for (auto &o : objects) {
        if (o.glass != glass || (pass == "shadow_depth" && !o.castsShadow))
            continue;
        auto &m = o.maps;
        if (pass == "gbuffer")
            bind({m[0], m[1], m[2], m[3], m[4], m[5], m[6]});
        else if (pass == "voxel")
            bind({m[0], m[3], m[6], &shadow}, &field);
        else if (glass)
            bind({&background, &g[0]});
        else
            bind({});
        vkCmdPushConstants(vk.cmd, layout, VK_SHADER_STAGE_ALL, 0, sizeof(Draw), &o.push);
        vkCmdDraw(vk.cmd, o.mesh->vertices.size(), 1, o.first, 0);
    }
}
void Renderer::solve() {
    auto dispatch = [&](const char *pipeline, glm::ivec4 config, unsigned x, unsigned y) {
        vkCmdBindPipeline(vk.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines.at(pipeline));
        vkCmdPushConstants(vk.cmd, layout, VK_SHADER_STAGE_ALL, 0, sizeof(config), &config);
        vkCmdDispatch(vk.cmd, (x + 3) / 4, (y + 3) / 4, (y + 3) / 4);
    };
    bind({}, &field, true);
    dispatch("clear_grid", {}, 3 * grid, 3 * grid);
    vk.barrier(compute, fragment);
    begin("voxel", {});
    drawObjects("voxel");
    end();
    for (int i = 3; i >= 0; --i) {
        int n = grid >> i;
        bind({&field, &atlas[1 - (i & 1)]}, &atlas[i & 1], true);
        dispatch("cascade", {n, i, i == 3, 0}, i == 0 ? n : n * 6, grid);
        vk.barrier(compute, compute);
    }
    for (int i = 0; i < 3; ++i) {
        bind({&field, &atlas[i & 1]}, &atlas[1 - (i & 1)], true);
        dispatch("filter_probes", {i, 0, 0, 0}, grid, grid);
        vk.barrier(compute, i == 2 ? fragment : compute);
    }
    ++builds;
}

void Renderer::collectTimers() {
    vk.wait();
    if (!pending)
        return;
    uint64_t times[4];
    const unsigned count = measuredGI ? 4 : 2;
    check(vkGetQueryPoolResults(vk.device, timestamps, 0, count, sizeof(times), times, sizeof(uint64_t),
                                VK_QUERY_RESULT_64_BIT));
    const auto mask = UINT64_MAX >> (64 - vk.timestampBits);
    auto ms = [&](int start) {
        return double((times[start + 1] - times[start]) & mask) * vk.timestampPeriod / 1e6;
    };
    gpuMs = ms(0);
    if (measuredGI)
        giMs = ms(2);
    pending = false;
}

bool Renderer::render(float dt, bool hud, bool capture) {
    collectTimers();
    if (grid != 16 + 8 * options.quality)
        allocateGrid();
    if (!vk.acquire())
        return false;
    const auto &camera = scene->camera;
    const auto w = vk.extent.width, h = vk.extent.height;
    if (options.aa != previous.aa || options.indirect != previous.indirect || options.gi != previous.gi ||
        options.reflections != previous.reflections || options.light != previous.light)
        frames = 0;
    if (options.gi && !previous.gi)
        dirty = true;
    previous = options;
    auto view = camera.getViewMatrix();
    auto projection = glm::perspective(glm::radians(options.fov), float(w) / h, .1f, 100.f);
    frame.previousView = frames ? frame.view : view;
    frame.previousProjection = frames ? frame.projection : projection;
    frame.view = view;
    frame.projection = projection;
    frame.invView = glm::inverse(view);
    frame.invProjection = glm::inverse(projection);
    glm::vec4 light(0, 3, 0, 5);
    glm::vec3 color(0);
    for (auto &e : scene->entities) {
        if (auto *b = e->getComponent<Behaviour>())
            b->Update(dt);
        if (auto *l = e->getComponent<LightComponent>()) {
            light =
                glm::vec4(scene->lightPosition(e->getComponent<TransformComponent>()->position), l->radius);
            if (options.light)
                color = l->intensity * l->color;
        }
    }
    bool glass = false;
    for (auto &o : objects) {
        auto model = o.entity->getComponent<TransformComponent>()->getModelMatrix();
        if (!o.glass && o.push.model != model)
            dirty = true;
        o.push.model = model;
        glass |= o.glass;
    }
    dirty |= light != frame.light || color != glm::vec3(frame.color) || options.skyLight != frame.eye.w;
    frame.sun = glm::vec4(scene->hasSun(), scene->haze, options.aa == 2 ? frames % 8 : 0, 0);
    frame.light = light;
    frame.color = glm::vec4(color, options.gi ? options.strength : 0);
    frame.eye = glm::vec4(camera.position, options.skyLight);
    frame.options = glm::vec4(options.indirect, options.sky, options.ao, 0);
    frame.screen = glm::vec4(1.f / w, 1.f / h, options.refraction, float(frames));
    if (dirty) {
        fitScene();
        float width = scene->shadowWidth();
        glm::vec3 p(light);
        float dist = glm::length(p);
        auto direction = dist > 1e-5f ? -p / dist : glm::vec3(0, -1, 0);
        auto up = std::abs(direction.y) > .99f ? glm::vec3(0, 0, -1) : glm::vec3(0, 1, 0);
        frame.shadow =
            glm::ortho(-width, width, -width, width, std::max(.5f, dist * .05f), dist + width + 5.f) *
            glm::lookAt(p, p + direction, up);
    }
    memcpy(uniform.mapped, &frame, sizeof(frame));
    vk.begin();
    if (timestamps) {
        vkCmdResetQueryPool(vk.cmd, timestamps, 0, 4);
        vkCmdWriteTimestamp(vk.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, timestamps, 0);
        measuredGI = dirty && options.gi;
    }
    vk.transition(field, general);
    for (auto &a : atlas)
        vk.transition(a, general);
    for (auto &img : history)
        vk.transition(img, general);
    vk.transition(blur, general);
    if (dirty) {
        begin("shadow_depth", {}, &shadow);
        drawObjects("shadow_depth");
        end();
        if (options.gi) {
            if (timestamps)
                vkCmdWriteTimestamp(vk.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timestamps, 2);
            solve();
            if (timestamps)
                vkCmdWriteTimestamp(vk.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timestamps, 3);
        }
        dirty = false;
    }
    begin("gbuffer", {&g[0], &g[1], &g[2], &g[3], &g[4], &g[5]}, &depth);
    drawObjects("gbuffer");
    end();
    if (options.ao) {
        fullscreen("ssao", ao, {&g[0], &g[1], &noise});
        fullscreen("ssao_blur", blur, {&ao, &g[0], &g[1]});
    }
    fullscreen("final_composite", lit, {&g[0], &g[1], &g[2], &g[4], &g[5], &shadow, &atlas[1], &blur});
    auto snapshot = [&] {
        vk.transition(lit, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        vk.transition(background, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageCopy region{};
        region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.extent = lit.size;
        vkCmdCopyImage(vk.cmd, lit.handle, lit.layout, background.handle, background.layout, 1, &region);
        vk.transition(background, general);
        vk.transition(lit, general);
    };
    if (options.reflections && !options.indirect) {
        snapshot();
        fullscreen("ssr", lit, {&g[0], &g[1], &g[2], &background, &g[5]}, true);
    }
    if (glass && !options.indirect) {
        snapshot();
        begin("transparent", {&lit}, &depth, true);
        drawObjects("transparent");
        end();
    }
    Image *output = &lit;
    if (options.aa == 2) {
        output = &history[frames & 1];
        fullscreen("taa", *output, {&lit, &history[1 - (frames & 1)], &g[3], &g[0]});
    } else if (options.aa == 1) {
        output = &history[0];
        fullscreen("fxaa", *output, {&lit});
    }
    auto &targetImage = vk.targets[vk.index];
    begin("copy", {&targetImage}, nullptr, false, true);
    bind({output});
    vkCmdDraw(vk.cmd, 3, 1, 0, 0);
    if (hud)
        ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), vk.cmd);
    end();
    // Exclude the optional capture transfer and presentation from GPU timing.
    if (timestamps) {
        vkCmdWriteTimestamp(vk.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timestamps, 1);
        pending = true;
    }
    if (vk.surface)
        vk.transition(targetImage, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    else if (capture) {
        vk.transition(targetImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy copy{};
        copy.imageExtent = targetImage.size;
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        vkCmdCopyImageToBuffer(vk.cmd, targetImage.handle, targetImage.layout, readback.handle, 1, &copy);
    }
    ++frames;
    return vk.submit(vk.surface != VK_NULL_HANDLE);
}
void Renderer::save(const std::string &path) {
    vk.wait();
    auto *p = static_cast<unsigned char *>(readback.mapped);
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << vk.extent.width << " " << vk.extent.height << "\n255\n";
    size_t count = vk.extent.width * vk.extent.height;
    int minValue = 255, maxValue = 0;
    for (size_t i = 0; i < count; ++i, p += 4) {
        minValue = std::min(minValue, int(p[0]));
        maxValue = std::max(maxValue, int(p[0]));
        out.write(reinterpret_cast<const char *>(p), 3);
    }
    if (!out)
        throw std::runtime_error("Failed to write " + path);
    if (maxValue - minValue < 4)
        throw std::runtime_error("Empty render");
}
