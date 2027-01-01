#include "x3d/renderer.h"

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <new>
#include <set>
#include <unistd.h>
#include <unordered_map>

namespace fbx::x3d {

namespace {

constexpr uint32_t kVert[] =
#include "scene.vert.inc"
    ;
constexpr uint32_t kFrag[] =
#include "scene.frag.inc"
    ;

constexpr uint32_t kShadowVert[] =
#include "shadow.vert.inc"
    ;
constexpr uint32_t kShadowFrag[] =
#include "shadow.frag.inc"
    ;

constexpr uint32_t kPresentVert[] =
#include "present.vert.inc"
    ;
constexpr uint32_t kPresentFrag[] =
#include "present.frag.inc"
    ;

constexpr VkFormat kPlainFormat = VK_FORMAT_R8G8B8A8_UNORM;   // the same numbers as they are
constexpr VkFormat kColorFormat = VK_FORMAT_R8G8B8A8_SRGB, kDepthFormat = VK_FORMAT_D32_SFLOAT;

// As the shaders have them.
struct LightData {
    float at_range[4], way_kind[4], color[4], cone[4];
};
struct FrameData {
    float to_picture[16];
    float eye[4], ambient[4];
    LightData lights[Renderer::kMaxLights];
    float to_shadow[16];
    float shadow[4];   // which light's (-1: nobody's), a step off the surface, a pixel of the map
};
struct DrawnData {
    float rows[12], base[4], glow_metal[4], rough_flags[4];
};
static_assert(sizeof(DrawnData) <= 128, "what every device takes");

struct Failure {
    std::string what;
};
void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw Failure{std::string(what) + " failed (Vulkan " + std::to_string(static_cast<int>(r)) + ")"};
}

// A piece of a larger buffer.
struct Piece {
    uint32_t block = 0;
    VkDeviceSize at = 0, size = 0;
};
struct Block {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    std::byte* bytes = nullptr;
    VkDeviceSize size = 0, used = 0;
    std::map<VkDeviceSize, VkDeviceSize> free;   // where → how much
};
struct Image {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDeviceSize bytes = 0;
};
// A canvas: somebody else's image, as we see it.
struct Theirs {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    uint32_t width = 0, height = 0;
};
struct Shape {
    std::weak_ptr<const Mesh> of;
    Piece vertices, indices;
    uint32_t count = 0;
};
// A shape that bones bend or that has another look, as it is in this drawing.
struct BentShape {
    Shape shape;   // (its indices are the Mesh's own Shape's)
    Box bounds;
    bool mirrored = false;
    uint64_t drawing = 0;   // the last that used it
};
// A material's picture, as the device has it.
struct Held {
    std::weak_ptr<const Texture> of;   // (none: our own white one)
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;   // one of Impl::samplers
    VkDeviceSize bytes = 0;
};
// One on its way there: copied in by the next drawing that's handed over.
struct Upload {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImage image = VK_NULL_HANDLE;
    std::vector<VkBufferImageCopy> copies;   // a smaller copy each
};
using MapIds = std::array<uint64_t, 4>;   // base, metal and rough, normal, glow; 0: none
struct ToDraw {
    const Shape* shape;
    DrawnData data;
    uint32_t pipeline;
    float away;   // from the camera, for what's seen through
    VkDescriptorSet maps;
};

}  // namespace

struct Renderer::Impl {
    RendererOptions options;
    std::string error, name;
    DrawStats stats;
    bool cpu = false, complains = false;

    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memories{};
    VkPhysicalDeviceLimits limits{};
    VkDevice device = VK_NULL_HANDLE;
    std::array<uint8_t, VK_UUID_SIZE> device_uuid{}, driver_uuid{};
    bool can_share = false;
    uint32_t family = 0;
    VkQueue queue = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool in_flight = false;   // not known to have ended: nothing it uses may go

    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkRenderPass pass = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorPool set_pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    enum : uint32_t { kBlend = 1, kTwoSided = 2, kMirrored = 4, kPipelines = 8 };
    std::array<VkPipeline, kPipelines> pipelines{};

    // From our picture into a canvas (none if it can't be shared).
    VkRenderPass present_pass = VK_NULL_HANDLE;
    VkDescriptorSetLayout present_set_layout = VK_NULL_HANDLE;
    VkDescriptorSet present_set = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    VkPipelineLayout present_layout = VK_NULL_HANDLE;
    VkPipeline present = VK_NULL_HANDLE;
    VkImageView plain = VK_NULL_HANDLE;   // our picture's, for that

    // A sun's shade: how far the nearest thing is from it, drawn before the picture. `none`
    // is what's read when no sun asks for shade: one pixel, nothing in the way.
    // (Drawn by the processor, a quarter of the pixels: the map is most of such a frame's work.)
    uint32_t shadeSide() const { return cpu ? 1024 : 2048; }
    VkRenderPass shade_pass = VK_NULL_HANDLE;
    VkPipeline shade_pipeline = VK_NULL_HANDLE;
    VkSampler shade_sampler = VK_NULL_HANDLE;
    struct Shade {
        Image image;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        uint32_t side = 0;
    } shade, none;
    bool none_cleared = false;
    const Shade* shade_bound = nullptr;   // which of the two the descriptor set has

    std::vector<Block> blocks;
    Piece frame_piece;
    std::unordered_map<uint64_t, Shape> shapes;   // by their Mesh's id
    std::map<std::pair<const void*, uint64_t>, BentShape> bent;   // by whose it is (only told apart) and its Mesh's id
    Bent bending;                                  // room to work it out in
    uint64_t drawing = 0;

    // Materials' pictures: each on the device once, and a descriptor set for every four
    // that some material has together.
    VkDescriptorSetLayout maps_layout = VK_NULL_HANDLE;
    std::vector<VkDescriptorPool> map_pools;
    uint32_t map_sets_left = 0;                        // in the last pool
    std::vector<VkDescriptorSet> spare_sets;           // of fours that are no more
    std::vector<VkDescriptorSet> passing_sets;         // of fours with a picture left out: for one drawing
    std::map<MapIds, VkDescriptorSet> map_sets;
    std::unordered_map<uint64_t, Held> textures;       // by their Texture's id
    Held white;
    std::map<uint32_t, VkSampler> samplers;            // by how they sample
    std::vector<Upload> uploads;
    std::set<uint64_t> no_room;                        // those this drawing found no memory for

    uint32_t width = 0, height = 0;
    Image color, many, depth;   // many: with several samples a pixel, if there are
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkBuffer back = VK_NULL_HANDLE;   // the picture, for us to read
    VkDeviceMemory back_memory = VK_NULL_HANDLE;
    const std::byte* back_bytes = nullptr;
    VkDeviceSize back_size = 0;
    bool back_coherent = true;

    std::vector<ToDraw> drawn, through;
    std::vector<ToDraw> shading;   // what's in the shading sun's way
    Box shaded;                    // and the room all of it takes, in the world
    std::vector<std::pair<Mat4, const Light*>> lights;

    ~Impl() {
        if (device) {
            vkDeviceWaitIdle(device);
            dropPicture();
            for (Block& b : blocks) {
                vkDestroyBuffer(device, b.buffer, nullptr);
                vkFreeMemory(device, b.memory, nullptr);
            }
            for (Upload& u : uploads) dropUpload(u);
            for (auto& t : textures) dropHeld(t.second);
            dropHeld(white);
            for (const auto& sm : samplers) vkDestroySampler(device, sm.second, nullptr);
            for (VkDescriptorPool mp : map_pools) vkDestroyDescriptorPool(device, mp, nullptr);
            vkDestroyDescriptorSetLayout(device, maps_layout, nullptr);
            for (VkPipeline p : pipelines) vkDestroyPipeline(device, p, nullptr);
            vkDestroyPipeline(device, shade_pipeline, nullptr);
            for (Shade* s : {&shade, &none}) {
                vkDestroyFramebuffer(device, s->framebuffer, nullptr);
                vkDestroyImageView(device, s->image.view, nullptr);
                vkDestroyImage(device, s->image.image, nullptr);
                vkFreeMemory(device, s->image.memory, nullptr);
            }
            vkDestroySampler(device, shade_sampler, nullptr);
            vkDestroyRenderPass(device, shade_pass, nullptr);
            vkDestroyPipeline(device, present, nullptr);
            vkDestroyPipelineLayout(device, present_layout, nullptr);
            vkDestroyDescriptorSetLayout(device, present_set_layout, nullptr);
            vkDestroySampler(device, sampler, nullptr);
            vkDestroyRenderPass(device, present_pass, nullptr);
            vkDestroyPipelineLayout(device, layout, nullptr);
            vkDestroyDescriptorPool(device, set_pool, nullptr);
            vkDestroyDescriptorSetLayout(device, set_layout, nullptr);
            vkDestroyRenderPass(device, pass, nullptr);
            vkDestroyFence(device, fence, nullptr);
            vkDestroyCommandPool(device, pool, nullptr);
            vkDestroyDevice(device, nullptr);
        }
        if (messenger) {
            const auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
            if (destroy) destroy(instance, messenger, nullptr);
        }
        if (instance) vkDestroyInstance(instance, nullptr);
    }

