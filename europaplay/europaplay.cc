#include "../europatrack/pvs/rgnv.hpp"
#include "../trinity/vk_mem_alloc.h"
#include <array>

#ifdef _WIN32
#define RACE_API extern "C" __declspec(dllexport)
#else
#define RACE_API extern "C"
#endif
extern "C" int trinity_glsl_to_spv(const char *, const char *);

namespace rgnv {
using Point = array<float, 4>;
using Span = array<Word, 2>;
constexpr Word batchSize = 256, maxGroups = 16384;
constexpr Word outputBytes = 80 + maxGroups * batchSize * 12;

struct Camera {
    float view[16], lens[4];
    Word width, height, groups, first;
    Word ends[4], bases[4];
};
static_assert(sizeof(Camera) == 128);

void check(VkResult result) {
    if (result != VK_SUCCESS)
        throw runtime_error("Vulkan returned " + to_string(result));
}
struct Buffer {
    VkBuffer handle = {};
    VmaAllocation memory = {};
    size_t size = 0;
};

struct Scene {
    VmaAllocator allocator;
    VkDevice dev;
    string dir, cache, name;
    Routes road;
    vector<Region> layout;
    Word passes, meshes = 0;
    Word faces() const { return indices.size() / 3; }
    vector<Point> vertices;
    vector<Word> indices, seeds;
    vector<Span> slots, groups;
    Word starts[4] = {};
    Camera camera = {};

    Buffer buffers[9] = {}, staging;
    VkDescriptorSetLayout bindings = {};
    VkDescriptorPool pool = {};
    VkDescriptorSet set = {};
    VkPipelineLayout pipelineLayout = {};
    VkPipeline draw = {}, reduce = {}, test = {}, scan = {}, emit = {};
    VkSampler sampler = {};
    VkRenderPass pass = {};
    VkFramebuffer frame = {};
    VkImage image = {};
    VmaAllocation depthMemory = {};
    VkImageView view = {};
    VkExtent2D extent = {};
    bool failed = false;

    Scene(VmaAllocator owner, const char *folder, const char *compiled, const char *track,
          const float *lines)
        : allocator(owner), dir(folder), cache(compiled), name(track),
          road{lines[0], lines[1], lines[2], lines[3], lines[4], lines[5]},
          layout(road.regions()), passes(name == "Rift" ? 1 : 2) {
        VmaAllocatorInfo info;
        vmaGetAllocatorInfo(allocator, &info);
        dev = info.device;
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(info.physicalDevice, &props);
        const auto &limits = props.limits;
        if (limits.maxComputeWorkGroupInvocations < batchSize ||
            limits.maxComputeWorkGroupSize[0] < batchSize ||
            limits.maxPerStageDescriptorStorageBuffers < 8 ||
            limits.maxDescriptorSetStorageBuffers < 8)
            throw runtime_error("Device limits are too low for RGNV");
        VkFormatProperties format;
        vkGetPhysicalDeviceFormatProperties(info.physicalDevice, VK_FORMAT_D32_SFLOAT,
                                            &format);
        VkFormatFeatureFlags flags = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT |
                     VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        if ((format.optimalTilingFeatures & flags) != flags)
            throw runtime_error("Sampled depth is unavailable");
    }

    void mesh(const float *p, Word n, Word stride, const Word *ids, Word count) {
        require(meshes < 4 && stride >= 3 && count % 3 == 0);
        Word base = vertices.size();
        camera.bases[meshes] = base;
        starts[meshes++] = faces();
        vertices.reserve(vertices.size() + n);
        indices.reserve(indices.size() + count);
        for (Word i = 0; i < n; ++i, p += stride)
            vertices.push_back({p[0], p[1], p[2], 1});
        for (Word i = 0; i < count; ++i)
            indices.push_back(base + ids[i]);
    }

    void load() {
        require(meshes == (passes == 2 ? 4 : 3));
        Format header(*this, *this, 3072, 5, 3);
        Packed packed(header, readFile(dir + "/" + name + ".rgnv"));
        size_t total = 0;
        for (Word i = 0; i < 64 * passes; ++i)
            total += packed.count(i);
        require(total > 0 && total <= 128 * 1024 * 1024 / sizeof(Word));
        seeds.reserve(total);
        // Only ice can hide the scene behind Rift's glass.
        const Word limit = name == "Rift" ? starts[1] : faces();
        for (Word i = 0; i < 64 * passes; ++i) {
            Word start = seeds.size();
            auto data = packed.from(packed.offsets.at(i));
            packed.runs(data, [&](Word first, Word n) {
                for (Word k = 0; k < n && first + k < limit; ++k)
                    seeds.push_back(first + k);
            });
            slots.push_back({start, Word(seeds.size() - start)});
        }
        groups.reserve(maxGroups);
    }

