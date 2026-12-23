#pragma once
#include "course.hpp"
#include <vulkan/vulkan.hpp>
#include "../../trinity/vk_mem_alloc.h"
#include <visibility-shaders.hpp>

extern "C" int trinity_gpu_rank(uint32_t, uint32_t);

using Stage = vk::PipelineStageFlagBits;
using Access = vk::AccessFlagBits;
using Shader = vk::ShaderStageFlagBits;
using Usage = vk::BufferUsageFlagBits;
using FormatFlag = vk::FormatFeatureFlagBits;
using Binding = vk::DescriptorType;
constexpr auto colorFormat = vk::Format::eR32Uint;
constexpr auto depthFormat = vk::Format::eD32Sfloat;
constexpr vk::Extent2D capacity{3072, 1728};

void checked(VkResult result) {
    if (result != VK_SUCCESS)
        throw runtime_error("Vulkan memory operation failed, " +
                            vk::to_string(vk::Result(result)));
}

struct Device {
    vk::UniqueInstance instance;
    vk::PhysicalDevice gpu;
    vk::PhysicalDeviceLimits limits;
    vk::UniqueDevice dev;
    vk::Queue queue;
    vk::UniqueCommandPool pool;
    vk::CommandBuffer cmd;
    vk::UniqueFence done;
    vk::UniqueQueryPool timers;
    VmaAllocator allocator{};
    uint64_t ticksMask = 0;
    double tickMs = 0;

    Device() {
#ifdef __APPLE__
        const char *icd = SILVER_INSTALL "/etc/vulkan/icd.d/MoltenVK_icd.json";
        if (!getenv("VK_DRIVER_FILES") && !getenv("VK_ICD_FILENAMES") && ifstream(icd))
            setenv("VK_ICD_FILENAMES", icd, 0);
#endif
        vk::ApplicationInfo app("Europa visibility", 1, "Trinity", 1,
                                VK_API_VERSION_1_2);
        vk::InstanceCreateInfo info({}, &app);
        const char *enumerate = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
        for (auto &e : vk::enumerateInstanceExtensionProperties()) {
            if (!strcmp(e.extensionName, enumerate)) {
                info.flags |= vk::InstanceCreateFlagBits::eEnumeratePortabilityKHR;
                info.setPEnabledExtensionNames(enumerate);
            }
        }
        instance = vk::createInstanceUnique(info);
        uint32_t family = 0, bits = 0;
        auto devices = instance->enumeratePhysicalDevices();
        auto rank = [](auto d) {
            auto p = d.getProperties();
            return trinity_gpu_rank(p.vendorID, uint32_t(p.deviceType));
        };
        stable_sort(devices.begin(), devices.end(),
                    [&](auto a, auto b) { return rank(a) > rank(b); });
        for (auto d : devices) {
            if (!rank(d)) continue;
            auto p = d.getProperties();
            auto &l = p.limits;
            if (p.apiVersion < VK_API_VERSION_1_2 ||
                l.maxComputeWorkGroupInvocations < 256 ||
                l.maxComputeWorkGroupSize[0] < 256 ||
                l.maxPerStageDescriptorStorageBuffers < 10 ||
                l.maxDescriptorSetStorageBuffers < 10)
                continue;
            auto supports = [&](vk::Format fmt, vk::FormatFeatureFlags flags) {
                flags |= FormatFlag::eSampledImage;
                return (d.getFormatProperties(fmt).optimalTilingFeatures & flags) ==
                       flags;
            };
            if (!supports(colorFormat, FormatFlag::eColorAttachment) ||
                !supports(depthFormat, FormatFlag::eDepthStencilAttachment))
                continue;
            auto families = d.getQueueFamilyProperties();
            auto need = vk::QueueFlagBits::eGraphics | vk::QueueFlagBits::eCompute;
            for (uint32_t i = 0; i < families.size(); ++i) {
                if ((families[i].queueFlags & need) != need) continue;
                gpu = d;
                family = i;
                bits = families[i].timestampValidBits;
                break;
            }
            if (gpu) break;
        }
        const bool eligible = gpu && rank(gpu) > 0;
        assert(eligible && "Europa requires a discrete NVIDIA GPU");
        if (!eligible)
            throw runtime_error("No eligible GPU for visibility. "
                                "Europa requires a discrete NVIDIA GPU.");
        auto props = gpu.getProperties();
        limits = props.limits;
        printf("Rendering with Vulkan %u.%u on %s\n",
               VK_API_VERSION_MAJOR(props.apiVersion),
               VK_API_VERSION_MINOR(props.apiVersion), props.deviceName.data());
        float priority = 1;
        vk::DeviceQueueCreateInfo qi({}, family, 1, &priority);
        vk::DeviceCreateInfo create({}, qi);
        const char *subset = "VK_KHR_portability_subset";
        for (auto &e : gpu.enumerateDeviceExtensionProperties())
            if (!strcmp(e.extensionName, subset))
                create.setPEnabledExtensionNames(subset);
        dev = gpu.createDeviceUnique(create);
        queue = dev->getQueue(family, 0);
        pool = dev->createCommandPoolUnique(
            {vk::CommandPoolCreateFlagBits::eTransient, family});
        cmd = dev->allocateCommandBuffers(
            {*pool, vk::CommandBufferLevel::ePrimary, 1})[0];
        done = dev->createFenceUnique({});
        if (bits) {
            timers = dev->createQueryPoolUnique({{}, vk::QueryType::eTimestamp, 3});
            ticksMask = UINT64_MAX >> (64 - bits);
            tickMs = props.limits.timestampPeriod * 1.e-6;
        }
        VmaAllocatorCreateInfo alloc{};
        alloc.physicalDevice = gpu;
        alloc.device = *dev;
        alloc.instance = *instance;
        alloc.vulkanApiVersion = VK_API_VERSION_1_2;
        checked(vmaCreateAllocator(&alloc, &allocator));
    }

