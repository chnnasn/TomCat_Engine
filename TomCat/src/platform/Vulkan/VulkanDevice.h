#pragma once

#include <vulkan/vulkan.h>
#include "TomCat/Renderer/TextureSampling.h"
#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct GLFWwindow;
struct ImDrawData;

namespace TomCat {

class VulkanFramebuffer;
class VulkanShader;
class VulkanTexture2D;
class VulkanTexture2DArray;

void VulkanCheck(VkResult result, const char* operation);

// The native objects never cross the renderer/backend boundary. Command-local
// allocations are retained until the submission fence signals.
struct VulkanBufferAllocation {
    VkDevice Device = VK_NULL_HANDLE;
    VkBuffer Buffer = VK_NULL_HANDLE;
    VkDeviceMemory Memory = VK_NULL_HANDLE;
    void* Mapped = nullptr;
    VkDeviceSize Size = 0;
    ~VulkanBufferAllocation();
};

// A snapshot in the current submission's upload arena. The slot owns its memory;
// callers may use the slice until Submit(), without retaining an allocation.
struct VulkanBufferSlice {
    VkBuffer Buffer = VK_NULL_HANDLE;
    VkDeviceSize Offset = 0, Size = 0;
    void* Mapped = nullptr;
};

struct VulkanSubmissionStats {
    uint64_t SubmissionCount = 0, ExplicitWaitCount = 0, SlotWaitCount = 0;
    uint64_t DeviceWaitCount = 0, BroadBarriers = 0, ScopedBarriers = 0;
    double QueueWaitMs = 0, SlotWaitMs = 0, DeviceWaitMs = 0;
    uint64_t UploadPageAllocations = 0, UploadBytes = 0, PeakInFlight = 0;
    uint64_t PipelineHits = 0, PipelineCreates = 0;
    uint64_t UniformUploadHits = 0, DescriptorCacheHits = 0, DescriptorUpdates = 0;
    uint64_t AsyncPickRequests = 0, AsyncPickHits = 0, SyncPickWaits = 0;
    uint64_t DeferredReleases = 0, DeferredReleasesCompleted = 0;
    uint64_t BufferAllocations = 0, RenderPassesBegun = 0;
};

struct VulkanDescriptorCacheKey {
    VkDescriptorSetLayout Layout = VK_NULL_HANDLE;
    struct ResourceEntry {
        uint64_t HandleA = 0; // VkBuffer or VkImageView
        uint64_t HandleB = 0; // Offset or VkSampler
        uint32_t SizeOrSlot = 0;
        uint32_t BindingSlot = 0;
        bool operator==(const ResourceEntry&) const = default;
    };
    uint32_t Count = 0;
    std::array<ResourceEntry, 36> Entries{};
    bool operator==(const VulkanDescriptorCacheKey& o) const {
        if (Layout != o.Layout || Count != o.Count) return false;
        for (uint32_t i = 0; i < Count; ++i)
            if (!(Entries[i] == o.Entries[i])) return false;
        return true;
    }
};

struct VulkanDescriptorCacheKeyHash {
    size_t operator()(const VulkanDescriptorCacheKey& k) const noexcept {
        uint64_t h = 14695981039346656037ULL;
        auto mix = [&](uint64_t v) { h ^= v; h *= 1099511628211ULL; };
        mix(reinterpret_cast<uint64_t>(k.Layout));
        mix(k.Count);
        for (uint32_t i = 0; i < k.Count; ++i) {
            mix(k.Entries[i].HandleA);
            mix(k.Entries[i].HandleB);
            mix((uint64_t(k.Entries[i].BindingSlot) << 32) | k.Entries[i].SizeOrSlot);
        }
        return static_cast<size_t>(h);
    }
};

struct VulkanImageAllocation {
    VkDevice Device = VK_NULL_HANDLE;
    VkImage Image = VK_NULL_HANDLE;
    VkImageView View = VK_NULL_HANDLE, SampleView = VK_NULL_HANDLE;
    VkDeviceMemory Memory = VK_NULL_HANDLE;
    VkSampler Sampler = VK_NULL_HANDLE;
    VkDeviceSize AllocationBytes = 0;
    VkFormat Format = VK_FORMAT_UNDEFINED;
    VkImageAspectFlags Aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    uint32_t Width = 0, Height = 0, Mips = 1, Layers = 1;
    ~VulkanImageAllocation();
};

class VulkanDevice : public std::enable_shared_from_this<VulkanDevice> {
public:
    static constexpr uint32_t FramesInFlight = 3;
    static std::shared_ptr<VulkanDevice> Current();
    static std::shared_ptr<VulkanDevice> Create(GLFWwindow* window);
    ~VulkanDevice();
    VulkanDevice(const VulkanDevice&) = delete;
    VulkanDevice& operator=(const VulkanDevice&) = delete;