    // ── the device ───────────────────────────────────────────────────────────

    static VKAPI_ATTR VkBool32 VKAPI_CALL complained(VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT,
                                                     const VkDebugUtilsMessengerCallbackDataEXT* data, void* self) {
        const auto& tell = static_cast<Impl*>(self)->options.on_complaint;
        if (tell && data && data->pMessage) tell(data->pMessage);
        return VK_FALSE;
    }

    void open() {
        constexpr const char* kChecks = "VK_LAYER_KHRONOS_validation";
        if (options.on_complaint) {
            uint32_t n = 0;
            vkEnumerateInstanceLayerProperties(&n, nullptr);
            std::vector<VkLayerProperties> layers(n);
            vkEnumerateInstanceLayerProperties(&n, layers.data());
            complains = std::any_of(layers.begin(), layers.end(), [&](const auto& l) { return std::strcmp(l.layerName, kChecks) == 0; });
        }
        const VkApplicationInfo app{.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pEngineName = "x3d", .engineVersion = 1, .apiVersion = VK_API_VERSION_1_1};
        const char* debug = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
        VkInstanceCreateInfo ii{.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
        if (complains) {
            ii.enabledLayerCount = 1;
            ii.ppEnabledLayerNames = &kChecks;
            ii.enabledExtensionCount = 1;
            ii.ppEnabledExtensionNames = &debug;
        }
        check(vkCreateInstance(&ii, nullptr, &instance), "Opening Vulkan");
        if (complains) {
            const auto make = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
            const VkDebugUtilsMessengerCreateInfoEXT mi{
                .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
                .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
                .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT,
                .pfnUserCallback = &complained, .pUserData = this};
            complains = make && make(instance, &mi, nullptr, &messenger) == VK_SUCCESS;
        }

        uint32_t n = 0;
        check(vkEnumeratePhysicalDevices(instance, &n, nullptr), "Looking for a graphics device");
        std::vector<VkPhysicalDevice> all(n);
        if (n) vkEnumeratePhysicalDevices(instance, &n, all.data());
        VkPhysicalDeviceProperties chosen{};
        for (VkPhysicalDevice d : all) {
            VkPhysicalDeviceIDProperties ids{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
            VkPhysicalDeviceProperties2 p{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            VkPhysicalDeviceProperties plain;
            vkGetPhysicalDeviceProperties(d, &plain);
            // (Which card it is can be asked only on Vulkan 1.1. A 1.0 device draws, and is read back.)
            const bool tells = plain.apiVersion >= VK_API_VERSION_1_1;
            p.pNext = &ids;
            if (tells) vkGetPhysicalDeviceProperties2(d, &p);
            const bool is_cpu = plain.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
            if (options.software ? !is_cpu : options.device && (!tells || std::memcmp(options.device->data(), ids.deviceUUID, VK_UUID_SIZE) != 0)) continue;
            if (physical && (is_cpu || !cpu)) continue;   // the first; a GPU before the CPU
            physical = d;
            cpu = is_cpu;
            chosen = plain;
            std::memcpy(device_uuid.data(), ids.deviceUUID, VK_UUID_SIZE);
            std::memcpy(driver_uuid.data(), ids.driverUUID, VK_UUID_SIZE);
        }
        if (!physical) throw Failure{"There is no graphics device that can draw this"};
        name = chosen.deviceName;
        limits = chosen.limits;
        vkGetPhysicalDeviceMemoryProperties(physical, &memories);

        vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, nullptr);
        std::vector<VkQueueFamilyProperties> families(n);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, families.data());
        while (family < n && !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) ++family;
        if (family == n) throw Failure{"The graphics device draws nothing"};
        const float priority = 1;
        const VkDeviceQueueCreateInfo qi{.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = family, .queueCount = 1, .pQueuePriorities = &priority};
        vkEnumerateDeviceExtensionProperties(physical, nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> extensions(n);
        vkEnumerateDeviceExtensionProperties(physical, nullptr, &n, extensions.data());
        const char* share = VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME;
        can_share = !cpu && chosen.apiVersion >= VK_API_VERSION_1_1 && std::any_of(extensions.begin(), extensions.end(), [&](const auto& e) { return std::strcmp(e.extensionName, share) == 0; });
        const VkDeviceCreateInfo di{.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi,
                                    .enabledExtensionCount = can_share ? 1u : 0u, .ppEnabledExtensionNames = &share};
        check(vkCreateDevice(physical, &di, nullptr, &device), "Opening the graphics device");
        vkGetDeviceQueue(device, family, 0, &queue);

        const VkCommandPoolCreateInfo pi{.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = family};
        check(vkCreateCommandPool(device, &pi, nullptr, &pool), "Making a command pool");
        const VkCommandBufferAllocateInfo ci{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
        check(vkAllocateCommandBuffers(device, &ci, &commands), "Making a command buffer");
        const VkFenceCreateInfo fi{.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        check(vkCreateFence(device, &fi, nullptr, &fence), "Making a fence");

        // The CPU draws every sample itself: one, unless it's asked for more.
        int wanted = options.samples > 0 ? options.samples : cpu ? 1 : 4;
        const VkSampleCountFlags can = limits.framebufferColorSampleCounts & limits.framebufferDepthSampleCounts;
        for (int s = 8; s >= 1; s /= 2)
            if (s <= wanted && (can & static_cast<VkSampleCountFlags>(s))) {
                samples = static_cast<VkSampleCountFlagBits>(s);
                break;
            }
        makePass();
        makePipelines();
        if (can_share) makePresent();
    }

    uint32_t memoryType(uint32_t types, std::initializer_list<VkMemoryPropertyFlags> best_first) const {
        for (const VkMemoryPropertyFlags want : best_first)
            for (uint32_t i = 0; i < memories.memoryTypeCount; ++i)
                if ((types & (1u << i)) && (memories.memoryTypes[i].propertyFlags & want) == want) return i;
        throw Failure{"The graphics device has no memory for this"};
    }

    // ── how it draws ─────────────────────────────────────────────────────────

    void makePass() {
        const bool several = samples != VK_SAMPLE_COUNT_1_BIT;
        // What's read back: the picture, or what the samples make together.
        const VkAttachmentDescription result{0, kColorFormat, VK_SAMPLE_COUNT_1_BIT, several ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_CLEAR,
                                             VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                             VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
        const VkAttachmentDescription far{0, kDepthFormat, samples, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                          VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                          VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        const VkAttachmentDescription each{0, kColorFormat, samples, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                           VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                           VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        const std::array attachments{result, far, each};
        const VkAttachmentReference to{several ? 2u : 0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, together{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
            depth_at{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        const VkSubpassDescription sub{.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &to,
                                       .pResolveAttachments = several ? &together : nullptr, .pDepthStencilAttachment = &depth_at};
        // What was drawn is there before it's copied out.
        const VkSubpassDependency after{0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0};
        const VkRenderPassCreateInfo ri{.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = several ? 3u : 2u, .pAttachments = attachments.data(),
                                        .subpassCount = 1, .pSubpasses = &sub, .dependencyCount = 1, .pDependencies = &after};
        check(vkCreateRenderPass(device, &ri, nullptr, &pass), "Making the render pass");

        // The shade map's: depth alone, kept, and read by the picture's pass after it.
        const VkAttachmentDescription how_far{0, kDepthFormat, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
                                              VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                              VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        const VkAttachmentReference shade_at{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        const VkSubpassDescription shade_sub{.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .pDepthStencilAttachment = &shade_at};
        const std::array shade_order{
            VkSubpassDependency{VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
                                VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, 0},
            VkSubpassDependency{0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, 0}};
        const VkRenderPassCreateInfo si{.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &how_far,
                                        .subpassCount = 1, .pSubpasses = &shade_sub, .dependencyCount = shade_order.size(), .pDependencies = shade_order.data()};
        check(vkCreateRenderPass(device, &si, nullptr, &shade_pass), "Making the render pass");
        // Compared as it's read: 1 where nothing nearer the sun is in the way. Between its
        // pixels smoothly, if the device does that for depth; past its edge, nothing's in the way.
        VkFormatProperties can;
        vkGetPhysicalDeviceFormatProperties(physical, kDepthFormat, &can);
        const VkFilter filter = can.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        const VkSamplerCreateInfo ci{.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = filter, .minFilter = filter,
                                     .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
                                     .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, .compareEnable = VK_TRUE, .compareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
                                     .borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE};
        check(vkCreateSampler(device, &ci, nullptr, &shade_sampler), "Making a sampler");
        makeShade(none, 1);
    }

    void makeShade(Shade& s, uint32_t side) {
        const VkImageCreateInfo ii{.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = kDepthFormat, .extent = {side, side, 1},
                                   .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                   .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
        try {
            check(vkCreateImage(device, &ii, nullptr, &s.image.image), "Making the shade map");
            VkMemoryRequirements need;
            vkGetImageMemoryRequirements(device, s.image.image, &need);
            const VkMemoryAllocateInfo ai{.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = need.size,
                                          .memoryTypeIndex = memoryType(need.memoryTypeBits, {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0})};
            check(vkAllocateMemory(device, &ai, nullptr, &s.image.memory), "Taking graphics memory for the shade map");
            s.image.bytes = need.size;
            check(vkBindImageMemory(device, s.image.image, s.image.memory, 0), "Using graphics memory");
            const VkImageViewCreateInfo vi{.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = s.image.image, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = kDepthFormat,
                                           .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1}};
            check(vkCreateImageView(device, &vi, nullptr, &s.image.view), "Making a view of the shade map");
            const VkFramebufferCreateInfo fi{.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = shade_pass, .attachmentCount = 1,
                                             .pAttachments = &s.image.view, .width = side, .height = side, .layers = 1};
            check(vkCreateFramebuffer(device, &fi, nullptr, &s.framebuffer), "Making a framebuffer");
            s.side = side;
        } catch (...) {
            vkDestroyFramebuffer(device, s.framebuffer, nullptr);
            vkDestroyImageView(device, s.image.view, nullptr);
            vkDestroyImage(device, s.image.image, nullptr);
            vkFreeMemory(device, s.image.memory, nullptr);
            s = {};
            throw;
        }
    }

    // A pipeline's shaders, while it's made.
    struct Modules {
        VkDevice device;
        std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
        Modules(const Impl& of, std::span<const uint32_t> vert, std::span<const uint32_t> frag) : device(of.device) {
            stages[0] = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .pName = "main"};
            stages[1] = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .pName = "main"};
            try {
                make(vert, stages[0].module);
                make(frag, stages[1].module);
            } catch (...) {
                drop();
                throw;
            }
        }
        ~Modules() { drop(); }
        Modules(const Modules&) = delete;
        Modules& operator=(const Modules&) = delete;

    private:
        void make(std::span<const uint32_t> code, VkShaderModule& m) const {
            const VkShaderModuleCreateInfo si{.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = code.size_bytes(), .pCode = code.data()};
            check(vkCreateShaderModule(device, &si, nullptr, &m), "Making a shader");
        }
        void drop() const {
            for (const auto& s : stages) vkDestroyShaderModule(device, s.module, nullptr);
        }
    };

    void makePipelines() {
        const std::array frame{VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                               VkDescriptorSetLayoutBinding{1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, &shade_sampler}};
        const VkDescriptorSetLayoutCreateInfo li{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = frame.size(), .pBindings = frame.data()};
        check(vkCreateDescriptorSetLayout(device, &li, nullptr, &set_layout), "Making a layout");
        const std::array sizes{VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}, VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2}};
        const VkDescriptorPoolCreateInfo pi{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 2, .poolSizeCount = sizes.size(), .pPoolSizes = sizes.data()};
        check(vkCreateDescriptorPool(device, &pi, nullptr, &set_pool), "Making a descriptor pool");
        const VkDescriptorSetAllocateInfo ai{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = set_pool, .descriptorSetCount = 1, .pSetLayouts = &set_layout};
        check(vkAllocateDescriptorSets(device, &ai, &set), "Making a descriptor set");
        frame_piece = take(sizeof(FrameData));
        const VkDescriptorBufferInfo bi{blocks[frame_piece.block].buffer, frame_piece.at, sizeof(FrameData)};
        const VkWriteDescriptorSet w{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .descriptorCount = 1,
                                     .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &bi};
        vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);

        std::array<VkDescriptorSetLayoutBinding, 4> maps;
        for (uint32_t i = 0; i < maps.size(); ++i) maps[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        const VkDescriptorSetLayoutCreateInfo mi{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = maps.size(), .pBindings = maps.data()};
        check(vkCreateDescriptorSetLayout(device, &mi, nullptr, &maps_layout), "Making a layout");

        const VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(DrawnData)};
        const std::array set_layouts{set_layout, maps_layout};
        const VkPipelineLayoutCreateInfo pl{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = set_layouts.size(), .pSetLayouts = set_layouts.data(),
                                            .pushConstantRangeCount = 1, .pPushConstantRanges = &push};
        check(vkCreatePipelineLayout(device, &pl, nullptr, &layout), "Making a pipeline layout");

        const Modules modules(*this, kVert, kFrag);
        const auto& stages = modules.stages;
        const VkVertexInputBindingDescription binding{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
        const std::array fields{VkVertexInputAttributeDescription{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, at)},
                                VkVertexInputAttributeDescription{1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)},
                                VkVertexInputAttributeDescription{2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, u)},
                                VkVertexInputAttributeDescription{3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, tangent)}};
        const VkPipelineVertexInputStateCreateInfo input{.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding,
                                                         .vertexAttributeDescriptionCount = fields.size(), .pVertexAttributeDescriptions = fields.data()};
        const VkPipelineInputAssemblyStateCreateInfo triangles{.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
        const VkPipelineViewportStateCreateInfo viewport{.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
        const VkPipelineMultisampleStateCreateInfo sampling{.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = samples};
        const std::array dynamic{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        const VkPipelineDynamicStateCreateInfo dyn{.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = dynamic.size(), .pDynamicStates = dynamic.data()};
        for (uint32_t which = 0; which < kPipelines; ++which) {
            const bool blend = which & kBlend;
            const VkPipelineRasterizationStateCreateInfo raster{
                .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL,
                .cullMode = static_cast<VkCullModeFlags>(which & kTwoSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT),
                .frontFace = which & kMirrored ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1};
            // The nearer the larger; what's seen through hides nothing itself.
            const VkPipelineDepthStencilStateCreateInfo nearer{.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .depthTestEnable = VK_TRUE,
                                                               .depthWriteEnable = !blend, .depthCompareOp = VK_COMPARE_OP_GREATER};
            const VkPipelineColorBlendAttachmentState over{blend, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD,
                                                           VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, 0xF};
            const VkPipelineColorBlendStateCreateInfo blending{.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &over};
            const VkGraphicsPipelineCreateInfo gi{.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = static_cast<uint32_t>(stages.size()), .pStages = stages.data(),
                                                  .pVertexInputState = &input, .pInputAssemblyState = &triangles, .pViewportState = &viewport, .pRasterizationState = &raster,
                                                  .pMultisampleState = &sampling, .pDepthStencilState = &nearer, .pColorBlendState = &blending, .pDynamicState = &dyn,
                                                  .layout = layout, .renderPass = pass};
            check(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gi, nullptr, &pipelines[which]), "Making a pipeline");
        }

        // The shade map's: places and picture places only, both sides of everything, and
        // pushed a little away from the sun, so that a surface doesn't shade itself.
        const Modules shade_modules(*this, kShadowVert, kShadowFrag);
        const std::array shade_fields{VkVertexInputAttributeDescription{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, at)},
                                      VkVertexInputAttributeDescription{1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, u)}};
        const VkPipelineVertexInputStateCreateInfo shade_input{.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1,
                                                               .pVertexBindingDescriptions = &binding, .vertexAttributeDescriptionCount = shade_fields.size(),
                                                               .pVertexAttributeDescriptions = shade_fields.data()};
        const VkPipelineRasterizationStateCreateInfo shade_raster{.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL,
                                                                  .cullMode = VK_CULL_MODE_NONE, .depthBiasEnable = VK_TRUE, .depthBiasConstantFactor = 1.5f,
                                                                  .depthBiasSlopeFactor = 2.0f, .lineWidth = 1};
        const VkPipelineMultisampleStateCreateInfo one{.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
        const VkPipelineDepthStencilStateCreateInfo nearest{.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .depthTestEnable = VK_TRUE,
                                                            .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS};
        const VkGraphicsPipelineCreateInfo si{.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = static_cast<uint32_t>(shade_modules.stages.size()),
                                              .pStages = shade_modules.stages.data(), .pVertexInputState = &shade_input, .pInputAssemblyState = &triangles,
                                              .pViewportState = &viewport, .pRasterizationState = &shade_raster, .pMultisampleState = &one, .pDepthStencilState = &nearest,
                                              .pDynamicState = &dyn, .layout = layout, .renderPass = shade_pass};
        check(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &si, nullptr, &shade_pipeline), "Making a pipeline");
    }

    void makePresent() {
        const VkAttachmentDescription theirs{0, kPlainFormat, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE,
                                             VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL};
        const VkAttachmentReference to{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        const VkSubpassDescription sub{.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &to};
        const VkRenderPassCreateInfo ri{.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &theirs, .subpassCount = 1, .pSubpasses = &sub};
        check(vkCreateRenderPass(device, &ri, nullptr, &present_pass), "Making the render pass");
        const VkSamplerCreateInfo si{.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        check(vkCreateSampler(device, &si, nullptr, &sampler), "Making a sampler");
        const VkDescriptorSetLayoutBinding picture{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, &sampler};
        const VkDescriptorSetLayoutCreateInfo li{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &picture};
        check(vkCreateDescriptorSetLayout(device, &li, nullptr, &present_set_layout), "Making a layout");
        const VkDescriptorSetAllocateInfo ai{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = set_pool, .descriptorSetCount = 1, .pSetLayouts = &present_set_layout};
        check(vkAllocateDescriptorSets(device, &ai, &present_set), "Making a descriptor set");
        const VkPipelineLayoutCreateInfo pl{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &present_set_layout};
        check(vkCreatePipelineLayout(device, &pl, nullptr, &present_layout), "Making a pipeline layout");
        const Modules modules(*this, kPresentVert, kPresentFrag);
        const VkPipelineVertexInputStateCreateInfo input{.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        const VkPipelineInputAssemblyStateCreateInfo triangles{.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
        const VkPipelineViewportStateCreateInfo viewport{.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
        const VkPipelineRasterizationStateCreateInfo raster{.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .lineWidth = 1};
        const VkPipelineMultisampleStateCreateInfo sampling{.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
        const VkPipelineColorBlendAttachmentState all{.colorWriteMask = 0xF};
        const VkPipelineColorBlendStateCreateInfo blending{.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &all};
        const std::array dynamic{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        const VkPipelineDynamicStateCreateInfo dyn{.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = dynamic.size(), .pDynamicStates = dynamic.data()};
        const VkGraphicsPipelineCreateInfo gi{.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = modules.stages.size(), .pStages = modules.stages.data(),
                                              .pVertexInputState = &input, .pInputAssemblyState = &triangles, .pViewportState = &viewport, .pRasterizationState = &raster,
                                              .pMultisampleState = &sampling, .pColorBlendState = &blending, .pDynamicState = &dyn, .layout = present_layout, .renderPass = present_pass};
        check(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gi, nullptr, &present), "Making a pipeline");
    }

    // ── memory ───────────────────────────────────────────────────────────────

    static constexpr VkDeviceSize kBlockSize = 4 << 20;

    Piece take(VkDeviceSize size) {
        const VkDeviceSize unit = std::max<VkDeviceSize>(limits.minUniformBufferOffsetAlignment, 16);
        size = (size + unit - 1) / unit * unit;
        for (uint32_t b = 0; b < blocks.size(); ++b)
            for (auto it = blocks[b].free.begin(); it != blocks[b].free.end(); ++it) {
                if (it->second < size) continue;
                const Piece p{b, it->first, size};
                const VkDeviceSize left = it->second - size;
                blocks[b].free.erase(it);
                if (left) blocks[b].free.emplace(p.at + size, left);
                blocks[b].used += size;
                return p;
            }
        Block n;
        n.size = std::max(kBlockSize, size);
        const VkBufferCreateInfo bi{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n.size,
                                    .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
        void* bytes = nullptr;
        // Written by us and read by it: its own memory if we can reach that.
        makeBuffer(bi, {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT}, n.buffer, n.memory, bytes);
        n.bytes = static_cast<std::byte*>(bytes);
        n.used = size;
        if (n.size > size) n.free.emplace(size, n.size - size);
        // Where one was given back, or at the end: the others stay where they are.
        uint32_t at = 0;
        while (at < blocks.size() && blocks[at].buffer) ++at;
        if (at == blocks.size()) blocks.emplace_back();
        blocks[at] = std::move(n);
        return {at, 0, size};
    }

    void giveBack(const Piece& p) {
        Block& b = blocks[p.block];
        b.used -= p.size;
        auto it = b.free.emplace(p.at, p.size).first;
        if (const auto next = std::next(it); next != b.free.end() && it->first + it->second == next->first) {
            it->second += next->second;
            b.free.erase(next);
        }
        if (it != b.free.begin())
            if (const auto before = std::prev(it); before->first + before->second == it->first) {
                before->second += it->second;
                b.free.erase(it);
            }
        if (b.used) return;
        vkDestroyBuffer(device, b.buffer, nullptr);
        vkFreeMemory(device, b.memory, nullptr);
        b = {};
    }

    // Its memory, seen by us at `bytes`. Nothing's left of it if it can't be.
    VkMemoryPropertyFlags makeBuffer(const VkBufferCreateInfo& bi, std::initializer_list<VkMemoryPropertyFlags> best_first, VkBuffer& buffer, VkDeviceMemory& memory, void*& bytes) {
        check(vkCreateBuffer(device, &bi, nullptr, &buffer), "Making a buffer");
        try {
            VkMemoryRequirements need;
            vkGetBufferMemoryRequirements(device, buffer, &need);
            const uint32_t type = memoryType(need.memoryTypeBits, best_first);
            const VkMemoryAllocateInfo ai{.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = need.size, .memoryTypeIndex = type};
            check(vkAllocateMemory(device, &ai, nullptr, &memory), "Taking graphics memory");
            check(vkBindBufferMemory(device, buffer, memory, 0), "Using graphics memory");
            check(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &bytes), "Reaching graphics memory");
            return memories.memoryTypes[type].propertyFlags;
        } catch (...) {
            vkDestroyBuffer(device, buffer, nullptr);
            vkFreeMemory(device, memory, nullptr);
            buffer = VK_NULL_HANDLE;
            memory = VK_NULL_HANDLE;
            throw;
        }
    }

    void makeImage(Image& i, VkFormat format, VkSampleCountFlagBits count, VkImageUsageFlags usage, VkImageAspectFlags aspect, VkImageCreateFlags flags = 0) {
        const VkImageCreateInfo ii{.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .flags = flags, .imageType = VK_IMAGE_TYPE_2D, .format = format, .extent = {width, height, 1},
                                   .mipLevels = 1, .arrayLayers = 1, .samples = count, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage};
        check(vkCreateImage(device, &ii, nullptr, &i.image), "Making a picture");
        VkMemoryRequirements need;
        vkGetImageMemoryRequirements(device, i.image, &need);
        const VkMemoryAllocateInfo ai{.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = need.size,
                                      .memoryTypeIndex = memoryType(need.memoryTypeBits, {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0})};
        check(vkAllocateMemory(device, &ai, nullptr, &i.memory), "Taking graphics memory for the picture");
        i.bytes = need.size;
        check(vkBindImageMemory(device, i.image, i.memory, 0), "Using graphics memory");
        const VkImageViewCreateInfo vi{.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = i.image, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format,
                                       .subresourceRange = {aspect, 0, 1, 0, 1}};
        check(vkCreateImageView(device, &vi, nullptr, &i.view), "Making a view of a picture");
    }

    void dropPicture() noexcept {
        vkDestroyFramebuffer(device, framebuffer, nullptr);
        framebuffer = VK_NULL_HANDLE;
        vkDestroyImageView(device, plain, nullptr);
        plain = VK_NULL_HANDLE;
        for (Image* i : {&color, &many, &depth}) {
            vkDestroyImageView(device, i->view, nullptr);
            vkDestroyImage(device, i->image, nullptr);
            vkFreeMemory(device, i->memory, nullptr);
            *i = {};
        }
        vkDestroyBuffer(device, back, nullptr);
        vkFreeMemory(device, back_memory, nullptr);
        back = VK_NULL_HANDLE;
        back_memory = VK_NULL_HANDLE;
        back_bytes = nullptr;
        back_size = 0;
        width = height = 0;
    }

    void sizePicture(uint32_t w, uint32_t h) {
        if (framebuffer && w == width && h == height) return;
        dropPicture();
        width = w;
        height = h;
        try {
            const bool several = samples != VK_SAMPLE_COUNT_1_BIT;
            makeImage(color, kColorFormat, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT);
            if (can_share) {
                const VkImageViewCreateInfo vi{.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = color.image, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = kPlainFormat,
                                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
                check(vkCreateImageView(device, &vi, nullptr, &plain), "Making a view of a picture");
                const VkDescriptorImageInfo di{VK_NULL_HANDLE, plain, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                const VkWriteDescriptorSet ws{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = present_set, .descriptorCount = 1,
                                              .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &di};
                vkUpdateDescriptorSets(device, 1, &ws, 0, nullptr);
            }
            makeImage(depth, kDepthFormat, samples, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
            if (several) makeImage(many, kColorFormat, samples, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
            const std::array views{color.view, depth.view, many.view};
            const VkFramebufferCreateInfo fi{.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = several ? 3u : 2u,
                                             .pAttachments = views.data(), .width = w, .height = h, .layers = 1};
            check(vkCreateFramebuffer(device, &fi, nullptr, &framebuffer), "Making a framebuffer");
        } catch (...) {
            dropPicture();
            throw;
        }
    }

    // Where the picture comes for us to read, if it's to.
    void makeBack() {
        if (back) return;
        try {
            back_size = VkDeviceSize{width} * height * 4;
            const VkBufferCreateInfo bi{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = back_size, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
            void* bytes = nullptr;
            const VkMemoryPropertyFlags is = makeBuffer(bi, {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT}, back, back_memory, bytes);
            back_bytes = static_cast<const std::byte*>(bytes);
            back_coherent = is & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        } catch (...) {
            dropPicture();
            throw;
        }
    }

    const Shape& shapeOf(const std::shared_ptr<const Mesh>& mesh) {
        if (const auto it = shapes.find(mesh->id()); it != shapes.end()) return it->second;
        Shape s{mesh, take(mesh->vertices().size_bytes()), {}, static_cast<uint32_t>(mesh->indices().size())};
        try {
            s.indices = take(mesh->indices().size_bytes());
        } catch (...) {
            giveBack(s.vertices);
            throw;
        }
        std::memcpy(blocks[s.vertices.block].bytes + s.vertices.at, mesh->vertices().data(), mesh->vertices().size_bytes());
        std::memcpy(blocks[s.indices.block].bytes + s.indices.at, mesh->indices().data(), mesh->indices().size_bytes());
        return shapes.emplace(mesh->id(), std::move(s)).first->second;
    }

    // The shape as the node's bones and looks have it, worked out once a drawing; null if it's at rest.
    const BentShape* bentOf(const Node& n, const std::shared_ptr<const Mesh>& mesh) {
        if (!bends(*mesh, n)) return nullptr;
        // (Bent by bones alone it's the same for each node that has them.)
        const bool own = !mesh->looks().empty() || mesh->follows().empty();
        const auto key = std::pair{own ? static_cast<const void*>(&n) : n.skin.get(), mesh->id()};
        auto it = bent.find(key);
        if (it != bent.end() && it->second.drawing == drawing) return &it->second;
        const Shape& rest = shapeOf(mesh);
        if (it == bent.end()) {
            it = bent.emplace(key, BentShape{}).first;
            try {
                it->second.shape.vertices = take(mesh->vertices().size_bytes());
            } catch (...) {
                bent.erase(it);
                throw;
            }
        }
        BentShape& b = it->second;
        bend(*mesh, n, bending);
        std::memcpy(blocks[b.shape.vertices.block].bytes + b.shape.vertices.at, bending.vertices.data(), mesh->vertices().size_bytes());
        b.shape.indices = rest.indices;
        b.shape.count = rest.count;
        b.bounds = bending.bounds;
        b.mirrored = bending.mirrored;
        b.drawing = drawing;
        return &b;
    }

    // ── materials' pictures ──────────────────────────────────────────────────

    void dropHeld(Held& h) noexcept {
        vkDestroyImageView(device, h.view, nullptr);
        vkDestroyImage(device, h.image, nullptr);
        vkFreeMemory(device, h.memory, nullptr);
        h = {};
    }
    void dropUpload(Upload& u) noexcept {
        vkDestroyBuffer(device, u.buffer, nullptr);
        vkFreeMemory(device, u.memory, nullptr);
        u = {};
    }

    VkSampler samplerFor(const Texture::Options& o) {
        const uint32_t key = static_cast<uint32_t>(o.wrap_u) | static_cast<uint32_t>(o.wrap_v) << 2 | uint32_t{o.smooth} << 4;
        if (const auto it = samplers.find(key); it != samplers.end()) return it->second;
        const auto wrap = [](Texture::Wrap w) {
            return w == Texture::Wrap::Clamp ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
                 : w == Texture::Wrap::Mirror ? VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT : VK_SAMPLER_ADDRESS_MODE_REPEAT;
        };
        // Seen small, it's always from its smaller copies, and between two of them.
        const VkSamplerCreateInfo si{.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = o.smooth ? VK_FILTER_LINEAR : VK_FILTER_NEAREST, .minFilter = VK_FILTER_LINEAR,
                                     .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR, .addressModeU = wrap(o.wrap_u), .addressModeV = wrap(o.wrap_v),
                                     .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT, .maxLod = VK_LOD_CLAMP_NONE};
        VkSampler made = VK_NULL_HANDLE;
        check(vkCreateSampler(device, &si, nullptr, &made), "Making a sampler");
        return samplers.emplace(key, made).first->second;
    }

    // A picture on the device, to be filled by the next drawing. `pixels` are w by h.
    Held hold(std::vector<uint8_t> pixels, uint32_t w, uint32_t h, const Texture::Options& o) {
        // Larger than the device takes: its smaller copy is what there is of it.
        while (w > limits.maxImageDimension2D || h > limits.maxImageDimension2D) {
            pixels = Texture::halved(pixels, w, h, o.color);
            w = std::max(1u, w / 2);
            h = std::max(1u, h / 2);
        }
        Held held;
        Upload up;
        try {
            // All its copies, one after another, in memory of ours.
            std::vector<std::vector<uint8_t>> levels;
            levels.push_back(std::move(pixels));
            for (uint32_t lw = w, lh = h; o.mipmaps && (lw > 1 || lh > 1); lw = std::max(1u, lw / 2), lh = std::max(1u, lh / 2))
                levels.push_back(Texture::halved(levels.back(), lw, lh, o.color));
            VkDeviceSize total = 0;
            for (const auto& l : levels) total += l.size();
            const VkBufferCreateInfo bi{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = total, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
            void* bytes = nullptr;
            makeBuffer(bi, {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT}, up.buffer, up.memory, bytes);
            VkDeviceSize at = 0;
            for (uint32_t l = 0, lw = w, lh = h; l < levels.size(); ++l, lw = std::max(1u, lw / 2), lh = std::max(1u, lh / 2)) {
                std::memcpy(static_cast<std::byte*>(bytes) + at, levels[l].data(), levels[l].size());
                up.copies.push_back({at, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1}, {0, 0, 0}, {lw, lh, 1}});
                at += levels[l].size();
            }
            const VkFormat format = o.color ? kColorFormat : kPlainFormat;
            const VkImageCreateInfo ii{.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format, .extent = {w, h, 1},
                                       .mipLevels = static_cast<uint32_t>(levels.size()), .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                       .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
            check(vkCreateImage(device, &ii, nullptr, &held.image), "Making a material's picture");
            VkMemoryRequirements need;
            vkGetImageMemoryRequirements(device, held.image, &need);
            const VkMemoryAllocateInfo ai{.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = need.size,
                                          .memoryTypeIndex = memoryType(need.memoryTypeBits, {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0})};
            check(vkAllocateMemory(device, &ai, nullptr, &held.memory), "Taking graphics memory for a material's picture");
            held.bytes = need.size;
            check(vkBindImageMemory(device, held.image, held.memory, 0), "Using graphics memory");
            const VkImageViewCreateInfo vi{.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = held.image, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format,
                                           .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, static_cast<uint32_t>(levels.size()), 0, 1}};
            check(vkCreateImageView(device, &vi, nullptr, &held.view), "Making a view of a picture");
            held.sampler = samplerFor(o);
            up.image = held.image;
            uploads.push_back(std::move(up));
        } catch (...) {
            dropUpload(up);
            dropHeld(held);
            throw;
        }
        return held;
    }

    const Held& heldOf(const std::shared_ptr<const Texture>& t) {
        if (!t) {
            if (!white.image) white = hold({255, 255, 255, 255}, 1, 1, {.color = false, .mipmaps = false});
            return white;
        }
        if (const auto it = textures.find(t->id()); it != textures.end()) return it->second;
        // (Asked once a drawing, not for each part that has it: making its copies takes long.)
        if (no_room.contains(t->id())) return heldOf(nullptr);
        try {
            Held h = hold({t->pixels().begin(), t->pixels().end()}, t->width(), t->height(), t->options());
            h.of = t;
            return textures.emplace(t->id(), std::move(h)).first->second;
        } catch (const Failure&) {
            // No room for it: it's drawn without, and tried again the next time.
        } catch (const std::bad_alloc&) {
        }
        ++stats.pictures_left_out;
        no_room.insert(t->id());
        return heldOf(nullptr);
    }

    // The descriptor set with a material's four pictures.
    VkDescriptorSet mapsOf(const Material& m) {
        const std::array<const std::shared_ptr<const Texture>*, 4> all{&m.base_map, &m.metal_rough_map, &m.normal_map, &m.glow_map};
        MapIds ids{};
        for (size_t i = 0; i < all.size(); ++i) ids[i] = *all[i] ? (*all[i])->id() : 0;
        if (const auto it = map_sets.find(ids); it != map_sets.end()) return it->second;
        std::array<VkDescriptorImageInfo, 4> infos;
        bool whole = true;
        for (size_t i = 0; i < all.size(); ++i) {
            const Held& h = heldOf(*all[i]);
            if (*all[i] && &h == &white) whole = false;
            infos[i] = {h.sampler, h.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        }
        // (One of them isn't there: the set isn't remembered, so the next drawing asks anew.)
        VkDescriptorSet made = VK_NULL_HANDLE;
        if (!spare_sets.empty()) {
            made = spare_sets.back();
            spare_sets.pop_back();
        } else {
            constexpr uint32_t kSets = 64;
            if (!map_sets_left) {
                const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSets * 4};
                const VkDescriptorPoolCreateInfo pi{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = kSets, .poolSizeCount = 1, .pPoolSizes = &size};
                VkDescriptorPool pool_made = VK_NULL_HANDLE;
                check(vkCreateDescriptorPool(device, &pi, nullptr, &pool_made), "Making a descriptor pool");
                map_pools.push_back(pool_made);
                map_sets_left = kSets;
            }
            const VkDescriptorSetAllocateInfo ai{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = map_pools.back(), .descriptorSetCount = 1, .pSetLayouts = &maps_layout};
            check(vkAllocateDescriptorSets(device, &ai, &made), "Making a descriptor set");
            --map_sets_left;
        }
        std::array<VkWriteDescriptorSet, 4> writes;
        for (uint32_t i = 0; i < writes.size(); ++i)
            writes[i] = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = made, .dstBinding = i, .descriptorCount = 1,
                         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &infos[i]};
        // (All four each time: a set that had other pictures keeps none of them.)
        vkUpdateDescriptorSets(device, writes.size(), writes.data(), 0, nullptr);
        if (whole) return map_sets.emplace(ids, made).first->second;
        passing_sets.push_back(made);
        return made;
    }

    // Pictures nobody has any more go, and the sets they were in. This is safe only because
    // nothing is being drawn: draw() waits for the drawing before it returns, and calls this
    // at its start. A renderer that let frames overlap would have to keep them a frame longer.
    void forgetPictures() {
        no_room.clear();
        spare_sets.insert(spare_sets.end(), passing_sets.begin(), passing_sets.end());
        passing_sets.clear();
        std::erase_if(textures, [&](auto& t) {
            if (!t.second.of.expired()) return false;
            const uint64_t id = t.first;
            std::erase_if(map_sets, [&](const auto& ms) {
                if (std::find(ms.first.begin(), ms.first.end(), id) == ms.first.end()) return false;
                spare_sets.push_back(ms.second);
                return true;
            });
            std::erase_if(uploads, [&](Upload& u) {
                if (u.image != t.second.image) return false;
                dropUpload(u);
                return true;
            });
            dropHeld(t.second);
            return true;
        });
    }

    // Those new since the last drawing, copied in before anything's drawn with them.
    void recordUploads() {
        for (const Upload& u : uploads) {
            const auto levels = static_cast<uint32_t>(u.copies.size());
            VkImageMemoryBarrier b{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                                   .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                   .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = u.image,
                                   .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1}};
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            vkCmdCopyBufferToImage(commands, u.buffer, u.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, levels, u.copies.data());
            b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        }
    }

    // ── a scene ──────────────────────────────────────────────────────────────

    static bool outOfSight(const Mat4& to_picture, const Box& b) {
        unsigned out = ~0u;   // the sides every corner is outside of
        for (int i = 0; i < 8; ++i) {
            const Vec3 c = b.corner(i);
            const Vec4 p = to_picture * Vec4{c.x, c.y, c.z, 1};
            out &= unsigned{p.x < -p.w} | unsigned{p.x > p.w} << 1 | unsigned{p.y < -p.w} << 2 | unsigned{p.y > p.w} << 3 | unsigned{p.z < 0} << 4 | unsigned{p.z > p.w} << 5;
        }
        return out != 0;
    }

    void gather(const Node& n, const Mat4& above, const Mat4& to_picture, Vec3 eye) {
        if (!n.shown) return;
        const Mat4 world = above * n.placement();
        if (n.light) lights.emplace_back(world, &*n.light);
        static const Material plain;
        for (const Part& p : n.parts) {
            if (!p.mesh) continue;
            const BentShape* changed = bentOf(n, p.mesh);   // (in the world already)
            const Mat4 placed = changed ? Mat4{} : world;
            const Box& box = changed ? changed->bounds : p.mesh->bounds();
            if (outOfSight(to_picture * placed, box)) {
                ++stats.hidden;
                continue;
            }
            const Material& m = p.material ? *p.material : plain;
            const bool blend = m.alpha == AlphaMode::Blend;
            if (blend && !(m.base.a > 0)) continue;
            // (No number, of a place past all floats: they're put in order by it, so it must be one.)
            const float away = length(transformPoint(placed, box.centre()) - eye);
            ToDraw d{changed ? &changed->shape : &shapeOf(p.mesh), {}, 0, std::isfinite(away) ? away : 0, mapsOf(m)};
            d.data = {{}, {m.base.r, m.base.g, m.base.b, m.base.a}, {m.glow.r, m.glow.g, m.glow.b, std::clamp(m.metal, 0.0f, 1.0f)},
                      {std::clamp(m.rough, 0.0f, 1.0f), blend ? 1.0f : 0.0f, m.normal_map ? 1.0f : 0.0f,
                       m.alpha == AlphaMode::Cut && m.cut > 0 ? m.cut : 0.0f}};
            for (int row = 0; row < 3; ++row)
                for (int c = 0; c < 4; ++c) d.data.rows[row * 4 + c] = placed.at(row, c);
            d.pipeline = (blend ? kBlend : 0u) | (m.two_sided ? kTwoSided : 0u) | ((changed ? changed->mirrored : determinant3(world) < 0) ? kMirrored : 0u);
            (blend ? through : drawn).push_back(d);
            ++stats.parts;
            stats.triangles += d.shape->count / 3;
        }
        for (const auto& c : n.children()) gather(*c, world, to_picture, eye);
    }

    // Everything that can be in a sun's way, seen by us or not: all but what's seen through.
    void gatherShading(const Node& n, const Mat4& above) {
        if (!n.shown) return;
        const Mat4 world = above * n.placement();
        static const Material plain;
        for (const Part& p : n.parts) {
            if (!p.mesh) continue;
            const Material& m = p.material ? *p.material : plain;
            if (m.alpha == AlphaMode::Blend) continue;
            const BentShape* changed = bentOf(n, p.mesh);
            const Mat4 placed = changed ? Mat4{} : world;
            const Box box = changed ? changed->bounds : transformed(world, p.mesh->bounds());
            if (box.empty() || !finite(box.low) || !finite(box.high)) continue;
            ToDraw d{changed ? &changed->shape : &shapeOf(p.mesh), {}, 0, 0, mapsOf(m)};
            d.data.base[3] = m.base.a;
            d.data.rough_flags[3] = m.alpha == AlphaMode::Cut && m.cut > 0 ? m.cut : 0.0f;
            for (int row = 0; row < 3; ++row)
                for (int c = 0; c < 4; ++c) d.data.rows[row * 4 + c] = placed.at(row, c);
            shading.push_back(d);
            shaded.add(box);
        }
        for (const auto& c : n.children()) gatherShading(*c, world);
    }

    // The shading sun's view of `shaded`: all of it in the map, the nearest to the sun at
    // depth 0. False if there's nothing to it.
    bool fitShade(FrameData& f, const Mat4& sun, int index) {
        if (shaded.empty()) return false;
        const Vec3 z = normalize(sun.column(2), {0, 0, 1});   // towards the sun
        Vec3 x = cross(std::abs(z.y) < 0.99f ? Vec3{0, 1, 0} : Vec3{1, 0, 0}, z);
        x = normalize(x, {1, 0, 0});
        const Vec3 y = cross(z, x);
        Box seen;   // by the sun: across, up, and towards it
        for (int i = 0; i < 8; ++i) {
            const Vec3 c = shaded.corner(i);
            seen.add(Vec3{dot(x, c), dot(y, c), dot(z, c)});
        }
        const Vec3 low = seen.low, high = seen.high;
        // A little room around, so that nothing sits on the map's edge or at its two ends.
        const float wide = std::max({high.x - low.x, high.y - low.y, 1e-3f}) * 1.02f, deep = std::max(high.z - low.z, 1e-3f) * 1.02f + 0.02f;
        const Vec3 mid = (low + high) * 0.5f;
        const float near = mid.z + deep / 2;
        if (!std::isfinite(wide) || !std::isfinite(deep)) return false;
        Mat4 m;
        m.m.fill(0);
        for (int c = 0; c < 3; ++c) {
            const float xc = c == 0 ? x.x : c == 1 ? x.y : x.z, yc = c == 0 ? y.x : c == 1 ? y.y : y.z, zc = c == 0 ? z.x : c == 1 ? z.y : z.z;
            m.at(0, c) = xc * 2 / wide;
            m.at(1, c) = yc * 2 / wide;
            m.at(2, c) = -zc / deep;
        }
        m.at(0, 3) = -mid.x * 2 / wide;
        m.at(1, 3) = -mid.y * 2 / wide;
        m.at(2, 3) = near / deep;
        m.at(3, 3) = 1;
        std::memcpy(f.to_shadow, m.m.data(), sizeof f.to_shadow);
        f.shadow[0] = static_cast<float>(index);
        f.shadow[1] = wide / static_cast<float>(shadeSide()) * 2.0f;   // two of its pixels off the surface
        f.shadow[2] = 1.0f / static_cast<float>(shadeSide());
        return true;
    }

    void useShade(const Shade& s) {
        if (shade_bound == &s) return;
        const VkDescriptorImageInfo di{VK_NULL_HANDLE, s.image.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        const VkWriteDescriptorSet w{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1, .descriptorCount = 1,
                                     .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &di};
        vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
        shade_bound = &s;
    }

    // Draws `shading` into a shade map (none of it: the map is only made empty).
    void recordShade(const Shade& s, bool with_parts) {
        const VkClearValue far{.depthStencil = {1, 0}};
        const VkRenderPassBeginInfo ri{.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = shade_pass, .framebuffer = s.framebuffer,
                                       .renderArea = {{0, 0}, {s.side, s.side}}, .clearValueCount = 1, .pClearValues = &far};
        vkCmdBeginRenderPass(commands, &ri, VK_SUBPASS_CONTENTS_INLINE);
        if (with_parts) {
            const VkViewport vp{0, 0, static_cast<float>(s.side), static_cast<float>(s.side), 0, 1};
            vkCmdSetViewport(commands, 0, 1, &vp);
            vkCmdSetScissor(commands, 0, 1, &ri.renderArea);
            vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, shade_pipeline);
            vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
            const Shape* shape = nullptr;
            VkDescriptorSet maps = VK_NULL_HANDLE;
            for (const ToDraw& d : shading) {
                if (d.maps != maps) vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 1, 1, &(maps = d.maps), 0, nullptr);
                if (d.shape != shape) {
                    shape = d.shape;
                    vkCmdBindVertexBuffers(commands, 0, 1, &blocks[shape->vertices.block].buffer, &shape->vertices.at);
                    vkCmdBindIndexBuffer(commands, blocks[shape->indices.block].buffer, shape->indices.at, VK_INDEX_TYPE_UINT32);
                }
                vkCmdPushConstants(commands, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof d.data, &d.data);
                vkCmdDrawIndexed(commands, shape->count, 1, 0, 0, 0);
            }
        }
        vkCmdEndRenderPass(commands);
    }

    void fillLights(FrameData& f, Vec3 eye) {
        // More than there's room for: the suns stay, then the brightest where we are.
        const auto weight = [&](const std::pair<Mat4, const Light*>& l) {
            if (l.second->kind == Light::Kind::Sun) return std::numeric_limits<float>::max();
            const Vec3 to = l.first.column(3) - eye;
            const float there = l.second->power / std::max(dot(to, to), 0.01f);
            return std::isfinite(there) ? there : 0.0f;   // (put in order by it: a number)
        };
        if (lights.size() > kMaxLights) {
            std::stable_sort(lights.begin(), lights.end(), [&](const auto& a, const auto& b) { return weight(a) > weight(b); });
            lights.resize(kMaxLights);
        }
        for (size_t i = 0; i < lights.size(); ++i) {
            const Light& l = *lights[i].second;
            const Vec3 at = lights[i].first.column(3), way = normalize(-lights[i].first.column(2), {0, 0, -1});
            const float full = std::cos(std::clamp(l.inner, 0.0f, kPi)), none = std::cos(std::clamp(l.outer, 0.0f, kPi));
            const float scale = 1 / std::max(full - none, 1e-3f);
            f.lights[i] = {{at.x, at.y, at.z, std::max(l.range, 0.0f)}, {way.x, way.y, way.z, static_cast<float>(l.kind)},
                           {l.color.r * l.power, l.color.g * l.power, l.color.b * l.power, 0}, {scale, -none * scale, 0, 0}};
        }
        f.ambient[3] = static_cast<float>(lights.size());
    }

    // `finish` records what becomes of our picture, in the TRANSFER_SRC layout by then.
    template <typename Finish>
    void draw(const Scene& scene, uint32_t w, uint32_t h, Finish finish) {
        const uint32_t most = std::min({kMaxSide, limits.maxImageDimension2D, limits.maxFramebufferWidth, limits.maxFramebufferHeight});
        if (!w || !h || w > most || h > most) throw Failure{"A picture can't be " + std::to_string(w) + " by " + std::to_string(h)};
        if (in_flight) wait();
        sizePicture(w, h);
        std::erase_if(shapes, [&](const auto& s) {
            if (!s.second.of.expired()) return false;
            giveBack(s.second.vertices);
            giveBack(s.second.indices);
            return true;
        });
        std::erase_if(bent, [&](const auto& b) {   // (the last drawing did without it)
            if (b.second.drawing == drawing) return false;
            giveBack(b.second.shape.vertices);
            return true;
        });
        ++drawing;
        stats = {};
        forgetPictures();
        drawn.clear();
        through.clear();
        shading.clear();
        shaded = {};
        lights.clear();

        FrameData f{};
        const Node* camera = scene.activeCamera();
        if (camera) {
            const Mat4 world = camera->world(), view = viewFrom(world);
            const Mat4 to_picture = camera->camera->projection(static_cast<float>(w) / static_cast<float>(h)) * view;
            const Vec3 at = world.column(3);
            std::memcpy(f.to_picture, to_picture.m.data(), sizeof f.to_picture);
            if (camera->camera->orthographic) {
                f.eye[0] = view.at(2, 0); f.eye[1] = view.at(2, 1); f.eye[2] = view.at(2, 2);
            } else {
                f.eye[0] = at.x; f.eye[1] = at.y; f.eye[2] = at.z; f.eye[3] = 1;
            }
            f.ambient[0] = scene.ambient.r; f.ambient[1] = scene.ambient.g; f.ambient[2] = scene.ambient.b;
            gather(scene.root(), {}, to_picture, at);
            // The first sun that asks for shade, before the lights are put in order.
            const Light* shader = nullptr;
            for (const auto& l : lights)
                if (l.second->shadows && l.second->kind == Light::Kind::Sun && l.second->power > 0) {
                    shader = l.second;
                    break;
                }
            fillLights(f, at);
            f.shadow[0] = -1;
            for (size_t i = 0; shader && i < lights.size(); ++i)
                if (lights[i].second == shader) {
                    gatherShading(scene.root(), {});
                    if (!fitShade(f, lights[i].first, static_cast<int>(i))) shading.clear();
                    break;
                }
        } else {
            f.shadow[0] = -1;
        }
        const bool shades = !shading.empty();
        if (shades && !shade.framebuffer) makeShade(shade, shadeSide());
        useShade(shades ? shade : none);
        std::stable_sort(shading.begin(), shading.end(), [](const ToDraw& a, const ToDraw& b) {
            return a.maps != b.maps ? std::less<>{}(a.maps, b.maps) : std::less<>{}(a.shape, b.shape);
        });
        std::memcpy(blocks[frame_piece.block].bytes + frame_piece.at, &f, sizeof f);
        // Alike after alike; what's seen through, the farthest first.
        std::stable_sort(drawn.begin(), drawn.end(), [](const ToDraw& a, const ToDraw& b) {
            return a.pipeline != b.pipeline ? a.pipeline < b.pipeline : a.maps != b.maps ? std::less<>{}(a.maps, b.maps) : std::less<>{}(a.shape, b.shape);
        });
        std::stable_sort(through.begin(), through.end(), [](const ToDraw& a, const ToDraw& b) { return a.away > b.away; });

        const VkCommandBufferBeginInfo bi{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        check(vkBeginCommandBuffer(commands, &bi), "Starting to draw");
        recordUploads();
        if (shades) recordShade(shade, true);
        else if (!none_cleared) recordShade(none, false);
        const float a = std::clamp(scene.sky.a, 0.0f, 1.0f);
        const VkClearValue sky{.color = {{std::clamp(scene.sky.r, 0.0f, 1.0f) * a, std::clamp(scene.sky.g, 0.0f, 1.0f) * a, std::clamp(scene.sky.b, 0.0f, 1.0f) * a, a}}};
        const std::array clears{sky, VkClearValue{.depthStencil = {0, 0}}, sky};
        const VkRenderPassBeginInfo ri{.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffer, .renderArea = {{0, 0}, {w, h}},
                                       .clearValueCount = samples == VK_SAMPLE_COUNT_1_BIT ? 2u : 3u, .pClearValues = clears.data()};
        vkCmdBeginRenderPass(commands, &ri, VK_SUBPASS_CONTENTS_INLINE);
        const VkViewport vp{0, static_cast<float>(h), static_cast<float>(w), -static_cast<float>(h), 0, 1};   // +Y up
        vkCmdSetViewport(commands, 0, 1, &vp);
        vkCmdSetScissor(commands, 0, 1, &ri.renderArea);
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
        uint32_t pipeline = kPipelines;
        const Shape* shape = nullptr;
        VkDescriptorSet maps = VK_NULL_HANDLE;
        for (const auto* list : {&drawn, &through})
            for (const ToDraw& d : *list) {
                if (d.pipeline != pipeline) vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[pipeline = d.pipeline]);
                if (d.maps != maps) vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 1, 1, &(maps = d.maps), 0, nullptr);
                if (d.shape != shape) {
                    shape = d.shape;
                    vkCmdBindVertexBuffers(commands, 0, 1, &blocks[shape->vertices.block].buffer, &shape->vertices.at);
                    vkCmdBindIndexBuffer(commands, blocks[shape->indices.block].buffer, shape->indices.at, VK_INDEX_TYPE_UINT32);
                }
                vkCmdPushConstants(commands, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof d.data, &d.data);
                vkCmdDrawIndexed(commands, shape->count, 1, 0, 0, 0);
            }
        vkCmdEndRenderPass(commands);
        finish();
        check(vkEndCommandBuffer(commands), "Drawing");
        const VkSubmitInfo si{.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &commands};
        check(vkQueueSubmit(queue, 1, &si, fence), "Handing over the drawing");
        in_flight = true;
        wait();
        none_cleared = none_cleared || !shades;
        for (Upload& u : uploads) dropUpload(u);   // they're there now
        uploads.clear();
        for (const Block& b : blocks) stats.gpu_bytes += b.size;
        for (const auto& t : textures) stats.gpu_bytes += t.second.bytes;
        stats.gpu_bytes += color.bytes + many.bytes + depth.bytes + back_size + shade.image.bytes + none.image.bytes;
    }

    void copyBack(uint32_t w, uint32_t h) {
        makeBack();
        const VkBufferImageCopy copy{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {w, h, 1}};
        vkCmdCopyImageToBuffer(commands, color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back, 1, &copy);
        const VkBufferMemoryBarrier ours{.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT,
                                         .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .buffer = back, .size = VK_WHOLE_SIZE};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &ours, 0, nullptr);
    }

    void draw(const Scene& scene, uint32_t w, uint32_t h, Picture& out) {
        draw(scene, w, h, [&] { copyBack(w, h); });
        if (!back_coherent) {
            const VkMappedMemoryRange all{.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, .memory = back_memory, .size = VK_WHOLE_SIZE};
            check(vkInvalidateMappedMemoryRanges(device, 1, &all), "Reading the picture");
        }
        out.width = w;
        out.height = h;
        out.pixels.resize(static_cast<size_t>(back_size));
        std::memcpy(out.pixels.data(), back_bytes, out.pixels.size());
    }

    void draw(const Scene& scene, const Theirs& to) {
        draw(scene, to.width, to.height, [&] {
            const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            VkImageMemoryBarrier theirs{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                        .oldLayout = VK_IMAGE_LAYOUT_GENERAL, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL, .dstQueueFamilyIndex = family, .image = to.image, .subresourceRange = all};
            const VkImageMemoryBarrier ours{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
                                            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = color.image, .subresourceRange = all};
            const std::array before{theirs, ours};
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                 0, 0, nullptr, 0, nullptr, before.size(), before.data());
            const VkRenderPassBeginInfo ri{.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = present_pass, .framebuffer = to.framebuffer, .renderArea = {{0, 0}, {to.width, to.height}}};
            vkCmdBeginRenderPass(commands, &ri, VK_SUBPASS_CONTENTS_INLINE);
            const VkViewport vp{0, 0, static_cast<float>(to.width), static_cast<float>(to.height), 0, 1};
            vkCmdSetViewport(commands, 0, 1, &vp);
            vkCmdSetScissor(commands, 0, 1, &ri.renderArea);
            vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, present);
            vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, present_layout, 0, 1, &present_set, 0, nullptr);
            vkCmdDraw(commands, 3, 1, 0, 0);
            vkCmdEndRenderPass(commands);
            theirs.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            theirs.dstAccessMask = 0;
            std::swap(theirs.srcQueueFamilyIndex, theirs.dstQueueFamilyIndex);
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &theirs);
        });
    }

    // ── what others share with us ────────────────────────────────────────────

    void import(const SharedMemory& m, Theirs& t) {
        if (!can_share) throw Failure{"This device can't draw in another's memory"};
        if (m.device != device_uuid || m.driver != driver_uuid) throw Failure{"That memory is on another graphics device"};
        const uint32_t most = std::min({kMaxSide, limits.maxImageDimension2D, limits.maxFramebufferWidth, limits.maxFramebufferHeight});
        if (m.fd < 0 || !m.width || !m.height || m.width > most || m.height > most) throw Failure{"That memory is no picture"};
        t.width = m.width;
        t.height = m.height;
        try {
            const VkExternalMemoryImageCreateInfo ei{.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
            const VkImageCreateInfo ii{.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .pNext = &ei, .imageType = VK_IMAGE_TYPE_2D, .format = kPlainFormat, .extent = {m.width, m.height, 1},
                                       .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                       .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
            check(vkCreateImage(device, &ii, nullptr, &t.image), "Making a picture");
            VkMemoryRequirements need;
            vkGetImageMemoryRequirements(device, t.image, &need);
            if (need.size > m.bytes) throw Failure{"That memory is too small for its picture"};
            const VkMemoryDedicatedAllocateInfo of{.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .image = t.image};
            const VkImportMemoryFdInfoKHR from{.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, .pNext = &of, .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, .fd = m.fd};
            // (A copy of the fd goes in: Vulkan's once it's taken, ours to close if it isn't.)
            VkImportMemoryFdInfoKHR copy = from;
            copy.fd = ::fcntl(m.fd, F_DUPFD_CLOEXEC, 3);
            const VkMemoryAllocateInfo ai{.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &copy, .allocationSize = m.bytes,
                                          .memoryTypeIndex = memoryType(need.memoryTypeBits, {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0})};
            if (const VkResult r = copy.fd < 0 ? VK_ERROR_INVALID_EXTERNAL_HANDLE : vkAllocateMemory(device, &ai, nullptr, &t.memory); r != VK_SUCCESS) {
                if (copy.fd >= 0) ::close(copy.fd);
                check(r, "Reaching the other's memory");
            }
            check(vkBindImageMemory(device, t.image, t.memory, 0), "Using the other's memory");
            const VkImageViewCreateInfo vi{.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = t.image, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = kPlainFormat,
                                           .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
            check(vkCreateImageView(device, &vi, nullptr, &t.view), "Making a view of a picture");
            const VkFramebufferCreateInfo fi{.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = present_pass, .attachmentCount = 1, .pAttachments = &t.view,
                                             .width = m.width, .height = m.height, .layers = 1};
            check(vkCreateFramebuffer(device, &fi, nullptr, &t.framebuffer), "Making a framebuffer");
        } catch (...) {
            drop(t);
            throw;
        }
    }

    void drop(Theirs& t) noexcept {
        if (in_flight) vkDeviceWaitIdle(device);
        vkDestroyFramebuffer(device, t.framebuffer, nullptr);
        vkDestroyImageView(device, t.view, nullptr);
        vkDestroyImage(device, t.image, nullptr);
        vkFreeMemory(device, t.memory, nullptr);
        t = {};
    }

    void wait() {
        constexpr uint64_t kTooLong = 10'000'000'000;   // ns: it hangs
        check(vkWaitForFences(device, 1, &fence, VK_TRUE, kTooLong), "Waiting for the drawing");
        in_flight = false;
        check(vkResetFences(device, 1, &fence), "Waiting for the drawing");
    }
};

class Renderer::Canvas {
public:
    Canvas(std::shared_ptr<Impl> of, Theirs t) : of_(std::move(of)), theirs(t) {}
    ~Canvas() { of_->drop(theirs); }
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;
    bool isOf(const Impl* i) const { return of_.get() == i; }

private:
    std::shared_ptr<Impl> of_;

public:
    Theirs theirs;
};

std::shared_ptr<Renderer::Canvas> Renderer::open(const SharedMemory& memory) {
    try {
        impl_->error.clear();
        Theirs t;
        impl_->import(memory, t);
        ::close(memory.fd);
        return std::make_shared<Canvas>(impl_, t);
    } catch (const Failure& f) {
        impl_->error = f.what;
        return nullptr;
    }
}

bool Renderer::draw(const Scene& scene, Canvas& canvas) {
    try {
        impl_->error.clear();
        if (!canvas.isOf(impl_.get())) throw Failure{"That canvas is another renderer's"};
        impl_->draw(scene, canvas.theirs);
        return true;
    } catch (const Failure& f) {
        impl_->error = f.what;
        return false;
    } catch (const std::bad_alloc&) {
        impl_->error = "There's no memory for the drawing";
        return false;
    }
}

Renderer::Renderer(std::shared_ptr<Impl> impl) : impl_(std::move(impl)) {}
Renderer::~Renderer() = default;

std::expected<std::unique_ptr<Renderer>, std::string> Renderer::create(RendererOptions options) {
    auto impl = std::make_shared<Impl>();
    impl->options = std::move(options);
    try {
        impl->open();
    } catch (const Failure& f) {
        return std::unexpected(f.what);
    }
    return std::unique_ptr<Renderer>(new Renderer(std::move(impl)));
}

bool Renderer::draw(const Scene& scene, uint32_t width, uint32_t height, Picture& out) {
    try {
        impl_->error.clear();
        impl_->draw(scene, width, height, out);
        return true;
    } catch (const Failure& f) {
        impl_->error = f.what;
        return false;
    } catch (const std::bad_alloc&) {
        impl_->error = "There's no memory for the drawing";
        return false;
    }
}

const std::string& Renderer::error() const { return impl_->error; }
std::string_view Renderer::deviceName() const { return impl_->name; }
bool Renderer::onCpu() const { return impl_->cpu; }
int Renderer::samples() const { return static_cast<int>(impl_->samples); }
bool Renderer::complains() const { return impl_->complains; }
const DrawStats& Renderer::stats() const { return impl_->stats; }

}  // namespace fbx::x3d
