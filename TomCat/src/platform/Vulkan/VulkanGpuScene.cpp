#include "tcpch.h"
#ifndef TC_PLATFORM_WEB
#include "TomCat/Renderer/GpuScene.h"
#include "TomCat/Renderer/LightGrid.h"
#include "VulkanShader.h"
#include <shaderc/shaderc.hpp>

namespace TomCat {
namespace {
struct Kernels {
    VkDevice Device;
    VkDescriptorSetLayout Descriptors{};
    VkPipelineLayout Layout{};
    VkPipeline Pyramid{}, Cull{};
    explicit Kernels(VkDevice device) : Device(device) {}
    ~Kernels() {
        vkDestroyPipeline(Device, Cull, nullptr);
        vkDestroyPipeline(Device, Pyramid, nullptr);
        vkDestroyPipelineLayout(Device, Layout, nullptr);
        vkDestroyDescriptorSetLayout(Device, Descriptors, nullptr);
    }
    VkPipeline Compile(const char *source) {
        shaderc::Compiler compiler;
        auto result = compiler.CompileGlslToSpv(source, shaderc_compute_shader, "TomCat.GpuScene");
        if (result.GetCompilationStatus() != shaderc_compilation_status_success)
            throw std::runtime_error(result.GetErrorMessage());
        std::vector<uint32_t> code(result.cbegin(), result.cend());
        VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        moduleInfo.codeSize = code.size() * 4;
        moduleInfo.pCode = code.data();
        VkShaderModule module{};
        VulkanCheck(vkCreateShaderModule(Device, &moduleInfo, nullptr, &module), "Create scene compute shader");
        VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pipeline.layout = Layout;
        pipeline.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        pipeline.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipeline.stage.pName = "main";
        pipeline.stage.module = module;
        VkPipeline handle{};
        const auto status = vkCreateComputePipelines(Device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &handle);
        vkDestroyShaderModule(Device, module, nullptr);
        VulkanCheck(status, "Create scene compute pipeline");
        return handle;
    }
    void Init(bool grid = false) {
        VkDescriptorSetLayoutBinding bindings[5]{};
        for (uint32_t i = 0; i < 5; ++i)
            bindings[i] = {i, i == 3 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                           VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        set.bindingCount = grid ? 1 : 5;
        set.pBindings = bindings;
        VulkanCheck(vkCreateDescriptorSetLayout(Device, &set, nullptr, &Descriptors),
                    "Create scene compute descriptors");
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount = 1;
        layout.pSetLayouts = &Descriptors;
        VulkanCheck(vkCreatePipelineLayout(Device, &layout, nullptr, &Layout), "Create scene compute layout");
        if (grid) {
            Cull = Compile(LightGridKernel);
            return;
        }
        Pyramid = Compile(GpuPyramidKernel());
        Cull = Compile(GpuCullKernel());
    }
};
using Allocation = std::shared_ptr<VulkanBufferAllocation>;
class VKGrid final : public LightGridCompute {
    std::shared_ptr<VulkanDevice> Device;
    std::shared_ptr<Kernels> Programs;
    std::array<Allocation,VulkanDevice::FramesInFlight> Outputs;
  public:
    explicit VKGrid(std::shared_ptr<VulkanDevice> device)
        : Device(std::move(device)), Programs(std::make_shared<Kernels>(Device->Device)) {
        Programs->Init(true);
    }
    bool Dispatch(Texture2D& texture, std::span<const glm::ivec4> bounds,
                  std::span<const glm::vec4> lights) override {
        if (!Valid(texture,bounds,lights)) return false;
        auto bytes = bounds.size_bytes() + size_t(texture.GetWidth()) * texture.GetHeight() * 16;
        const auto& limits = Device->Properties.limits;
        if (bytes > limits.maxStorageBufferRange || limits.maxComputeWorkGroupInvocations < 64 ||
            limits.maxComputeWorkGroupSize[0] < 64 || uint32_t(bounds[0].x) > limits.maxComputeWorkGroupCount[0] ||
            uint32_t(bounds[0].y) > limits.maxComputeWorkGroupCount[1]) return false;
        auto image = static_cast<VulkanTexture2D&>(texture).NativeImage();
        if (!image || image->Format != VK_FORMAT_R32G32B32A32_SFLOAT ||
            image->Width != texture.GetWidth() || image->Height != texture.GetHeight()) return false;
        auto& Output = Outputs.at(Device->AcquireScratchSlot());
        if (!Output || Output->Size < bytes || Output->Size > 2*bytes)
            Output = Device->Buffer(bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        const auto rect = Device->Upload(bounds.size_bytes(),VK_BUFFER_USAGE_TRANSFER_SRC_BIT,bounds.data(),16);
        const auto prefix = Device->Upload(lights.size_bytes(),VK_BUFFER_USAGE_TRANSFER_SRC_BIT,lights.data(),16);
        auto set = Device->AllocateDescriptor(Programs->Descriptors);
        VkDescriptorBufferInfo info{Output->Buffer,0,bytes};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo = &info;
        vkUpdateDescriptorSets(Device->Device,1,&write,0,nullptr);
        Device->Keep(Programs);
        Device->Keep(Output);
        Device->Keep(image);
        auto cb = Device->Commands();
        // A previous view may still be reading this buffer or sampling the image.
        Device->ScopedBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        VkBufferCopy a{rect.Offset,0,rect.Size}, b{prefix.Offset,rect.Size,prefix.Size};
        vkCmdCopyBuffer(cb,rect.Buffer,Output->Buffer,1,&a);
        vkCmdCopyBuffer(cb,prefix.Buffer,Output->Buffer,1,&b);
        Device->ScopedBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_COMPUTE,Programs->Layout,0,1,&set,0,nullptr);
        vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_COMPUTE,Programs->Cull);
        vkCmdDispatch(cb,bounds[0].x,bounds[0].y,1);
        Device->ScopedBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferImageCopy copy{};
        copy.bufferOffset = rect.Size;
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        copy.imageExtent = {texture.GetWidth(),texture.GetHeight(),1};
        vkCmdCopyBufferToImage(cb,Output->Buffer,image->Image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);
        Device->ScopedBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
        return true;
    }
};
class VKStream final : public GpuDrawStream {
    std::shared_ptr<VulkanDevice> Device;
    std::shared_ptr<Kernels> Programs;
    Allocation Vertices, Indices, Objects, Commands, Pyramid;
    Ref<VertexArray> Format;
    // Count buffers return here only after their readback observed the
    // submission as complete, so a reused buffer is never still in flight.
    std::shared_ptr<std::vector<Allocation>> StatsPool = std::make_shared<std::vector<Allocation>>();

