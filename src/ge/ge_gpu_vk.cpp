#include "ge/ge_gpu_vk.hpp"

#include "ge/ge_perf.hpp"

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <unordered_map>
#include <vector>

#include "ge_shaders.hpp"

namespace pes6::ge {
namespace {

constexpr std::uint32_t kLogicalW = 512u;
constexpr std::uint32_t kLogicalH = 272u;
constexpr VkDeviceSize kVertexBytes = 12u * 1024u * 1024u;
constexpr std::uint32_t kMaxSets = 8192u;
constexpr std::uint64_t kTextureBudget = 192ull * 1024ull * 1024ull;

struct PushConstants {
    std::uint32_t flags;
    std::uint32_t tex_func;
    std::uint32_t atest_func;
    std::uint32_t atest_ref;
    float env[4];
};

struct Draw {
    GpuDrawState state;
    std::uint32_t first = 0;
    std::uint32_t count = 0;
};

bool same_state(const GpuDrawState &a, const GpuDrawState &b) {
    return a.texture == b.texture && a.tex_func == b.tex_func &&
           a.tex_alpha == b.tex_alpha && a.tex_env == b.tex_env && a.blend == b.blend &&
           a.blend_eq == b.blend_eq && a.blend_src == b.blend_src &&
           a.blend_dst == b.blend_dst && a.blend_fix_a == b.blend_fix_a &&
           a.blend_fix_b == b.blend_fix_b && a.alpha_test == b.alpha_test &&
           a.atest_func == b.atest_func && a.atest_ref == b.atest_ref &&
           a.wrap_u == b.wrap_u && a.wrap_v == b.wrap_v &&
           a.clamp_u == b.clamp_u && a.clamp_v == b.clamp_v && a.linear == b.linear &&
           a.scissor == b.scissor && a.sc_x0 == b.sc_x0 && a.sc_y0 == b.sc_y0 &&
           a.sc_x1 == b.sc_x1 && a.sc_y1 == b.sc_y1;
}

// Factor de blend GE -> Vulkan. `fix` es el color fijo (RGB, R en el byte bajo).
VkBlendFactor map_factor(std::uint8_t code, std::uint32_t fix, bool is_dst,
                         bool &uses_constant) {
    switch (code) {
        case 0: return is_dst ? VK_BLEND_FACTOR_SRC_COLOR : VK_BLEND_FACTOR_DST_COLOR;
        case 1: return is_dst ? VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR
                              : VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
        case 2: case 6: return VK_BLEND_FACTOR_SRC_ALPHA;
        case 3: case 7: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        case 4: case 8: return VK_BLEND_FACTOR_DST_ALPHA;
        case 5: case 9: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
        default:
            if (fix == 0u) return VK_BLEND_FACTOR_ZERO;
            if (fix == 0x00FFFFFFu) return VK_BLEND_FACTOR_ONE;
            uses_constant = true;
            return VK_BLEND_FACTOR_CONSTANT_COLOR;
    }
}

VkBlendOp map_op(std::uint8_t eq) {
    switch (eq) {
        case 1: return VK_BLEND_OP_SUBTRACT;
        case 2: return VK_BLEND_OP_REVERSE_SUBTRACT;
        case 3: return VK_BLEND_OP_MIN;
        case 4: return VK_BLEND_OP_MAX;
        default: return VK_BLEND_OP_ADD;
    }
}

// Modo de direccion efectivo de un eje: TWRAP manda si lo fija; si no, se
// conservan clamp_u/clamp_v (compatibilidad con el estado anterior).
std::uint8_t sampler_mode(std::uint8_t wrap, bool clamp) {
    if (wrap >= 2u) return wrap == 2u ? 2u : 1u;  // 2 espejo; 3 -> clamp
    if (wrap == 1u) return 1u;
    return clamp ? 1u : 0u;
}

VkSamplerAddressMode address_mode(std::uint8_t mode) {
    switch (mode) {
        case 0: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
        case 2: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
        default: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
}

// Indices 0-7: las 8 combinaciones de repetir/clamp y filtro de siempre.
// Indices 8-25: combinaciones con espejo en algun eje (3x3 modos x 2 filtros).
std::uint32_t sampler_index(const GpuDrawState &st) {
    const std::uint32_t u = sampler_mode(st.wrap_u, st.clamp_u);
    const std::uint32_t v = sampler_mode(st.wrap_v, st.clamp_v);
    const std::uint32_t lin = st.linear ? 1u : 0u;
    if (u < 2u && v < 2u) return (u ? 1u : 0u) | (v ? 2u : 0u) | (lin << 2u);
    return 8u + (u * 3u + v) * 2u + lin;
}

constexpr std::uint32_t kSamplerCount = 8u + 9u * 2u;

struct Tex {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    std::uint32_t w = 0, h = 0;
    std::uint64_t key = 0;
    std::uint64_t last_frame = 0;
};

struct Target {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    std::uint32_t stride = 0, format = 0;
    std::uint64_t last_draw_frame = 0;
    bool drawn = false;
};

}  // namespace

struct GpuRenderer::Impl {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    std::uint32_t queue_family = 0;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;    // dibujo
    VkCommandBuffer ucmd = VK_NULL_HANDLE;   // subidas
    VkFence fence = VK_NULL_HANDLE;

    VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
    VkRenderPass pass = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool desc_pool = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkShaderModule vert = VK_NULL_HANDLE;
    VkShaderModule frag = VK_NULL_HANDLE;
    VkSampler samplers[kSamplerCount]{};
    std::map<std::uint32_t, VkPipeline> pipelines;
    std::unordered_map<std::uint64_t, VkDescriptorSet> sets;
    bool reset_pool_after_flush = false;

