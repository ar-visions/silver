#include "../europatrack/pvs/rgnv.hpp"
#include "../trinity/vk_mem_alloc.h"
#include <array>
#include <unordered_map>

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
    vector<Word> detail;
    Word original[4] = {}, extra[4] = {};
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

    void mesh(const float *p, Word n, Word stride, const Word *ids,
              Word count, Word full) {
        require(meshes < 4 && stride >= 3 && count % 3 == 0);
        if (!full) full = count;
        require(full <= count && full % 3 == 0);
        Word base = vertices.size();
        camera.bases[meshes] = base;
        original[meshes] = full / 3;
        extra[meshes] = detail.size() / 3;
        starts[meshes++] = faces();
        vertices.reserve(vertices.size() + n);
        indices.reserve(indices.size() + count);
        for (Word i = 0; i < n; ++i, p += stride)
            vertices.push_back({p[0], p[1], p[2], 1});
        for (Word i = 0; i < full; ++i)
            indices.push_back(base + ids[i]);
        for (Word i = full; i < count; ++i)
            detail.push_back(base + ids[i]);
    }

    Packed visibility(const Format &header) const {
        const auto file = name + ".rgnv";
        try {
            return Packed(header, readFile(dir + "/" + file));
        } catch (const runtime_error &) {
            // Vertex positions can differ across platforms.
            const auto local = cache + "/" + file;
            if (!ifstream(local)) throw;
            return Packed(header, readFile(local));
        }
    }

    void load() {
        require(meshes == (passes == 2 ? 4 : 3));
        Format header(*this, *this, 3072, 5, 3);
        auto packed = visibility(header);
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
        // Cached face numbers refer to the original models.
        for (Word i = 0; i < meshes; ++i) extra[i] += faces();
        indices.insert(indices.end(), detail.begin(), detail.end());
        vector<Word>().swap(detail);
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
        attachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pDepthStencilAttachment = &ref;
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rp.attachmentCount = rp.subpassCount = 1;
        rp.pAttachments = &attachment;
        rp.pSubpasses = &subpass;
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
            Word local = runs[k + 1] / 3;
            Word first = local < original[part] ? starts[part] + local
                : extra[part] + local - original[part];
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

        // The depth test must read this camera's image.
        VkImageMemoryBarrier depth{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        depth.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        depth.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        depth.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depth.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        depth.srcQueueFamilyIndex = depth.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        depth.image = image;
        depth.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cmd,
                             VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                 VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                             0, nullptr, 0, nullptr, 1, &depth);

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
                        Word count, Word full) try {
    if (!s->failed)
        s->mesh(data, n, stride, ids, count, full);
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

// Quintic interpolation keeps the slopes continuous.
RACE_API float land_noise(float x, float y) {
    int ix = int(floor(x)), iy = int(floor(y));
    auto gradient = [=](int a, int b) {
        uint32_t h = uint32_t(a) * 0x8da6b343u ^ uint32_t(b) * 0xd8163841u;
        h = (h ^ (h >> 16)) * 0x7feb352du;
        h ^= h >> 15;
        float u = x-a, v = y-b;
        if (h & 1) u = -u;
        if (h & 2) v = -v;
        return (h & 4) ? .70710678f*(u+v) : (h & 8) ? u : v;
    };
    auto fade = [](float t) { return t*t*t*(t*(t*6-15)+10); };
    float u = fade(x-ix), v = fade(y-iy);
    float low = (1-u)*gradient(ix,iy) + u*gradient(ix+1,iy);
    float high = (1-u)*gradient(ix,iy+1) + u*gradient(ix+1,iy+1);
    return (1-v)*low + v*high;
}

extern "C" float cave_lift(float x, float y);

namespace tunnel {
using namespace std;
using Vertex = array<float, 10>;

struct Station {
    float x, y, z, width, dx, dy, top, depth;
};

struct Cell {
    vector<int> rows;
    vector<int> faces;
};

int block(float x) { return int(floor(x / 24)); }

uint64_t key(int x, int y) {
    return (uint64_t(uint32_t(x)) << 32) | uint32_t(y);
}

struct Cut {
    const float *data;
    const Word *ids;
    int size, stride;
    unordered_map<uint64_t, Cell> cells;
    vector<Station> road;
    vector<float> extra;
    vector<Word> faces;

    Cut(const float *v, const Word *ix, int n, int width)
        : data(v), ids(ix), size(n), stride(width) {}

    const float *point(Word i) const { return &data[i * stride]; }

    void station(const float *p) {
        int i = int(road.size());
        road.push_back({p[0],p[1],p[2],p[3],p[4],p[5],p[6],p[7]});
        if (!p[3]) return;
        float r = p[3] + 10;
        for (int y = block(p[1]-r); y <= block(p[1]+r); ++y)
            for (int x = block(p[0]-r); x <= block(p[0]+r); ++x)
                cells[key(x,y)].rows.push_back(i);
    }

    // Positive distances are outside the driveable arch.
    float gap(const float *p, const Station **closest = nullptr) const {
        auto it = cells.find(key(block(p[0]), block(p[1])));
        float result = 1000;
        if (it == cells.end()) return result;
        for (int i : it->second.rows) {
            auto &s = road[i];
            float x = p[0]-s.x, y = p[1]-s.y, z = p[2]-s.z;
            float along = x*s.dx+y*s.dy;
            if (abs(along) > 5) continue;
            float rise = max(0.f, z-5)/(abs(s.top)-5+1.25f);
            float radius = s.width+1.1f;
            float side = (x*x+y*y)/(radius*radius);
            float wall = (side+rise*rise-1)*radius*.5f;
            float d = max(wall, -z-s.depth);
            if (d < result) {
                if (closest) *closest = &s;
                result = d;
            }
        }
        return result;
    }

    // Index only faces close to a possible tunnel.
    void index(int at) {
        auto a = point(ids[at]), b = point(ids[at+1]);
        auto c = point(ids[at+2]);
        int left = block(min({a[0],b[0],c[0]}));
        int right = block(max({a[0],b[0],c[0]}));
        int bot = block(min({a[1],b[1],c[1]}));
        int top = block(max({a[1],b[1],c[1]}));
        for (int y = bot; y <= top; ++y)
            for (int x = left; x <= right; ++x) {
                auto it = cells.find(key(x,y));
                if (it != cells.end()) it->second.faces.push_back(at);
            }
    }

    float surface(float x, float y) const {
        auto it = cells.find(key(block(x),block(y)));
        float top = -1e20f;
        if (it == cells.end()) return top;
        for (int i : it->second.faces) {
            auto a = point(ids[i]), b = point(ids[i+1]);
            auto c = point(ids[i+2]);
            float bx = b[0]-a[0], by = b[1]-a[1];
            float cx = c[0]-a[0], cy = c[1]-a[1];
            float det = bx*cy-by*cx;
            if (abs(det) < 1e-7f) continue;
            float u = ((x-a[0])*cy-(y-a[1])*cx)/det;
            float v = ((y-a[1])*bx-(x-a[0])*by)/det;
            if (u < 0 || v < 0 || u+v > 1) continue;
            top = max(top, a[2]+u*(b[2]-a[2])+v*(c[2]-a[2]));
        }
        return top;
    }

    Word append(const Vertex &v) {
        Word i = size + extra.size()/stride;
        extra.insert(extra.end(), v.begin(), v.begin()+stride);
        return i;
    }

    struct Corner {
        Vertex v;
        float d;
        Word id;
    };

    Corner original(Word i, float d) const {
        Corner p{{},d,i};
        copy_n(point(i),stride,p.v.begin());
        return p;
    }

    Vertex mix(const Corner &a, const Corner &b, float t) const {
        Vertex v{};
        for (int i = 0; i < stride; i++)
            v[i] = a.v[i]+(b.v[i]-a.v[i])*t;
        return v;
    }

    // Return the cut edge into the rock lining.
    Vertex rim(Vertex p) const {
        const Station *s = nullptr;
        gap(p.data(), &s);
        if (!s || s->top < 0) return p;
        float side = (p[0]-s->x)*s->dy-(p[1]-s->y)*s->dx;
        float rise = max(0.f, p[2]-s->z-5);
        float scale = 1.25f / max(1.f,hypotf(side,rise));
        if (p[2] < s->z-s->depth+1 && abs(side) < s->width-2) {
            p[2] += .55f;
        } else {
            p[0] -= scale*side*s->dy;
            p[1] += scale*side*s->dx;
            p[2] -= scale*rise;
        }
        return p;
    }

    // Visibility tiles use six indices per face.
    void clip(const Corner &a, const Corner &b, const Corner &c,
              bool outside = false) {
        Word out[4];
        int n = 0, edges = 0;
        Word edge[2], inner[2];
        const Corner *prev = &c;
        for (auto p : {&a,&b,&c}) {
            if ((p->d < 0) != (prev->d < 0)) {
                float t = prev->d/(prev->d-p->d);
                auto v = mix(*prev,*p,t);
                out[n++] = append(v);
                if (outside) {
                    edge[edges] = out[n-1];
                    inner[edges++] = append(rim(v));
                }
            }
            if (p->d >= 0)
                out[n++] = p->id == ~0u ? append(p->v) : p->id;
            prev = p;
        }
        if (n < 3) return;
        faces.insert(faces.end(), {out[0],out[1],out[2],
            out[0],out[2],out[n-1]});
        if (edges == 2)
            faces.insert(faces.end(), {edge[0],edge[1],inner[1],
                edge[0],inner[1],inner[0]});
    }

    // Match the spacing of the lining at uneven edges.
    void slice(Corner a, Corner b, Corner c, int level = 0) {
        if (level < 9) {
            float ab = abs(a.v[2]-b.v[2]);
            float bc = abs(b.v[2]-c.v[2]);
            float ca = abs(c.v[2]-a.v[2]);
            if (max({ab,bc,ca}) > 5.f) {
                if (ab > ca && ab >= bc) {
                    swap(a,b);
                    swap(b,c);
                } else if (bc > ca) {
                    swap(b,c);
                    swap(a,b);
                }
                Corner mid{mix(a,c,.5f),0,~0u};
                mid.d = gap(mid.v.data());
                slice(a,b,mid,level+1);
                slice(mid,b,c,level+1);
                return;
            }
        }
        clip(a,b,c,true);
    }

    void carve(int first, int count) {
        faces.reserve(count);
        faces.insert(faces.end(),ids,ids+first);
        vector<float> dist(size);
        for (int i = 0; i < size; i++)
            dist[i] = gap(point(i));
        for (int i = first; i < count; i += 6) {
            bool cut = false;
            for (int k : {i,i+3}) {
                index(k);
                auto a = ids[k], b = ids[k+1], c = ids[k+2];
                cut |= min({dist[a],dist[b],dist[c]}) < 0;
                if (!cut && max({dist[a],dist[b],dist[c]}) < 1000) {
                    float low = min({point(a)[2],point(b)[2],point(c)[2]});
                    float high = max({point(a)[2],point(b)[2],point(c)[2]});
                    cut = high-low > 16 &&
                        min({dist[a],dist[b],dist[c]}) < high-low;
                }
            }
            if (!cut) {
                faces.insert(faces.end(),ids+i,ids+i+6);
                continue;
            }
            for (int k : {i,i+3})
                slice(original(ids[k],dist[ids[k]]),
                      original(ids[k+1],dist[ids[k+1]]),
                      original(ids[k+2],dist[ids[k+2]]));
        }
    }

    // Terminate the inner wall at the actual rock surface.
    int line(float material, float *cover) {
        constexpr int sides = 40, base = sides + 3, steps = 20;
        using Ring = array<Corner, base + steps + 1>;
        Ring prev{}, next{};
        int total = 0;
        bool connect = false;
        for (size_t i = 0; i < road.size(); ++i) {
            auto &s = road[i];
            if (s.top <= 0) {
                connect = false;
                continue;
            }
            for (int j = 0; j < int(next.size()); j++) {
                float a = (clamp(j-1,0,sides)-sides/2)*3.14159265f/sides;
                float sn = sin(a), cs = cos(a);
                bool floor = j >= base;
                if (floor) sn = 1.f-2.f*(j-base)/steps;
                float side = s.width*sn;
                float x = s.x+side*s.dy, y = s.y-side*s.dx;
                float z = s.z+5+(s.top-5)*cs;
                if (!j || j >= sides+2) z = s.z-s.depth;
                float height = surface(x,y);
                if (j == sides/2+1 && height > z) {
                    cover[i] = height-s.z;
                    total++;
                }
                float depth = clamp(height-z+2.f,-15.f,15.f);
                float nx = floor ? 0 : -sn*s.dy;
                float ny = floor ? 0 : sn*s.dx;
                float nz = floor ? 1.f : -cs;
                next[j] = {{x,y,z,material,1,nx,ny,nz,.6f,.5f},
                            depth,~0u};
            }
            if (connect) {
                for (int j = 1; j < int(next.size()); j++) {
                    if (j == base) continue;
                    clip(prev[j-1],prev[j],next[j]);
                    clip(prev[j-1],next[j],next[j-1]);
                }
            }
            prev = next;
            connect = true;
        }
        return total;
    }
};

// A single surface crosses the hill, portal and tunnel.
struct Relief {
    struct Bed {
        float z = -1e9f, kind = 0, tint = 0, rust = 0;
    };
    struct Arch {
        float side, width, bottom, height, crown, round;
    };
    struct Column {
        float x, y;
        Bed bed;
        vector<Arch> cuts;
        int low, high;
    };
    struct Value { float d, cave; };
    Cut &mesh;
    float relief;
    vector<float> xs, ys;
    vector<Bed> beds;
    static constexpr float step = 4.f;

    vector<float> axis(int dim) {
        float low = 1e9f, high = -low;
        for (int i = 0; i < mesh.size; i++) {
            float p = mesh.point(i)[dim];
            low = min(low, p);
            high = max(high, p);
        }
        float start = high, end = low;
        for (auto &s : mesh.road) {
            float at = dim ? s.y : s.x;
            start = min(start, at-170);
            end = max(end, at+170);
        }
        float pitch = max(5.f, (end-start)/1080);
        vector<float> a;
        for (float p = max(low,start); p > low;) {
            p -= pitch + .035f*(start-p);
            a.push_back(max(p,low));
        }
        reverse(a.begin(),a.end());
        for (float p = max(low,start); p < high;) {
            a.push_back(p);
            p += pitch + .035f*max(0.f,p-end);
        }
        a.push_back(high);
        return a;
    }

    // Sample the actual moved hills in world XY.
    void heights(int count) {
        xs = axis(0);
        ys = axis(1);
        beds.resize(xs.size()*ys.size());
        for (int i = 0; i < count; i += 3) {
            auto a = mesh.point(mesh.ids[i]);
            auto b = mesh.point(mesh.ids[i+1]);
            auto c = mesh.point(mesh.ids[i+2]);
            float bx = b[0]-a[0], by = b[1]-a[1];
            float cx = c[0]-a[0], cy = c[1]-a[1];
            float det = bx*cy-by*cx;
            if (abs(det) < 1e-7f) continue;
            auto first = lower_bound(xs.begin(),xs.end(),
                min({a[0],b[0],c[0]})) - xs.begin();
            auto row = lower_bound(ys.begin(),ys.end(),
                min({a[1],b[1],c[1]})) - ys.begin();
            float right = max({a[0],b[0],c[0]});
            float top = max({a[1],b[1],c[1]});
            for (; row < int(ys.size()) && ys[row] <= top; ++row) {
                float dy = ys[row]-a[1];
                for (int j = first; j < int(xs.size()) && xs[j] <= right; ++j) {
                    float dx = xs[j]-a[0];
                    float u = (dx*cy-dy*cx)/det, v = (dy*bx-dx*by)/det;
                    if (min({u,v,1-u-v}) < -1e-5f) continue;
                    auto mix = [&](int k) {
                        return a[k]+u*(b[k]-a[k])+v*(c[k]-a[k]);
                    };
                    auto &p = beds[row*xs.size()+j];
                    float z = mix(2);
                    if (z <= p.z) continue;
                    p = {z,mix(3),mix(4),mesh.stride > 8 ? mix(9) : 0};
                }
            }
        }
    }

    // Resolve the closest section on each crossing.
    void prepare(Column &p, int x, int y) {
        p.x = xs[x];
        p.y = ys[y];
        p.bed = beds[y*xs.size()+x];
        p.cuts.clear();
        p.low = p.high = int(floor(p.bed.z/step));
        if (p.bed.z < -1e8f) return;
        auto tile = mesh.cells.find(key(block(p.x),block(p.y)));
        if (tile == mesh.cells.end()) return;
        int prev = -100, nearest = -1;
        float best = 1e9f;
        auto add = [&] {
            if (nearest < 0) return;
            auto &s = mesh.road[nearest];
            float base = s.z-s.depth;
            if (base > p.bed.z+10) return;
            float dx = p.x-s.x, dy = p.y-s.y;
            float side = abs(dx*s.dy-dy*s.dx);
            if (side > s.width+10) return;
            float crown = abs(s.top)+relief*cave_lift(p.x,p.y)-5;
            float lip = 6+4*land_noise(p.x/23,p.y/32);
            p.cuts.push_back({side,s.width,base,s.z+5,crown,lip});
            // A negative top means the vault owns the interior.
            float low = base-10;
            if (s.top < 0) low = max(low,p.bed.z-2*lip);
            p.low = min(p.low,int(floor(low/step)));
        };
        for (int i : tile->second.rows) {
            auto &s = mesh.road[i];
            float dx = p.x-s.x, dy = p.y-s.y;
            float along = abs(dx*s.dx+dy*s.dy);
            if (along > 3) continue;
            if (i-prev > 5) {
                add();
                best = 1e9f;
            }
            if (along < best) { best = along; nearest = i; }
            prev = i;
        }
        add();
    }

    // Smooth subtraction rounds the two sides of the lip.
    Value sample(const Column &p, float z) const {
        float rock = p.bed.z-z;
        float cave = 0;
        for (auto &s : p.cuts) {
            float u = s.side/s.width;
            float v = max(0.f,z-s.height)/s.crown;
            float arch = (sqrt(u*u+v*v)-1)*min(s.width,s.crown);
            float gap = max(arch,s.bottom-z);
            float t = clamp(.5f+.5f*(rock-gap)/s.round,0.f,1.f);
            rock += t*(gap-rock)-s.round*t*(1-t);
            cave = max(cave,t);
        }
        return {rock,cave};
    }

    // Each crossing contributes to its four neighbouring cells.
    unordered_map<uint64_t,Word> rows[2];
    vector<int> samples;
    Word corner(int i, int j, int k, const Vertex &v) {
        auto &row = rows[j&1];
        auto inserted = row.emplace(key(i,k),Word(samples.size()));
        Word id = inserted.first->second;
        if (inserted.second) {
            mesh.append(v);
            samples.push_back(1);
        } else {
            auto p = mesh.extra.data()+id*mesh.stride;
            for (int n = 0; n < mesh.stride; n++) p[n] += v[n];
            samples[id]++;
        }
        return id;
    }

    void edge(int i, int j, int k, int axis, const Column &a,
              const Column &b, Value from, Value to) {
        if ((from.d < 0) == (to.d < 0)) return;
        float t = from.d/(from.d-to.d);
        float u = 1-t;
        float mix = u*from.cave+t*to.cave;
        float x = u*a.x+t*b.x, y = u*a.y+t*b.y;
        float z = step*(k+(axis == 2 ? t : 0));
        float kind = u*a.bed.kind+t*b.bed.kind;
        float tint = u*a.bed.tint+t*b.bed.tint;
        float rust = u*a.bed.rust+t*b.bed.rust;
        if (mesh.stride == 10) {
            kind = mix;
            tint = max(2.f,tint);
        } else {
            kind *= 1-mix;
            tint = clamp(tint,0.f,1.f)*(1-mix)-mix;
        }
        Vertex v{x,y,z,kind,tint,0,0,0,1,rust};
        Word q[4];
        for (int n = 0; n < 4; n++) {
            int off[3]{};
            off[(axis+1)%3] = (n == 1 || n == 2) ? 0 : -1;
            off[(axis+2)%3] = n >= 2 ? 0 : -1;
            q[n] = corner(i+off[0],j+off[1],k+off[2],v);
        }
        if (from.d < 0) swap(q[1],q[3]);
        mesh.faces.insert(mesh.faces.end(),
            {q[0],q[1],q[2],q[0],q[2],q[3]});
    }

    int build(int count, float *cover) {
        heights(count);
        int covered = 0;
        for (int i = 0; i < int(mesh.road.size()); i++) {
            auto &s = mesh.road[i];
            if (s.top <= 0) continue;
            auto x = lower_bound(xs.begin(),xs.end(),s.x);
            auto y = lower_bound(ys.begin(),ys.end(),s.y);
            if (x == xs.begin() || x == xs.end() ||
                y == ys.begin() || y == ys.end()) continue;
            float u = (s.x-x[-1])/(*x-x[-1]);
            float v = (s.y-y[-1])/(*y-y[-1]);
            auto k = (y-ys.begin())*xs.size()+(x-xs.begin());
            auto height = [&](size_t at) {
                return (1-u)*beds[at-1].z+u*beds[at].z;
            };
            float depth = (1-v)*height(k-xs.size())+v*height(k)-s.z;
            if (depth <= s.top+relief*cave_lift(s.x,s.y)) continue;
            cover[i] = depth;
            ++covered;
        }
        mesh.size = 0;
        mesh.extra.reserve(beds.size()*mesh.stride);
        mesh.faces.reserve(beds.size()*6);
        vector<Column> prev(xs.size()), row(xs.size());
        for (int j = 0; j < int(ys.size()); j++) {
            rows[j&1].clear();
            for (int i = 0; i < int(xs.size()); i++) {
                auto &a = row[i];
                prepare(a,i,j);
                if (a.bed.z < -1e8f) continue;
                int low = a.low, high = a.high;
                bool left = i && row[i-1].bed.z > -1e8f;
                bool south = j && prev[i].bed.z > -1e8f;
                if (left) low = min(low,row[i-1].low);
                if (south) low = min(low,prev[i].low);
                if (i) high = max(high,row[i-1].high);
                if (j) high = max(high,prev[i].high);
                Value top = sample(a,step*low);
                for (int k = low; k <= high+1; k++) {
                    float z = step*k;
                    if (left) edge(i-1,j,k,0,row[i-1],a,sample(row[i-1],z),top);
                    if (south) edge(i,j-1,k,1,prev[i],a,sample(prev[i],z),top);
                    auto next = sample(a,z+step);
                    edge(i,j,k,2,a,a,top,next);
                    top = next;
                }
            }
            row.swap(prev);
        }
        for (int i = 0; i < int(samples.size()); i++) {
            auto p = mesh.extra.data()+i*mesh.stride;
            for (int n = 0; n < mesh.stride; n++) p[n] /= samples[i];
        }
        return covered;
    }
};
} // namespace tunnel

RACE_API tunnel::Cut *land_cut(const float *v, int n, int stride,
    const Word *ids, int first, int count, const float *road, int rows,
    float material, float relief, float *cover, int *sizes) {
    auto cut = new tunnel::Cut(v, ids, n, stride);
    for (int i = 0; i < rows; i++) cut->station(road+8*i);
    if (relief) {
        tunnel::Relief field{*cut,relief};
        sizes[2] = field.build(count,cover);
    } else {
        cut->carve(first,count);
        sizes[2] = cut->line(material,cover);
    }
    sizes[0] = cut->size*stride + int(cut->extra.size());
    sizes[1] = int(cut->faces.size());
    return cut;
}

RACE_API void land_result(tunnel::Cut *cut, float *v, Word *faces) {
    if (cut->size) std::copy_n(cut->data,cut->size*cut->stride,v);
    if (!cut->extra.empty())
        std::copy(cut->extra.begin(),cut->extra.end(),
                  v+cut->size*cut->stride);
    std::copy(cut->faces.begin(),cut->faces.end(),faces);
    delete cut;
}

namespace {
enum class RoadProfile {
    block, sign, pipe, brace, pane, deck, lip, collar, rumble
};
struct ProfileSpan {
    int first, rows, width;
    RoadProfile shape;
};

constexpr Word omitted = ~1u;

// Keep the lens edges and the joins between tiles.
void track_profiles(const ProfileSpan *profiles, int n, bool far,
                    const std::vector<int>& owner, std::vector<Word>& map) {
    std::vector<int> columns;
    for (int i = 0; i < n; ++i) {
        auto [first, rows, width, shape] = profiles[i];
        int step = far ? 4 : 2;
        columns.resize(width);
        auto keep = [&](std::initializer_list<int> corners) {
            auto next = corners.begin();
            int last = 0;
            for (int j = 0; j < width; ++j) {
                if (next != corners.end() && *next == j) last = *next++;
                columns[j] = last;
            }
        };
        switch (shape) {
        case RoadProfile::block:
            if (far) keep({0,3,4,7});
            else keep({0,3,4,5,6,7});
            break;
        case RoadProfile::rumble:
            keep({0,3,4,7});
            if (far) step = rows;
            break;
        case RoadProfile::sign:
            // Drop bottom and back, then ends and top.
            for (int row = 0; row < rows; ++row) {
                int base = first + row*width;
                for (int j = 0; j < width; ++j) {
                    bool hide = j == 1 || (far && j != 0 && j != 3);
                    map[base+j] = hide ? omitted : Word(base+j);
                }
            }
            continue;
        case RoadProfile::pipe:
            if (far) keep({0,3,5,8});
            else keep({0,2,3,5,7,8});
            break;
        case RoadProfile::brace:
            keep({0,1,2,3});
            break;
        case RoadProfile::pane:
            if (far) keep({0,4,8});
            else keep({0,2,4,6,8});
            break;
        case RoadProfile::deck:
            if (far) keep({0,5,6,12,16,25,36,40,41,42,46});
            else keep({0,1,5,6,7,12,14,16,18,21,24,27,29,35,
                       36,40,41,42,44,46});
            break;
        case RoadProfile::lip:
            if (far) keep({0,5,6,12,14,15,16,17,18,22});
            else keep({0,1,5,6,7,12,13,14,15,16,17,18,20,22});
            break;
        case RoadProfile::collar:
            for (int j = 0; j < width; ++j)
                columns[j] = j+1 == width ? j : j - j%step;
            break;
        }
        for (int row = 0; row < rows; ++row) {
            int src = first + row*width;
            int dst = row+1 == rows ? src : src - row%step*width;
            if (shape == RoadProfile::collar) {
                int ring = row;
                if (row > 0 && row < 10)
                    ring = far ? (row < 5 ? 1 : 9) : row - (row-1)%2;
                dst = first + ring*width;
            }
            for (int j = 0; j < width; ++j) {
                int v = src+j, to = dst+columns[j];
                if (shape == RoadProfile::rumble) {
                    // Only the ends need the bottom bevel.
                    if (far && row && row+1 < rows &&
                        (j == 1 || j == 2)) {
                        map[v] = omitted;
                        continue;
                    }
                    if (!columns[j]) to = src;
                }
                if (owner[v] == -2 || owner[v] != owner[to]) to = v;
                map[v] = Word(to);
            }
        }
    }
}
}

// The two lower levels reuse the original vertex buffer.
RACE_API std::vector<Word> *track_levels(const float *data, int points,
    int stride, const Word *ids, int *ranges, int tiles, int *count,
    const ProfileSpan *profiles, int nprofiles) {
    std::vector<int> owner(points, -1);
    for (int tile = 0; tile < tiles; ++tile) {
        int *r = ranges + 6*tile;
        for (int i = r[0]; i < r[0]+r[1]; ++i) {
            auto &at = owner[ids[i]];
            if (at == -1) at = tile;
            if (at != tile) at = -2;
        }
    }
    auto levels = new std::vector<Word>;
    std::vector<Word> map(points);
    for (int level = 1; level <= 2; ++level) {
        float step = level == 1 ? .16f : .52f;
        for (int i = 0; i < points; ++i)
            map[i] = owner[i] == -2 ? i : ~0u;
        track_profiles(profiles, nprofiles, level == 2, owner, map);
        for (int tile = 0; tile < tiles; ++tile) {
            int *r = ranges + 6*tile;
            int start = levels->size();
            bool removed = false;
            for (int i = r[0]; i < r[0]+r[1]; i += 3) {
                if (map[ids[i]] == omitted || map[ids[i+1]] == omitted ||
                    map[ids[i+2]] == omitted) {
                    removed = true;
                    continue;
                }
                for (int j = 0; j < 3; ++j) {
                    Word a = ids[i+j], b = ids[i+(j+1)%3];
                    if (map[a] != ~0u && map[b] != ~0u) continue;
                    if (map[b] != ~0u) std::swap(a, b);
                    Word root = map[a] == ~0u ? a : map[a];
                    const float *p = data + stride*root, *q = data + stride*b;
                    float x = p[0]-q[0], y = p[1]-q[1], z = p[2]-q[2];
                    if (x*x+y*y+z*z <= step*step) map[b] = map[a] = root;
                }
                for (int j = 0; j < 3; ++j) {
                    Word v = ids[i+j];
                    if (map[v] == ~0u) map[v] = v;
                }
                Word a = map[ids[i]], b = map[ids[i+1]], c = map[ids[i+2]];
                if (a == b || a == c || b == c) continue;
                levels->insert(levels->end(), {a, b, c});
            }
            int n = int(levels->size()) - start;
            if ((!n && !removed) || n == r[1]) {
                levels->resize(start);
                r[level*2] = r[0];
                r[level*2+1] = r[1];
            } else {
                r[level*2] = *count + start;
                r[level*2+1] = n;
            }
        }
    }
    if (levels->empty()) {
        delete levels;
        return nullptr;
    }
    *count += levels->size();
    return levels;
}

RACE_API void track_copy(std::vector<Word> *levels, Word *dst) {
    std::copy(levels->begin(), levels->end(), dst);
    delete levels;
}

// Project the saved panels from above once at track load.
RACE_API void deck_surface(unsigned char *sheet, int index, float left,
                           float width, const float *points,
                           const Word *ids, int count) {
    constexpr int cols = 512, rows = 1536;
    constexpr int w = 2*cols, h = 2*rows, pad = 16;
    const float sx = (w-2*pad) / width, sy = (h-2*pad) / 12.f;
    std::vector<float> height(w*h, .81f);
    std::vector<unsigned char> samples(4*w*h);
    for (int i = 0; i < count; i += 3) {
        const auto *a = points + ids[i]*8;
        const auto *b = points + ids[i+1]*8;
        const auto *c = points + ids[i+2]*8;
        if (std::max({a[2], b[2], c[2]}) <= .81f) continue;
        float x = pad + (a[0]-left)*sx - .5f;
        float y = pad + a[1]*sy - .5f;
        float u = (b[0]-a[0])*sx, v = (b[1]-a[1])*sy;
        float s = (c[0]-a[0])*sx, t = (c[1]-a[1])*sy;
        float det = u*t - v*s;
        if (std::abs(det) < 1.e-6f) continue;
        int lo = std::max(0, int(std::ceil(x+std::min({0.f,u,s}))));
        int hi = std::min(w-1, int(x+std::max({0.f,u,s})));
        int top = std::max(0, int(std::ceil(y+std::min({0.f,v,t}))));
        int end = std::min(h-1, int(y+std::max({0.f,v,t})));
        int mat = int(a[3]);
        constexpr int metal[] = {225, 0, 73, 202, 15, 242, 104};
        int value = mat >= 0 && mat <= 6 ? metal[mat] : 0;
        bool warm = mat == 5 || mat == 6;
        bool lens = mat == 1 || mat == 8 || mat == 10 ||
                    mat == 12 || mat == 14;
        bool lamp = mat == 7 || mat == 9 || mat == 11;
        for (int j = top; j <= end; ++j) {
            for (int k = lo; k <= hi; ++k) {
                float p = ((k-x)*t - (j-y)*s) / det;
                float q = ((j-y)*u - (k-x)*v) / det;
                if (p < 0 || q < 0 || p+q > 1) continue;
                float z = a[2] + p*(b[2]-a[2]) + q*(c[2]-a[2]);
                float &surface = height[j*w+k];
                if (z < surface) continue;
                surface = z;
                float ao = a[4] + p*(b[4]-a[4]) + q*(c[4]-a[4]);
                auto *pixel = samples.data() + 4*(j*w+k);
                pixel[0] = value * (1.f - .65f*ao);
                // Green minus red is negative for copper.
                pixel[1] = lens ? 255 : warm ? 0 : pixel[0];
                pixel[2] = lamp ? 255 : 0;
                pixel[3] = std::clamp(int((z-.81f)*720), 0, 255);
            }
        }
    }
    // Average coverage before the game builds mipmaps.
    auto *tile = sheet + 4*(index/3*rows*3*cols + index%3*cols);
    for (int y = 0; y < rows; ++y) {
        const auto *row = samples.data() + 8*y*w;
        auto *dst = tile + 12*y*cols;
        for (int x = 0; x < cols; ++x) {
            const auto *p = row + 8*x;
            for (int c = 0; c < 4; ++c, ++p)
                dst[4*x+c] = (p[0]+p[4]+p[4*w]+p[4*w+4]+2)/4;
        }
    }
}

RACE_API void palette_visible(VkCommandBuffer cmd, VkBuffer buffer,
                             const Word *visible, int count) {
    VkBufferMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.buffer = buffer;
    barrier.size = VkDeviceSize(count)*sizeof(Word);
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1, &barrier, 0, nullptr);
    for (int i = 0; i < count; i += 16384) {
        int n = std::min(16384, count - i);
        vkCmdUpdateBuffer(cmd, buffer, i*sizeof(Word), n*sizeof(Word), visible+i);
    }
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, 0, 0, nullptr, 1, &barrier, 0, nullptr);
}