    void begin() {
        dev->resetCommandPool(*pool);
        cmd.begin({vk::CommandBufferUsageFlagBits::eOneTimeSubmit});
    }

    void submit() {
        cmd.end();
        vk::SubmitInfo info;
        info.setCommandBuffers(cmd);
        queue.submit(info, *done);
        if (dev->waitForFences(*done, true, UINT64_MAX) != vk::Result::eSuccess)
            throw runtime_error("Vulkan did not finish the visibility pass");
        dev->resetFences(*done);
    }

    void stamp(uint32_t i) {
        if (!timers) return;
        if (i == 0) cmd.resetQueryPool(*timers, 0, 3);
        cmd.writeTimestamp(Stage::eBottomOfPipe, *timers, i);
    }

    void times(double &checkedMs, double &visibleMs) {
        if (!timers) return;
        uint64_t t[3];
        auto result = dev->getQueryPoolResults(
            *timers, 0, 3, sizeof(t), t, sizeof(t[0]),
            vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWait);
        if (result != vk::Result::eSuccess)
            throw runtime_error("Could not read GPU timestamps");
        checkedMs += ((t[1] - t[0]) & ticksMask) * tickMs;
        visibleMs += ((t[2] - t[0]) & ticksMask) * tickMs;
    }

    ~Device() { vmaDestroyAllocator(allocator); }
};

struct Buffer {
    VmaAllocator owner;
    VmaAllocation memory{};
    vk::Buffer handle;
    size_t bytes;

    Buffer(Device &d, size_t size, vk::BufferUsageFlags usage = Usage::eStorageBuffer,
           VmaAllocationCreateFlags flags = 0)
        : owner(d.allocator), bytes(size) {
        if ((usage & Usage::eStorageBuffer) && size > d.limits.maxStorageBufferRange)
            throw runtime_error("Scene exceeds the GPU storage buffer limit");
        VkBufferCreateInfo spec = vk::BufferCreateInfo({}, size, usage);
        VmaAllocationCreateInfo alloc{};
        alloc.usage = flags ? VMA_MEMORY_USAGE_AUTO_PREFER_HOST
                            : VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        alloc.flags = flags;
        VkBuffer b;
        checked(vmaCreateBuffer(owner, &spec, &alloc, &b, &memory, nullptr));
        handle = b;
    }

    Buffer(const Buffer &) = delete;
    ~Buffer() { vmaDestroyBuffer(owner, handle, memory); }

    template <class T> void write(const vector<T> &data) {
        if (data.empty()) return;
        checked(vmaCopyMemoryToAllocation(owner, data.data(), memory, 0,
                                          data.size() * sizeof(T)));
    }