  public:
    explicit VKStream(std::shared_ptr<VulkanDevice> device)
        : Device(std::move(device)), Programs(std::make_shared<Kernels>(Device->Device)) {
        Programs->Init();
        Pyramid = Device->Buffer(1365 * sizeof(float), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        Format = CreateRef<VulkanVertexArray>();
        auto mesh = CreateRef<VulkanVertexBuffer>(1);
        mesh->SetLayout(
            {{ShaderDataType::Float3, "position"}, {ShaderDataType::Float3, "normal"}, {ShaderDataType::Float2, "uv"}, {ShaderDataType::Float4, "tangent"}});
        Format->AddVertexBuffer(mesh);
        auto objects = CreateRef<VulkanVertexBuffer>(1);
        objects->SetLayout({{ShaderDataType::Mat4, "model", false, true},
                            {ShaderDataType::Float4, "color", false, true},
                            {ShaderDataType::Float4, "params", false, true},
                            {ShaderDataType::Float4, "emission", false, true},
                            {ShaderDataType::Int4, "entity", false, true},
                            {ShaderDataType::Float4, "center", false, true},
                            {ShaderDataType::Float4, "extent", false, true},
                            {ShaderDataType::Int4, "first", false, true},
                            {ShaderDataType::Int4, "count", false, true},
                            {ShaderDataType::Int4, "draw", false, true}});
        Format->AddVertexBuffer(objects);
    }
    bool Supports(size_t n, size_t v, size_t i) const override {
        auto &limits = Device->Properties.limits;
        return n <= limits.maxStorageBufferRange / sizeof(GpuObject) &&
               (n + 63) / 64 <= limits.maxComputeWorkGroupCount[0] && v <= INT32_MAX && i <= UINT32_MAX;
    }
    void Pack(std::span<const GpuGeometry> meshes, size_t nv, size_t ni) override {
        Vertices = Device->Buffer(nv * sizeof(Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        Indices = Device->Buffer(ni * 4, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        for (auto &entry : meshes) {
            const auto source = entry.Geometry.lock();
            auto &m = *source;
            auto data = static_cast<VulkanVertexBuffer *>(m.GetVertexArray()->GetVertexBuffers().front().get())->Data();
            std::memcpy(static_cast<uint8_t *>(Vertices->Mapped) + size_t(entry.BaseVertex) * sizeof(Vertex),
                        data.data(), data.size());
            for (unsigned l = 0; l < m.GetLodCount(); ++l) {
                auto indices = static_cast<VulkanIndexBuffer *>(m.GetLodBuffer(l).get())->Data();
                std::memcpy(static_cast<uint32_t *>(Indices->Mapped) + entry.First[l], indices.data(),
                            indices.size_bytes());
            }
        }
    }
    void Resize(size_t n) override {
        Objects = Device->Buffer(n * sizeof(GpuObject), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                            VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        Commands = Device->Buffer(n * sizeof(VkDrawIndexedIndirectCommand),
                                  VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    }
    void Update(size_t first, std::span<const GpuObject> data) override {
        if (data.empty()) return;
        // Staging comes from the submission's upload pages, which are recycled
        // once that submission completes, instead of a new allocation per update.
        const auto stage = Device->Upload(data.size_bytes(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, data.data(), 16);
        // Replacing object bytes must wait for previous culling/vertex reads.
        Device->ScopedBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT);
        VkBufferCopy copy{stage.Offset, first * sizeof(GpuObject), data.size_bytes()};
        vkCmdCopyBuffer(Device->Commands(), stage.Buffer, Objects->Buffer, 1, &copy);
        Device->Keep(Objects);
    }
    GpuCountReadback Dispatch(const GpuCullView &view) override {
        // Object uploads feed compute; indirect commands and the pyramid may
        // be reused after the preceding view's draw/cull has consumed them.
        Device->ScopedBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        const auto params = Device->Upload(sizeof(view), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &view);
        GpuCullCounts zero{};
        Allocation stats;
        if (!StatsPool->empty()) {
            stats = std::move(StatsPool->back());
            StatsPool->pop_back();
            std::memcpy(stats->Mapped, &zero, sizeof(zero));
        } else
            stats = Device->Buffer(sizeof(zero), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &zero);
        auto set = Device->AllocateDescriptor(Programs->Descriptors);
        Allocation allocations[] = {Objects, Commands, Pyramid, nullptr, stats};
        VkDescriptorBufferInfo buffers[5]{};
        VkWriteDescriptorSet writes[5]{};
        for (uint32_t i = 0; i < 5; ++i) {
            if (allocations[i]) {
                Device->Keep(allocations[i]);
                buffers[i] = {allocations[i]->Buffer, 0, allocations[i]->Size};
            } else
                buffers[i] = {params.Buffer, params.Offset, params.Size};
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[i].dstSet = set;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = i == 3 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[i].pBufferInfo = &buffers[i];
        }
        vkUpdateDescriptorSets(Device->Device, 5, writes, 0, nullptr);
        Device->Keep(Programs);
        auto cb = Device->Commands();
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, Programs->Layout, 0, 1, &set, 0, nullptr);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, Programs->Pyramid);
        vkCmdDispatch(cb, 1, 1, 1);
        Device->ScopedBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, Programs->Cull);
        vkCmdDispatch(cb, (view.Info.z + 63) / 64, 1, 1);
        // Generated commands feed indirect draw. Stats become host-visible
        // only after this submission's fence; object uploads feed vertex input.
        Device->ScopedBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_HOST_BIT,
            VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_HOST_READ_BIT);
        std::weak_ptr<std::vector<Allocation>> poolWeak = StatsPool;
        return [device = Device, stats, poolWeak,
                serial = Device->CurrentSubmissionSerial()](bool wait) -> std::optional<GpuCullCounts> {
            if (!wait && !device->PollSubmission(serial))
                return {};
            if (wait)
                device->WaitForReadback(serial);
            GpuCullCounts result;
            std::memcpy(&result, stats->Mapped, sizeof(result));
            if (auto pool = poolWeak.lock(); pool && pool->size() < 32)
                pool->push_back(stats);
            return result;
        };
    }
    uint32_t Draw(uint32_t first, uint32_t count) override {
        uint32_t calls = 0;
        while (count) {
            const auto chunk = std::min(count, Device->Properties.limits.maxDrawIndirectCount);
            VulkanIndirectBatch batch{Vertices->Buffer, Objects->Buffer, Indices->Buffer,
                                      Commands->Buffer, first,           chunk};
            Device->Shader->Draw(Format, 1, true, false, 1, 0, &batch);
            Device->Keep(Vertices);
            Device->Keep(Indices);
            Device->Keep(Objects);
            Device->Keep(Commands);
            first += chunk;
            count -= chunk;
            ++calls;
        }
        return calls;
    }
};
} // namespace
Ref<LightGridCompute> CreateVulkanLightGrid() {
    auto device = VulkanDevice::Current();
    return device->ComputeQueue ? std::make_shared<VKGrid>(device) : nullptr;
}
Ref<GpuDrawStream> CreateVulkanDrawStream() {
    auto device = VulkanDevice::Current();
    return device->ComputeQueue && device->Features.multiDrawIndirect && device->Features.drawIndirectFirstInstance
               ? std::make_shared<VKStream>(device)
               : nullptr;
}
} // namespace TomCat
#endif