    void release(Buffer &b) {
        if (b.memory)
            vmaDestroyBuffer(allocator, b.handle, b.memory);
        b = {};
    }

    void allocate(Buffer &b, size_t bytes, bool upload = false) {
        VkBufferCreateInfo spec{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        spec.size = bytes;
        spec.usage = upload ? VK_BUFFER_USAGE_TRANSFER_SRC_BIT
                            : VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                  VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo alloc{};
        alloc.usage = upload ? VMA_MEMORY_USAGE_AUTO_PREFER_HOST
                             : VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        if (upload)
            alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
        check(vmaCreateBuffer(allocator, &spec, &alloc, &b.handle, &b.memory, nullptr));
        b.size = bytes;
    }

    void prepare(VkBuffer output) {
        load();
        allocate(buffers[0], vertices.size() * sizeof(Point));
        allocate(buffers[1], indices.size() * sizeof(Word));
        allocate(buffers[2], seeds.size() * sizeof(Word));
        allocate(buffers[3], maxGroups * sizeof(Span));
        allocate(buffers[6], maxGroups * 8 * sizeof(Word));
        allocate(buffers[7], (maxGroups + 1) * sizeof(Word));
        buffers[8] = {output, {}, outputBytes};
        allocate(staging, buffers[0].size + buffers[1].size + buffers[2].size, true);
        void *dst;
        check(vmaMapMemory(allocator, staging.memory, &dst));
        const void *src[] = {vertices.data(), indices.data(), seeds.data()};
        for (int i = 0; i < 3; ++i) {
            memcpy(dst, src[i], buffers[i].size);
            dst = static_cast<char *>(dst) + buffers[i].size;
        }
        vmaFlushAllocation(allocator, staging.memory, 0, VK_WHOLE_SIZE);
        vmaUnmapMemory(allocator, staging.memory);
        vector<Point>().swap(vertices);
        vector<Word>().swap(indices);
        vector<Word>().swap(seeds);
        descriptors();
        pipelines();
    }

    void upload(VkCommandBuffer cmd) {
        VkDeviceSize at = 0;
        for (int i = 0; i < 3; ++i) {
            VkBufferCopy copy{at, 0, buffers[i].size};
            vkCmdCopyBuffer(cmd, staging.handle, buffers[i].handle, 1, &copy);
            at += copy.size;
        }
    }

    void descriptors() {
        VkDescriptorSetLayoutBinding slots[9]{};
        for (int i = 0; i < 9; ++i) {
            auto &b = slots[i];
            b.binding = i;
            b.descriptorType = i == 4 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                      : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            b.descriptorCount = 1;
            b.stageFlags = i == 2 ? 0 : VK_SHADER_STAGE_COMPUTE_BIT;
            if (i < 3)
                b.stageFlags |= VK_SHADER_STAGE_VERTEX_BIT;
        }
        VkDescriptorSetLayoutCreateInfo spec{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        spec.bindingCount = 9;
        spec.pBindings = slots;
        check(vkCreateDescriptorSetLayout(dev, &spec, nullptr, &bindings));
        VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 8},
                                        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}};
        VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pi.maxSets = 1;
        pi.poolSizeCount = 2;
        pi.pPoolSizes = sizes;
        check(vkCreateDescriptorPool(dev, &pi, nullptr, &pool));
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &bindings;
        check(vkAllocateDescriptorSets(dev, &ai, &set));
        VkPushConstantRange range{
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Camera)};
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount = 1;
        layout.pSetLayouts = &bindings;
        layout.pushConstantRangeCount = 1;
        layout.pPushConstantRanges = &range;
        check(vkCreatePipelineLayout(dev, &layout, nullptr, &pipelineLayout));
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.addressModeU = si.addressModeV = si.addressModeW =
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        check(vkCreateSampler(dev, &si, nullptr, &sampler));
    }

    VkShaderModule shader(string file) {
        string src = dir + "/" + file;
        auto data = readFile(src);
        auto key = crc32_z(0, data.data(), data.size());
        string dst = cache + "/rgnv-" + to_string(key) + "-" + file + ".spv";
        if (!ifstream(dst).good() && trinity_glsl_to_spv(src.c_str(), dst.c_str()) != 0)
            throw runtime_error("Could not compile " + file);
        auto code = readFile(dst);
        require(code.size() % 4 == 0);
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize = code.size();
        info.pCode = reinterpret_cast<const Word *>(code.data());
        VkShaderModule mod;
        check(vkCreateShaderModule(dev, &info, nullptr, &mod));
        return mod;
    }

    VkPipeline compute(const char *file) {
        VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        info.layout = pipelineLayout;
        info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        info.stage.pName = "main";
        info.stage.module = shader(file);
        VkPipeline p;
        auto result =
            vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &info, nullptr, &p);
        vkDestroyShaderModule(dev, info.stage.module, nullptr);
        check(result);
        return p;
    }

    void pipelines() {
        VkAttachmentDescription attachment{};
        attachment.format = VK_FORMAT_D32_SFLOAT;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pDepthStencilAttachment = &ref;
        VkSubpassDependency dep{};
        dep.srcSubpass = 0;
        dep.dstSubpass = VK_SUBPASS_EXTERNAL;
        dep.srcStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dep.dstStageMask = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        dep.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dep.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rp.attachmentCount = rp.subpassCount = rp.dependencyCount = 1;
        rp.pAttachments = &attachment;
        rp.pSubpasses = &subpass;
        rp.pDependencies = &dep;
        check(vkCreateRenderPass(dev, &rp, nullptr, &pass));

        VkPipelineVertexInputStateCreateInfo vertex{
            VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo input{
            VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        input.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{
            VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{
            VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo samples{
            VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo depth{
            VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depth.depthTestEnable = depth.depthWriteEnable = VK_TRUE;
        depth.depthCompareOp = VK_COMPARE_OP_LESS;
        VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{
            VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = 2;
        dynamic.pDynamicStates = states;
        VkPipelineShaderStageCreateInfo stage{
            VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stage.stage = VK_SHADER_STAGE_VERTEX_BIT;
        stage.module = shader("depth.vert");
        stage.pName = "main";
        VkGraphicsPipelineCreateInfo info{
            VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        info.stageCount = 1;
        info.pStages = &stage;
        info.pVertexInputState = &vertex;
        info.pInputAssemblyState = &input;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &samples;
        info.pDepthStencilState = &depth;
        info.pDynamicState = &dynamic;
        info.layout = pipelineLayout;
        info.renderPass = pass;
        auto result =
            vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &info, nullptr, &draw);
        vkDestroyShaderModule(dev, stage.module, nullptr);
        check(result);
        reduce = compute("reduce.comp");
        test = compute("test.comp");
        scan = compute("scan.comp");
        emit = compute("emit.comp");
    }

    void closeImage() {
        vkDestroyFramebuffer(dev, frame, nullptr);
        vkDestroyImageView(dev, view, nullptr);
        if (image)
            vmaDestroyImage(allocator, image, depthMemory);
        frame = {};
        image = {};
        view = {};
        release(buffers[5]);
    }
    void resize(Word width, Word height) {
        if (width <= extent.width && height <= extent.height)
            return;
        if (frame) {
            check(vkDeviceWaitIdle(dev));
            closeImage();
        }
        extent = {max(extent.width, width), max(extent.height, height)};
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.format = VK_FORMAT_D32_SFLOAT;
        ci.extent = {extent.width, extent.height, 1};
        ci.mipLevels = ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.usage =
            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        VmaAllocationCreateInfo alloc{};
        alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        check(vmaCreateImage(allocator, &ci, &alloc, &image, &depthMemory, nullptr));
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = ci.format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        check(vkCreateImageView(dev, &vi, nullptr, &view));
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = pass;
        fi.attachmentCount = 1;
        fi.pAttachments = &view;
        fi.width = extent.width;
        fi.height = extent.height;
        fi.layers = 1;
        check(vkCreateFramebuffer(dev, &fi, nullptr, &frame));
        allocate(buffers[5], extent.width * extent.height / 4);

        VkDescriptorBufferInfo buf[9]{};
        VkDescriptorImageInfo img{sampler, view,
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet writes[9]{};
        for (int i = 0; i < 9; ++i) {
            auto &w = writes[i];
            w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet = set;
            w.dstBinding = i;
            w.descriptorCount = 1;
            if (i == 4) {
                w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                w.pImageInfo = &img;
            } else {
                buf[i] = {buffers[i].handle, 0, buffers[i].size};
                w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                w.pBufferInfo = &buf[i];
            }
        }
        vkUpdateDescriptorSets(dev, 9, writes, 0, nullptr);
    }

    ~Scene() {
        if (frame)
            vkDeviceWaitIdle(dev);
        closeImage();
        for (auto pipe : {draw, reduce, test, scan, emit})
            vkDestroyPipeline(dev, pipe, nullptr);
        vkDestroyRenderPass(dev, pass, nullptr);
        vkDestroyDescriptorPool(dev, pool, nullptr);
        vkDestroyPipelineLayout(dev, pipelineLayout, nullptr);
        vkDestroyDescriptorSetLayout(dev, bindings, nullptr);
        vkDestroySampler(dev, sampler, nullptr);
        for (auto &b : buffers)
            release(b);
        release(staging);
    }

    void ranges(Word part, const Word *runs, Word n) {
        if (part == 0)
            groups.clear();
        for (Word k = 0; k < n; k += 3) {
            Word first = starts[part] + runs[k + 1] / 3;
            Word end = first + runs[k + 2] / 3;
            for (Word i = first; i < end; i += batchSize)
                groups.push_back({i, min(end - i, batchSize)});
        }
        for (Word i = part; i < 4; ++i)
            camera.ends[i] = groups.size();
    }

    void record(VkCommandBuffer cmd, Span seed, Word width, Word height,
                const float *viewMatrix, const float *lens) {
        VkExtent2D size{(width + 3) & ~3u, (height + 3) & ~3u};
        resize(max(size.width, 832u), max(size.height, 468u));
        memcpy(camera.view, viewMatrix, sizeof(camera.view));
        camera.lens[0] = lens[0];
        camera.lens[1] = lens[5];
        camera.lens[2] = lens[10];
        camera.lens[3] = lens[14];
        camera.width = width;
        camera.height = height;
        camera.groups = groups.size();
        camera.first = seed[0];
        vkCmdPushConstants(cmd, pipelineLayout,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_COMPUTE_BIT, 0,
                           sizeof(camera), &camera);
        constexpr size_t step = 65536 / sizeof(Span);
        for (size_t i = 0; i < groups.size(); i += step)
            vkCmdUpdateBuffer(cmd, buffers[3].handle, i * sizeof(Span),
                              min(groups.size() - i, step) * sizeof(Span),
                              groups.data() + i);
        VkClearValue clear{};
        clear.depthStencil.depth = 1;
        VkRenderPassBeginInfo pi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        pi.renderPass = pass;
        pi.framebuffer = frame;
        pi.renderArea.extent = size;
        pi.clearValueCount = 1;
        pi.pClearValues = &clear;
        vkCmdBeginRenderPass(cmd, &pi, VK_SUBPASS_CONTENTS_INLINE);
        VkViewport vp{0, 0, float(width), float(height), 0, 1};
        VkRect2D scissor{{0, 0}, {width, height}};
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, draw);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0,
                                1, &set, 0, nullptr);
        vkCmdDraw(cmd, seed[1] * 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);

        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0, 1,
                                &set, 0, nullptr);
        auto dispatch = [&](VkPipeline p, Word x, Word y) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p);
            vkCmdDispatch(cmd, x, y, 1);
            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            barrier.srcAccessMask =
                VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask =
                p == emit ? VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_INDEX_READ_BIT
                          : VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            vkCmdPipelineBarrier(cmd,
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                                     VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 p == emit ? VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT |
                                                 VK_PIPELINE_STAGE_VERTEX_INPUT_BIT
                                           : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 0, 1, &barrier, 0, nullptr, 0, nullptr);
        };
        dispatch(reduce, (width + 63) / 64, (height + 31) / 32);
        dispatch(test, camera.groups, 1);
        dispatch(scan, 1, 1);
        dispatch(emit, camera.groups, 1);
    }
};
} // namespace rgnv

using rgnv::Scene;
using rgnv::Word;
void fallback(const std::exception &e) {
    fprintf(stderr, "RGNV unavailable. Drawing the original tiles. %s\n", e.what());
}
RACE_API Scene *rgnv_open(VmaAllocator allocator, const char *dir, const char *cache,
                          const char *name, const float *road) try {
    return new Scene(allocator, dir, cache, name, road);
} catch (const std::exception &e) {
    fallback(e);
    return nullptr;
}
RACE_API void rgnv_mesh(Scene *s, const float *data, Word n, Word stride, const Word *ids,
                        Word count) try {
    if (!s->failed)
        s->mesh(data, n, stride, ids, count);
} catch (const std::exception &e) {
    s->failed = true;
    fallback(e);
}
RACE_API Word rgnv_bytes() {
    return rgnv::outputBytes;
}
RACE_API int rgnv_prepare(Scene *s, VkBuffer output, VkCommandBuffer cmd) try {
    if (s->failed)
        return 0;
    s->prepare(output);
    s->upload(cmd);
    return 1;
} catch (const std::exception &e) {
    fallback(e);
    return 0;
}
RACE_API void rgnv_uploaded(Scene *s) {
    s->release(s->staging);
}
RACE_API void rgnv_close(Scene *s) {
    delete s;
}
RACE_API void rgnv_ranges(Scene *s, Word part, const Word *runs, Word n) {
    s->ranges(part, runs, n);
}
RACE_API int rgnv_record(Scene *s, VkCommandBuffer cmd, Word pass, Word width,
                         Word height, const float *view, const float *lens, float d,
                         int lower) try {
    if (s->failed || pass >= s->passes || s->groups.empty() ||
        s->groups.size() > rgnv::maxGroups || !width || !height)
        return -1;
    int id = s->road.lookup(s->layout, lower, d);
    if (id < 0)
        return -1;
    s->record(cmd, s->slots[id * s->passes + pass], width, height, view, lens);
    return id;
} catch (const std::exception &e) {
    s->failed = true;
    fallback(e);
    return -1;
}