    template <class T> void upload(Device &d, const vector<T> &data) {
        Buffer staging(d, bytes, Usage::eTransferSrc,
                       VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
        staging.write(data);
        d.begin();
        d.cmd.copyBuffer(staging.handle, handle, vk::BufferCopy(0, 0, bytes));
        vk::MemoryBarrier ready(Access::eTransferWrite, Access::eShaderRead);
        d.cmd.pipelineBarrier(Stage::eTransfer,
                              Stage::eVertexShader | Stage::eComputeShader, {}, ready,
                              {}, {});
        d.submit();
    }

    void read(void *out, size_t count, size_t offset = 0) {
        checked(vmaCopyAllocationToMemory(owner, memory, offset, out, count));
    }
};

vk::UniqueRenderPass renderPass(vk::Device dev) {
    using Layout = vk::ImageLayout;
    vk::AttachmentDescription attachments[2];
    for (auto &a : attachments) {
        a.samples = vk::SampleCountFlagBits::e1;
        a.loadOp = vk::AttachmentLoadOp::eClear;
        a.storeOp = vk::AttachmentStoreOp::eStore;
        a.stencilLoadOp = vk::AttachmentLoadOp::eDontCare;
        a.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
        a.finalLayout = Layout::eShaderReadOnlyOptimal;
    }
    attachments[0].format = colorFormat;
    attachments[1].format = depthFormat;
    vk::AttachmentReference color(0, Layout::eColorAttachmentOptimal);
    vk::AttachmentReference depth(1, Layout::eDepthStencilAttachmentOptimal);
    vk::SubpassDescription pass;
    pass.setColorAttachments(color).setPDepthStencilAttachment(&depth);
    auto stages = Stage::eColorAttachmentOutput | Stage::eEarlyFragmentTests |
                  Stage::eLateFragmentTests;
    auto writes = Access::eColorAttachmentWrite | Access::eDepthStencilAttachmentWrite;
    vk::SubpassDependency dependencies[] = {
        {VK_SUBPASS_EXTERNAL, 0, Stage::eComputeShader | stages, stages,
         Access::eShaderRead | writes, writes | Access::eDepthStencilAttachmentRead},
        {0, VK_SUBPASS_EXTERNAL, stages, Stage::eComputeShader, writes,
         Access::eShaderRead}};
    return dev.createRenderPassUnique({{}, attachments, pass, dependencies});
}

struct Target {
    VmaAllocator owner;
    VmaAllocation memory{};
    VkImage image{};
    vk::UniqueImageView view;

    Target(Device &d, vk::Format format) : owner(d.allocator) {
        using ImageUse = vk::ImageUsageFlagBits;
        bool depth = format == depthFormat;
        auto usage =
            depth ? ImageUse::eDepthStencilAttachment : ImageUse::eColorAttachment;
        VkImageCreateInfo info = vk::ImageCreateInfo(
            {}, vk::ImageType::e2D, format, {capacity.width, capacity.height, 1}, 1, 1,
            vk::SampleCountFlagBits::e1, vk::ImageTiling::eOptimal,
            usage | ImageUse::eSampled);
        VmaAllocationCreateInfo alloc{};
        alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        checked(vmaCreateImage(owner, &info, &alloc, &image, &memory, nullptr));
        auto aspect =
            depth ? vk::ImageAspectFlagBits::eDepth : vk::ImageAspectFlagBits::eColor;
        try {
            view = d.dev->createImageViewUnique(
                {{}, image, vk::ImageViewType::e2D, format, {}, {aspect, 0, 1, 0, 1}});
        } catch (...) {
            vmaDestroyImage(owner, image, memory);
            throw;
        }
    }
    ~Target() {
        view.reset();
        vmaDestroyImage(owner, image, memory);
    }
};

struct Surface {
    Target id, depth;
    vk::UniqueFramebuffer frame;

    Surface(Device &d, vk::RenderPass pass)
        : id(d, colorFormat), depth(d, depthFormat) {
        vk::ImageView views[] = {*id.view, *depth.view};
        frame = d.dev->createFramebufferUnique(
            {{}, pass, views, capacity.width, capacity.height, 1});
    }
};

struct Pipelines {
    vk::Device dev;
    vk::UniqueRenderPass pass;
    vk::UniqueSampler sampler;
    vk::UniqueDescriptorSetLayout bindings;
    vk::UniqueDescriptorPool pool;
    vk::DescriptorSet set;
    vk::UniquePipelineLayout layout;
    vk::UniquePipeline draw, mark, reduce, test, scan, select, expand, compare;