    VkBuffer vbuf = VK_NULL_HANDLE;
    VkDeviceMemory vmem = VK_NULL_HANDLE;
    GpuVertex *vptr = nullptr;
    std::uint32_t vused = 0;
    std::uint32_t vcap = 0;

    std::vector<Tex> texs;                       // handle = indice + 1
    std::unordered_map<std::uint64_t, std::uint32_t> by_key;
    std::uint64_t tex_bytes = 0;
    Tex dummy;

    std::map<std::uint32_t, Target> targets;
    std::uint32_t cur_addr = 0xFFFFFFFFu;
    Target *cur = nullptr;
    std::vector<Draw> draws;
    std::uint64_t frame = 0;
    std::uint32_t width = 0, height = 0;
    bool logged_texture_in_target = false;
};

namespace {

std::uint32_t find_memory(VkPhysicalDevice gpu, std::uint32_t bits, VkMemoryPropertyFlags wanted) {
    VkPhysicalDeviceMemoryProperties props{};
    vkGetPhysicalDeviceMemoryProperties(gpu, &props);
    for (std::uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        if ((bits & (1u << i)) != 0u && (props.memoryTypes[i].propertyFlags & wanted) == wanted)
            return i;
    }
    return UINT32_MAX;
}

}  // namespace

GpuRenderer::GpuRenderer() : impl_(new Impl) {}

std::unique_ptr<GpuRenderer> GpuRenderer::create(VulkanOffscreen &vk, std::uint32_t scale,
                                                 std::string &error) {
    std::unique_ptr<GpuRenderer> r(new GpuRenderer);
    r->vk_ = &vk;
    r->scale_ = std::clamp(scale, 1u, 4u);
    Impl &v = *r->impl_;
    const auto core = vk.core_handles();
    v.instance = reinterpret_cast<VkInstance>(core.instance);
    v.gpu = reinterpret_cast<VkPhysicalDevice>(core.gpu);
    v.device = reinterpret_cast<VkDevice>(core.device);
    v.queue = reinterpret_cast<VkQueue>(core.queue);
    v.queue_family = core.queue_family;
    v.width = kLogicalW * r->scale_;
    v.height = kLogicalH * r->scale_;
    auto fail = [&](const char *what) {
        error = what;
        r->broken_ = true;
        return std::unique_ptr<GpuRenderer>();
    };
    if (v.device == VK_NULL_HANDLE) return fail("sin dispositivo Vulkan");

    // Pool propio (el del presentador es de otro uso).
    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.queueFamilyIndex = v.queue_family;
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    if (vkCreateCommandPool(v.device, &pci, nullptr, &v.pool) != VK_SUCCESS)
        return fail("vkCreateCommandPool");
    VkCommandBufferAllocateInfo cba{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cba.commandPool = v.pool;
    cba.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cba.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(v.device, &cba, &v.cmd) != VK_SUCCESS ||
        vkAllocateCommandBuffers(v.device, &cba, &v.ucmd) != VK_SUCCESS)
        return fail("vkAllocateCommandBuffers");
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vkCreateFence(v.device, &fci, nullptr, &v.fence) != VK_SUCCESS) return fail("fence");

    // Render pass: la imagen se conserva entre frames (loadOp LOAD).
    VkAttachmentDescription att{};
    att.format = v.format;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;
    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                       VK_PIPELINE_STAGE_TRANSFER_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT |
                        VK_ACCESS_TRANSFER_WRITE_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo rpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpi.attachmentCount = 1;
    rpi.pAttachments = &att;
    rpi.subpassCount = 1;
    rpi.pSubpasses = &sub;
    rpi.dependencyCount = 1;
    rpi.pDependencies = &dep;
    if (vkCreateRenderPass(v.device, &rpi, nullptr, &v.pass) != VK_SUCCESS)
        return fail("vkCreateRenderPass");

