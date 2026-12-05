// The GPU ASTC decoder (tools/shaders/astc/decode.comp) against the CPU one (runtime/src/nvn/nvn_astc.cpp), on every
// Vulkan device: every block size, UNORM and sRGB, partial edge blocks, two slices, void-extent blocks and random
// blocks (most of them redrawn until they are valid encodings, the rest left invalid), read and written at word
// offsets into the buffers as nvn_upload.cpp binds them. Every texel must match. Exit code 77 (skipped) without a
// Vulkan device. Built by CMake with -DNX_TESTS=ON where the Vulkan SDK is found.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include <vulkan/vulkan.h>

#include "nvn_astc.h"

namespace {

#include "nvn_astc_spirv.inc"

int g_failed = 0;

struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint8_t* ptr = nullptr;
};

struct Device {
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkDescriptorPool descriptors = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
};

bool make_buffer(const Device& d, uint64_t size, Buffer& b) {
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size, bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (vkCreateBuffer(d.device, &bi, nullptr, &b.buffer) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(d.device, b.buffer, &req);
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(d.physical, &mp);
    const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size, ai.memoryTypeIndex = UINT32_MAX;
    for (uint32_t k = 0; k < mp.memoryTypeCount && ai.memoryTypeIndex == UINT32_MAX; k++)
        if ((req.memoryTypeBits >> k & 1) && (mp.memoryTypes[k].propertyFlags & want) == want) ai.memoryTypeIndex = k;
    void* p = nullptr;
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(d.device, &ai, nullptr, &b.memory) != VK_SUCCESS ||
        vkBindBufferMemory(d.device, b.buffer, b.memory, 0) != VK_SUCCESS ||
        vkMapMemory(d.device, b.memory, 0, VK_WHOLE_SIZE, 0, &p) != VK_SUCCESS)
        return false;
    b.ptr = static_cast<uint8_t*>(p);
    return true;
}

void free_buffer(const Device& d, Buffer& b) {
    if (b.memory) vkFreeMemory(d.device, b.memory, nullptr);
    if (b.buffer) vkDestroyBuffer(d.device, b.buffer, nullptr);
    b = {};
}