    vk::UniqueShaderModule shader(span<const uint32_t> code) {
        return dev.createShaderModuleUnique({{}, code.size_bytes(), code.data()});
    }

    vk::UniquePipeline compute(span<const uint32_t> code) {
        auto mod = shader(code);
        vk::PipelineShaderStageCreateInfo stage({}, Shader::eCompute, *mod, "main");
        return dev.createComputePipelineUnique({}, {{}, stage, *layout}).value;
    }

    vk::UniquePipeline graphics() {
        auto vertex = shader(spirv::face);
        auto fragment = shader(spirv::id);
        vk::PipelineShaderStageCreateInfo stages[] = {
            {{}, Shader::eVertex, *vertex, "main"},
            {{}, Shader::eFragment, *fragment, "main"}};
        vk::PipelineVertexInputStateCreateInfo input;
        vk::PipelineInputAssemblyStateCreateInfo triangles(
            {}, vk::PrimitiveTopology::eTriangleList);
        vk::PipelineViewportStateCreateInfo viewport({}, 1, nullptr, 1, nullptr);
        vk::PipelineRasterizationStateCreateInfo raster;
        raster.lineWidth = 1;
        vk::PipelineMultisampleStateCreateInfo samples;
        vk::PipelineDepthStencilStateCreateInfo depth({}, true, true,
                                                      vk::CompareOp::eLess);
        vk::PipelineColorBlendAttachmentState write;
        write.colorWriteMask = vk::ColorComponentFlagBits::eR;
        vk::PipelineColorBlendStateCreateInfo blend;
        blend.setAttachments(write);
        vk::DynamicState states[] = {vk::DynamicState::eViewport,
                                     vk::DynamicState::eScissor};
        vk::PipelineDynamicStateCreateInfo dynamic({}, states);
        vk::GraphicsPipelineCreateInfo pipeline({}, stages, &input, &triangles, nullptr,
                                                &viewport, &raster, &samples, &depth,
                                                &blend, &dynamic, *layout, *pass);
        return dev.createGraphicsPipelineUnique({}, pipeline).value;
    }

    explicit Pipelines(vk::Device device) : dev(device), pass(renderPass(device)) {
        vk::SamplerCreateInfo sample;
        sample.addressModeU = sample.addressModeV = sample.addressModeW =
            vk::SamplerAddressMode::eClampToEdge;
        sampler = dev.createSamplerUnique(sample);
        vk::DescriptorSetLayoutBinding slots[14];
        for (uint32_t i = 0; i < size(slots); ++i) {
            auto type = i == 4 || i >= 11 ? Binding::eCombinedImageSampler
                                          : Binding::eStorageBuffer;
            auto stages = vk::ShaderStageFlags(Shader::eCompute);
            if (i < 2) stages |= Shader::eVertex;
            slots[i] = {i, type, 1, stages};
        }
        bindings = dev.createDescriptorSetLayoutUnique({{}, slots});
        vk::DescriptorPoolSize sizes[] = {{Binding::eStorageBuffer, 10},
                                          {Binding::eCombinedImageSampler, 4}};
        pool = dev.createDescriptorPoolUnique({{}, 1, sizes});
        set = dev.allocateDescriptorSets({*pool, *bindings})[0];
        vk::PushConstantRange camera(Shader::eVertex | Shader::eCompute, 0, 128);
        layout = dev.createPipelineLayoutUnique({{}, *bindings, camera});
        draw = graphics();
        mark = compute(spirv::mark);
        reduce = compute(spirv::reduce);
        test = compute(spirv::test);
        scan = compute(spirv::scan);
        select = compute(spirv::select);
        expand = compute(spirv::expand);
        compare = compute(spirv::compare);
    }

    void bind(uint32_t slot, const Buffer &b) {
        vk::DescriptorBufferInfo info(b.handle, 0, b.bytes);
        vk::WriteDescriptorSet update(set, slot, 0, 1, Binding::eStorageBuffer, nullptr,
                                      &info);
        dev.updateDescriptorSets(update, {});
    }

    void bind(uint32_t slot, const Target &target) {
        vk::DescriptorImageInfo info(*sampler, *target.view,
                                     vk::ImageLayout::eShaderReadOnlyOptimal);
        vk::WriteDescriptorSet update(set, slot, 0, 1, Binding::eCombinedImageSampler,
                                      &info);
        dev.updateDescriptorSets(update, {});
    }
};