    VkInstance Instance = VK_NULL_HANDLE;
    VkPhysicalDevice PhysicalDevice = VK_NULL_HANDLE;
    VkDevice Device = VK_NULL_HANDLE;
    VkQueue Queue = VK_NULL_HANDLE;
    uint32_t QueueFamily = 0;
    VkPhysicalDeviceProperties Properties{};
    VkPhysicalDeviceFeatures Features{};
    VkPhysicalDeviceDepthStencilResolveProperties DepthStencilResolveProperties{};
    bool ComputeQueue = false;
    VkDescriptorPool ImGuiPool = VK_NULL_HANDLE;
    // Shared by every graphics and compute pipeline creation. Loaded from and
    // saved to the per-user product data directory; data recorded for another
    // device or driver is ignored.
    VkPipelineCache PipelineCache = VK_NULL_HANDLE;
    VulkanFramebuffer* Target = nullptr;
    VulkanFramebuffer* DefaultTarget = nullptr;
    const VulkanShader* Shader = nullptr;
    std::array<const VulkanTexture2D*, 32> Textures{};
    std::array<const VulkanTexture2DArray*, 32> TextureArrays{};
    std::array<std::shared_ptr<VulkanImageAllocation>, 32> SampledAttachments{};
    std::array<std::vector<uint8_t>, 16> Uniforms;
    std::array<uint64_t, 16> UniformRevisions{ 1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1 };
    bool DepthTest = true;
    bool DepthWrite = true, DepthLessEqual = false, Blending = true, Additive = false, CullFaces = false, FrontClockwise = true;
    unsigned OutputMask = ~0u;
    float LineWidth = 1.0f;
    std::array<float, 4> ClearColor{0, 0, 0, 1};
    VkViewport Viewport{0, 0, 1, 1, 0, 1};

