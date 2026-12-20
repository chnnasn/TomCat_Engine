#include "tcpch.h"
#include "VulkanShader.h"
#include "TomCat/Asset/ShaderArtifact.h"
#include <spirv_cross/spirv_cross.hpp>
#include <fstream>
#include <stdexcept>
#include <sstream>

namespace TomCat {
VulkanShader::VulkanShader(const std::filesystem::path& path) : m_Device(VulkanDevice::Current()), m_Name(path.stem().string()) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot read shader " + path.string());
    std::string source((std::istreambuf_iterator<char>(input)), {});
    Compile(source);
}
VulkanShader::VulkanShader(const std::string& name, const std::string& vertex, const std::string& fragment)
    : m_Device(VulkanDevice::Current()), m_Name(name) { Compile("#type vertex\n" + vertex + "\n#type fragment\n" + fragment); }
VulkanShader::VulkanShader(const std::string& name, std::span<const uint8_t> artifact)
    : m_Device(VulkanDevice::Current()), m_Name(name) { Load(artifact); }
void VulkanShader::Compile(const std::string& source) {
    std::vector<uint8_t> artifact; std::string error;
    if (!BuildShaderArtifact(std::span(reinterpret_cast<const uint8_t*>(source.data()), source.size()),
        m_Name + ".glsl", {{"optimize", "false"}}, "vulkan", artifact, error)) throw std::runtime_error(error);
    Load(artifact);
}
void VulkanShader::Load(std::span<const uint8_t> bytes) {
    ShaderArtifactView artifact; std::string error;
    if (!ParseShaderArtifact(bytes, artifact, error)) throw std::runtime_error(error);
    if (artifact.Target != ShaderArtifactTarget::Vulkan) throw std::runtime_error("Shader artifact target does not match Vulkan");
    try {
        for (const auto& stage : artifact.Stages) {
            std::vector<uint32_t> code(stage.Spirv.size() / 4);
            std::memcpy(code.data(), stage.Spirv.data(), stage.Spirv.size());
            VkShaderModuleCreateInfo create{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            create.codeSize = stage.Spirv.size(); create.pCode = code.data();
            VkShaderModule module{};
            VulkanCheck(vkCreateShaderModule(m_Device->Device, &create, nullptr, &module), "Create shader module");
            m_Modules.push_back(module);
            VkPipelineShaderStageCreateInfo shader{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
            shader.stage = stage.Stage == ShaderArtifactStage::Vertex ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
            shader.module = module; shader.pName = "main"; m_Stages.push_back(shader);
            spirv_cross::Compiler reflection(code);
            auto resources = reflection.get_shader_resources();
            if (stage.Stage == ShaderArtifactStage::Vertex) {
                for (const auto& input : resources.stage_inputs) {
                    const auto first = reflection.get_decoration(input.id, spv::DecorationLocation);
                    const auto& type = reflection.get_type(input.type_id);
                    uint32_t locations = type.columns;
                    for (auto length : type.array) locations *= length;
                    for (uint32_t col = 0; col < locations; ++col) m_VertexLocations.push_back(first + col);
                }
            }
            if (!resources.storage_buffers.empty() || !resources.storage_images.empty() || !resources.push_constant_buffers.empty()
                || !resources.separate_images.empty() || !resources.separate_samplers.empty())
                throw std::runtime_error("The graphics RHI supports uniform buffers and combined sampled images; unsupported shader resource");
            auto reflect = [&](const spirv_cross::Resource& resource, VkDescriptorType type) {
                Binding binding;
                binding.Set = reflection.get_decoration(resource.id, spv::DecorationDescriptorSet);
                binding.Slot = reflection.get_decoration(resource.id, spv::DecorationBinding);
                binding.Type = type; binding.Stages = shader.stage;
                const auto& variable = reflection.get_type(resource.type_id);
                // sampler2D[N] is an array of descriptors. sampler2DArray is a layered view.
                if (type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)
                    binding.ArrayImage = reflection.get_type(resource.base_type_id).image.arrayed;
                if (!variable.array.empty()) binding.Count = variable.array[0];
                if (!binding.Count || binding.Set > 2) throw std::runtime_error("Unsupported shader descriptor set/array size");
                if (type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) {
                    const auto& block = reflection.get_type(resource.base_type_id);
                    binding.Size = static_cast<uint32_t>(reflection.get_declared_struct_size(block));
                    if (binding.Set == 2) {
                        binding.NamedData.resize(binding.Size);
                        for (uint32_t member = 0; member < block.member_types.size(); ++member) {
                            auto memberName = reflection.get_member_name(block.self, member);
                            const auto& memberType = reflection.get_type(block.member_types[member]);
                            binding.Members.emplace(memberName, Binding::Member{
                                reflection.type_struct_member_offset(block, member),
                                static_cast<uint32_t>(reflection.get_declared_struct_member_size(block, member)),
                                memberType.array.empty() ? 0u : reflection.type_struct_member_array_stride(block, member)});
                        }
                    }
                }
                auto existing = std::find_if(m_Bindings.begin(), m_Bindings.end(), [&](const Binding& b) { return b.Set == binding.Set && b.Slot == binding.Slot; });
                if (existing == m_Bindings.end()) m_Bindings.push_back(std::move(binding));
                else {
                    if (existing->Type != binding.Type || existing->Count != binding.Count || existing->Size != binding.Size || existing->ArrayImage != binding.ArrayImage)
                        throw std::runtime_error("Incompatible shader bindings across stages");
                    existing->Stages |= shader.stage;
                }
            };
            for (auto& resource : resources.uniform_buffers) reflect(resource, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
            for (auto& resource : resources.sampled_images) reflect(resource, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
        }
        uint32_t sets = 0;
        for (auto& binding : m_Bindings) sets = std::max(sets, binding.Set + 1);
        for (uint32_t set = 0; set < sets; ++set) {
            std::vector<VkDescriptorSetLayoutBinding> bindings;
            for (auto& b : m_Bindings) if (b.Set == set) bindings.push_back({b.Slot, b.Type, b.Count, b.Stages, nullptr});
            VkDescriptorSetLayoutCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            create.bindingCount = static_cast<uint32_t>(bindings.size()); create.pBindings = bindings.data();
            VkDescriptorSetLayout layout{};
            VulkanCheck(vkCreateDescriptorSetLayout(m_Device->Device, &create, nullptr, &layout), "Create descriptor layout");
            m_Layouts.push_back(layout);
        }
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount = static_cast<uint32_t>(m_Layouts.size()); layout.pSetLayouts = m_Layouts.data();
        VulkanCheck(vkCreatePipelineLayout(m_Device->Device, &layout, nullptr, &m_Layout), "Create pipeline layout");
    } catch (...) { Destroy(); throw; }
}
void VulkanShader::Destroy() {
    for (auto& [key, pipeline] : m_Pipelines) vkDestroyPipeline(m_Device->Device, pipeline, nullptr);
    m_Pipelines.clear();
    if (m_Layout) vkDestroyPipelineLayout(m_Device->Device, m_Layout, nullptr);
    m_Layout = VK_NULL_HANDLE;
    for (auto layout : m_Layouts) vkDestroyDescriptorSetLayout(m_Device->Device, layout, nullptr);
    m_Layouts.clear();
    for (auto module : m_Modules) vkDestroyShaderModule(m_Device->Device, module, nullptr);
    m_Modules.clear();
}
VulkanShader::~VulkanShader() { m_Device->DrainForDestruction(); Unbind(); Destroy(); }
void VulkanShader::SetUniform(const std::string& name, const void* value, size_t size) {
    for (auto& binding : m_Bindings) {
        auto found = binding.Members.find(name);
        if (found == binding.Members.end()) continue;
        if (size > found->second.Size) throw std::out_of_range("Named uniform size mismatch: " + name);
        std::memcpy(binding.NamedData.data() + found->second.Offset, value, size);
    }
}
void VulkanShader::SetInt(const std::string& name, int value) { SetUniform(name, &value, sizeof(value)); }
void VulkanShader::SetFloat(const std::string& name, float value) { SetUniform(name, &value, sizeof(value)); }
void VulkanShader::SetFloat2(const std::string& name, const glm::vec2& value) { SetUniform(name, &value, sizeof(value)); }
void VulkanShader::SetFloat3(const std::string& name, const glm::vec3& value) { SetUniform(name, &value, sizeof(value)); }
void VulkanShader::SetFloat4(const std::string& name, const glm::vec4& value) { SetUniform(name, &value, sizeof(value)); }
void VulkanShader::SetMat4(const std::string& name, const glm::mat4& value) { SetUniform(name, &value, sizeof(value)); }
void VulkanShader::SetIntArray(const std::string& name, int* values, uint32_t count) {
    if (!values && count) throw std::invalid_argument("Null uniform array");
    if (name == "u_Textures") {
        for (uint32_t i = 0; i < count; ++i) if (values[i] != static_cast<int>(i)) throw std::invalid_argument("Texture slots must use consecutive bindings");
        return;
    }
    for (auto& binding : m_Bindings) {
        auto found = binding.Members.find(name);
        if (found == binding.Members.end()) continue;
        auto member = found->second;
        const uint32_t stride = member.ArrayStride ? member.ArrayStride : 4;
        if (count && uint64_t(count - 1) * stride + 4 > member.Size) throw std::out_of_range("Uniform array too large");
        for (uint32_t i = 0; i < count; ++i) std::memcpy(binding.NamedData.data() + member.Offset + i * stride, values + i, 4);
    }
}
namespace {
VkFormat VertexFormat(ShaderDataType type) {
    switch (type) {
    case ShaderDataType::Float: return VK_FORMAT_R32_SFLOAT;
    case ShaderDataType::Float2: return VK_FORMAT_R32G32_SFLOAT;
    case ShaderDataType::Float3: return VK_FORMAT_R32G32B32_SFLOAT;
    case ShaderDataType::Float4: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case ShaderDataType::Int: return VK_FORMAT_R32_SINT;
    case ShaderDataType::Int2: return VK_FORMAT_R32G32_SINT;
    case ShaderDataType::Int3: return VK_FORMAT_R32G32B32_SINT;
    case ShaderDataType::Int4: return VK_FORMAT_R32G32B32A32_SINT;
    default: throw std::invalid_argument("Unsupported Vulkan vertex attribute type");
    }
}
}
VkPipeline VulkanShader::Pipeline(const VertexArray& array, VulkanFramebuffer& target, bool indexed, bool colorOnly) const {
    const auto& vbs = array.GetVertexBuffers();
    const auto& colors = target.Colors();
    if (vbs.size() > 4 || colors.size() > 4)
        throw std::invalid_argument("Vulkan pipeline key exceeds supported attachment/binding count");
    PipelineKey key{};
    key.OutputMask = m_Device->OutputMask;
    key.StateBits =
        (indexed ? 1u << 0 : 0u) |
        (m_Device->DepthTest ? 1u << 1 : 0u) |
        (colorOnly ? 1u << 2 : 0u) |
        (m_Device->DepthWrite ? 1u << 3 : 0u) |
        (m_Device->DepthLessEqual ? 1u << 4 : 0u) |
        (m_Device->Additive ? 1u << 5 : 0u) |
        (m_Device->Blending ? 1u << 6 : 0u) |
        (m_Device->CullFaces ? 1u << 7 : 0u) |
        (m_Device->FrontClockwise ? 1u << 8 : 0u);
    key.Pass = target.Compatibility();
    key.VertexBufferCount = static_cast<uint8_t>(vbs.size());
    for (uint8_t i = 0; i < key.VertexBufferCount; ++i) {
        const auto& layout = vbs[i]->GetLayout();
        key.VertexLayoutHashes[i] = layout.GetLayoutHash();
        key.VertexLayouts[i] = layout;
    }
    if (auto found = m_Pipelines.find(key); found != m_Pipelines.end()) {
        m_Device->RecordPipelineHit();
        return found->second;
    }

    std::vector<VkVertexInputBindingDescription> bindings;
    std::vector<VkVertexInputAttributeDescription> attributes;
    bindings.reserve(vbs.size());
    uint32_t location = 0;
    for (uint32_t i = 0; i < vbs.size(); ++i) {
        const auto& layout = vbs[i]->GetLayout();
        const bool instanced = layout.GetElements().front().Instanced;
        bindings.push_back({i, layout.GetStride(), instanced ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX});
        for (auto& element : layout) {
            if (element.Instanced != instanced) throw std::invalid_argument("A Vulkan binding must have one input rate");
            if (element.Location == -2) continue;
            const bool explicitLocation = element.Location >= 0;
            const uint32_t baseLoc = explicitLocation ? static_cast<uint32_t>(element.Location) : location;
            const bool matrix = element.Type == ShaderDataType::Mat3 || element.Type == ShaderDataType::Mat4;
            const uint32_t columns = matrix ? element.GetComponentCount() : 1;
            const auto format = matrix ? (columns == 4 ? VK_FORMAT_R32G32B32A32_SFLOAT : VK_FORMAT_R32G32B32_SFLOAT)
                : VertexFormat(element.Type);
            for (uint32_t col = 0; col < columns; ++col) {
                const uint32_t attrLoc = baseLoc + col;
                if (std::find(m_VertexLocations.begin(), m_VertexLocations.end(), attrLoc) != m_VertexLocations.end())
                    attributes.push_back({attrLoc, i, format, element.Offset + col * columns * 4u});
            }
            if (!explicitLocation)
                location += columns;
        }
    }
    VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vertex.vertexBindingDescriptionCount = static_cast<uint32_t>(bindings.size()); vertex.pVertexBindingDescriptions = bindings.data();
    vertex.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributes.size()); vertex.pVertexAttributeDescriptions = attributes.data();
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = indexed ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST : VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = !colorOnly && m_Device->CullFaces ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
    // A positive-height Vulkan viewport reverses the OpenGL window-space winding.
    raster.frontFace = m_Device->FrontClockwise ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE; raster.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = key.Pass.Samples;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable = !colorOnly && m_Device->DepthTest && target.Depth();
    depth.depthWriteEnable = depth.depthTestEnable && m_Device->DepthWrite;
    depth.depthCompareOp = m_Device->DepthLessEqual ? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_LESS;
    std::vector<VkPipelineColorBlendAttachmentState> blends;
    for (auto& color : colors) {
        VkPipelineColorBlendAttachmentState blend{};
        const VkColorComponentFlags fullMask = color->Format == VK_FORMAT_R32_SINT
            ? VK_COLOR_COMPONENT_R_BIT
            : (VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT);
        blend.colorWriteMask = (colorOnly && !blends.empty()) || !(m_Device->OutputMask & (1u<<blends.size())) ? 0 : fullMask;
        blend.blendEnable = !colorOnly && m_Device->Blending && color->Format != VK_FORMAT_R32_SINT;
        blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend.dstColorBlendFactor=m_Device->Additive ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend.colorBlendOp = blend.alphaBlendOp = VK_BLEND_OP_ADD;
        blends.push_back(blend);
    }
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = static_cast<uint32_t>(blends.size()); blend.pAttachments = blends.data();
    VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_LINE_WIDTH};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 3; dynamic.pDynamicStates = states;
    VkGraphicsPipelineCreateInfo create{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    create.stageCount = static_cast<uint32_t>(m_Stages.size()); create.pStages = m_Stages.data();
    create.pVertexInputState = &vertex; create.pInputAssemblyState = &assembly; create.pViewportState = &viewport;
    create.pRasterizationState = &raster; create.pMultisampleState = &multisample; create.pDepthStencilState = &depth;
    create.pColorBlendState = &blend; create.pDynamicState = &dynamic; create.layout = m_Layout; create.renderPass = target.RenderPass();
    VkPipeline pipeline{};
    VulkanCheck(vkCreateGraphicsPipelines(m_Device->Device, m_Device->PipelineCache, 1, &create, nullptr, &pipeline), "Create graphics pipeline");
    m_Device->RecordPipelineCreate();
    m_Pipelines.emplace(std::move(key), pipeline); return pipeline;
}
void VulkanShader::Draw(const Ref<VertexArray>& array, uint32_t count, bool indexed, bool colorOnly, uint32_t instances, uint32_t first, const VulkanIndirectBatch* indirect) const {
    auto* target = m_Device->Target ? m_Device->Target : m_Device->DefaultTarget;
    if (!array || !target || !count) return;
    m_Device->PrepareDraw();
    auto pipeline = Pipeline(*array, *target, indexed, colorOnly);
    std::vector<VkBuffer> buffers;
    std::vector<VkDeviceSize> offsets;
    if (indirect) { buffers = {indirect->Vertices, indirect->Objects}; offsets = {0,0}; }
    else for (auto& vertex : array->GetVertexBuffers()) {
        auto* source = dynamic_cast<VulkanVertexBuffer*>(vertex.get());
        if (!source) throw std::invalid_argument("Mixed backend vertex buffer");
        if (auto resident = source->ResidentBuffer(*m_Device)) {
            m_Device->Keep(resident);
            buffers.push_back(resident->Buffer); offsets.push_back(0);
        } else {
            auto data = source->Data();
            // Each draw owns a snapshot until its submission completes, even if the
            // CPU buffer is updated again before this frame reaches the GPU.
            auto buffer = m_Device->Upload(data.size(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, data.data(), 4);
            buffers.push_back(buffer.Buffer); offsets.push_back(buffer.Offset);
        }
    }
    VulkanBufferSlice indices{};
    if (indirect) indices.Buffer = indirect->Indices;
    else if (indexed) {
        auto* source = dynamic_cast<VulkanIndexBuffer*>(array->GetIndexBuffer().get());
        if (!source || count > source->GetCount()) throw std::invalid_argument("Invalid index buffer/count");
        auto resident = source->ResidentBuffer(*m_Device);
        m_Device->Keep(resident);
        indices = {resident->Buffer, 0, VkDeviceSize(count) * sizeof(uint32_t), nullptr};
    }
    std::vector<VkDescriptorSet> sets(m_Layouts.size(), VK_NULL_HANDLE);
    std::array<VulkanDescriptorCacheKey, 3> setKeys{};
    std::array<bool, 3> setCacheable{};
    struct ResolvedBinding {
        const Binding* Spec = nullptr;
        VkDescriptorBufferInfo BufferInfo{};
        uint32_t ImageStart = 0;
    };
    std::array<ResolvedBinding, 16> resolvedBindings{};
    std::vector<VkDescriptorImageInfo> allImages;
    allImages.reserve(32);
    const size_t bindingCount = m_Bindings.size();
    std::vector<ResolvedBinding> overflowBindings;
    if (bindingCount > resolvedBindings.size()) overflowBindings.resize(bindingCount);
    ResolvedBinding* resolved = bindingCount <= resolvedBindings.size() ? resolvedBindings.data() : overflowBindings.data();

    for (uint32_t sIdx = 0; sIdx < m_Layouts.size() && sIdx < setKeys.size(); ++sIdx) {
        setKeys[sIdx].Layout = m_Layouts[sIdx];
        setCacheable[sIdx] = true;
    }

    for (size_t bi = 0; bi < bindingCount; ++bi) {
        const auto& binding = m_Bindings[bi];
        auto& rb = resolved[bi];
        rb.Spec = &binding;
        const bool canTrackKey = binding.Set < setKeys.size() && setCacheable[binding.Set];
        if (binding.Type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) {
            const bool isNamed = !binding.NamedData.empty();
            const auto& bytes = isNamed ? binding.NamedData : m_Device->Uniforms.at(binding.Slot);
            if (bytes.size() < binding.Size || binding.Count != 1) throw std::runtime_error("Uniform buffer missing or too small");
            VulkanBufferSlice buffer = isNamed
                ? m_Device->Upload(binding.Size, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, bytes.data())
                : m_Device->UploadUniform(binding.Slot, binding.Size, bytes.data(), m_Device->UniformRevisions.at(binding.Slot));
            rb.BufferInfo = {buffer.Buffer, buffer.Offset, binding.Size};
            if (canTrackKey) {
                auto& k = setKeys[binding.Set];
                if (k.Count < k.Entries.size())
                    k.Entries[k.Count++] = { reinterpret_cast<uint64_t>(buffer.Buffer), static_cast<uint64_t>(buffer.Offset), binding.Size, binding.Slot };
                else
                    setCacheable[binding.Set] = false;
            }
        } else {
            rb.ImageStart = static_cast<uint32_t>(allImages.size());
            for (uint32_t i = 0; i < binding.Count; ++i) {
                const uint32_t slot = binding.Slot + i;
                if (slot >= m_Device->Textures.size()) throw std::runtime_error("Shader texture array exceeds RHI capacity");
                auto image = m_Device->SampledAttachments[slot];
                if (binding.ArrayImage) {
                    auto array = m_Device->TextureArrays[slot];
                    if (!array || !array->IsLoaded())
                        throw std::runtime_error(m_Name + " requires an array image at slot " + std::to_string(slot));
                    image = array->NativeImage();
                }
                if (!image) {
                    auto texture = m_Device->Textures[slot] ? m_Device->Textures[slot] : m_Device->Textures[0];
                    if (!texture || !texture->IsLoaded()) throw std::runtime_error(m_Name + " requires a texture at slot " + std::to_string(slot));
                    image = texture->NativeImage();
                }
                const VkImageView view = image->SampleView ? image->SampleView : image->View;
                allImages.push_back({image->Sampler, view, VK_IMAGE_LAYOUT_GENERAL});
                m_Device->Keep(image);
                if (canTrackKey) {
                    auto& k = setKeys[binding.Set];
                    if (k.Count < k.Entries.size())
                        k.Entries[k.Count++] = { reinterpret_cast<uint64_t>(view), reinterpret_cast<uint64_t>(image->Sampler), i, binding.Slot };
                    else
                        setCacheable[binding.Set] = false;
                }
            }
        }
    }

    std::array<bool, 3> setNeedUpdate{};
    for (uint32_t sIdx = 0; sIdx < m_Layouts.size(); ++sIdx) {
        if (sIdx < setKeys.size() && setCacheable[sIdx]) {
            if (VkDescriptorSet cached = m_Device->FindCachedDescriptor(setKeys[sIdx]); cached != VK_NULL_HANDLE) {
                sets[sIdx] = cached;
                continue;
            }
        }
        sets[sIdx] = m_Device->AllocateDescriptor(m_Layouts[sIdx]);
        if (sIdx < setNeedUpdate.size()) setNeedUpdate[sIdx] = true;
        if (sIdx < setKeys.size() && setCacheable[sIdx])
            m_Device->CacheDescriptor(setKeys[sIdx], sets[sIdx]);
    }

    std::array<VkWriteDescriptorSet, 16> stackWrites{};
    std::vector<VkWriteDescriptorSet> overflowWrites;
    uint32_t writeCount = 0;
    for (size_t bi = 0; bi < bindingCount; ++bi) {
        const auto& rb = resolved[bi];
        const auto& binding = *rb.Spec;
        if (binding.Set < setNeedUpdate.size() && !setNeedUpdate[binding.Set])
            continue;
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = sets.at(binding.Set);
        write.dstBinding = binding.Slot;
        write.descriptorCount = binding.Count;
        write.descriptorType = binding.Type;
        if (binding.Type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER)
            write.pBufferInfo = &rb.BufferInfo;
        else
            write.pImageInfo = allImages.data() + rb.ImageStart;
        if (writeCount < stackWrites.size() && overflowWrites.empty())
            stackWrites[writeCount++] = write;
        else {
            if (overflowWrites.empty()) overflowWrites.assign(stackWrites.begin(), stackWrites.begin() + writeCount);
            overflowWrites.push_back(write);
            ++writeCount;
        }
    }
    if (writeCount > 0) {
        const VkWriteDescriptorSet* writesPtr = overflowWrites.empty() ? stackWrites.data() : overflowWrites.data();
        vkUpdateDescriptorSets(m_Device->Device, writeCount, writesPtr, 0, nullptr);
        m_Device->RecordDescriptorUpdate();
    }
    m_Device->BeginGraphicsPass(*target);
    auto commands = m_Device->Commands();
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdSetViewport(commands, 0, 1, &m_Device->Viewport);
    VkRect2D scissor{{0, 0}, {target->GetSpecification().Width, target->GetSpecification().Height}};
    vkCmdSetScissor(commands, 0, 1, &scissor);
    const auto& limits = m_Device->Properties.limits;
    vkCmdSetLineWidth(commands, m_Device->Features.wideLines ? std::clamp(m_Device->LineWidth, limits.lineWidthRange[0], limits.lineWidthRange[1]) : 1.0f);
    if (!buffers.empty()) vkCmdBindVertexBuffers(commands, 0, static_cast<uint32_t>(buffers.size()), buffers.data(), offsets.data());
    if (!sets.empty()) vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Layout, 0, static_cast<uint32_t>(sets.size()), sets.data(), 0, nullptr);
    if (indirect) {
        vkCmdBindIndexBuffer(commands, indices.Buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexedIndirect(commands, indirect->Commands, VkDeviceSize(indirect->First)*sizeof(VkDrawIndexedIndirectCommand),
            indirect->Count, sizeof(VkDrawIndexedIndirectCommand));
    }
    else if (indexed) { vkCmdBindIndexBuffer(commands, indices.Buffer, indices.Offset, VK_INDEX_TYPE_UINT32); vkCmdDrawIndexed(commands, count, instances, 0, 0, first); }
    else vkCmdDraw(commands, count, 1, 0, 0);
    m_Device->FinishDraw();
    FrameProfiler::Get().RecordDraw(indirect ? 0 : count * instances);
}
}
