#include "ge/ge_vulkan.hpp"

#include "ge/ge_aspect.hpp"

#include <utility>
#include <vulkan/vulkan.h>

#if defined(__ANDROID__) && defined(VK_USE_PLATFORM_ANDROID_KHR)
#include <android/native_window.h>
#endif

#include "ge_shaders.hpp"

#include <cstring>
#include <stdexcept>

namespace pes6::ge {
namespace {

void check(VkResult result, const char *what, std::string &error) {
    if (result == VK_SUCCESS) return;
    error = std::string(what) + " (VkResult " + std::to_string(static_cast<int>(result)) + ")";
}

std::uint32_t find_memory(VkPhysicalDevice gpu, std::uint32_t type_bits,
                          VkMemoryPropertyFlags wanted) {
    VkPhysicalDeviceMemoryProperties props{};
    vkGetPhysicalDeviceMemoryProperties(gpu, &props);
    for (std::uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        if ((type_bits & (1u << i)) != 0u &&
            (props.memoryTypes[i].propertyFlags & wanted) == wanted) {
            return i;
        }
    }
    return UINT32_MAX;
}

}  // namespace

struct VulkanOffscreen::Impl {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    std::uint32_t queue_family = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;

    VkImage color = VK_NULL_HANDLE;
    VkDeviceMemory color_memory = VK_NULL_HANDLE;
    VkImageView color_view = VK_NULL_HANDLE;
    VkFormat color_format = VK_FORMAT_R8G8B8A8_UNORM;
    VkRenderPass pass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;

    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool desc_pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipeline pipeline_color = VK_NULL_HANDLE;
    VkShaderModule vert_color = VK_NULL_HANDLE;
    VkShaderModule frag_color = VK_NULL_HANDLE;
    VkShaderModule vert = VK_NULL_HANDLE;
    VkShaderModule frag = VK_NULL_HANDLE;

    VkImage texture = VK_NULL_HANDLE;
    VkDeviceMemory texture_memory = VK_NULL_HANDLE;
    VkImageView texture_view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;

    VkBuffer readback = VK_NULL_HANDLE;
    VkDeviceMemory readback_memory = VK_NULL_HANDLE;
    void *readback_ptr = nullptr;