    VkCommandBuffer Commands();
    void PrepareDraw();
    // Acquire after PrepareDraw, which can roll over to a new submission.
    uint32_t AcquireScratchSlot() { PrepareDraw(); AcquireSlot(); return m_CurrentSlot; }
    void GroupDraws(bool enabled);
    void BeginGraphicsPass(VulkanFramebuffer& target);
    void FinishDraw();
    void EndGraphicsPass();
    void Barrier();
    void ScopedBarrier(VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage,
        VkAccessFlags srcAccess, VkAccessFlags dstAccess);
    uint64_t Submit(VkSemaphore signal = VK_NULL_HANDLE, VkSemaphore wait = VK_NULL_HANDLE,
        VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    uint64_t CurrentSubmissionSerial() const { return m_NextSerial + 1; }
    bool PollSubmission(uint64_t serial) { CollectCompleted(); return serial <= m_CompletedSerial; }
    void WaitForReadback(uint64_t serial) { if (serial > m_NextSerial) Submit(); WaitForSubmission(serial); }
    void WaitForSubmission(uint64_t serial);
    void SubmitAndWait(VkSemaphore signal = VK_NULL_HANDLE);
    VkResult WaitDeviceIdle() noexcept;
    void DrainForDestruction() noexcept;
    void Keep(std::shared_ptr<void> object);
    // Runs `release` once the GPU has finished every submission that may still
    // use the resource: the batch being recorded, and the next one, which is
    // queued after any ImGui platform-window submissions of this frame. A fence
    // signal covers all earlier queue submissions, so no device wait is needed.
    void DeferRelease(std::function<void()> release);
    size_t PendingDeferredReleases() const;
    VulkanBufferSlice Upload(VkDeviceSize size, VkBufferUsageFlags usage, const void* data, VkDeviceSize alignment = 1);
    VulkanBufferSlice UploadUniform(uint32_t bindingSlot, VkDeviceSize size, const void* data, uint64_t revision);
    VkDescriptorSet FindCachedDescriptor(const VulkanDescriptorCacheKey& key);
    void CacheDescriptor(const VulkanDescriptorCacheKey& key, VkDescriptorSet set);
    void RecordPipelineHit() { ++m_Stats.PipelineHits; }
    void RecordPipelineCreate() { ++m_Stats.PipelineCreates; }
    void RecordDescriptorUpdate() { ++m_Stats.DescriptorUpdates; }
    void RecordAsyncPickRequest() { ++m_Stats.AsyncPickRequests; }
    void RecordAsyncPickHit() { ++m_Stats.AsyncPickHits; }
    void RecordSyncPickWait() { ++m_Stats.SyncPickWaits; }
    std::shared_ptr<VulkanBufferAllocation> Buffer(VkDeviceSize size, VkBufferUsageFlags usage, const void* data = nullptr);
    std::shared_ptr<VulkanBufferAllocation> DeviceBuffer(VkDeviceSize size, VkBufferUsageFlags usage, const void* data);
    std::shared_ptr<VulkanImageAllocation> Image(uint32_t width, uint32_t height, VkFormat format,
        VkImageUsageFlags usage, VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT, uint32_t mips = 1,
        const TextureSampling& sampling = {}, VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT,
        uint32_t arrayLayers = 1, bool arrayView = false);
    VkDescriptorSet AllocateDescriptor(VkDescriptorSetLayout layout);
    uint32_t MemoryType(uint32_t bits, VkMemoryPropertyFlags flags) const;
    VkFormat DepthFormat() const;
    void BeginProfile(uint64_t frame);
    void EndProfile();
    void BeginGpuPass(const char* name);
    void EndGpuPass();
    bool SupportsProfiling() const { return m_TimestampBits != 0; }
    const VulkanSubmissionStats& SubmissionStats() const { return m_Stats; }
    std::atomic<uint32_t> ValidationErrors{0};

private:
    VulkanDevice() = default;
    void Initialize(GLFWwindow* window);
    struct UploadPage {
        std::shared_ptr<VulkanBufferAllocation> Allocation;
        VkDeviceSize Used = 0;
        bool Cacheable = true;
    };
    struct SubmissionSlot {
        static constexpr uint32_t MaxGpuPasses = 24;
        static constexpr uint32_t QueryPoolCapacity = 2 + MaxGpuPasses * 2;
        struct GpuPassSpan {
            const char* Name = nullptr;
            uint32_t StartQuery = 0;
            uint32_t EndQuery = 0;
            bool Ended = false;
        };
        VkCommandPool CommandPool = VK_NULL_HANDLE;
        VkCommandBuffer CommandBuffer = VK_NULL_HANDLE;
        VkFence Fence = VK_NULL_HANDLE;
        std::vector<VkDescriptorPool> DescriptorPools;
        size_t DescriptorPoolIndex = 0;
        VkQueryPool QueryPool = VK_NULL_HANDLE;
        bool Recording = false, InFlight = false, ProfileEnded = false;
        uint64_t Serial = 0, ProfileFrame = 0;
        uint32_t DescriptorSets = 0;
        uint32_t NextPassQuery = 2;
        std::vector<GpuPassSpan> PassSpans;
        std::vector<std::shared_ptr<void>> Retained;
        std::unordered_set<const void*> RetainedSet;
        struct CachedUniformSlice {
            uint64_t Revision = 0;
            VkDeviceSize Size = 0;
            VulkanBufferSlice Slice{};
        };
        std::array<CachedUniformSlice, 16> UniformSlices{};
        std::unordered_map<VulkanDescriptorCacheKey, VkDescriptorSet, VulkanDescriptorCacheKeyHash> DescriptorCache;
        std::vector<UploadPage> UploadPages;
        VkDeviceSize UploadUsed = 0;
    };
    struct ProfileResult {
        double Milliseconds = 0;
        std::vector<std::pair<std::string, double>> Passes;
        uint32_t PendingSegments = 0;
        bool Ended = false;
    };
    SubmissionSlot& AcquireSlot();
    VkDescriptorPool CreateDescriptorPool(VkDescriptorPoolCreateFlags flags = 0);
    bool CompleteSlot(SubmissionSlot& slot, bool wait);
    void CollectCompleted();
    void StartProfileSegment(SubmissionSlot& slot);
    void EndProfileSegment(SubmissionSlot& slot);
    void PublishProfiles();
    std::array<SubmissionSlot, FramesInFlight> m_Slots;
    uint32_t m_CurrentSlot = 0;
    uint64_t m_NextSerial = 0, m_CompletedSerial = 0;
    VulkanSubmissionStats m_Stats;
    uint32_t m_TimestampBits = 0;
    uint64_t m_ProfileFrame = 0;
    std::unordered_map<uint64_t, ProfileResult> m_ProfileResults;
    struct DeferredReleaseEntry {
        uint64_t Serial = 0;
        std::function<void()> Release;
    };
    void RunDeferredReleases(bool all);
    void CreatePipelineCache();
    void SavePipelineCache() noexcept;
    mutable std::mutex m_DeferredReleaseMutex;
    std::vector<DeferredReleaseEntry> m_DeferredReleases;
    // Consecutive draws to one target share a render pass. The pass ends on a
    // target switch, barrier, transfer, readback or submission.
    bool m_Draining = false, m_GroupDraws = true;
    VulkanFramebuffer* m_ActivePass = nullptr;
    VkDebugUtilsMessengerEXT m_DebugMessenger = VK_NULL_HANDLE;
};

}