bool make_device(VkPhysicalDevice physical, Device& d) {
    d.physical = physical;
    uint32_t n = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, nullptr);
    std::vector<VkQueueFamilyProperties> families(n);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, families.data());
    uint32_t family = UINT32_MAX;
    for (uint32_t k = 0; k < n && family == UINT32_MAX; k++)
        if (families[k].queueFlags & VK_QUEUE_COMPUTE_BIT) family = k;
    if (family == UINT32_MAX) return false;
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueFamilyIndex = family, qi.queueCount = 1, qi.pQueuePriorities = &priority;
    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    di.queueCreateInfoCount = 1, di.pQueueCreateInfos = &qi;
    if (vkCreateDevice(physical, &di, nullptr, &d.device) != VK_SUCCESS) return false;
    vkGetDeviceQueue(d.device, family, 0, &d.queue);
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, pi.queueFamilyIndex = family;
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
    VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, dpi.maxSets = 1, dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &size;
    VkDescriptorSetLayoutBinding b[2] = {{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
                                         {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo dli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dli.bindingCount = 2, dli.pBindings = b;
    VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1, pli.pSetLayouts = &d.set_layout, pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &push;
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mi.codeSize = sizeof kAstcDecode, mi.pCode = kAstcDecode;
    VkShaderModule sm = VK_NULL_HANDLE;
    if (vkCreateCommandPool(d.device, &pi, nullptr, &d.pool) != VK_SUCCESS ||
        vkCreateDescriptorPool(d.device, &dpi, nullptr, &d.descriptors) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(d.device, &dli, nullptr, &d.set_layout) != VK_SUCCESS ||
        vkCreatePipelineLayout(d.device, &pli, nullptr, &d.layout) != VK_SUCCESS ||
        vkCreateShaderModule(d.device, &mi, nullptr, &sm) != VK_SUCCESS)
        return false;
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT, ci.stage.module = sm, ci.stage.pName = "main";
    ci.layout = d.layout;
    VkResult r = vkCreateComputePipelines(d.device, VK_NULL_HANDLE, 1, &ci, nullptr, &d.pipeline);
    vkDestroyShaderModule(d.device, sm, nullptr);
    return r == VK_SUCCESS;
}

void free_device(Device& d) {
    if (!d.device) return;
    vkDeviceWaitIdle(d.device);
    if (d.pipeline) vkDestroyPipeline(d.device, d.pipeline, nullptr);
    if (d.layout) vkDestroyPipelineLayout(d.device, d.layout, nullptr);
    if (d.set_layout) vkDestroyDescriptorSetLayout(d.device, d.set_layout, nullptr);
    if (d.descriptors) vkDestroyDescriptorPool(d.device, d.descriptors, nullptr);
    if (d.pool) vkDestroyCommandPool(d.device, d.pool, nullptr);
    vkDestroyDevice(d.device, nullptr);
}

// The shader over one image of `blocks`, read from word 3 of its buffer and written from word 5 of the other (the
// offsets the runtime pushes when staging is not 256-byte aligned).
bool decode_gpu(const Device& d, const std::vector<uint8_t>& blocks, uint32_t width, uint32_t height, uint32_t slices,
                uint32_t bw, uint32_t bh, bool srgb, std::vector<uint8_t>& rgba) {
    constexpr uint32_t kInWord = 3, kOutWord = 5;
    const uint64_t texels = uint64_t(width) * height * slices;
    Buffer in, out;
    bool ok = make_buffer(d, kInWord * 4 + blocks.size(), in) && make_buffer(d, kOutWord * 4 + texels * 4, out);
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    if (ok) {
        std::memcpy(in.ptr + kInWord * 4, blocks.data(), blocks.size());
        std::memset(out.ptr, 0xCD, kOutWord * 4 + texels * 4);  // a texel the shader skips does not match by chance
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = d.descriptors, ai.descriptorSetCount = 1, ai.pSetLayouts = &d.set_layout;
        VkCommandBufferAllocateInfo ci{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ci.commandPool = d.pool, ci.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, ci.commandBufferCount = 1;
        ok = vkAllocateDescriptorSets(d.device, &ai, &set) == VK_SUCCESS &&
             vkAllocateCommandBuffers(d.device, &ci, &cb) == VK_SUCCESS;
    }
    if (ok) {
        VkDescriptorBufferInfo bi[2] = {{in.buffer, 0, VK_WHOLE_SIZE}, {out.buffer, 0, VK_WHOLE_SIZE}};
        VkWriteDescriptorSet w[2] = {};
        for (uint32_t k = 0; k < 2; k++) {
            w[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[k].dstSet = set, w[k].dstBinding = k, w[k].descriptorCount = 1;
            w[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, w[k].pBufferInfo = &bi[k];
        }
        vkUpdateDescriptorSets(d.device, 2, w, 0, nullptr);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cb, &begin);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, d.pipeline);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, d.layout, 0, 1, &set, 0, nullptr);
        const uint32_t push[8] = {width, height, slices, bw, bh, srgb ? 1u : 0u, kInWord, kOutWord};
        vkCmdPushConstants(cb, d.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, push);
        vkCmdDispatch(cb, (width + 7) / 8, (height + 7) / 8, slices);
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr,
                             0, nullptr);
        vkEndCommandBuffer(cb);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1, si.pCommandBuffers = &cb;
        ok = vkQueueSubmit(d.queue, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS && vkQueueWaitIdle(d.queue) == VK_SUCCESS;
    }
    if (ok) rgba.assign(out.ptr + kOutWord * 4, out.ptr + kOutWord * 4 + texels * 4);
    if (cb) vkFreeCommandBuffers(d.device, d.pool, 1, &cb);
    if (set) vkFreeDescriptorSets(d.device, d.descriptors, 1, &set);
    free_buffer(d, in), free_buffer(d, out);
    return ok;
}

// An LDR void-extent block of colour `c` (16-bit channels; the decoder keeps their top bytes).
void void_extent(uint8_t* b, const uint16_t c[4]) {
    const uint64_t lo = 0xFFFFFFFFFFFFFDFCull;  // mode 0x1FC, LDR, the extent coordinates all ones (none given)
    const uint64_t hi = uint64_t(c[0]) | uint64_t(c[1]) << 16 | uint64_t(c[2]) << 32 | uint64_t(c[3]) << 48;
    std::memcpy(b, &lo, 8), std::memcpy(b + 8, &hi, 8);
}

// One image's blocks: every 16th a void extent, a quarter random (mostly invalid), the rest random but valid.
std::vector<uint8_t> make_blocks(std::mt19937_64& rng, uint64_t count, uint32_t bw, uint32_t bh) {
    std::vector<uint8_t> blocks(count * 16);
    uint8_t texels[12 * 12 * 4];
    for (uint64_t k = 0; k < count; k++) {
        uint8_t* b = blocks.data() + k * 16;
        if (k % 16 == 5) {
            const uint64_t r = rng();
            const uint16_t c[4] = {uint16_t(r), uint16_t(r >> 16), uint16_t(r >> 32), uint16_t(r >> 48)};
            void_extent(b, c);
            continue;
        }
        for (int tries = 0; tries < 200; tries++) {
            const uint64_t w[2] = {rng(), rng()};
            std::memcpy(b, w, 16);
            if (k % 4 == 3 || nx::nvn::astc_decode_block(b, bw, bh, false, texels)) break;
        }
    }
    return blocks;
}

bool test_device(VkPhysicalDevice physical) {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physical, &props);
    Device d;
    if (!make_device(physical, d)) {
        std::printf("FAIL: %s: no compute pipeline for the decoder\n", props.deviceName);
        free_device(d);
        return false;
    }
    static const uint32_t kSizes[][2] = {{4, 4},  {5, 4},  {5, 5},  {6, 5},  {6, 6},   {8, 5},   {8, 6},
                                         {8, 8},  {10, 5}, {10, 6}, {10, 8}, {10, 10}, {12, 10}, {12, 12}};
    std::mt19937_64 rng(0xA57C);
    uint64_t texels = 0, mismatched = 0, blocks_seen = 0, invalid = 0;
    bool ok = true;
    for (const auto& s : kSizes)
        for (int srgb = 0; srgb < 2 && ok; srgb++) {
            const uint32_t bw = s[0], bh = s[1], slices = 2;
            // Edge blocks only partly inside the image, on both axes.
            const uint32_t width = 23 * bw - bw / 2, height = 11 * bh - 1;
            const uint64_t count = uint64_t((width + bw - 1) / bw) * ((height + bh - 1) / bh) * slices;
            std::vector<uint8_t> blocks = make_blocks(rng, count, bw, bh), gpu;
            std::vector<uint8_t> cpu(uint64_t(width) * height * slices * 4);
            invalid += nx::nvn::astc_decode_image(blocks.data(), width, height, slices, bw, bh, srgb != 0, cpu.data());
            blocks_seen += count;
            if (!decode_gpu(d, blocks, width, height, slices, bw, bh, srgb != 0, gpu)) {
                std::printf("FAIL: %s: the dispatch failed\n", props.deviceName);
                ok = false;
                break;
            }
            uint64_t bad = 0;
            for (uint64_t k = 0; k < cpu.size() / 4; k++)
                if (std::memcmp(&cpu[k * 4], &gpu[k * 4], 4) != 0 && bad++ < 3)
                    std::printf("  %ux%u %s texel %llu: CPU %02x%02x%02x%02x, GPU %02x%02x%02x%02x\n", bw, bh,
                                srgb ? "sRGB" : "UNORM", (unsigned long long)k, cpu[k * 4], cpu[k * 4 + 1],
                                cpu[k * 4 + 2], cpu[k * 4 + 3], gpu[k * 4], gpu[k * 4 + 1], gpu[k * 4 + 2],
                                gpu[k * 4 + 3]);
            texels += cpu.size() / 4, mismatched += bad;
        }
    if (ok && mismatched) std::printf("FAIL: %s: %llu of %llu texels differ\n", props.deviceName,
                                      (unsigned long long)mismatched, (unsigned long long)texels);
    if (ok && !mismatched)
        std::printf("astc_gpu_test: %s: %llu texels of %llu blocks (%llu invalid), all as the CPU decodes them\n",
                    props.deviceName, (unsigned long long)texels, (unsigned long long)blocks_seen,
                    (unsigned long long)invalid);
    free_device(d);
    return ok && !mismatched;
}

}  // namespace

int main() {
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "astc_gpu_test", app.apiVersion = VK_API_VERSION_1_0;
    VkInstanceCreateInfo ii{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ii.pApplicationInfo = &app;
    VkInstance instance = VK_NULL_HANDLE;
    uint32_t n = 0;
    if (vkCreateInstance(&ii, nullptr, &instance) != VK_SUCCESS ||
        vkEnumeratePhysicalDevices(instance, &n, nullptr) != VK_SUCCESS || !n) {
        std::printf("astc_gpu_test: no Vulkan device: skipped\n");
        if (instance) vkDestroyInstance(instance, nullptr);
        return 77;
    }
    std::vector<VkPhysicalDevice> devices(n);
    vkEnumeratePhysicalDevices(instance, &n, devices.data());
    for (VkPhysicalDevice p : devices)
        if (!test_device(p)) g_failed++;
    vkDestroyInstance(instance, nullptr);
    return g_failed ? 1 : 0;
}