    // Presentacion headless.
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkExtent2D swap_extent{};
    std::vector<VkImage> swap_images;
    VkSemaphore acquire_sem = VK_NULL_HANDLE;
    VkSemaphore render_sem = VK_NULL_HANDLE;
    VkFence present_fence = VK_NULL_HANDLE;
    bool has_swap = false;
};

VulkanOffscreen::VulkanOffscreen(std::uint32_t width, std::uint32_t height,
                                 bool present, std::uintptr_t native_window)
    : impl_(new Impl), width_(width), height_(height) {
    Impl &v = *impl_;
    auto fail = [this](const char *what) {
        error_ = what;
        ok_ = false;
    };

    bool use_swapchain = present || native_window != 0;

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "PES6-Recomp GE";
    app.apiVersion = VK_API_VERSION_1_0;
    const char *android_extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME,
                                        "VK_KHR_android_surface"};
    const char *headless_extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME,
                                         "VK_EXT_headless_surface"};
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    if (use_swapchain) {
        std::uint32_t ext_count = 0;
        vkEnumerateInstanceExtensionProperties(nullptr, &ext_count, nullptr);
        std::vector<VkExtensionProperties> exts(ext_count);
        vkEnumerateInstanceExtensionProperties(nullptr, &ext_count, exts.data());
        auto disponible = [&exts](const char *name) {
            for (const auto &ext : exts) {
                if (std::strcmp(ext.extensionName, name) == 0) return true;
            }
            return false;
        };
        if (native_window != 0) {
            if (!disponible(VK_KHR_SURFACE_EXTENSION_NAME) ||
                !disponible("VK_KHR_android_surface")) {
                fail("VK_KHR_android_surface no disponible");
                return;
            }
            ici.enabledExtensionCount = 2;
            ici.ppEnabledExtensionNames = android_extensions;
        } else if (disponible(VK_KHR_SURFACE_EXTENSION_NAME) &&
                   disponible("VK_EXT_headless_surface")) {
            ici.enabledExtensionCount = 2;
            ici.ppEnabledExtensionNames = headless_extensions;
        } else {
            use_swapchain = false;  // sin swapchain headless: queda offscreen
        }
    }
    if (vkCreateInstance(&ici, nullptr, &v.instance) != VK_SUCCESS) {
        fail("vkCreateInstance");
        return;
    }

    // Superficie de presentacion (ventana Android o headless).
    if (use_swapchain) {
        if (native_window != 0) {
#if defined(__ANDROID__) && defined(VK_USE_PLATFORM_ANDROID_KHR)
            auto create_surface = reinterpret_cast<PFN_vkCreateAndroidSurfaceKHR>(
                vkGetInstanceProcAddr(v.instance, "vkCreateAndroidSurfaceKHR"));
            if (create_surface == nullptr) {
                fail("vkCreateAndroidSurfaceKHR no disponible");
                return;
            }
            VkAndroidSurfaceCreateInfoKHR surface_info{
                VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
            surface_info.window = reinterpret_cast<ANativeWindow *>(native_window);
            if (create_surface(v.instance, &surface_info, nullptr, &v.surface) != VK_SUCCESS) {
                fail("vkCreateAndroidSurfaceKHR");
                return;
            }
#else
            fail("ventana nativa sin soporte Android");
            return;
#endif
        } else {
            auto create_surface = reinterpret_cast<PFN_vkCreateHeadlessSurfaceEXT>(
                vkGetInstanceProcAddr(v.instance, "vkCreateHeadlessSurfaceEXT"));
            if (create_surface == nullptr) {
                fail("vkCreateHeadlessSurfaceEXT no disponible");
                return;
            }
            VkHeadlessSurfaceCreateInfoEXT surface_info{
                VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT};
            if (create_surface(v.instance, &surface_info, nullptr, &v.surface) != VK_SUCCESS) {
                fail("vkCreateHeadlessSurfaceEXT");
                return;
            }
        }
    }

    std::uint32_t gpu_count = 0;
    vkEnumeratePhysicalDevices(v.instance, &gpu_count, nullptr);
    if (gpu_count == 0) {
        fail("sin dispositivos Vulkan");
        return;
    }
    std::vector<VkPhysicalDevice> gpus(gpu_count);
    vkEnumeratePhysicalDevices(v.instance, &gpu_count, gpus.data());
    v.gpu = gpus.front();

    std::uint32_t family_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(v.gpu, &family_count, nullptr);
    std::vector<VkQueueFamilyProperties> families(family_count);
    vkGetPhysicalDeviceQueueFamilyProperties(v.gpu, &family_count, families.data());
    bool found = false;
    bool found_present = false;
    std::uint32_t graphics_family = 0;
    for (std::uint32_t i = 0; i < family_count; ++i) {
        if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0) continue;
        if (!found) graphics_family = i;
        found = true;
        if (v.surface == VK_NULL_HANDLE) {
            v.queue_family = i;
            break;
        }
        VkBool32 soporte = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(v.gpu, i, v.surface, &soporte);
        if (soporte == VK_TRUE) {
            v.queue_family = i;
            found_present = true;
            break;
        }
    }
    if (!found) {
        fail("sin cola de graficos");
        return;
    }
    if (!found_present && v.surface != VK_NULL_HANDLE) {
        // Algunos drivers no marcan present en ninguna cola; se usa la de
        // graficos y se deja que vkQueuePresentKHR decida.
        v.queue_family = graphics_family;
    }

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = v.queue_family;
    qci.queueCount = 1;
    qci.pQueuePriorities = &priority;
    const char *device_extensions[] = {"VK_KHR_swapchain"};
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    if (v.surface != VK_NULL_HANDLE) {
        dci.enabledExtensionCount = 1;
        dci.ppEnabledExtensionNames = device_extensions;
    }
    if (vkCreateDevice(v.gpu, &dci, nullptr, &v.device) != VK_SUCCESS) {
        fail("vkCreateDevice");
        return;
    }
    vkGetDeviceQueue(v.device, v.queue_family, 0, &v.queue);

    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = v.queue_family;
    if (vkCreateCommandPool(v.device, &pci, nullptr, &v.pool) != VK_SUCCESS) {
        fail("vkCreateCommandPool");
        return;
    }
    VkCommandBufferAllocateInfo cba{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cba.commandPool = v.pool;
    cba.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cba.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(v.device, &cba, &v.cmd) != VK_SUCCESS) {
        fail("vkAllocateCommandBuffers");
        return;
    }

    // Swapchain. Se crea antes de la imagen de color para que esta use el mismo
    // formato que la superficie y el blit final no cambie de formato.
    if (v.surface != VK_NULL_HANDLE) {
        VkSurfaceCapabilitiesKHR caps{};
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR(v.gpu, v.surface, &caps);
        std::uint32_t format_count = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(v.gpu, v.surface, &format_count, nullptr);
        std::vector<VkSurfaceFormatKHR> formats(format_count);
        vkGetPhysicalDeviceSurfaceFormatsKHR(v.gpu, v.surface, &format_count,
                                             formats.data());
        VkSurfaceFormatKHR chosen{VK_FORMAT_R8G8B8A8_UNORM,
                                  VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
        if (!formats.empty()) {
            bool preferido = false;
            for (const auto &format : formats) {
                if (format.format == VK_FORMAT_R8G8B8A8_UNORM) {
                    chosen = format;
                    preferido = true;
                    break;
                }
            }
            if (!preferido) {
                for (const auto &format : formats) {
                    if (format.format == VK_FORMAT_B8G8R8A8_UNORM) {
                        chosen = format;
                        preferido = true;
                        break;
                    }
                }
            }
            if (!preferido) chosen = formats.front();
        }
        v.swap_extent = caps.currentExtent.width == UINT32_MAX
            ? VkExtent2D{width_, height_} : caps.currentExtent;
        if (v.swap_extent.width == 0) v.swap_extent.width = width_;
        if (v.swap_extent.height == 0) v.swap_extent.height = height_;
        if (caps.minImageExtent.width != 0 &&
            v.swap_extent.width < caps.minImageExtent.width)
            v.swap_extent.width = caps.minImageExtent.width;
        if (caps.minImageExtent.height != 0 &&
            v.swap_extent.height < caps.minImageExtent.height)
            v.swap_extent.height = caps.minImageExtent.height;
        if (caps.maxImageExtent.width != 0 &&
            v.swap_extent.width > caps.maxImageExtent.width)
            v.swap_extent.width = caps.maxImageExtent.width;
        if (caps.maxImageExtent.height != 0 &&
            v.swap_extent.height > caps.maxImageExtent.height)
            v.swap_extent.height = caps.maxImageExtent.height;

        VkCompositeAlphaFlagBitsKHR composite = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        if ((caps.supportedCompositeAlpha & composite) == 0) {
            if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) != 0)
                composite = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
            else if ((caps.supportedCompositeAlpha &
                      VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR) != 0)
                composite = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
            else if ((caps.supportedCompositeAlpha &
                      VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR) != 0)
                composite = VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR;
        }

        VkSwapchainCreateInfoKHR sci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        sci.surface = v.surface;
        sci.minImageCount = caps.minImageCount + 1;
        if (caps.maxImageCount > 0 && sci.minImageCount > caps.maxImageCount)
            sci.minImageCount = caps.maxImageCount;
        sci.imageFormat = chosen.format;
        sci.imageColorSpace = chosen.colorSpace;
        sci.imageExtent = v.swap_extent;
        sci.imageArrayLayers = 1;
        sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                         VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        // IDENTITY: el compositor de Android gira la imagen (la dibujamos siempre
        // apaisada y derecha). Con currentTransform haria falta pre-rotar el
        // contenido y el juego salia girado 90 grados.
        sci.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) != 0
            ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform;
        sci.compositeAlpha = composite;
        sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        sci.clipped = VK_TRUE;
        if (vkCreateSwapchainKHR(v.device, &sci, nullptr, &v.swapchain) != VK_SUCCESS) {
            fail("vkCreateSwapchainKHR");
            return;
        }
        std::uint32_t image_count = 0;
        vkGetSwapchainImagesKHR(v.device, v.swapchain, &image_count, nullptr);
        v.swap_images.resize(image_count);
        vkGetSwapchainImagesKHR(v.device, v.swapchain, &image_count, v.swap_images.data());
        VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        vkCreateSemaphore(v.device, &sem, nullptr, &v.acquire_sem);
        vkCreateSemaphore(v.device, &sem, nullptr, &v.render_sem);
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        vkCreateFence(v.device, &fence, nullptr, &v.present_fence);
        v.color_format = chosen.format;
        v.has_swap = true;
    }

    // Imagen de color del framebuffer (mismo formato que la swapchain si hay).
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = v.color_format;
    image.extent = {width_, height_, 1};
    image.mipLevels = 1;
    image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(v.device, &image, nullptr, &v.color) != VK_SUCCESS) {
        fail("vkCreateImage(color)");
        return;
    }
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(v.device, v.color, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = find_memory(v.gpu, req.memoryTypeBits,
                                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (alloc.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(v.device, &alloc, nullptr, &v.color_memory) != VK_SUCCESS ||
        vkBindImageMemory(v.device, v.color, v.color_memory, 0) != VK_SUCCESS) {
        fail("memoria de color");
        return;
    }
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = v.color;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = v.color_format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(v.device, &view, nullptr, &v.color_view) != VK_SUCCESS) {
        fail("vkCreateImageView(color)");
        return;
    }

    // Render pass: limpia y deja la imagen lista para transfer.
    VkAttachmentDescription attachment{};
    attachment.format = v.color_format;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachment.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &ref;
    VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rp.attachmentCount = 1;
    rp.pAttachments = &attachment;
    rp.subpassCount = 1;
    rp.pSubpasses = &subpass;
    if (vkCreateRenderPass(v.device, &rp, nullptr, &v.pass) != VK_SUCCESS) {
        fail("vkCreateRenderPass");
        return;
    }
    VkFramebufferCreateInfo fci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fci.renderPass = v.pass;
    fci.attachmentCount = 1;
    fci.pAttachments = &v.color_view;
    fci.width = width_;
    fci.height = height_;
    fci.layers = 1;
    if (vkCreateFramebuffer(v.device, &fci, nullptr, &v.framebuffer) != VK_SUCCESS) {
        fail("vkCreateFramebuffer");
        return;
    }

    // Descriptor + pipeline.
    VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                         1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dsl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dsl.bindingCount = 1;
    dsl.pBindings = &binding;
    if (vkCreateDescriptorSetLayout(v.device, &dsl, nullptr, &v.set_layout) != VK_SUCCESS) {
        fail("vkCreateDescriptorSetLayout");
        return;
    }
    VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
    VkDescriptorPoolCreateInfo dpc{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpc.maxSets = 1;
    dpc.poolSizeCount = 1;
    dpc.pPoolSizes = &pool_size;
    if (vkCreateDescriptorPool(v.device, &dpc, nullptr, &v.desc_pool) != VK_SUCCESS) {
        fail("vkCreateDescriptorPool");
        return;
    }
    VkDescriptorSetAllocateInfo dsa{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dsa.descriptorPool = v.desc_pool;
    dsa.descriptorSetCount = 1;
    dsa.pSetLayouts = &v.set_layout;
    if (vkAllocateDescriptorSets(v.device, &dsa, &v.set) != VK_SUCCESS) {
        fail("vkAllocateDescriptorSets");
        return;
    }

    VkPipelineLayoutCreateInfo plc{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plc.setLayoutCount = 1;
    plc.pSetLayouts = &v.set_layout;
    if (vkCreatePipelineLayout(v.device, &plc, nullptr, &v.pipeline_layout) != VK_SUCCESS) {
        fail("vkCreatePipelineLayout");
        return;
    }

    auto make_module = [&](const std::uint32_t *code, std::size_t words,
                           VkShaderModule &out) {
        VkShaderModuleCreateInfo sci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        sci.codeSize = words * sizeof(std::uint32_t);
        sci.pCode = code;
        return vkCreateShaderModule(v.device, &sci, nullptr, &out) == VK_SUCCESS;
    };
    if (!make_module(shaders::kQuadVertSpv, shaders::kQuadVertSpvWords, v.vert) ||
        !make_module(shaders::kQuadFragSpv, shaders::kQuadFragSpvWords, v.frag) ||
        !make_module(shaders::kColorVertSpv, shaders::kColorVertSpvWords, v.vert_color) ||
        !make_module(shaders::kColorFragSpv, shaders::kColorFragSpvWords, v.frag_color)) {
        fail("vkCreateShaderModule");
        return;
    }
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = v.vert;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = v.frag;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vi{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkViewport viewport{0.0f, 0.0f, static_cast<float>(width_),
                        static_cast<float>(height_), 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, {width_, height_}};
    VkPipelineViewportStateCreateInfo vp{
        VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1;
    vp.pViewports = &viewport;
    vp.scissorCount = 1;
    vp.pScissors = &scissor;
    VkPipelineRasterizationStateCreateInfo raster{
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = 0xF;
    VkPipelineColorBlendStateCreateInfo cb{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &blend;
    VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gp.stageCount = 2;
    gp.pStages = stages;
    gp.pVertexInputState = &vi;
    gp.pInputAssemblyState = &ia;
    gp.pViewportState = &vp;
    gp.pRasterizationState = &raster;
    gp.pMultisampleState = &ms;
    gp.pColorBlendState = &cb;
    gp.layout = v.pipeline_layout;
    gp.renderPass = v.pass;
    if (vkCreateGraphicsPipelines(v.device, VK_NULL_HANDLE, 1, &gp, nullptr,
                                  &v.pipeline) != VK_SUCCESS) {
        fail("vkCreateGraphicsPipelines");
        return;
    }

    // Pipeline de rectangulos: posicion en NDC + color RGBA por vertice.
    VkPipelineShaderStageCreateInfo color_stages[2]{};
    color_stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    color_stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    color_stages[0].module = v.vert_color;
    color_stages[0].pName = "main";
    color_stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    color_stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    color_stages[1].module = v.frag_color;
    color_stages[1].pName = "main";
    VkVertexInputBindingDescription binding_desc{0, 6u * sizeof(float),
                                                 VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attributes[2]{};
    attributes[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
    attributes[1] = {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 2u * sizeof(float)};
    VkPipelineVertexInputStateCreateInfo cvi{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    cvi.vertexBindingDescriptionCount = 1;
    cvi.pVertexBindingDescriptions = &binding_desc;
    cvi.vertexAttributeDescriptionCount = 2;
    cvi.pVertexAttributeDescriptions = attributes;
    VkGraphicsPipelineCreateInfo cgp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    cgp.stageCount = 2;
    cgp.pStages = color_stages;
    cgp.pVertexInputState = &cvi;
    cgp.pInputAssemblyState = &ia;
    cgp.pViewportState = &vp;
    cgp.pRasterizationState = &raster;
    cgp.pMultisampleState = &ms;
    cgp.pColorBlendState = &cb;
    cgp.layout = v.pipeline_layout;
    cgp.renderPass = v.pass;
    if (vkCreateGraphicsPipelines(v.device, VK_NULL_HANDLE, 1, &cgp, nullptr,
                                  &v.pipeline_color) != VK_SUCCESS) {
        fail("vkCreateGraphicsPipelines(color)");
        return;
    }

    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = VK_FILTER_NEAREST;
    sci.minFilter = VK_FILTER_NEAREST;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(v.device, &sci, nullptr, &v.sampler) != VK_SUCCESS) {
        fail("vkCreateSampler");
        return;
    }

    const VkDeviceSize bytes = static_cast<VkDeviceSize>(width_) * height_ * 4u;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = bytes;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (vkCreateBuffer(v.device, &bci, nullptr, &v.readback) != VK_SUCCESS) {
        fail("vkCreateBuffer(readback)");
        return;
    }
    vkGetBufferMemoryRequirements(v.device, v.readback, &req);
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = find_memory(v.gpu, req.memoryTypeBits,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (alloc.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(v.device, &alloc, nullptr, &v.readback_memory) != VK_SUCCESS ||
        vkBindBufferMemory(v.device, v.readback, v.readback_memory, 0) != VK_SUCCESS ||
        vkMapMemory(v.device, v.readback_memory, 0, bytes, 0, &v.readback_ptr) != VK_SUCCESS) {
        fail("memoria de readback");
        return;
    }

    ok_ = true;
}

VulkanOffscreen::~VulkanOffscreen() {
    Impl &v = *impl_;
    if (v.device != VK_NULL_HANDLE) vkDeviceWaitIdle(v.device);
    if (v.device != VK_NULL_HANDLE) {
        if (v.present_fence) vkDestroyFence(v.device, v.present_fence, nullptr);
        if (v.render_sem) vkDestroySemaphore(v.device, v.render_sem, nullptr);
        if (v.acquire_sem) vkDestroySemaphore(v.device, v.acquire_sem, nullptr);
        if (v.swapchain) vkDestroySwapchainKHR(v.device, v.swapchain, nullptr);
        if (v.readback_ptr) vkUnmapMemory(v.device, v.readback_memory);
        if (v.readback) vkDestroyBuffer(v.device, v.readback, nullptr);
        if (v.readback_memory) vkFreeMemory(v.device, v.readback_memory, nullptr);
        if (v.sampler) vkDestroySampler(v.device, v.sampler, nullptr);
        if (v.texture_view) vkDestroyImageView(v.device, v.texture_view, nullptr);
        if (v.texture) vkDestroyImage(v.device, v.texture, nullptr);
        if (v.texture_memory) vkFreeMemory(v.device, v.texture_memory, nullptr);
        if (v.pipeline) vkDestroyPipeline(v.device, v.pipeline, nullptr);
        if (v.pipeline_color) vkDestroyPipeline(v.device, v.pipeline_color, nullptr);
        if (v.vert_color) vkDestroyShaderModule(v.device, v.vert_color, nullptr);
        if (v.frag_color) vkDestroyShaderModule(v.device, v.frag_color, nullptr);
        if (v.pipeline_layout) vkDestroyPipelineLayout(v.device, v.pipeline_layout, nullptr);
        if (v.vert) vkDestroyShaderModule(v.device, v.vert, nullptr);
        if (v.frag) vkDestroyShaderModule(v.device, v.frag, nullptr);
        if (v.desc_pool) vkDestroyDescriptorPool(v.device, v.desc_pool, nullptr);
        if (v.set_layout) vkDestroyDescriptorSetLayout(v.device, v.set_layout, nullptr);
        if (v.framebuffer) vkDestroyFramebuffer(v.device, v.framebuffer, nullptr);
        if (v.pass) vkDestroyRenderPass(v.device, v.pass, nullptr);
        if (v.color_view) vkDestroyImageView(v.device, v.color_view, nullptr);
        if (v.color) vkDestroyImage(v.device, v.color, nullptr);
        if (v.color_memory) vkFreeMemory(v.device, v.color_memory, nullptr);
        if (v.pool) vkDestroyCommandPool(v.device, v.pool, nullptr);
        vkDestroyDevice(v.device, nullptr);
    }
    if (v.surface && v.instance) vkDestroySurfaceKHR(v.instance, v.surface, nullptr);
    if (v.instance) vkDestroyInstance(v.instance, nullptr);
}

bool VulkanOffscreen::upload_rgba(const std::uint8_t *pixels, std::uint32_t w,
                                  std::uint32_t h) {
    Impl &v = *impl_;
    if (pixels == nullptr || w == 0 || h == 0) return false;
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(w) * h * 4u;

    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_memory = VK_NULL_HANDLE;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = bytes;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (vkCreateBuffer(v.device, &bci, nullptr, &staging) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(v.device, staging, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = find_memory(v.gpu, req.memoryTypeBits,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (alloc.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(v.device, &alloc, nullptr, &staging_memory) != VK_SUCCESS ||
        vkBindBufferMemory(v.device, staging, staging_memory, 0) != VK_SUCCESS) {
        return false;
    }
    void *dst = nullptr;
    vkMapMemory(v.device, staging_memory, 0, bytes, 0, &dst);
    std::memcpy(dst, pixels, static_cast<std::size_t>(bytes));
    vkUnmapMemory(v.device, staging_memory);

    if (v.texture != VK_NULL_HANDLE) {
        vkDestroyImageView(v.device, v.texture_view, nullptr);
        vkDestroyImage(v.device, v.texture, nullptr);
        vkFreeMemory(v.device, v.texture_memory, nullptr);
        v.texture_view = VK_NULL_HANDLE;
        v.texture = VK_NULL_HANDLE;
        v.texture_memory = VK_NULL_HANDLE;
    }
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = VK_FORMAT_R8G8B8A8_UNORM;
    image.extent = {w, h, 1};
    image.mipLevels = 1;
    image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(v.device, &image, nullptr, &v.texture) != VK_SUCCESS) return false;
    vkGetImageMemoryRequirements(v.device, v.texture, &req);
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = find_memory(v.gpu, req.memoryTypeBits,
                                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (alloc.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(v.device, &alloc, nullptr, &v.texture_memory) != VK_SUCCESS ||
        vkBindImageMemory(v.device, v.texture, v.texture_memory, 0) != VK_SUCCESS) {
        return false;
    }

    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    vkBeginCommandBuffer(v.cmd, &bi);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = v.texture;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(v.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                         1, &barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {w, h, 1};
    vkCmdCopyBufferToImage(v.cmd, staging, v.texture,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(v.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &barrier);
    vkEndCommandBuffer(v.cmd);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &v.cmd;
    vkQueueSubmit(v.queue, 1, &submit, VK_NULL_HANDLE);
    vkQueueWaitIdle(v.queue);

    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = v.texture;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = VK_FORMAT_R8G8B8A8_UNORM;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCreateImageView(v.device, &view, nullptr, &v.texture_view);

    VkDescriptorImageInfo image_info{v.sampler, v.texture_view,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = v.set;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image_info;
    vkUpdateDescriptorSets(v.device, 1, &write, 0, nullptr);

    vkDestroyBuffer(v.device, staging, nullptr);
    vkFreeMemory(v.device, staging_memory, nullptr);
    return true;
}

namespace {

VkClearColorValue to_clear(std::uint32_t rgba) {
    VkClearColorValue value{};
    value.float32[0] = ((rgba >> 24) & 0xFFu) / 255.0f;
    value.float32[1] = ((rgba >> 16) & 0xFFu) / 255.0f;
    value.float32[2] = ((rgba >> 8) & 0xFFu) / 255.0f;
    value.float32[3] = (rgba & 0xFFu) / 255.0f;
    return value;
}

}  // namespace

bool VulkanOffscreen::clear(std::uint32_t rgba) {
    Impl &v = *impl_;
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    if (vkBeginCommandBuffer(v.cmd, &bi) != VK_SUCCESS) return false;
    VkClearValue clear_value{};
    clear_value.color = to_clear(rgba);
    VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rp.renderPass = v.pass;
    rp.framebuffer = v.framebuffer;
    rp.renderArea.extent = {width_, height_};
    rp.clearValueCount = 1;
    rp.pClearValues = &clear_value;
    vkCmdBeginRenderPass(v.cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdEndRenderPass(v.cmd);
    vkEndCommandBuffer(v.cmd);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &v.cmd;
    return vkQueueSubmit(v.queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS &&
           vkQueueWaitIdle(v.queue) == VK_SUCCESS;
}

bool VulkanOffscreen::draw_textured() {
    Impl &v = *impl_;
    if (v.texture_view == VK_NULL_HANDLE) return false;
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    if (vkBeginCommandBuffer(v.cmd, &bi) != VK_SUCCESS) return false;
    VkClearValue clear_value{};
    clear_value.color = to_clear(0x000000FFu);
    VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rp.renderPass = v.pass;
    rp.framebuffer = v.framebuffer;
    rp.renderArea.extent = {width_, height_};
    rp.clearValueCount = 1;
    rp.pClearValues = &clear_value;
    vkCmdBeginRenderPass(v.cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(v.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, v.pipeline);
    vkCmdBindDescriptorSets(v.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, v.pipeline_layout,
                            0, 1, &v.set, 0, nullptr);
    vkCmdDraw(v.cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(v.cmd);
    vkEndCommandBuffer(v.cmd);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &v.cmd;
    return vkQueueSubmit(v.queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS &&
           vkQueueWaitIdle(v.queue) == VK_SUCCESS;
}

bool VulkanOffscreen::draw_rects(const std::vector<Rect> &rects,
                                 std::uint32_t clear_rgba) {
    Impl &v = *impl_;
    if (rects.empty()) return clear(clear_rgba);
    struct Vertex { float pos[2]; float color[4]; };
    std::vector<Vertex> vertices;
    vertices.reserve(rects.size() * 6u);
    const float w = static_cast<float>(width_);
    const float h = static_cast<float>(height_);
    for (const auto &rect : rects) {
        const float x0 = rect.x / w * 2.0f - 1.0f;
        const float y0 = rect.y / h * 2.0f - 1.0f;
        const float x1 = (rect.x + rect.w) / w * 2.0f - 1.0f;
        const float y1 = (rect.y + rect.h) / h * 2.0f - 1.0f;
        const float r = ((rect.rgba >> 24) & 0xFFu) / 255.0f;
        const float g = ((rect.rgba >> 16) & 0xFFu) / 255.0f;
        const float b = ((rect.rgba >> 8) & 0xFFu) / 255.0f;
        const float a = (rect.rgba & 0xFFu) / 255.0f;
        const Vertex quad[6] = {
            {{x0, y0}, {r, g, b, a}}, {{x1, y0}, {r, g, b, a}},
            {{x1, y1}, {r, g, b, a}}, {{x0, y0}, {r, g, b, a}},
            {{x1, y1}, {r, g, b, a}}, {{x0, y1}, {r, g, b, a}}};
        vertices.insert(vertices.end(), quad, quad + 6);
    }
    const VkDeviceSize bytes = vertices.size() * sizeof(Vertex);
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = bytes;
    bci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (vkCreateBuffer(v.device, &bci, nullptr, &buffer) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(v.device, buffer, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = find_memory(v.gpu, req.memoryTypeBits,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (alloc.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(v.device, &alloc, nullptr, &memory) != VK_SUCCESS ||
        vkBindBufferMemory(v.device, buffer, memory, 0) != VK_SUCCESS) {
        return false;
    }
    void *dst = nullptr;
    vkMapMemory(v.device, memory, 0, bytes, 0, &dst);
    std::memcpy(dst, vertices.data(), static_cast<std::size_t>(bytes));
    vkUnmapMemory(v.device, memory);

    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    if (vkBeginCommandBuffer(v.cmd, &bi) != VK_SUCCESS) return false;
    VkClearValue clear_value{};
    clear_value.color = to_clear(clear_rgba);
    VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rp.renderPass = v.pass;
    rp.framebuffer = v.framebuffer;
    rp.renderArea.extent = {width_, height_};
    rp.clearValueCount = 1;
    rp.pClearValues = &clear_value;
    vkCmdBeginRenderPass(v.cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(v.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, v.pipeline_color);
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(v.cmd, 0, 1, &buffer, &offset);
    vkCmdDraw(v.cmd, static_cast<std::uint32_t>(vertices.size()), 1, 0, 0);
    vkCmdEndRenderPass(v.cmd);
    vkEndCommandBuffer(v.cmd);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &v.cmd;
    const bool ok = vkQueueSubmit(v.queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS &&
                    vkQueueWaitIdle(v.queue) == VK_SUCCESS;
    vkDestroyBuffer(v.device, buffer, nullptr);
    vkFreeMemory(v.device, memory, nullptr);
    return ok;
}

bool VulkanOffscreen::has_swapchain() const { return impl_->has_swap; }

bool VulkanOffscreen::present() {
    Impl &v = *impl_;
    if (!v.has_swap || v.swapchain == VK_NULL_HANDLE) return false;
    std::uint32_t index = 0;
    if (vkAcquireNextImageKHR(v.device, v.swapchain, UINT64_MAX, v.acquire_sem,
                              VK_NULL_HANDLE, &index) != VK_SUCCESS) {
        return false;
    }
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    if (vkBeginCommandBuffer(v.cmd, &bi) != VK_SUCCESS) return false;
    VkImageMemoryBarrier to_dst{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_dst.image = v.swap_images[index];
    to_dst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(v.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                         1, &to_dst);
    // La pantalla visible de la PSP es de 480x272 dentro de un buffer de 512:
    // se recorta a 480 y se presenta con relacion de aspecto 16:9 centrada (sin
    // deformar), con bandas negras si la pantalla del movil es mas alargada.
    const std::uint32_t src_w = width_ >= 480u ? 480u : width_;
    const FitRect fit = fit_aspect(src_w, height_, v.swap_extent.width,
                                   v.swap_extent.height);
    const std::int32_t dx = fit.x, dy = fit.y, dw = fit.w, dh = fit.h;
    VkClearColorValue black{};
    VkImageSubresourceRange clear_range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(v.cmd, v.swap_images[index],
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &clear_range);
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[0] = {0, 0, 0};
    blit.srcOffsets[1] = {static_cast<std::int32_t>(src_w),
                          static_cast<std::int32_t>(height_), 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstOffsets[0] = {dx, dy, 0};
    blit.dstOffsets[1] = {dx + dw, dy + dh, 1};
    vkCmdBlitImage(v.cmd, v.color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   v.swap_images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                   &blit, VK_FILTER_NEAREST);
    VkImageMemoryBarrier to_present = to_dst;
    to_present.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_present.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    to_present.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_present.dstAccessMask = 0;
    vkCmdPipelineBarrier(v.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &to_present);
    vkEndCommandBuffer(v.cmd);

    vkResetFences(v.device, 1, &v.present_fence);
    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &v.acquire_sem;
    submit.pWaitDstStageMask = &wait_stage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &v.cmd;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &v.render_sem;
    if (vkQueueSubmit(v.queue, 1, &submit, v.present_fence) != VK_SUCCESS) return false;
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &v.render_sem;
    pi.swapchainCount = 1;
    pi.pSwapchains = &v.swapchain;
    pi.pImageIndices = &index;
    const VkResult presented = vkQueuePresentKHR(v.queue, &pi);
    vkWaitForFences(v.device, 1, &v.present_fence, VK_TRUE, UINT64_MAX);
    return presented == VK_SUCCESS || presented == VK_SUBOPTIMAL_KHR;
}

VulkanOffscreen::CoreHandles VulkanOffscreen::core_handles() const {
    const Impl &v = *impl_;
    CoreHandles h;
    h.instance = reinterpret_cast<void *>(v.instance);
    h.gpu = reinterpret_cast<void *>(v.gpu);
    h.device = reinterpret_cast<void *>(v.device);
    h.queue = reinterpret_cast<void *>(v.queue);
    h.pool = (std::uint64_t)v.pool;
    h.queue_family = v.queue_family;
    h.color_format = static_cast<std::uint32_t>(v.color_format);
    return h;
}

bool VulkanOffscreen::present_image(std::uint64_t vk_image, std::uint32_t src_w,
                                    std::uint32_t src_h) {
    Impl &v = *impl_;
    if (!v.has_swap || v.swapchain == VK_NULL_HANDLE || vk_image == 0u) return false;
    const VkImage src = (VkImage)vk_image;
    std::uint32_t index = 0;
    if (vkAcquireNextImageKHR(v.device, v.swapchain, UINT64_MAX, v.acquire_sem,
                              VK_NULL_HANDLE, &index) != VK_SUCCESS) {
        return false;
    }
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    if (vkBeginCommandBuffer(v.cmd, &bi) != VK_SUCCESS) return false;
    VkImageMemoryBarrier src_to_read{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    src_to_read.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    src_to_read.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    src_to_read.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    src_to_read.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    src_to_read.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    src_to_read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    src_to_read.image = src;
    src_to_read.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageMemoryBarrier to_dst{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_dst.image = v.swap_images[index];
    to_dst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    const VkImageMemoryBarrier first[2] = {src_to_read, to_dst};
    vkCmdPipelineBarrier(v.cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                    VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2,
                         first);
    // Fondo negro en las bandas y presentacion 16:9 centrada.
    VkClearColorValue black{};
    VkImageSubresourceRange clear_range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(v.cmd, v.swap_images[index],
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &clear_range);
    const FitRect fit = fit_aspect(src_w, src_h, v.swap_extent.width,
                                   v.swap_extent.height);
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[0] = {0, 0, 0};
    blit.srcOffsets[1] = {static_cast<std::int32_t>(src_w), static_cast<std::int32_t>(src_h), 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstOffsets[0] = {fit.x, fit.y, 0};
    blit.dstOffsets[1] = {fit.x + fit.w, fit.y + fit.h, 1};
    vkCmdBlitImage(v.cmd, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   v.swap_images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                   VK_FILTER_LINEAR);
    VkImageMemoryBarrier to_present = to_dst;
    to_present.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_present.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    to_present.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_present.dstAccessMask = 0;
    VkImageMemoryBarrier src_back = src_to_read;
    src_back.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    src_back.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                             VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    src_back.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    src_back.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    const VkImageMemoryBarrier last[2] = {to_present, src_back};
    vkCmdPipelineBarrier(v.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT |
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         0, 0, nullptr, 0, nullptr, 2, last);
    vkEndCommandBuffer(v.cmd);

    vkResetFences(v.device, 1, &v.present_fence);
    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &v.acquire_sem;
    submit.pWaitDstStageMask = &wait_stage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &v.cmd;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &v.render_sem;
    if (vkQueueSubmit(v.queue, 1, &submit, v.present_fence) != VK_SUCCESS) return false;
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &v.render_sem;
    pi.swapchainCount = 1;
    pi.pSwapchains = &v.swapchain;
    pi.pImageIndices = &index;
    const VkResult presented = vkQueuePresentKHR(v.queue, &pi);
    vkWaitForFences(v.device, 1, &v.present_fence, VK_TRUE, UINT64_MAX);
    return presented == VK_SUCCESS || presented == VK_SUBOPTIMAL_KHR;
}

bool VulkanOffscreen::read_pixels(std::vector<std::uint8_t> &out) {
    Impl &v = *impl_;
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(width_) * height_ * 4u;
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    if (vkBeginCommandBuffer(v.cmd, &bi) != VK_SUCCESS) return false;
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {width_, height_, 1};
    vkCmdCopyImageToBuffer(v.cmd, v.color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           v.readback, 1, &copy);
    if (vkEndCommandBuffer(v.cmd) != VK_SUCCESS) return false;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &v.cmd;
    if (vkQueueSubmit(v.queue, 1, &submit, VK_NULL_HANDLE) != VK_SUCCESS) return false;
    if (vkQueueWaitIdle(v.queue) != VK_SUCCESS) return false;
    out.resize(static_cast<std::size_t>(bytes));
    std::memcpy(out.data(), v.readback_ptr, static_cast<std::size_t>(bytes));
    return true;
}

}  // namespace pes6::ge