    // Descriptores: una textura combinada.
    VkDescriptorSetLayoutBinding bind{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                      VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dsl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dsl.bindingCount = 1;
    dsl.pBindings = &bind;
    if (vkCreateDescriptorSetLayout(v.device, &dsl, nullptr, &v.set_layout) != VK_SUCCESS)
        return fail("descriptor layout");
    VkDescriptorPoolSize psz{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaxSets};
    VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.maxSets = kMaxSets;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &psz;
    if (vkCreateDescriptorPool(v.device, &dpi, nullptr, &v.desc_pool) != VK_SUCCESS)
        return fail("descriptor pool");
    VkPushConstantRange pcr{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConstants)};
    VkPipelineLayoutCreateInfo plc{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plc.setLayoutCount = 1;
    plc.pSetLayouts = &v.set_layout;
    plc.pushConstantRangeCount = 1;
    plc.pPushConstantRanges = &pcr;
    if (vkCreatePipelineLayout(v.device, &plc, nullptr, &v.pipeline_layout) != VK_SUCCESS)
        return fail("pipeline layout");

    auto make_module = [&](const unsigned int *code, unsigned long words, VkShaderModule &out) {
        VkShaderModuleCreateInfo smi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        smi.codeSize = words * 4u;
        smi.pCode = code;
        return vkCreateShaderModule(v.device, &smi, nullptr, &out) == VK_SUCCESS;
    };
    if (!make_module(shaders::kGeVertSpv, shaders::kGeVertSpvWords, v.vert) ||
        !make_module(shaders::kGeFragSpv, shaders::kGeFragSpvWords, v.frag))
        return fail("shaders GE");

    // 8 samplers base (repetir/clamp U, V y filtro) + los de espejo.
    for (std::uint32_t i = 0; i < kSamplerCount; ++i) {
        std::uint32_t mode_u = 0, mode_v = 0, linear = 0;
        if (i < 8u) {
            mode_u = (i & 1u) != 0u ? 1u : 0u;
            mode_v = (i & 2u) != 0u ? 1u : 0u;
            linear = (i & 4u) != 0u ? 1u : 0u;
        } else {
            const std::uint32_t combo = (i - 8u) / 2u;
            mode_u = combo / 3u;
            mode_v = combo % 3u;
            linear = (i - 8u) & 1u;
            if (mode_u < 2u && mode_v < 2u) continue;  // ya esta en 0-7
        }
        VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        const VkFilter filter = linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        sci.magFilter = filter;
        sci.minFilter = filter;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = address_mode(static_cast<std::uint8_t>(mode_u));
        sci.addressModeV = address_mode(static_cast<std::uint8_t>(mode_v));
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.maxLod = 0.0f;
        if (vkCreateSampler(v.device, &sci, nullptr, &v.samplers[i]) != VK_SUCCESS)
            return fail("sampler");
    }

    // Buffer de vertices persistente (host visible + coherente).
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = kVertexBytes;
    bci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (vkCreateBuffer(v.device, &bci, nullptr, &v.vbuf) != VK_SUCCESS) return fail("vbuf");
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(v.device, v.vbuf, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = find_memory(v.gpu, req.memoryTypeBits,
                                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    void *mapped = nullptr;
    if (mai.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(v.device, &mai, nullptr, &v.vmem) != VK_SUCCESS ||
        vkBindBufferMemory(v.device, v.vbuf, v.vmem, 0) != VK_SUCCESS ||
        vkMapMemory(v.device, v.vmem, 0, kVertexBytes, 0, &mapped) != VK_SUCCESS)
        return fail("memoria de vertices");
    v.vptr = static_cast<GpuVertex *>(mapped);
    v.vcap = static_cast<std::uint32_t>(kVertexBytes / sizeof(GpuVertex));

    // Textura blanca 1x1 para los draws sin textura.
    const std::uint8_t white[4] = {255, 255, 255, 255};
    const std::uint32_t h = r->create_texture(0xFFFFFFFFFFFFFFFFull, 1, 1, white);
    if (h == 0u) return fail("textura blanca");
    v.dummy = v.texs[h - 1u];
    return r;
}

GpuRenderer::~GpuRenderer() {
    Impl &v = *impl_;
    if (v.device == VK_NULL_HANDLE) return;
    vkDeviceWaitIdle(v.device);
    for (auto &t : v.texs) {
        if (t.view) vkDestroyImageView(v.device, t.view, nullptr);
        if (t.image) vkDestroyImage(v.device, t.image, nullptr);
        if (t.memory) vkFreeMemory(v.device, t.memory, nullptr);
    }
    for (auto &kv : v.targets) {
        Target &t = kv.second;
        if (t.framebuffer) vkDestroyFramebuffer(v.device, t.framebuffer, nullptr);
        if (t.view) vkDestroyImageView(v.device, t.view, nullptr);
        if (t.image) vkDestroyImage(v.device, t.image, nullptr);
        if (t.memory) vkFreeMemory(v.device, t.memory, nullptr);
    }
    for (auto &kv : v.pipelines) vkDestroyPipeline(v.device, kv.second, nullptr);
    for (auto s : v.samplers) if (s) vkDestroySampler(v.device, s, nullptr);
    if (v.vptr) vkUnmapMemory(v.device, v.vmem);
    if (v.vbuf) vkDestroyBuffer(v.device, v.vbuf, nullptr);
    if (v.vmem) vkFreeMemory(v.device, v.vmem, nullptr);
    if (v.vert) vkDestroyShaderModule(v.device, v.vert, nullptr);
    if (v.frag) vkDestroyShaderModule(v.device, v.frag, nullptr);
    if (v.pipeline_layout) vkDestroyPipelineLayout(v.device, v.pipeline_layout, nullptr);
    if (v.desc_pool) vkDestroyDescriptorPool(v.device, v.desc_pool, nullptr);
    if (v.set_layout) vkDestroyDescriptorSetLayout(v.device, v.set_layout, nullptr);
    if (v.pass) vkDestroyRenderPass(v.device, v.pass, nullptr);
    if (v.fence) vkDestroyFence(v.device, v.fence, nullptr);
    if (v.pool) vkDestroyCommandPool(v.device, v.pool, nullptr);
}

namespace {

// Ejecuta `cmd` y espera a que termine.
bool submit_wait(VkDevice device, VkQueue queue, VkCommandBuffer cmd, VkFence fence) {
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    if (vkQueueSubmit(queue, 1, &si, fence) != VK_SUCCESS) return false;
    const VkResult w = vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
    vkResetFences(device, 1, &fence);
    return w == VK_SUCCESS;
}

VkImageMemoryBarrier barrier(VkImage image, VkImageLayout from, VkImageLayout to,
                             VkAccessFlags src, VkAccessFlags dst) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = src;
    b.dstAccessMask = dst;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return b;
}

}  // namespace

std::uint32_t GpuRenderer::find_texture(std::uint64_t key) {
    Impl &v = *impl_;
    const auto it = v.by_key.find(key);
    if (it == v.by_key.end()) return 0u;
    v.texs[it->second - 1u].last_frame = v.frame;
    return it->second;
}

std::uint32_t GpuRenderer::create_texture(std::uint64_t key, std::uint32_t w, std::uint32_t h,
                                          const std::uint8_t *rgba) {
    PerfTimer timer(PerfSlot::TexUpload);
    Impl &v = *impl_;
    if (broken_ || rgba == nullptr || w == 0u || h == 0u) return 0u;
    Tex t;
    t.w = w;
    t.h = h;
    t.key = key;
    t.last_frame = v.frame;
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent = {w, h, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory smem = VK_NULL_HANDLE;
    auto cleanup = [&](bool keep) {
        if (staging) vkDestroyBuffer(v.device, staging, nullptr);
        if (smem) vkFreeMemory(v.device, smem, nullptr);
        if (!keep) {
            if (t.view) vkDestroyImageView(v.device, t.view, nullptr);
            if (t.image) vkDestroyImage(v.device, t.image, nullptr);
            if (t.memory) vkFreeMemory(v.device, t.memory, nullptr);
        }
    };
    if (vkCreateImage(v.device, &ici, nullptr, &t.image) != VK_SUCCESS) { cleanup(false); return 0u; }
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(v.device, t.image, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = find_memory(v.gpu, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mai.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(v.device, &mai, nullptr, &t.memory) != VK_SUCCESS ||
        vkBindImageMemory(v.device, t.image, t.memory, 0) != VK_SUCCESS) {
        cleanup(false);
        return 0u;
    }
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = t.image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = VK_FORMAT_R8G8B8A8_UNORM;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(v.device, &vci, nullptr, &t.view) != VK_SUCCESS) { cleanup(false); return 0u; }

    const VkDeviceSize bytes = static_cast<VkDeviceSize>(w) * h * 4u;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = bytes;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (vkCreateBuffer(v.device, &bci, nullptr, &staging) != VK_SUCCESS) { cleanup(false); return 0u; }
    VkMemoryRequirements sreq{};
    vkGetBufferMemoryRequirements(v.device, staging, &sreq);
    VkMemoryAllocateInfo smai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    smai.allocationSize = sreq.size;
    smai.memoryTypeIndex = find_memory(v.gpu, sreq.memoryTypeBits,
                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    void *dst = nullptr;
    if (smai.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(v.device, &smai, nullptr, &smem) != VK_SUCCESS ||
        vkBindBufferMemory(v.device, staging, smem, 0) != VK_SUCCESS ||
        vkMapMemory(v.device, smem, 0, bytes, 0, &dst) != VK_SUCCESS) {
        cleanup(false);
        return 0u;
    }
    std::memcpy(dst, rgba, static_cast<std::size_t>(bytes));
    vkUnmapMemory(v.device, smem);

    vkResetCommandBuffer(v.ucmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(v.ucmd, &bi);
    VkImageMemoryBarrier to_dst = barrier(t.image, VK_IMAGE_LAYOUT_UNDEFINED,
                                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                                          VK_ACCESS_TRANSFER_WRITE_BIT);
    vkCmdPipelineBarrier(v.ucmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &to_dst);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {w, h, 1};
    vkCmdCopyBufferToImage(v.ucmd, staging, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    VkImageMemoryBarrier to_read = barrier(t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                           VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    vkCmdPipelineBarrier(v.ucmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &to_read);
    vkEndCommandBuffer(v.ucmd);
    const bool ok = submit_wait(v.device, v.queue, v.ucmd, v.fence);
    cleanup(ok);
    if (!ok) { broken_ = true; return 0u; }
    v.tex_bytes += bytes;
    v.texs.push_back(t);
    const std::uint32_t handle = static_cast<std::uint32_t>(v.texs.size());
    if (key != 0xFFFFFFFFFFFFFFFFull) v.by_key[key] = handle;
    return handle;
}

void GpuRenderer::begin_target(std::uint32_t address, std::uint32_t stride, std::uint32_t format) {
    Impl &v = *impl_;
    if (broken_) return;
    if (v.cur != nullptr && v.cur_addr == address) {
        v.cur->stride = stride;
        v.cur->format = format;
        return;
    }
    // Cambio de destino: lo pendiente pertenece al anterior.
    if (!v.draws.empty()) flush();
    if (broken_) return;
    auto it = v.targets.find(address);
    if (it == v.targets.end()) {
        Target t;
        t.stride = stride;
        t.format = format;
        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = v.format;
        ici.extent = {v.width, v.height, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                    VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkMemoryRequirements req{};
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        bool ok = vkCreateImage(v.device, &ici, nullptr, &t.image) == VK_SUCCESS;
        if (ok) {
            vkGetImageMemoryRequirements(v.device, t.image, &req);
            mai.allocationSize = req.size;
            mai.memoryTypeIndex = find_memory(v.gpu, req.memoryTypeBits,
                                              VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            ok = mai.memoryTypeIndex != UINT32_MAX &&
                 vkAllocateMemory(v.device, &mai, nullptr, &t.memory) == VK_SUCCESS &&
                 vkBindImageMemory(v.device, t.image, t.memory, 0) == VK_SUCCESS;
        }
        if (ok) {
            VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vci.image = t.image;
            vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vci.format = v.format;
            vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            ok = vkCreateImageView(v.device, &vci, nullptr, &t.view) == VK_SUCCESS;
        }
        if (ok) {
            VkFramebufferCreateInfo fbi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fbi.renderPass = v.pass;
            fbi.attachmentCount = 1;
            fbi.pAttachments = &t.view;
            fbi.width = v.width;
            fbi.height = v.height;
            fbi.layers = 1;
            ok = vkCreateFramebuffer(v.device, &fbi, nullptr, &t.framebuffer) == VK_SUCCESS;
        }
        if (ok) {
            // Negro opaco y layout de dibujo.
            vkResetCommandBuffer(v.ucmd, 0);
            VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            vkBeginCommandBuffer(v.ucmd, &bi);
            VkImageMemoryBarrier b1 = barrier(t.image, VK_IMAGE_LAYOUT_UNDEFINED,
                                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                                              VK_ACCESS_TRANSFER_WRITE_BIT);
            vkCmdPipelineBarrier(v.ucmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b1);
            VkClearColorValue black{};
            black.float32[3] = 1.0f;
            VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdClearColorImage(v.ucmd, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
            VkImageMemoryBarrier b2 = barrier(t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                              VK_ACCESS_TRANSFER_WRITE_BIT,
                                              VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
            vkCmdPipelineBarrier(v.ucmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0,
                                 nullptr, 1, &b2);
            vkEndCommandBuffer(v.ucmd);
            ok = submit_wait(v.device, v.queue, v.ucmd, v.fence);
        }
        if (!ok) {
            std::fprintf(stderr, "[gpu] no se pudo crear el framebuffer GPU 0x%X\n", address);
            broken_ = true;
            return;
        }
        std::fprintf(stderr, "[gpu] framebuffer GPU 0x%X %ux%u (x%u)\n", address, v.width,
                     v.height, scale_);
        it = v.targets.emplace(address, t).first;
    }
    v.cur = &it->second;
    v.cur_addr = address;
    v.cur->stride = stride;
    v.cur->format = format;
}

void GpuRenderer::draw_triangles(const GpuDrawState &state, const GpuVertex *verts,
                                 std::size_t count) {
    Impl &v = *impl_;
    if (std::getenv("PES6_GPU_TRACE") != nullptr) {
        static int n = 0;
        static int nonzero = 0;
        ++n;
        if (verts[0].rgba != 0u && nonzero < 6) {
            ++nonzero;
            std::fprintf(stderr,
                "[gpu-tri] #%d v0=(%.1f,%.1f) uv=(%.3f,%.3f) color=%08X blend=%d tex=%u\n",
                n, verts[0].x, verts[0].y, verts[0].u, verts[0].v, verts[0].rgba,
                state.blend ? 1 : 0, state.texture);
        }
    }
    if (broken_ || v.cur == nullptr || count == 0u) return;
    if (v.vused + count > v.vcap) flush();
    if (broken_ || v.vused + count > v.vcap) return;
    std::memcpy(v.vptr + v.vused, verts, count * sizeof(GpuVertex));
    if (!v.draws.empty() && same_state(v.draws.back().state, state) &&
        v.draws.back().first + v.draws.back().count == v.vused) {
        v.draws.back().count += static_cast<std::uint32_t>(count);
    } else {
        Draw d;
        d.state = state;
        d.first = v.vused;
        d.count = static_cast<std::uint32_t>(count);
        v.draws.push_back(d);
    }
    v.vused += static_cast<std::uint32_t>(count);
    v.cur->drawn = true;
    v.cur->last_draw_frame = v.frame;
}

namespace {

VkPipeline get_pipeline(GpuRenderer::Impl &v, const GpuDrawState &st, bool &uses_constant,
                        std::uint32_t &constant_rgb) {
    VkBlendFactor src = VK_BLEND_FACTOR_ONE, dst = VK_BLEND_FACTOR_ZERO;
    VkBlendOp op = VK_BLEND_OP_ADD;
    uses_constant = false;
    constant_rgb = 0u;
    std::uint32_t key = 0u;
    if (st.blend) {
        bool c1 = false, c2 = false;
        src = map_factor(st.blend_src, st.blend_fix_a, false, c1);
        dst = map_factor(st.blend_dst, st.blend_fix_b, true, c2);
        op = map_op(st.blend_eq);
        uses_constant = c1 || c2;
        constant_rgb = c2 ? st.blend_fix_b : st.blend_fix_a;
        key = 1u | (static_cast<std::uint32_t>(src) << 4u) |
              (static_cast<std::uint32_t>(dst) << 12u) | (static_cast<std::uint32_t>(op) << 20u);
    }
    const auto it = v.pipelines.find(key);
    if (it != v.pipelines.end()) return it->second;

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = v.vert;
    stages[0].pName = "main";
    stages[1] = stages[0];
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = v.frag;
    VkVertexInputBindingDescription binding{0, sizeof(GpuVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attrs[3] = {
        {0, 0, VK_FORMAT_R32G32_SFLOAT, 0},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, 8},
        {2, 0, VK_FORMAT_R8G8B8A8_UNORM, 16},
    };
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &binding;
    vi.vertexAttributeDescriptionCount = 3;
    vi.pVertexAttributeDescriptions = attrs;
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1;
    vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState cba{};
    cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                         VK_COLOR_COMPONENT_B_BIT;
    cba.blendEnable = st.blend ? VK_TRUE : VK_FALSE;
    cba.srcColorBlendFactor = src;
    cba.dstColorBlendFactor = dst;
    cba.colorBlendOp = op;
    cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    cba.alphaBlendOp = VK_BLEND_OP_ADD;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &cba;
    const VkDynamicState dyn[3] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                                   VK_DYNAMIC_STATE_BLEND_CONSTANTS};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = 3;
    ds.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gp.stageCount = 2;
    gp.pStages = stages;
    gp.pVertexInputState = &vi;
    gp.pInputAssemblyState = &ia;
    gp.pViewportState = &vp;
    gp.pRasterizationState = &rs;
    gp.pMultisampleState = &ms;
    gp.pColorBlendState = &cb;
    gp.pDynamicState = &ds;
    gp.layout = v.pipeline_layout;
    gp.renderPass = v.pass;
    gp.subpass = 0;
    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult pipe_result =
        vkCreateGraphicsPipelines(v.device, VK_NULL_HANDLE, 1, &gp, nullptr, &pipeline);
    if (pipe_result != VK_SUCCESS) {
        std::fprintf(stderr, "[gpu] vkCreateGraphicsPipelines fallo (%d) key=%X\n",
                     static_cast<int>(pipe_result), key);
        return VK_NULL_HANDLE;
    }
    v.pipelines[key] = pipeline;
    return pipeline;
}

// Descriptor (textura, sampler). Devuelve el dummy blanco si no hay sitio.
VkDescriptorSet get_set(GpuRenderer::Impl &v, std::uint32_t tex, std::uint32_t sampler_idx) {
    const std::uint64_t key = (static_cast<std::uint64_t>(tex) << 5u) | sampler_idx;
    const auto it = v.sets.find(key);
    if (it != v.sets.end()) return it->second;
    const Tex &t = tex == 0u ? v.dummy : v.texs[tex - 1u];
    VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dai.descriptorPool = v.desc_pool;
    dai.descriptorSetCount = 1;
    dai.pSetLayouts = &v.set_layout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (vkAllocateDescriptorSets(v.device, &dai, &set) != VK_SUCCESS) {
        v.reset_pool_after_flush = true;
        if (tex == 0u) return VK_NULL_HANDLE;
        return get_set(v, 0u, 0u);
    }
    VkDescriptorImageInfo info{v.samplers[sampler_idx], t.view,
                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &info;
    vkUpdateDescriptorSets(v.device, 1, &w, 0, nullptr);
    v.sets[key] = set;
    return set;
}

}  // namespace

void GpuRenderer::flush() {
    Impl &v = *impl_;
    if (broken_ || v.draws.empty() || v.cur == nullptr) {
        v.draws.clear();
        v.vused = 0;
        return;
    }
    if (std::getenv("PES6_GPU_TRACE") != nullptr) {
        static int n = 0;
        if (n < 6) {
            ++n;
            std::size_t with_tex = 0;
            for (const Draw &d : v.draws) if (d.state.texture != 0u) ++with_tex;
            std::fprintf(stderr, "[gpu-flush] draws=%zu tex_draws=%zu vused=%u target=%X\n",
                         v.draws.size(), with_tex, v.vused, v.cur_addr);
        }
    }
    vkResetCommandBuffer(v.cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(v.cmd, &bi);
    VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rp.renderPass = v.pass;
    rp.framebuffer = v.cur->framebuffer;
    rp.renderArea.extent = {v.width, v.height};
    vkCmdBeginRenderPass(v.cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp{0.0f, 0.0f, static_cast<float>(v.width), static_cast<float>(v.height), 0.0f, 1.0f};
    vkCmdSetViewport(v.cmd, 0, 1, &vp);
    const VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(v.cmd, 0, 1, &v.vbuf, &zero);
    VkPipeline bound_pipe = VK_NULL_HANDLE;
    VkDescriptorSet bound_set = VK_NULL_HANDLE;
    const float s = static_cast<float>(scale_);
    for (const Draw &d : v.draws) {
        GpuDrawState st_override = d.state;
        if (std::getenv("PES6_GPU_NOBLEND") != nullptr) st_override.blend = false;
        if (std::getenv("PES6_GPU_NOTEX") != nullptr) st_override.texture = 0;
        if (std::getenv("PES6_GPU_NOATEST") != nullptr) st_override.alpha_test = false;
        if (std::getenv("PES6_GPU_NEAREST") != nullptr) st_override.linear = false;
        const GpuDrawState &st = st_override;
        bool uses_const = false;
        std::uint32_t const_rgb = 0u;
        const VkPipeline pipe = get_pipeline(v, st, uses_const, const_rgb);
        if (pipe == VK_NULL_HANDLE) continue;
        if (pipe != bound_pipe) {
            vkCmdBindPipeline(v.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
            bound_pipe = pipe;
        }
        const std::uint32_t sampler_idx = sampler_index(st);
        const VkDescriptorSet set = get_set(v, st.texture, st.texture != 0u ? sampler_idx : 0u);
        if (set == VK_NULL_HANDLE) continue;
        if (set != bound_set) {
            vkCmdBindDescriptorSets(v.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, v.pipeline_layout,
                                    0, 1, &set, 0, nullptr);
            bound_set = set;
        }
        PushConstants pc{};
        pc.flags = (st.texture != 0u ? 1u : 0u) | (st.alpha_test ? 2u : 0u);
        pc.tex_func = st.tex_func;
        pc.atest_func = st.atest_func;
        pc.atest_ref = st.atest_ref;
        pc.env[0] = static_cast<float>(st.tex_env & 0xFFu) / 255.0f;
        pc.env[1] = static_cast<float>((st.tex_env >> 8u) & 0xFFu) / 255.0f;
        pc.env[2] = static_cast<float>((st.tex_env >> 16u) & 0xFFu) / 255.0f;
        pc.env[3] = 1.0f;
        vkCmdPushConstants(v.cmd, v.pipeline_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof pc, &pc);
        if (uses_const) {
            const float bc[4] = {static_cast<float>(const_rgb & 0xFFu) / 255.0f,
                                 static_cast<float>((const_rgb >> 8u) & 0xFFu) / 255.0f,
                                 static_cast<float>((const_rgb >> 16u) & 0xFFu) / 255.0f, 1.0f};
            vkCmdSetBlendConstants(v.cmd, bc);
        }
        VkRect2D sc{{0, 0}, {v.width, v.height}};
        if (st.scissor) {
            const std::int32_t x0 = std::clamp(static_cast<std::int32_t>(st.sc_x0 * s), 0,
                                               static_cast<std::int32_t>(v.width));
            const std::int32_t y0 = std::clamp(static_cast<std::int32_t>(st.sc_y0 * s), 0,
                                               static_cast<std::int32_t>(v.height));
            const std::int32_t x1 = std::clamp(static_cast<std::int32_t>((st.sc_x1 + 1) * s), 0,
                                               static_cast<std::int32_t>(v.width));
            const std::int32_t y1 = std::clamp(static_cast<std::int32_t>((st.sc_y1 + 1) * s), 0,
                                               static_cast<std::int32_t>(v.height));
            if (x1 > x0 && y1 > y0) {
                sc.offset = {x0, y0};
                sc.extent = {static_cast<std::uint32_t>(x1 - x0), static_cast<std::uint32_t>(y1 - y0)};
            }
        }
        vkCmdSetScissor(v.cmd, 0, 1, &sc);
        vkCmdDraw(v.cmd, d.count, 1, d.first, 0);
        perf_count(PerfSlot::Draws);
        perf_count(PerfSlot::Triangles, d.count / 3u);
    }
    vkCmdEndRenderPass(v.cmd);
    vkEndCommandBuffer(v.cmd);
    {
        PerfTimer timer(PerfSlot::GpuSubmit);
        if (!submit_wait(v.device, v.queue, v.cmd, v.fence)) broken_ = true;
    }
    perf_count(PerfSlot::Flushes);
    v.draws.clear();
    v.vused = 0;
    if (v.reset_pool_after_flush) {
        vkResetDescriptorPool(v.device, v.desc_pool, 0);
        v.sets.clear();
        v.reset_pool_after_flush = false;
    }
}

bool GpuRenderer::has_target(std::uint32_t address) const {
    const Impl &v = *impl_;
    return v.targets.find(address) != v.targets.end();
}

bool GpuRenderer::read_target(std::uint32_t address, std::vector<std::uint8_t> &rgba) {
    Impl &v = *impl_;
    if (broken_) return false;
    auto it = v.targets.find(address);
    if (it == v.targets.end()) return false;
    flush();
    if (v.cur == nullptr) return false;
    const VkImage image = v.cur->image;
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(v.width) * v.height * 4u;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = bytes;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (vkCreateBuffer(v.device, &bci, nullptr, &staging) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(v.device, staging, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = find_memory(v.gpu, req.memoryTypeBits,
                                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (mai.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(v.device, &mai, nullptr, &memory) != VK_SUCCESS ||
        vkBindBufferMemory(v.device, staging, memory, 0) != VK_SUCCESS) {
        vkDestroyBuffer(v.device, staging, nullptr);
        return false;
    }
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    if (vkBeginCommandBuffer(v.cmd, &bi) != VK_SUCCESS) return false;
    if (const char *hex = std::getenv("PES6_GPU_CLEAR")) {
        const std::uint32_t rgba = static_cast<std::uint32_t>(std::strtoul(hex, nullptr, 16));
        VkClearColorValue cc{};
        cc.float32[0] = ((rgba >> 24) & 0xFFu) / 255.0f;
        cc.float32[1] = ((rgba >> 16) & 0xFFu) / 255.0f;
        cc.float32[2] = ((rgba >> 8) & 0xFFu) / 255.0f;
        cc.float32[3] = 1.0f;
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(v.cmd, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                             &cc, 1, &range);
        VkImageMemoryBarrier b = barrier(image,
                                         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                         VK_ACCESS_TRANSFER_WRITE_BIT,
                                         VK_ACCESS_TRANSFER_READ_BIT);
        vkCmdPipelineBarrier(v.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    }
    auto to_src = barrier(image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    vkCmdPipelineBarrier(v.cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                         &to_src);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {v.width, v.height, 1};
    vkCmdCopyImageToBuffer(v.cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           staging, 1, &copy);
    auto to_color = barrier(image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                            VK_ACCESS_TRANSFER_READ_BIT,
                            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    vkCmdPipelineBarrier(v.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &to_color);
    vkEndCommandBuffer(v.cmd);
    const bool ok = submit_wait(v.device, v.queue, v.cmd, v.fence);
    if (ok) {
        void *ptr = nullptr;
        if (vkMapMemory(v.device, memory, 0, bytes, 0, &ptr) == VK_SUCCESS) {
            rgba.resize(static_cast<std::size_t>(bytes));
            std::memcpy(rgba.data(), ptr, static_cast<std::size_t>(bytes));
            vkUnmapMemory(v.device, memory);
        } else {
            rgba.clear();
        }
    }
    vkDestroyBuffer(v.device, staging, nullptr);
    vkFreeMemory(v.device, memory, nullptr);
    return ok && !rgba.empty();
}

bool GpuRenderer::read_texture(std::uint32_t handle, std::vector<std::uint8_t> &rgba) {
    Impl &v = *impl_;
    if (broken_ || handle == 0u || handle > v.texs.size()) return false;
    const Tex &t = v.texs[handle - 1u];
    if (t.image == VK_NULL_HANDLE) return false;
    const std::uint32_t w = t.w, h = t.h;
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(w) * h * 4u;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = bytes;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (vkCreateBuffer(v.device, &bci, nullptr, &staging) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(v.device, staging, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = find_memory(v.gpu, req.memoryTypeBits,
                                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (mai.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(v.device, &mai, nullptr, &memory) != VK_SUCCESS ||
        vkBindBufferMemory(v.device, staging, memory, 0) != VK_SUCCESS) {
        vkDestroyBuffer(v.device, staging, nullptr);
        return false;
    }
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    vkBeginCommandBuffer(v.cmd, &bi);
    auto to_src = barrier(t.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                          VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    vkCmdPipelineBarrier(v.cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                         &to_src);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {w, h, 1};
    vkCmdCopyImageToBuffer(v.cmd, t.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           staging, 1, &copy);
    auto to_read = barrier(t.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT);
    vkCmdPipelineBarrier(v.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &to_read);
    vkEndCommandBuffer(v.cmd);
    const bool ok = submit_wait(v.device, v.queue, v.cmd, v.fence);
    if (ok) {
        void *ptr = nullptr;
        if (vkMapMemory(v.device, memory, 0, bytes, 0, &ptr) == VK_SUCCESS) {
            rgba.resize(static_cast<std::size_t>(bytes));
            std::memcpy(rgba.data(), ptr, static_cast<std::size_t>(bytes));
            vkUnmapMemory(v.device, memory);
        }
    }
    vkDestroyBuffer(v.device, staging, nullptr);
    vkFreeMemory(v.device, memory, nullptr);
    return ok && !rgba.empty();
}

bool GpuRenderer::read_current(std::vector<std::uint8_t> &rgba) {
    Impl &v = *impl_;
    if (v.cur == nullptr) return false;
    return read_target(v.cur_addr, rgba);
}

bool GpuRenderer::present(std::uint32_t address) {
    Impl &v = *impl_;
    if (broken_) return false;
    flush();
    ++v.frame;
    // Evicta texturas viejas si hay demasiada memoria.
    if (v.tex_bytes > kTextureBudget) {
        std::uint64_t freed = 0;
        for (std::size_t i = 0; i < v.texs.size(); ++i) {
            Tex &t = v.texs[i];
            if (t.image == VK_NULL_HANDLE || v.frame - t.last_frame < 120u) continue;
            freed += static_cast<std::uint64_t>(t.w) * t.h * 4u;
            vkDestroyImageView(v.device, t.view, nullptr);
            vkDestroyImage(v.device, t.image, nullptr);
            vkFreeMemory(v.device, t.memory, nullptr);
            v.by_key.erase(t.key);
            t = Tex{};
        }
        v.tex_bytes = v.tex_bytes > freed ? v.tex_bytes - freed : 0u;
        vkResetDescriptorPool(v.device, v.desc_pool, 0);
        v.sets.clear();
    }
    // El destino de presentacion es el framebuffer que el juego acaba de
    // mostrar. Si aun no se dibujo ahi (arranque, doble buffer) se presenta el
    // target dibujado mas reciente en vez de devolver false: en GPU la VRAM del
    // guest no tiene pixeles nuevos y caer a la CPU produciria parpadeo
    // (frame bueno / frame viejo alternos).
    auto it = v.targets.find(address);
    if (it == v.targets.end()) return false;  // sin GPU: lo escribe la CPU (video)
    bool chosen = it->second.drawn && v.frame - it->second.last_draw_frame <= 4u;
    if (!chosen) {
        if (!it->second.drawn) {
            // Existe target pero nunca se dibujo: aun no hay imagen del GE.
            Target *best = nullptr;
            for (auto &entry : v.targets) {
                if (!entry.second.drawn) continue;
                if (best == nullptr || entry.second.last_draw_frame > best->last_draw_frame)
                    best = &entry.second;
            }
            if (best == nullptr) return false;
            return vk_->present_image((std::uint64_t)best->image, 480u * scale_, v.height);
        }
        Target *best = nullptr;
        for (auto &entry : v.targets) {
            if (!entry.second.drawn) continue;
            if (best == nullptr ||
                entry.second.last_draw_frame > best->last_draw_frame) {
                best = &entry.second;
            }
        }
        if (best == nullptr) return false;
        chosen = vk_->present_image((std::uint64_t)best->image, 480u * scale_,
                                    v.height);
        if (const char *trace = std::getenv("PES6_PRESENT_TRACE")) {
            if (trace[0] != '0') {
                std::fprintf(stderr,
                             "[present-gpu] 0x%X sin dibujo reciente; se usa el "
                             "ultimo target (frame %llu) ok=%d\n",
                             address, static_cast<unsigned long long>(best->last_draw_frame),
                             chosen ? 1 : 0);
            }
        }
        return chosen;
    }
    const bool ok = vk_->present_image((std::uint64_t)it->second.image,
                                       480u * scale_, v.height);
    if (const char *trace = std::getenv("PES6_PRESENT_TRACE")) {
        if (trace[0] != '0') {
            std::fprintf(stderr, "[present-gpu] 0x%X dibujado hace %llu frames ok=%d\n",
                         address,
                         static_cast<unsigned long long>(v.frame - it->second.last_draw_frame),
                         ok ? 1 : 0);
        }
    }
    return ok;
}

}  // namespace pes6::ge
