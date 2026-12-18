#include "tcpch.h"
#include "TomCat/Renderer/GpuExecutionError.h"
#include "VulkanDevice.h"
#include "TomCat/Core/ApplicationPaths.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string_view>
#include "VulkanSupport.h"
#include "VulkanResources.h"
#include "TomCat/Asset/AssetManager.h"
#include <GLFW/glfw3.h>
#include <stdexcept>
#include <cstring>
#include <limits>
#include <chrono>


namespace TomCat {
namespace {
std::weak_ptr<VulkanDevice> s_Device;
constexpr VkBufferUsageFlags UploadUsage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT
    | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
constexpr VkDeviceSize UploadPageSize = 1024 * 1024;
constexpr VkDeviceSize SubmissionUploadBudget = 8 * UploadPageSize;
VKAPI_ATTR VkBool32 VKAPI_CALL ValidationMessage(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* message, void* user) {
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
        static_cast<VulkanDevice*>(user)->ValidationErrors.fetch_add(1);
    std::fprintf(stderr, "Vulkan validation %s: %s\n",
        severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT ? "ERROR" : "warning", message->pMessage);
    return VK_FALSE;
}
}

void VulkanCheck(VkResult result, const char* operation) {
    if (result == VK_ERROR_DEVICE_LOST || result == VK_TIMEOUT)
        throw GpuExecutionError(std::string(operation) + " failed (VkResult " + std::to_string(result) + ")");
    if (result != VK_SUCCESS)
        throw std::runtime_error(std::string(operation) + " failed (VkResult " + std::to_string(result) + ")");
}

VulkanBufferAllocation::~VulkanBufferAllocation() {
    if (Mapped) vkUnmapMemory(Device, Memory);
    if (Buffer) vkDestroyBuffer(Device, Buffer, nullptr);
    if (Memory) vkFreeMemory(Device, Memory, nullptr);
    if (Size) ProfileResourceTracker::Get().Buffer(-1, -static_cast<int64_t>(Size));
}
VulkanImageAllocation::~VulkanImageAllocation() {
    if (Sampler) vkDestroySampler(Device, Sampler, nullptr);
    if (SampleView) vkDestroyImageView(Device, SampleView, nullptr);
    if (View) vkDestroyImageView(Device, View, nullptr);
    if (Image) vkDestroyImage(Device, Image, nullptr);
    if (Memory) vkFreeMemory(Device, Memory, nullptr);
}
std::shared_ptr<VulkanDevice> VulkanDevice::Current() {
    auto device = s_Device.lock();
    if (!device) throw std::logic_error("Vulkan device has not been initialized");
    return device;
}
std::shared_ptr<VulkanDevice> VulkanDevice::Create(GLFWwindow* window) {
    if (!s_Device.expired()) throw std::logic_error("Only one Vulkan device may be active");
    auto device = std::shared_ptr<VulkanDevice>(new VulkanDevice);
    device->Initialize(window);
    s_Device = device;
    return device;
}
void VulkanDevice::Initialize(GLFWwindow* window) {
    if (!glfwVulkanSupported()) throw VulkanUnsupportedError("Vulkan loader/driver is unavailable");
    auto enumerateVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(glfwGetInstanceProcAddress(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"));
    if (!enumerateVersion) throw VulkanUnsupportedError("Vulkan loader does not support Vulkan 1.2");
    uint32_t version = VK_API_VERSION_1_0;
    VulkanCheck(enumerateVersion(&version), "Query Vulkan loader version");
    if (version < RequiredVulkanVersion) throw VulkanUnsupportedError("Vulkan loader does not support Vulkan 1.2");
    uint32_t count = 0;
    const char** required = glfwGetRequiredInstanceExtensions(&count);
    if (!required || !count) throw VulkanUnsupportedError("GLFW cannot provide a Vulkan surface");
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "TomCat";
    app.apiVersion = RequiredVulkanVersion;
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = count;
    info.ppEnabledExtensionNames = required;
    std::vector<const char*> extensions(required, required + count);
    VkDebugUtilsMessengerCreateInfoEXT debug{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    debug.pfnUserCallback = ValidationMessage; debug.pUserData = this;
    VkValidationFeatureEnableEXT synchronization = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
    VkValidationFeaturesEXT validationFeatures{VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT};
    validationFeatures.enabledValidationFeatureCount = 1; validationFeatures.pEnabledValidationFeatures = &synchronization;
    // Validation is opt-in so a shipping installation does not require the SDK.
    const char* validation = "VK_LAYER_KHRONOS_validation";
    if (std::getenv("TC_VULKAN_VALIDATION")) {
        uint32_t layerCount = 0;
        VulkanCheck(vkEnumerateInstanceLayerProperties(&layerCount, nullptr), "Enumerate layers");
        std::vector<VkLayerProperties> layers(layerCount);
        VulkanCheck(vkEnumerateInstanceLayerProperties(&layerCount, layers.data()), "Enumerate layers");
        if (std::none_of(layers.begin(), layers.end(), [&](auto& l) { return std::strcmp(l.layerName, validation) == 0; }))
            throw std::runtime_error("TC_VULKAN_VALIDATION requested, but validation layer is not installed");
        info.enabledLayerCount = 1;
        info.ppEnabledLayerNames = &validation;
        extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
        info.ppEnabledExtensionNames = extensions.data();
        debug.pNext = &validationFeatures; info.pNext = &debug;
    }
    VkInstance instance = VK_NULL_HANDLE;
    const auto instanceResult = vkCreateInstance(&info, nullptr, &instance);
    // An explicitly requested validation/debug extension must not silently turn
    // validation off by selecting another backend.
    if (info.enabledLayerCount && instanceResult == VK_ERROR_EXTENSION_NOT_PRESENT)
        VulkanCheck(instanceResult, "Create validation instance");
    VulkanCheckSupport(instanceResult, "Create instance");
    Instance = instance;
    if (info.enabledLayerCount) {
        debug.pNext = nullptr;
        auto createDebug = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(Instance, "vkCreateDebugUtilsMessengerEXT"));
        if (!createDebug) throw std::runtime_error("Vulkan debug utils unavailable");
        VulkanCheck(createDebug(Instance, &debug, nullptr, &m_DebugMessenger), "Create validation messenger");
    }
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VulkanCheckSupport(glfwCreateWindowSurface(Instance, window, nullptr, &surface), "Create probe surface");
    try {
        VulkanCheck(vkEnumeratePhysicalDevices(Instance, &count, nullptr), "Enumerate physical devices");
        std::vector<VkPhysicalDevice> devices(count);
        VulkanCheck(vkEnumeratePhysicalDevices(Instance, &count, devices.data()), "Enumerate physical devices");
        int bestScore = -1;
        const char* requestedDevice = std::getenv("TC_VULKAN_DEVICE");
        for (auto candidate : devices) {
            VkPhysicalDeviceProperties properties{};
            VkPhysicalDeviceFeatures features{};
            vkGetPhysicalDeviceProperties(candidate, &properties);
            vkGetPhysicalDeviceFeatures(candidate, &features);
            if (!VulkanDeviceMatchesRequest(properties, requestedDevice)) continue;
            const int score = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 : 1;
            if (score <= bestScore) continue;
            if (VulkanDeviceRequirementFailure(properties, features)) continue;
            uint32_t extensionCount = 0;
            VulkanCheck(vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extensionCount, nullptr), "Enumerate device extensions");
            std::vector<VkExtensionProperties> extensions(extensionCount);
            VulkanCheck(vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extensionCount, extensions.data()), "Enumerate device extensions");
            if (!VulkanHasSwapchainExtension(extensions)) continue;
            uint32_t familyCount = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, nullptr);
            std::vector<VkQueueFamilyProperties> families(familyCount);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, families.data());
            uint32_t presentFamily = UINT32_MAX;
            for (uint32_t i = 0; i < familyCount; ++i) {
                VkBool32 present = false;
                VulkanCheck(vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &present), "Query present support");
                if (!families[i].queueCount || !(families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) || !present) continue;
                presentFamily = i;
                break;
            }
            if (presentFamily == UINT32_MAX) continue;
            VkSurfaceCapabilitiesKHR capabilities{};
            VulkanCheck(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(candidate, surface, &capabilities), "Query device surface capabilities");
            uint32_t formatCount = 0;
            VulkanCheck(vkGetPhysicalDeviceSurfaceFormatsKHR(candidate, surface, &formatCount, nullptr), "Query device surface formats");
            std::vector<VkSurfaceFormatKHR> formats(formatCount);
            VulkanCheck(vkGetPhysicalDeviceSurfaceFormatsKHR(candidate, surface, &formatCount, formats.data()), "Query device surface formats");
            if (VulkanSurfaceRequirementFailure(capabilities, formats)) continue;
            PhysicalDevice = candidate; QueueFamily = presentFamily; Properties = properties; Features = features;
            ComputeQueue = (families[presentFamily].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0;
            m_TimestampBits = families[presentFamily].timestampValidBits;
            bestScore = score;
        }
    } catch (...) { vkDestroySurfaceKHR(Instance, surface, nullptr); throw; }
    vkDestroySurfaceKHR(Instance, surface, nullptr);
    if (!PhysicalDevice) throw VulkanUnsupportedError("Vulkan requires a 1.2 graphics/present device with independent blend, 32 texture slots and a compatible window surface");
    DepthStencilResolveProperties = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES};
    VkPhysicalDeviceProperties2 properties2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    properties2.pNext = &DepthStencilResolveProperties;
    vkGetPhysicalDeviceProperties2(PhysicalDevice, &properties2);
    float priority = 1;
    VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue.queueFamilyIndex = QueueFamily; queue.queueCount = 1; queue.pQueuePriorities = &priority;
    VkPhysicalDeviceFeatures enabled{};
    enabled.independentBlend = true;
    enabled.wideLines = Features.wideLines;
    enabled.multiDrawIndirect = Features.multiDrawIndirect;
    enabled.drawIndirectFirstInstance = Features.drawIndirectFirstInstance;
    const char* extension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo create{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    create.queueCreateInfoCount = 1; create.pQueueCreateInfos = &queue;
    create.enabledExtensionCount = 1; create.ppEnabledExtensionNames = &extension;
    create.pEnabledFeatures = &enabled;
    VkDevice device = VK_NULL_HANDLE;
    VulkanCheckSupport(vkCreateDevice(PhysicalDevice, &create, nullptr, &device), "Create device");
    Device = device;
    vkGetDeviceQueue(Device, QueueFamily, 0, &Queue);
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT; pool.queueFamilyIndex = QueueFamily;
    VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; allocate.commandBufferCount = 1;
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    for (auto& slot : m_Slots) {
        VulkanCheck(vkCreateCommandPool(Device, &pool, nullptr, &slot.CommandPool), "Create command pool");
        allocate.commandPool = slot.CommandPool;
        VulkanCheck(vkAllocateCommandBuffers(Device, &allocate, &slot.CommandBuffer), "Allocate command buffer");
        VulkanCheck(vkCreateFence(Device, &fence, nullptr, &slot.Fence), "Create submission fence");
        slot.DescriptorPools.push_back(CreateDescriptorPool());
        if (SupportsProfiling()) {
            VkQueryPoolCreateInfo query{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            query.queryType = VK_QUERY_TYPE_TIMESTAMP; query.queryCount = SubmissionSlot::QueryPoolCapacity;
            VulkanCheck(vkCreateQueryPool(Device, &query, nullptr, &slot.QueryPool), "Create timestamps");
        }
    }
    ImGuiPool = CreateDescriptorPool(VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT);
    CreatePipelineCache();
    TC_Core_Info("Vulkan device: {0}", Properties.deviceName);
}
VulkanDevice::~VulkanDevice() {
    if (Device) WaitDeviceIdle();
    // No submission may outlive its command buffer, descriptors or attachments.
    // In particular SampledAttachments owns images whose destructors use Device.
    for (auto& slot : m_Slots) {
        if (slot.CommandPool) vkDestroyCommandPool(Device,slot.CommandPool,nullptr);
        slot.CommandPool = VK_NULL_HANDLE;
        for (auto pool : slot.DescriptorPools) vkDestroyDescriptorPool(Device,pool,nullptr);
        slot.DescriptorPools.clear();
        slot.DescriptorCache.clear();
        slot.Retained.clear();
        slot.UploadPages.clear();
    }
    SampledAttachments = {};
    RunDeferredReleases(true);
    SavePipelineCache();
    if (PipelineCache) vkDestroyPipelineCache(Device, PipelineCache, nullptr);
    for (auto& slot : m_Slots) {
        if (slot.QueryPool) vkDestroyQueryPool(Device, slot.QueryPool, nullptr);
        if (slot.Fence) vkDestroyFence(Device, slot.Fence, nullptr);
    }
    if (ImGuiPool) vkDestroyDescriptorPool(Device, ImGuiPool, nullptr);
    if (Device) vkDestroyDevice(Device, nullptr);
    if (m_DebugMessenger) {
        auto destroyDebug = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(Instance, "vkDestroyDebugUtilsMessengerEXT"));
        destroyDebug(Instance, m_DebugMessenger, nullptr);
    }
    if (Instance) vkDestroyInstance(Instance, nullptr);
}
VkCommandBuffer VulkanDevice::Commands() {
    auto& slot = AcquireSlot();
    if (!slot.Recording) {
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VulkanCheck(vkBeginCommandBuffer(slot.CommandBuffer, &begin), "Begin commands");
        slot.Recording = true;
        StartProfileSegment(slot);
    }
    return slot.CommandBuffer;
}
VulkanDevice::SubmissionSlot& VulkanDevice::AcquireSlot() {
    auto& slot = m_Slots[m_CurrentSlot];
    if (slot.InFlight) CompleteSlot(slot, true);
    return slot;
}
bool VulkanDevice::CompleteSlot(SubmissionSlot& slot, bool wait) {
    if (!slot.InFlight) return true;
    const auto status = vkGetFenceStatus(Device, slot.Fence);
    if (status == VK_NOT_READY) {
        if (!wait) return false;
        ++m_Stats.SlotWaitCount;
        const auto waitStart = std::chrono::steady_clock::now();
        VulkanCheck(vkWaitForFences(Device, 1, &slot.Fence, true, 10000000000ULL), "Wait for submission slot");
        m_Stats.SlotWaitMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - waitStart).count();
    } else VulkanCheck(status, "Query submission fence");
    if (slot.ProfileFrame) {
        const uint32_t queryCount = (std::min)(slot.NextPassQuery, SubmissionSlot::QueryPoolCapacity);
        std::array<uint64_t, SubmissionSlot::QueryPoolCapacity> timestamps{};
        // Fence completion makes both timestamp results available; never wait on
        // query retrieval while the CPU could be preparing another submission.
        VulkanCheck(vkGetQueryPoolResults(Device, slot.QueryPool, 0, queryCount, queryCount * sizeof(uint64_t), timestamps.data(),
            sizeof(uint64_t), VK_QUERY_RESULT_64_BIT), "Read timestamps");
        const uint64_t mask = m_TimestampBits == 64 ? UINT64_MAX : ((uint64_t(1) << m_TimestampBits) - 1);
        const double scale = double(Properties.limits.timestampPeriod) / 1000000.0;
        auto& result = m_ProfileResults.at(slot.ProfileFrame);
        result.Milliseconds += double((timestamps[1] - timestamps[0]) & mask) * scale;
        for (const auto& span : slot.PassSpans) {
            if (!span.Ended || !span.Name || span.EndQuery >= queryCount) continue;
            const double ms = double((timestamps[span.EndQuery] - timestamps[span.StartQuery]) & mask) * scale;
            bool merged = false;
            for (auto& existing : result.Passes) {
                if (existing.first == span.Name) { existing.second += ms; merged = true; break; }
            }
            if (!merged) result.Passes.emplace_back(span.Name, ms);
        }
        --result.PendingSegments;
    }
    VulkanCheck(vkResetFences(Device, 1, &slot.Fence), "Reset submission fence");
    VulkanCheck(vkResetCommandPool(Device, slot.CommandPool, 0), "Reset command pool");
    for (auto descriptors : slot.DescriptorPools)
        VulkanCheck(vkResetDescriptorPool(Device, descriptors, 0), "Reset draw descriptors");
    while (slot.DescriptorPools.size() > 2) {
        vkDestroyDescriptorPool(Device, slot.DescriptorPools.back(), nullptr);
        slot.DescriptorPools.pop_back();
    }
    slot.DescriptorPoolIndex = 0;
    slot.InFlight = false;
    m_CompletedSerial = (std::max)(m_CompletedSerial, slot.Serial);
    slot.ProfileFrame = 0; slot.ProfileEnded = false; slot.DescriptorSets = 0;
    slot.NextPassQuery = 2; slot.PassSpans.clear();
    slot.UploadUsed = 0;
    // Keep a bounded warm cache. One-off texture uploads must not pin their
    // oversized staging buffers, while full Renderer2D batches reuse geometry
    // pages larger than the standard page. Prefer large reusable allocations.
    std::stable_sort(slot.UploadPages.begin(), slot.UploadPages.end(), [](const auto& a, const auto& b) {
        return a.Allocation->Size > b.Allocation->Size;
    });
    VkDeviceSize cachedBytes = 0;
    std::erase_if(slot.UploadPages, [&](const auto& page) {
        if (!page.Cacheable || page.Allocation->Size > SubmissionUploadBudget - cachedBytes) return true;
        cachedBytes += page.Allocation->Size;
        return false;
    });
    for (auto& page : slot.UploadPages) page.Used = 0;
    slot.Retained.clear();
    slot.RetainedSet.clear();
    slot.UniformSlices = {};
    slot.DescriptorCache.clear();
    PublishProfiles();
    return true;
}
void VulkanDevice::CollectCompleted() {
    for (auto& slot : m_Slots) CompleteSlot(slot, false);
    PublishProfiles();
    RunDeferredReleases(false);
}
namespace {
std::optional<std::filesystem::path> PipelineCachePath() {
    if (const char* disabled = std::getenv("TC_VULKAN_PIPELINE_CACHE"); disabled && std::string_view(disabled) == "0")
        return std::nullopt;
    const auto root = ApplicationPaths::GetProductDataRoot(ApplicationPaths::IdentifyCurrentExecutable());
    if (!root) return std::nullopt;
    return *root / "ShaderCache" / "vulkan-pipelines.bin";
}
}
void VulkanDevice::CreatePipelineCache() {
    std::vector<char> initial;
    if (const auto path = PipelineCachePath()) {
        std::ifstream input(*path, std::ios::binary);
        if (input) initial.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
        // Header version one: size, version, vendor, device, then the cache UUID.
        constexpr size_t headerSize = 16 + VK_UUID_SIZE;
        uint32_t header[4]{};
        if (initial.size() >= headerSize) std::memcpy(header, initial.data(), sizeof(header));
        if (initial.size() < headerSize || header[0] < headerSize
            || header[1] != VK_PIPELINE_CACHE_HEADER_VERSION_ONE
            || header[2] != Properties.vendorID || header[3] != Properties.deviceID
            || std::memcmp(initial.data() + 16, Properties.pipelineCacheUUID, VK_UUID_SIZE) != 0)
            initial.clear();
    }
    VkPipelineCacheCreateInfo create{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    create.initialDataSize = initial.size();
    create.pInitialData = initial.empty() ? nullptr : initial.data();
    if (vkCreatePipelineCache(Device, &create, nullptr, &PipelineCache) != VK_SUCCESS) {
        create.initialDataSize = 0; create.pInitialData = nullptr;
        if (vkCreatePipelineCache(Device, &create, nullptr, &PipelineCache) != VK_SUCCESS)
            PipelineCache = VK_NULL_HANDLE;
    }
}
void VulkanDevice::SavePipelineCache() noexcept {
    try {
        const auto path = PipelineCachePath();
        if (!PipelineCache || !path) return;
        size_t size = 0;
        if (vkGetPipelineCacheData(Device, PipelineCache, &size, nullptr) != VK_SUCCESS || !size) return;
        std::string data(size, '\0');
        if (vkGetPipelineCacheData(Device, PipelineCache, &size, data.data()) != VK_SUCCESS) return;
        data.resize(size);
        std::error_code error;
        std::filesystem::create_directories(path->parent_path(), error);
        std::string message;
        if (error || !FileSystem::WriteFileAtomically(*path, data, message))
            TC_Core_Warn("Could not save the Vulkan pipeline cache: {0}", error ? error.message() : message);
    } catch (...) {}
}
void VulkanDevice::DeferRelease(std::function<void()> release) {
    if (!release) return;
    std::scoped_lock lock(m_DeferredReleaseMutex);
    m_DeferredReleases.push_back({CurrentSubmissionSerial() + 1, std::move(release)});
    ++m_Stats.DeferredReleases;
}
size_t VulkanDevice::PendingDeferredReleases() const {
    std::scoped_lock lock(m_DeferredReleaseMutex);
    return m_DeferredReleases.size();
}
void VulkanDevice::RunDeferredReleases(bool all) {
    std::vector<DeferredReleaseEntry> ready;
    {
        std::scoped_lock lock(m_DeferredReleaseMutex);
        auto split = std::stable_partition(m_DeferredReleases.begin(), m_DeferredReleases.end(),
            [&](const DeferredReleaseEntry& entry) { return !all && entry.Serial > m_CompletedSerial; });
        ready.assign(std::make_move_iterator(split), std::make_move_iterator(m_DeferredReleases.end()));
        m_DeferredReleases.erase(split, m_DeferredReleases.end());
    }
    // Releases run outside the lock; one may defer further work.
    for (auto& entry : ready) entry.Release();
    m_Stats.DeferredReleasesCompleted += ready.size();
}
void VulkanDevice::PrepareDraw() {
    auto& slot = AcquireSlot();
    // Roll over only before a draw: all slices and descriptor sets assembled by
    // that draw must belong to the same slot until its commands are submitted.
    if (slot.Retained.size() > 512 || slot.DescriptorSets >= 1024 || slot.UploadUsed >= SubmissionUploadBudget)
        Submit();
}
void VulkanDevice::GroupDraws(bool enabled) {
    EndGraphicsPass();
    m_GroupDraws = enabled;
}
void VulkanDevice::BeginGraphicsPass(VulkanFramebuffer& target) {
    if (m_ActivePass == &target) return;
    target.BeginPass(); // The attachment barrier ends any preceding graphics pass.
    m_ActivePass = &target;
    ++m_Stats.RenderPassesBegun;
}
void VulkanDevice::EndGraphicsPass() {
    if (!m_ActivePass) return;
    vkCmdEndRenderPass(Commands());
    m_ActivePass = nullptr;
}
void VulkanDevice::FinishDraw() {
    if (!m_GroupDraws) EndGraphicsPass();
}
void VulkanDevice::Barrier() {
    ++m_Stats.BroadBarriers;
    EndGraphicsPass();
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(Commands(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        0, 1, &barrier, 0, nullptr, 0, nullptr);
}
void VulkanDevice::ScopedBarrier(VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage,
    VkAccessFlags srcAccess, VkAccessFlags dstAccess) {
    ++m_Stats.ScopedBarriers;
    EndGraphicsPass();
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = srcAccess;
    barrier.dstAccessMask = dstAccess;
    vkCmdPipelineBarrier(Commands(), srcStage, dstStage,
        0, 1, &barrier, 0, nullptr, 0, nullptr);
}
VulkanBufferSlice VulkanDevice::UploadUniform(uint32_t bindingSlot, VkDeviceSize size, const void* data, uint64_t revision) {
    Commands();
    auto& slot = m_Slots[m_CurrentSlot];
    if (bindingSlot < slot.UniformSlices.size() && revision != 0) {
        const auto& cached = slot.UniformSlices[bindingSlot];
        if (cached.Revision == revision && cached.Size == size && cached.Slice.Buffer != VK_NULL_HANDLE) {
            ++m_Stats.UniformUploadHits;
            return cached.Slice;
        }
    }
    VulkanBufferSlice slice = Upload(size, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, data);
    if (bindingSlot < slot.UniformSlices.size() && revision != 0)
        slot.UniformSlices[bindingSlot] = { revision, size, slice };
    return slice;
}
VkDescriptorSet VulkanDevice::FindCachedDescriptor(const VulkanDescriptorCacheKey& key) {
    Commands();
    auto& cache = m_Slots[m_CurrentSlot].DescriptorCache;
    if (auto it = cache.find(key); it != cache.end()) {
        ++m_Stats.DescriptorCacheHits;
        return it->second;
    }
    return VK_NULL_HANDLE;
}
void VulkanDevice::CacheDescriptor(const VulkanDescriptorCacheKey& key, VkDescriptorSet set) {
    auto& cache = m_Slots[m_CurrentSlot].DescriptorCache;
    if (cache.size() < 2048)
        cache.emplace(key, set);
}
uint64_t VulkanDevice::Submit(VkSemaphore signal, VkSemaphore wait, VkPipelineStageFlags waitStage) {
    if (signal || wait) Commands();
    auto& slot = m_Slots[m_CurrentSlot];
    if (!slot.Recording) return 0;
    EndGraphicsPass();
    EndProfileSegment(slot);
    VulkanCheck(vkEndCommandBuffer(slot.CommandBuffer), "End commands");
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1; submit.pCommandBuffers = &slot.CommandBuffer;
    if (signal) { submit.signalSemaphoreCount = 1; submit.pSignalSemaphores = &signal; }
    if (wait) {
        submit.waitSemaphoreCount = 1; submit.pWaitSemaphores = &wait; submit.pWaitDstStageMask = &waitStage;
    }
    // EndCommandBuffer already made this buffer executable. Never try to
    // end or resubmit it during unwinding after a failed queue submission.
    slot.Recording = false;
    VulkanCheck(vkQueueSubmit(Queue, 1, &submit, slot.Fence), "Submit commands");
    slot.InFlight = true; slot.Serial = ++m_NextSerial;
    ++m_Stats.SubmissionCount;
    const auto inFlight = static_cast<uint64_t>(std::count_if(m_Slots.begin(), m_Slots.end(), [](const auto& s) { return s.InFlight; }));
    m_Stats.PeakInFlight = (std::max)(m_Stats.PeakInFlight, inFlight);
    m_CurrentSlot = (m_CurrentSlot + 1) % FramesInFlight;
    // Acquiring the next slot is deliberately deferred until recording resumes.
    return slot.Serial;
}
void VulkanDevice::WaitForSubmission(uint64_t serial) {
    if (!serial || serial <= m_CompletedSerial) return;
    for (auto& slot : m_Slots) {
        if (slot.InFlight && slot.Serial == serial) {
            CompleteSlot(slot, true);
            CollectCompleted();
            return;
        }
    }
    throw std::invalid_argument("Unknown Vulkan submission serial");
}
void VulkanDevice::SubmitAndWait(VkSemaphore signal) {
    Submit(signal);
    ++m_Stats.ExplicitWaitCount;
    // ImGui platform windows submit directly to this queue. A queue drain also
    // covers them when there is no engine command buffer currently recording.
    const auto start = std::chrono::steady_clock::now();
    const auto result = vkQueueWaitIdle(Queue);
    m_Stats.QueueWaitMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    VulkanCheck(result, "Wait for graphics queue");
    CollectCompleted();
}
VkResult VulkanDevice::WaitDeviceIdle() noexcept {
    ++m_Stats.DeviceWaitCount;
    const auto start = std::chrono::steady_clock::now();
    const auto result = vkDeviceWaitIdle(Device);
    m_Stats.DeviceWaitMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return result;
}
void VulkanDevice::Keep(std::shared_ptr<void> object) {
    if (!object) return;
    Commands();
    auto& slot = m_Slots[m_CurrentSlot];
    if (slot.RetainedSet.insert(object.get()).second)
        slot.Retained.push_back(std::move(object));
}
void VulkanDevice::DrainForDestruction() noexcept {
    if (m_Draining) return;
    m_Draining = true;
    try { SubmitAndWait(); }
    catch (const std::exception& e) { std::fprintf(stderr, "Vulkan cleanup: %s\n", e.what()); }
    if (Device) WaitDeviceIdle();
    RunDeferredReleases(true);
    m_Draining = false;
}
VulkanBufferSlice VulkanDevice::Upload(VkDeviceSize size, VkBufferUsageFlags usage, const void* data, VkDeviceSize alignment) {
    if (!size || !data) throw std::invalid_argument("Empty Vulkan upload");
    if (size > (std::numeric_limits<size_t>::max)() || size > VkDeviceSize((std::numeric_limits<int64_t>::max)()))
        throw std::length_error("Vulkan upload is too large");
    if (!usage || (usage & ~UploadUsage)) throw std::invalid_argument("Unsupported Vulkan upload usage");
    if ((usage & VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) && size > Properties.limits.maxUniformBufferRange)
        throw std::length_error("Vulkan upload exceeds the uniform buffer range");
    if (!alignment || (alignment & (alignment - 1))) throw std::invalid_argument("Upload alignment must be a power of two");
    alignment = (std::max)(alignment, VkDeviceSize(4));
    if (usage & VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)
        alignment = (std::max)(alignment, Properties.limits.minUniformBufferOffsetAlignment);
    if (usage & VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)
        alignment = (std::max)(alignment, Properties.limits.minStorageBufferOffsetAlignment);
    Commands();
    auto& slot = m_Slots[m_CurrentSlot];
    if (size > (std::numeric_limits<VkDeviceSize>::max)() - slot.UploadUsed)
        throw std::length_error("Vulkan submission upload size overflow");
    const bool standardPage = size <= UploadPageSize;
    const bool geometry = (usage & (VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)) != 0;
    const bool cacheable = standardPage || (geometry && size <= SubmissionUploadBudget);
    UploadPage* selected = nullptr;
    VkDeviceSize selectedOffset = 0;
    for (auto& page : slot.UploadPages) {
        // Small allocations must not consume the beginning of a cached large
        // geometry page before the frame's full batch arrives. Temporary large
        // texture staging also stays separate from the warm geometry cache.
        if ((page.Allocation->Size <= UploadPageSize) != standardPage || page.Cacheable != cacheable) continue;
        const auto remainder = page.Used % alignment;
        const auto padding = remainder ? alignment - remainder : 0;
        if (padding <= page.Allocation->Size - page.Used && size <= page.Allocation->Size - page.Used - padding) {
            if (!selected || page.Allocation->Size - page.Used < selected->Allocation->Size - selected->Used) {
                selected = &page;
                selectedOffset = page.Used + padding;
            }
        }
    }
    if (selected) {
        auto* destination = static_cast<uint8_t*>(selected->Allocation->Mapped) + selectedOffset;
        std::memcpy(destination, data, static_cast<size_t>(size));
        selected->Used = selectedOffset + size;
        slot.UploadUsed += size; m_Stats.UploadBytes += size;
        return {selected->Allocation->Buffer, selectedOffset, size, destination};
    }
    const auto capacity = (std::max)(UploadPageSize, size);
    slot.UploadPages.push_back({Buffer(capacity, UploadUsage), 0, cacheable});
    ++m_Stats.UploadPageAllocations;
    auto& page = slot.UploadPages.back();
    std::memcpy(page.Allocation->Mapped, data, static_cast<size_t>(size));
    page.Used = size; slot.UploadUsed += size; m_Stats.UploadBytes += size;
    return {page.Allocation->Buffer, 0, size, page.Allocation->Mapped};
}
uint32_t VulkanDevice::MemoryType(uint32_t bits, VkMemoryPropertyFlags flags) const {
    VkPhysicalDeviceMemoryProperties memory{};
    vkGetPhysicalDeviceMemoryProperties(PhysicalDevice, &memory);
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & flags) == flags) return i;
    throw std::runtime_error("No compatible Vulkan memory type");
}
std::shared_ptr<VulkanBufferAllocation> VulkanDevice::Buffer(VkDeviceSize size, VkBufferUsageFlags usage, const void* data) {
    if (!size) throw std::invalid_argument("Zero-sized GPU buffer");
    auto buffer = std::make_shared<VulkanBufferAllocation>(); buffer->Device = Device;
    VkBufferCreateInfo create{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    create.size = size; create.usage = usage; create.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VulkanCheck(vkCreateBuffer(Device, &create, nullptr, &buffer->Buffer), "Create buffer");
    VkMemoryRequirements requirements{}; vkGetBufferMemoryRequirements(Device, buffer->Buffer, &requirements);
    VkMemoryAllocateInfo memory{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    memory.allocationSize = requirements.size;
    memory.memoryTypeIndex = MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VulkanCheck(vkAllocateMemory(Device, &memory, nullptr, &buffer->Memory), "Allocate buffer memory");
    ++m_Stats.BufferAllocations;
    VulkanCheck(vkBindBufferMemory(Device, buffer->Buffer, buffer->Memory, 0), "Bind buffer memory");
    VulkanCheck(vkMapMemory(Device, buffer->Memory, 0, size, 0, &buffer->Mapped), "Map buffer");
    if (data) std::memcpy(buffer->Mapped, data, static_cast<size_t>(size));
    buffer->Size = size;
    ProfileResourceTracker::Get().Buffer(1, static_cast<int64_t>(size));
    return buffer;
}
std::shared_ptr<VulkanBufferAllocation> VulkanDevice::DeviceBuffer(VkDeviceSize size, VkBufferUsageFlags usage, const void* data) {
    EndGraphicsPass(); // transfer commands are invalid inside a render pass
    if (!size) throw std::invalid_argument("Zero-sized GPU buffer");
    auto buffer = std::make_shared<VulkanBufferAllocation>(); buffer->Device = Device;
    VkBufferCreateInfo create{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    create.size = size; create.usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT; create.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VulkanCheck(vkCreateBuffer(Device, &create, nullptr, &buffer->Buffer), "Create device buffer");
    VkMemoryRequirements requirements{}; vkGetBufferMemoryRequirements(Device, buffer->Buffer, &requirements);
    VkMemoryAllocateInfo memory{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    memory.allocationSize = requirements.size;
    memory.memoryTypeIndex = MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VulkanCheck(vkAllocateMemory(Device, &memory, nullptr, &buffer->Memory), "Allocate device buffer memory");
    VulkanCheck(vkBindBufferMemory(Device, buffer->Buffer, buffer->Memory, 0), "Bind device buffer memory");
    buffer->Size = size;
    ProfileResourceTracker::Get().Buffer(1, static_cast<int64_t>(size));
    AssetManager::Get().RecordStaticGpuBufferCreate();
    if (data) {
        auto stage = Buffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, data);
        EndGraphicsPass();
        VkBufferCopy copy{0, 0, size};
        vkCmdCopyBuffer(Commands(), stage->Buffer, buffer->Buffer, 1, &copy);
        VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = buffer->Buffer; barrier.size = size;
        vkCmdPipelineBarrier(Commands(), VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 0, nullptr, 1, &barrier, 0, nullptr);
        Keep(stage);
        Keep(buffer);
    }
    return buffer;
}
std::shared_ptr<VulkanImageAllocation> VulkanDevice::Image(uint32_t width, uint32_t height, VkFormat format,
    VkImageUsageFlags usage, VkImageAspectFlags aspect, uint32_t mips, const TextureSampling& sampling,
    VkSampleCountFlagBits samples, uint32_t arrayLayers, bool arrayView) {
    EndGraphicsPass(); // transfer commands are invalid inside a render pass
    if (!width || !height || !arrayLayers || width > Properties.limits.maxImageDimension2D
        || height > Properties.limits.maxImageDimension2D || arrayLayers > Properties.limits.maxImageArrayLayers)
        throw std::invalid_argument("Invalid Vulkan image dimensions");
    if (samples != VK_SAMPLE_COUNT_1_BIT && mips != 1)
        throw std::invalid_argument("Multisampled Vulkan images cannot have mip chains");
    auto image = std::make_shared<VulkanImageAllocation>();
    image->Device = Device; image->Width = width; image->Height = height; image->Format = format; image->Aspect = aspect; image->Mips = mips; image->Layers = arrayLayers;
    VkImageCreateInfo create{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    create.imageType = VK_IMAGE_TYPE_2D; create.format = format; create.extent = {width, height, 1};
    create.mipLevels = mips; create.arrayLayers = arrayLayers; create.samples = samples;
    create.tiling = VK_IMAGE_TILING_OPTIMAL; create.usage = usage; create.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VulkanCheck(vkCreateImage(Device, &create, nullptr, &image->Image), "Create image");
    VkMemoryRequirements requirements{}; vkGetImageMemoryRequirements(Device, image->Image, &requirements);
    VkMemoryAllocateInfo memory{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    memory.allocationSize = requirements.size; memory.memoryTypeIndex = MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VulkanCheck(vkAllocateMemory(Device, &memory, nullptr, &image->Memory), "Allocate image memory");
    image->AllocationBytes = requirements.size;
    VulkanCheck(vkBindImageMemory(Device, image->Image, image->Memory, 0), "Bind image memory");
    const bool isArrayView = arrayView || arrayLayers > 1;
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = image->Image; view.viewType = isArrayView ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D; view.format = format;
    view.subresourceRange = {aspect, 0, mips, 0, arrayLayers};
    VulkanCheck(vkCreateImageView(Device, &view, nullptr, &image->View), "Create image view");
    if (usage & VK_IMAGE_USAGE_SAMPLED_BIT) {
        if ((aspect&VK_IMAGE_ASPECT_DEPTH_BIT) && (aspect&VK_IMAGE_ASPECT_STENCIL_BIT)) {
            view.subresourceRange.aspectMask=VK_IMAGE_ASPECT_DEPTH_BIT;
            VulkanCheck(vkCreateImageView(Device,&view,nullptr,&image->SampleView),"Create sampled depth view");
        }
        VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        VkFormatProperties formatProperties{};
        vkGetPhysicalDeviceFormatProperties(PhysicalDevice, format, &formatProperties);
        const bool nearest = sampling.Filter == TextureFilterMode::Nearest
            || !(formatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT);
        sampler.magFilter = sampler.minFilter = format == VK_FORMAT_R32_SINT || nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        sampler.mipmapMode = nearest ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sampler.addressModeU = sampling.WrapU == TextureWrapMode::Clamp ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sampler.addressModeV = sampling.WrapV == TextureWrapMode::Clamp ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sampler.maxLod = float(mips - 1);
        VulkanCheck(vkCreateSampler(Device, &sampler, nullptr, &image->Sampler), "Create sampler");
    }
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image->Image; barrier.subresourceRange = {aspect, 0, mips, 0, arrayLayers};
    barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(Commands(), VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        0, 0, nullptr, 0, nullptr, 1, &barrier);
    Keep(image);
    return image;
}
VkDescriptorPool VulkanDevice::CreateDescriptorPool(VkDescriptorPoolCreateFlags flags) {
    constexpr VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4096},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 32768},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4096}
    };
    VkDescriptorPoolCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    create.flags = flags;
    create.maxSets = 4096;
    create.poolSizeCount = static_cast<uint32_t>(std::size(sizes));
    create.pPoolSizes = sizes;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VulkanCheck(vkCreateDescriptorPool(Device, &create, nullptr, &pool), "Create descriptor pool");
    return pool;
}
VkDescriptorSet VulkanDevice::AllocateDescriptor(VkDescriptorSetLayout layout) {
    Commands();
    auto& slot = m_Slots[m_CurrentSlot];
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorSetCount = 1; allocate.pSetLayouts = &layout;
    VkDescriptorSet set{};
    while (slot.DescriptorPoolIndex < slot.DescriptorPools.size()) {
        allocate.descriptorPool = slot.DescriptorPools[slot.DescriptorPoolIndex];
        const auto result = vkAllocateDescriptorSets(Device, &allocate, &set);
        if (result == VK_SUCCESS) { ++slot.DescriptorSets; return set; }
        if (result != VK_ERROR_OUT_OF_POOL_MEMORY && result != VK_ERROR_FRAGMENTED_POOL)
            VulkanCheck(result, "Allocate draw descriptor");
        ++slot.DescriptorPoolIndex;
    }
    // Descriptor-heavy shaders may exhaust one descriptor type before maxSets.
    // Grow the current slot without submitting slices from an unfinished draw.
    slot.DescriptorPools.push_back(CreateDescriptorPool());
    allocate.descriptorPool = slot.DescriptorPools.back();
    VulkanCheck(vkAllocateDescriptorSets(Device, &allocate, &set), "Allocate draw descriptor in new pool");
    ++slot.DescriptorSets;
    return set;
}
VkFormat VulkanDevice::DepthFormat() const {
    for (auto format : {VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT}) {
        VkFormatProperties properties{}; vkGetPhysicalDeviceFormatProperties(PhysicalDevice, format, &properties);
        if (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) return format;
    }
    throw std::runtime_error("No supported depth/stencil format");
}
void VulkanDevice::StartProfileSegment(SubmissionSlot& slot) {
    if (!m_ProfileFrame || slot.ProfileFrame) return;
    slot.ProfileFrame = m_ProfileFrame;
    slot.NextPassQuery = 2;
    slot.PassSpans.clear();
    ++m_ProfileResults.at(m_ProfileFrame).PendingSegments;
    vkCmdResetQueryPool(slot.CommandBuffer, slot.QueryPool, 0, SubmissionSlot::QueryPoolCapacity);
    vkCmdWriteTimestamp(slot.CommandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, slot.QueryPool, 0);
}
void VulkanDevice::EndProfileSegment(SubmissionSlot& slot) {
    if (!slot.ProfileFrame || slot.ProfileEnded) return;
    for (auto it = slot.PassSpans.rbegin(); it != slot.PassSpans.rend(); ++it) {
        if (!it->Ended) {
            vkCmdWriteTimestamp(slot.CommandBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, slot.QueryPool, it->EndQuery);
            it->Ended = true;
        }
    }
    vkCmdWriteTimestamp(slot.CommandBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, slot.QueryPool, 1);
    slot.ProfileEnded = true;
}
void VulkanDevice::BeginGpuPass(const char* name) {
    if (!m_ProfileFrame || !SupportsProfiling() || !name) return;
    auto cb = Commands();
    auto& slot = m_Slots[m_CurrentSlot];
    if (!slot.ProfileFrame || slot.ProfileEnded || slot.NextPassQuery + 2 > SubmissionSlot::QueryPoolCapacity) return;
    EndGraphicsPass();
    const uint32_t q0 = slot.NextPassQuery;
    slot.NextPassQuery += 2;
    vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, slot.QueryPool, q0);
    slot.PassSpans.push_back({name, q0, q0 + 1, false});
}
void VulkanDevice::EndGpuPass() {
    if (!m_ProfileFrame || !SupportsProfiling()) return;
    auto& slot = m_Slots[m_CurrentSlot];
    if (!slot.Recording || !slot.ProfileFrame || slot.ProfileEnded) return;
    for (auto it = slot.PassSpans.rbegin(); it != slot.PassSpans.rend(); ++it) {
        if (!it->Ended) {
            EndGraphicsPass();
            vkCmdWriteTimestamp(slot.CommandBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, slot.QueryPool, it->EndQuery);
            it->Ended = true;
            return;
        }
    }
}
void VulkanDevice::PublishProfiles() {
    for (auto it = m_ProfileResults.begin(); it != m_ProfileResults.end();) {
        // FrameProfiler accepts results only after EndFrame has stored the frame.
        // A readback may finish the GPU while that CPU frame is still active.
        if (it->second.Ended && !it->second.PendingSegments && FrameProfiler::Get().ActiveFrame() != it->first) {
            FrameProfiler::Get().SetGpuTime(it->first, it->second.Milliseconds);
            for (const auto& [name, ms] : it->second.Passes)
                FrameProfiler::Get().RecordGpuPass(it->first, name, ms);
            it = m_ProfileResults.erase(it);
        } else ++it;
    }
}
void VulkanDevice::BeginProfile(uint64_t frame) {
    CollectCompleted();
    if (m_ProfileFrame) EndProfile();
    if (!frame || !SupportsProfiling()) return;
    // A slot has one query pair. Preserve an ended frame's queries when callers
    // start another profile before submitting its commands.
    if (m_Slots[m_CurrentSlot].ProfileFrame) Submit();
    m_ProfileFrame = frame;
    m_ProfileResults.try_emplace(frame);
    Commands();
    EndGraphicsPass(); // query commands are invalid inside a render pass
    StartProfileSegment(m_Slots[m_CurrentSlot]);
}
void VulkanDevice::EndProfile() {
    if (!m_ProfileFrame) return;
    Commands();
    EndProfileSegment(m_Slots[m_CurrentSlot]);
    m_ProfileResults.at(m_ProfileFrame).Ended = true;
    m_ProfileFrame = 0;
}
}
