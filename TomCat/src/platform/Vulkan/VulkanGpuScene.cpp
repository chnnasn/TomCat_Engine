#include "tcpch.h"
#ifndef TC_PLATFORM_WEB
#include "TomCat/Renderer/GpuScene.h"
#include "TomCat/Renderer/LightGrid.h"
#include "TomCat/Lighting/GpuLightmapper.h"
#include "VulkanShader.h"
#include "TomCat/Renderer/ParticleStream.h"
#include <shaderc/shaderc.hpp>
#include <cstring>

namespace TomCat {
namespace {
struct Kernels {
    VkDevice Device;
    VkDescriptorSetLayout Descriptors{};
    VkPipelineLayout Layout{};
    VkPipeline Pyramid{}, Cull{}, ScanBlock{}, ScanTop{}, Fill{};
    explicit Kernels(VkDevice device) : Device(device) {}
    ~Kernels() {
        vkDestroyPipeline(Device, Fill, nullptr);
        vkDestroyPipeline(Device, ScanTop, nullptr);
        vkDestroyPipeline(Device, ScanBlock, nullptr);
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
    void Init(bool grid = false, const char* particleKernel=nullptr) {
        VkDescriptorSetLayoutBinding bindings[5]{};
        for (uint32_t i = 0; i < 5; ++i)
            bindings[i] = {i, (!grid && i == 3) ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                           VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        set.bindingCount = grid ? 3 : 5;
        set.pBindings = bindings;
        VulkanCheck(vkCreateDescriptorSetLayout(Device, &set, nullptr, &Descriptors),
                    "Create scene compute descriptors");
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount = 1;
        layout.pSetLayouts = &Descriptors;
        VulkanCheck(vkCreatePipelineLayout(Device, &layout, nullptr, &Layout), "Create scene compute layout");
        if (particleKernel) {
            Cull=Compile(particleKernel);
            return;
        }
        if (grid) {
            Cull = Compile(LightGridCountKernel);
            ScanBlock = Compile(LightGridScanBlockKernel);
            ScanTop = Compile(LightGridScanTopKernel);
            Fill = Compile(LightGridFillKernel);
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
    std::array<Allocation, VulkanDevice::FramesInFlight> Outputs;
    std::array<Allocation, VulkanDevice::FramesInFlight> Scratches;
  public:
    explicit VKGrid(std::shared_ptr<VulkanDevice> device)
        : Device(std::move(device)), Programs(std::make_shared<Kernels>(Device->Device)) {
        Programs->Init(true);
    }
    bool Dispatch(Texture2D& texture, std::span<const glm::ivec4> bounds,
                  std::span<const glm::vec4> lights, uint32_t uploadRows = 0) override {
        if (!Valid(texture, bounds, lights, uploadRows)) return false;
        const uint32_t rows = uploadRows ? uploadRows : texture.GetHeight();
        const uint32_t numClusters = static_cast<uint32_t>(bounds[1].w);
        const uint32_t numBlocks = (numClusters + 511u) / 512u;
        const uint32_t clusterGroups = (numClusters + 63u) / 64u;
        const size_t outBytes = size_t(texture.GetWidth()) * rows * 16;
        const size_t scratchBytes = size_t(numClusters * 2 + numBlocks) * sizeof(uint32_t);
        const auto& limits = Device->Properties.limits;
        if (bounds.size_bytes() > limits.maxStorageBufferRange || outBytes > limits.maxStorageBufferRange ||
            scratchBytes > limits.maxStorageBufferRange || limits.maxComputeWorkGroupInvocations < 256 ||
            limits.maxComputeWorkGroupSize[0] < 256 || clusterGroups > limits.maxComputeWorkGroupCount[0])
            return false;
        auto image = static_cast<VulkanTexture2D&>(texture).NativeImage();
        if (!image || image->Format != VK_FORMAT_R32G32B32A32_SFLOAT ||
            image->Width != texture.GetWidth() || image->Height != texture.GetHeight()) return false;
        const uint32_t slotIdx = Device->AcquireScratchSlot();
        auto& Output = Outputs.at(slotIdx);
        auto& Scratch = Scratches.at(slotIdx);
        if (!Output || Output->Size < outBytes || Output->Size > 4 * outBytes + 65536)
            Output = Device->DeviceBuffer(outBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, nullptr);
        if (!Scratch || Scratch->Size < scratchBytes || Scratch->Size > 4 * scratchBytes + 65536)
            Scratch = Device->DeviceBuffer(scratchBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, nullptr);
        const auto boundsSlice = Device->Upload(bounds.size_bytes(), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, bounds.data(), 16);
        const auto prefixSlice = Device->Upload(lights.size_bytes(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, lights.data(), 16);
        auto set = Device->AllocateDescriptor(Programs->Descriptors);
        VkDescriptorBufferInfo infos[3] = {
            {boundsSlice.Buffer, boundsSlice.Offset, boundsSlice.Size},
            {Output->Buffer, 0, outBytes},
            {Scratch->Buffer, 0, scratchBytes}
        };
        VkWriteDescriptorSet writes[3]{};
        for (uint32_t i = 0; i < 3; ++i) {
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[i].dstSet = set;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[i].pBufferInfo = &infos[i];
        }
        vkUpdateDescriptorSets(Device->Device, 3, writes, 0, nullptr);
        Device->Keep(Programs);
        Device->Keep(Output);
        Device->Keep(Scratch);
        Device->Keep(image);
        auto cb = Device->Commands();
        Device->ScopedBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        VkBufferCopy prefixCopy{prefixSlice.Offset, 0, prefixSlice.Size};
        vkCmdCopyBuffer(cb, prefixSlice.Buffer, Output->Buffer, 1, &prefixCopy);
        Device->ScopedBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);

        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, Programs->Layout, 0, 1, &set, 0, nullptr);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, Programs->Cull);
        vkCmdDispatch(cb, clusterGroups, 1, 1);
        Device->ScopedBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);

        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, Programs->ScanBlock);
        vkCmdDispatch(cb, numBlocks, 1, 1);
        Device->ScopedBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);

        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, Programs->ScanTop);
        vkCmdDispatch(cb, 1, 1, 1);
        Device->ScopedBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);

        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, Programs->Fill);
        vkCmdDispatch(cb, clusterGroups, 1, 1);
        Device->ScopedBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_TRANSFER_READ_BIT);

        VkBufferImageCopy copy{};
        copy.bufferOffset = 0;
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {texture.GetWidth(), rows, 1};
        vkCmdCopyBufferToImage(cb, Output->Buffer, image->Image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
        Device->ScopedBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
        return true;
    }
};
class VKParticles final : public ParticleStream {
    std::shared_ptr<VulkanDevice> device;
    std::shared_ptr<Kernels> compute;
    Allocation vertices, indices, live, indirect, params;
    Ref<VertexArray> format;
public:
    explicit VKParticles(std::shared_ptr<VulkanDevice> d) : device(d), compute(std::make_shared<Kernels>(d->Device)) {
        compute->Init(true,Kernel);
        vertices=d->Buffer(sizeof(Quad),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,Quad);
        indices=d->Buffer(sizeof(Indices),VK_BUFFER_USAGE_INDEX_BUFFER_BIT,Indices);
        live=d->Buffer(Capacity*32,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        const auto storage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        indirect=d->Buffer(Emitters*sizeof(ParticleCommand),storage|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
        params=d->Buffer(Emitters*sizeof(ParticleJob),storage);
        format=CreateRef<VulkanVertexArray>();
        auto quad=CreateRef<VulkanVertexBuffer>(1);
        quad->SetLayout({{ShaderDataType::Float2,"corner"}});
        format->AddVertexBuffer(quad);
        auto instances=CreateRef<VulkanVertexBuffer>(1);
        instances->SetLayout({{ShaderDataType::Float4,"positionLife",false,true},
                              {ShaderDataType::Float4,"tangent",false,true}});
        format->AddVertexBuffer(instances);
    }
    void Simulate(std::span<const ParticleJob> jobs) override {
        ParticleCommand draws[Emitters];
        for(size_t i=0;i<jobs.size();++i) draws[i].Base=jobs[i].Range.x;
        device->ScopedBarrier(VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT|VK_PIPELINE_STAGE_VERTEX_INPUT_BIT|
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_INDIRECT_COMMAND_READ_BIT|VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_SHADER_READ_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_SHADER_WRITE_BIT);
        auto cb=device->Commands();
        vkCmdUpdateBuffer(cb,params->Buffer,0,jobs.size_bytes(),jobs.data());
        vkCmdUpdateBuffer(cb,indirect->Buffer,0,jobs.size()*sizeof(ParticleCommand),draws);
        device->ScopedBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
        auto set=device->AllocateDescriptor(compute->Descriptors);
        VkDescriptorBufferInfo info[3]{};
        VkWriteDescriptorSet writes[3]{};
        Allocation buffers[]={live,indirect,params};
        for(uint32_t i=0;i<3;++i) {
            device->Keep(buffers[i]);
            info[i]={buffers[i]->Buffer,0,buffers[i]->Size};
            writes[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[i].dstSet=set;
            writes[i].dstBinding=i;
            writes[i].descriptorCount=1;
            writes[i].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[i].pBufferInfo=&info[i];
        }
        vkUpdateDescriptorSets(device->Device,3,writes,0,nullptr);
        device->Keep(compute);
        vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_COMPUTE,compute->Layout,0,1,&set,0,nullptr);
        vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_COMPUTE,compute->Cull);
        vkCmdDispatch(cb,(jobs[0].Range.w+127)/128,1,1);
        device->ScopedBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT|VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
            VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
    }
    void Draw(uint32_t emitter) override {
        VulkanIndirectBatch batch{vertices->Buffer,live->Buffer,indices->Buffer,indirect->Buffer,emitter,1};
        device->Shader->Draw(format,1,true,false,1,0,&batch);
        device->Keep(vertices);
        device->Keep(indices);
        device->Keep(live);
        device->Keep(indirect);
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
            {{ShaderDataType::Float3, "position"}, {ShaderDataType::Float3, "normal"}, {ShaderDataType::Float2, "uv"},
             {ShaderDataType::Float4, "tangent"}, {ShaderDataType::Float2, "uv2", false, false, 14}});
        Format->AddVertexBuffer(mesh);
        auto objects = CreateRef<VulkanVertexBuffer>(1);
        objects->SetLayout({{ShaderDataType::Mat4, "model", false, true},
                            {ShaderDataType::Float4, "color", false, true},
                            {ShaderDataType::Float4, "params", false, true},
                            {ShaderDataType::Float4, "emission", false, true},
                            {ShaderDataType::Int4, "entity", false, true},
                            {ShaderDataType::Float4, "center", false, true, -2},
                            {ShaderDataType::Float4, "extent", false, true, -2},
                            {ShaderDataType::Int4, "first", false, true, -2},
                            {ShaderDataType::Int4, "count", false, true, -2},
                            {ShaderDataType::Int4, "draw", false, true, -2}});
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
std::shared_ptr<ParticleStream> CreateVKParticles() {
    auto d=VulkanDevice::Current();
    return d->ComputeQueue && d->Features.drawIndirectFirstInstance && d->Properties.limits.maxStorageBufferRange>=ParticleStream::Capacity*32
        ? std::make_shared<VKParticles>(d) : nullptr;
}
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

bool DispatchVulkanLightmapCompute(const GpuLightmapComputeJob& job, std::vector<glm::vec4>& outRadiance, std::string* outReason) {
    if (!job.Texels || job.Texels->empty()) {
        if (outReason) *outReason = "Empty lightmap texel buffer.";
        return false;
    }
    try {
        auto device = VulkanDevice::Current();
        if (!device || !device->ComputeQueue) {
            if (outReason) *outReason = "Vulkan compute queue unavailable; fell back to CPU.";
            return false;
        }
        VkDescriptorSetLayoutBinding bindings[6]{};
        for (uint32_t i = 0; i < 6; ++i)
            bindings[i] = { i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
        VkDescriptorSetLayoutCreateInfo setInfo{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        setInfo.bindingCount = 6;
        setInfo.pBindings = bindings;
        VkDescriptorSetLayout descLayout{};
        VulkanCheck(vkCreateDescriptorSetLayout(device->Device, &setInfo, nullptr, &descLayout), "Create lightmap compute descriptor layout");

        VkPipelineLayoutCreateInfo plInfo{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        plInfo.setLayoutCount = 1;
        plInfo.pSetLayouts = &descLayout;
        VkPipelineLayout pipeLayout{};
        VulkanCheck(vkCreatePipelineLayout(device->Device, &plInfo, nullptr, &pipeLayout), "Create lightmap compute pipeline layout");

        shaderc::Compiler compiler;
        auto spv = compiler.CompileGlslToSpv(GetGpuLightmapComputeShaderSource(), shaderc_compute_shader, "TomCat.GpuLightmapper");
        if (spv.GetCompilationStatus() != shaderc_compilation_status_success) {
            vkDestroyPipelineLayout(device->Device, pipeLayout, nullptr);
            vkDestroyDescriptorSetLayout(device->Device, descLayout, nullptr);
            if (outReason) *outReason = std::string("Vulkan lightmap shader compile error: ") + spv.GetErrorMessage();
            return false;
        }
        std::vector<uint32_t> code(spv.cbegin(), spv.cend());
        VkShaderModuleCreateInfo smInfo{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
        smInfo.codeSize = code.size() * 4;
        smInfo.pCode = code.data();
        VkShaderModule mod{};
        VulkanCheck(vkCreateShaderModule(device->Device, &smInfo, nullptr, &mod), "Create lightmap compute module");

        VkComputePipelineCreateInfo cpInfo{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
        cpInfo.layout = pipeLayout;
        cpInfo.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        cpInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cpInfo.stage.pName = "main";
        cpInfo.stage.module = mod;
        VkPipeline pipeline{};
        const VkResult pipeRes = vkCreateComputePipelines(device->Device, VK_NULL_HANDLE, 1, &cpInfo, nullptr, &pipeline);
        vkDestroyShaderModule(device->Device, mod, nullptr);
        VulkanCheck(pipeRes, "Create lightmap compute pipeline");

        auto cleanupPipeline = [&]() {
            vkDestroyPipeline(device->Device, pipeline, nullptr);
            vkDestroyPipelineLayout(device->Device, pipeLayout, nullptr);
            vkDestroyDescriptorSetLayout(device->Device, descLayout, nullptr);
        };

        const uint32_t texelCount = static_cast<uint32_t>(job.Texels->size());
        outRadiance.assign(texelCount, glm::vec4(0.0f));
        static const uint8_t zero[16]{};

        auto makeBuf = [&](const void* data, size_t bytes) {
            const size_t safeBytes = std::max<size_t>(bytes, 16);
            return device->Buffer(safeBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, bytes ? data : zero);
        };
        auto bNodes = makeBuf(job.Nodes ? job.Nodes->data() : nullptr, job.Nodes ? job.Nodes->size() * sizeof(GpuBvhNodeStd430) : 0);
        auto bTris = makeBuf(job.Triangles ? job.Triangles->data() : nullptr, job.Triangles ? job.Triangles->size() * sizeof(GpuBakeTriStd430) : 0);
        auto bLights = makeBuf(job.Lights ? job.Lights->data() : nullptr, job.Lights ? job.Lights->size() * sizeof(GpuBakeLightStd430) : 0);
        auto bTexels = makeBuf(job.Texels->data(), job.Texels->size() * sizeof(GpuBakeTexelStd430));
        auto bOut = device->Buffer(outRadiance.size() * sizeof(glm::vec4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, nullptr);
        auto bCfg = device->Buffer(sizeof(GpuBakeConfigStd430), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &job.Config);

        const uint32_t batchSize = std::max<uint32_t>(64u, job.TileBatchTexels);
        GpuBakeConfigStd430 cfg = job.Config;
        for (uint32_t offset = 0; offset < texelCount; offset += batchSize) {
            if (job.CancelFlag && job.CancelFlag->load(std::memory_order_relaxed)) {
                cleanupPipeline();
                if (outReason) *outReason = "GPU lightmap bake canceled.";
                return false;
            }
            const uint32_t count = std::min(batchSize, texelCount - offset);
            cfg.Params.z = offset;
            cfg.Params.w = count;
            std::memcpy(bCfg->Mapped, &cfg, sizeof(cfg));

            auto set = device->AllocateDescriptor(descLayout);
            VkDescriptorBufferInfo infos[6] = {
                { bNodes->Buffer, 0, bNodes->Size },
                { bTris->Buffer, 0, bTris->Size },
                { bLights->Buffer, 0, bLights->Size },
                { bTexels->Buffer, 0, bTexels->Size },
                { bOut->Buffer, 0, bOut->Size },
                { bCfg->Buffer, 0, bCfg->Size }
            };
            VkWriteDescriptorSet writes[6]{};
            for (uint32_t i = 0; i < 6; ++i) {
                writes[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
                writes[i].dstSet = set;
                writes[i].dstBinding = i;
                writes[i].descriptorCount = 1;
                writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                writes[i].pBufferInfo = &infos[i];
            }
            vkUpdateDescriptorSets(device->Device, 6, writes, 0, nullptr);
            device->Keep(bNodes);
            device->Keep(bTris);
            device->Keep(bLights);
            device->Keep(bTexels);
            device->Keep(bOut);
            device->Keep(bCfg);

            auto cb = device->Commands();
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeLayout, 0, 1, &set, 0, nullptr);
            vkCmdDispatch(cb, (count + 63u) / 64u, 1, 1);
            device->ScopedBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
            device->SubmitAndWait();
        }

        std::memcpy(outRadiance.data(), bOut->Mapped, outRadiance.size() * sizeof(glm::vec4));
        cleanupPipeline();
        if (outReason) *outReason = "Vulkan Compute Pipeline (BVH tile-batched)";
        return true;
    } catch (const std::exception& ex) {
        if (outReason) *outReason = std::string("Vulkan compute lightmapper failed: ") + ex.what();
        return false;
    }
}
} // namespace TomCat
#endif
