#include "tcpch.h"
#ifndef TC_PLATFORM_WEB
#include "TomCat/Renderer/GpuScene.h"
#include "TomCat/Renderer/LightGrid.h"
#include "TomCat/Lighting/GpuLightmapper.h"
#include "OpenGLApi.h"
#include "TomCat/Renderer/ParticleStream.h"
#include "OpenGLBuffer.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <memory>
#include <stdexcept>

namespace TomCat {
namespace {
struct Buffer {
    GLuint Id = 0;
    Buffer() {
        glGenBuffers(1, &Id);
    }
    ~Buffer() {
        glDeleteBuffers(1, &Id);
    }
    Buffer(const Buffer &) = delete;
};
struct BufferBinding {
    GLenum Target;
    GLint Old;
    BufferBinding(GLenum target, GLenum binding) : Target(target) {
        glGetIntegerv(binding, &Old);
    }
    ~BufferBinding() {
        glBindBuffer(Target, Old);
    }
};
struct IndexedBinding {
    GLenum Target;
    GLuint Slot;
    GLint Old;
    GLint64 Offset, Size;
    IndexedBinding(GLenum target, GLuint slot, GLenum binding, GLenum offset, GLenum size)
        : Target(target), Slot(slot) {
        glGetIntegeri_v(binding, slot, &Old);
        glGetInteger64i_v(offset, slot, &Offset);
        glGetInteger64i_v(size, slot, &Size);
    }
    ~IndexedBinding() {
        if (Old && Size)
            glBindBufferRange(Target, Slot, Old, Offset, Size);
        else
            glBindBufferBase(Target, Slot, Old);
    }
};
struct Program {
    GLuint Id;
    explicit Program(const char *text) {
        auto shader = glCreateShader(GL_COMPUTE_SHADER);
        glShaderSource(shader, 1, &text, nullptr);
        glCompileShader(shader);
        GLint ok;
        char log[2048]{};
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
            glDeleteShader(shader);
            throw std::runtime_error(log);
        }
        Id = glCreateProgram();
        glAttachShader(Id, shader);
        glLinkProgram(Id);
        glDeleteShader(shader);
        glGetProgramiv(Id, GL_LINK_STATUS, &ok);
        if (!ok) {
            glGetProgramInfoLog(Id, sizeof(log), nullptr, log);
            glDeleteProgram(Id);
            throw std::runtime_error(log);
        }
    }
    ~Program() {
        glDeleteProgram(Id);
    }
};
class GLGrid final : public LightGridCompute {
    Program CountProg{LightGridCountKernel};
    Program ScanBlockProg{LightGridScanBlockKernel};
    Program ScanTopProg{LightGridScanTopKernel};
    Program FillProg{LightGridFillKernel};
    Buffer BoundsBuf, OutBuf, ScratchBuf;
    size_t BoundsCap = 0, OutCap = 0, ScratchCap = 0;
  public:
    bool Dispatch(Texture2D& texture, std::span<const glm::ivec4> bounds,
                  std::span<const glm::vec4> lights, uint32_t uploadRows = 0) override {
        if (!Valid(texture, bounds, lights, uploadRows)) return false;
        const uint32_t rows = uploadRows ? uploadRows : texture.GetHeight();
        const uint32_t numClusters = static_cast<uint32_t>(bounds[1].w);
        const uint32_t numBlocks = (numClusters + 511u) / 512u;
        const size_t boundsBytes = bounds.size_bytes();
        const size_t outBytes = size_t(texture.GetWidth()) * rows * 16;
        const size_t scratchBytes = size_t(numClusters * 2 + numBlocks) * sizeof(uint32_t);
        GLint64 limit = 0;
        glGetInteger64v(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &limit);
        if (boundsBytes > size_t(limit) || outBytes > size_t(limit) || scratchBytes > size_t(limit)) return false;

        BufferBinding storage(GL_SHADER_STORAGE_BUFFER, GL_SHADER_STORAGE_BUFFER_BINDING);
        IndexedBinding s0(GL_SHADER_STORAGE_BUFFER, 0, GL_SHADER_STORAGE_BUFFER_BINDING,
                          GL_SHADER_STORAGE_BUFFER_START, GL_SHADER_STORAGE_BUFFER_SIZE);
        IndexedBinding s1(GL_SHADER_STORAGE_BUFFER, 1, GL_SHADER_STORAGE_BUFFER_BINDING,
                          GL_SHADER_STORAGE_BUFFER_START, GL_SHADER_STORAGE_BUFFER_SIZE);
        IndexedBinding s2(GL_SHADER_STORAGE_BUFFER, 2, GL_SHADER_STORAGE_BUFFER_BINDING,
                          GL_SHADER_STORAGE_BUFFER_START, GL_SHADER_STORAGE_BUFFER_SIZE);
        BufferBinding unpack(GL_PIXEL_UNPACK_BUFFER, GL_PIXEL_UNPACK_BUFFER_BINDING);

        auto ensureBuf = [](Buffer& buf, size_t& cap, size_t needed, GLenum usage) -> bool {
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, buf.Id);
            if (needed > cap || cap > needed * 4 + 65536) {
                glBufferData(GL_SHADER_STORAGE_BUFFER, needed, nullptr, usage);
                GLint64 allocated = 0;
                glGetBufferParameteri64v(GL_SHADER_STORAGE_BUFFER, GL_BUFFER_SIZE, &allocated);
                if (allocated != GLint64(needed)) { cap = 0; return false; }
                cap = needed;
            }
            return true;
        };
        if (!ensureBuf(BoundsBuf, BoundsCap, boundsBytes, GL_STREAM_DRAW)) return false;
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, boundsBytes, bounds.data());
        if (!ensureBuf(OutBuf, OutCap, outBytes, GL_STREAM_COPY)) return false;
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, lights.size_bytes(), lights.data());
        if (!ensureBuf(ScratchBuf, ScratchCap, scratchBytes, GL_DYNAMIC_COPY)) return false;

        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, BoundsBuf.Id);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, OutBuf.Id);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, ScratchBuf.Id);

        GLint previous = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &previous);
        const uint32_t clusterGroups = (numClusters + 63u) / 64u;
        glUseProgram(CountProg.Id);
        glDispatchCompute(clusterGroups, 1, 1);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

        glUseProgram(ScanBlockProg.Id);
        glDispatchCompute(numBlocks, 1, 1);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

        glUseProgram(ScanTopProg.Id);
        glDispatchCompute(1, 1, 1);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

        glUseProgram(FillProg.Id);
        glDispatchCompute(clusterGroups, 1, 1);
        glUseProgram(previous);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_PIXEL_BUFFER_BARRIER_BIT);

        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, OutBuf.Id);
        constexpr GLenum fields[] = {GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_PIXELS, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SWAP_BYTES};
        GLint saved[4];
        for (int i = 0; i < 4; ++i) {
            glGetIntegerv(fields[i], &saved[i]);
            glPixelStorei(fields[i], 0);
        }
        glTextureSubImage2D(texture.GetRendererID(), 0, 0, 0, texture.GetWidth(), rows, GL_RGBA, GL_FLOAT, nullptr);
        for (int i = 0; i < 4; ++i) glPixelStorei(fields[i], saved[i]);
        return true;
    }
};
class GLParticles final : public ParticleStream {
    Buffer vertices, indices, live, indirect, params;
    Program compute{Kernel};
    GLuint array{};
public:
    GLParticles() {
        auto allocate=[](GLuint buffer, size_t bytes, const void* data=nullptr) {
            glNamedBufferData(buffer,bytes,data,GL_DYNAMIC_COPY);
        };
        // Buffer names from glGenBuffers need a first bind before DSA use.
        BufferBinding guard(GL_COPY_WRITE_BUFFER,GL_COPY_WRITE_BUFFER_BINDING);
        for(auto name:{vertices.Id,indices.Id,live.Id,indirect.Id,params.Id})
            glBindBuffer(GL_COPY_WRITE_BUFFER,name);
        allocate(vertices.Id,sizeof(Quad),Quad);
        allocate(indices.Id,sizeof(Indices),Indices);
        allocate(live.Id,Capacity*32);
        allocate(indirect.Id,Emitters*sizeof(ParticleCommand));
        allocate(params.Id,Emitters*sizeof(ParticleJob));
        glCreateVertexArrays(1,&array);
        glVertexArrayElementBuffer(array,indices.Id);
        glVertexArrayVertexBuffer(array,0,vertices.Id,0,8);
        glVertexArrayVertexBuffer(array,1,live.Id,0,32);
        glVertexArrayBindingDivisor(array,1,1);
        for(unsigned i=0;i<3;++i) {
            glEnableVertexArrayAttrib(array,i);
            glVertexArrayAttribFormat(array,i,i?4:2,GL_FLOAT,GL_FALSE,i==2?16:0);
            glVertexArrayAttribBinding(array,i,i?1:0);
        }
    }
    ~GLParticles() override { glDeleteVertexArrays(1,&array); }
    void Simulate(std::span<const ParticleJob> jobs) override {
        GLint program;
        glGetIntegerv(GL_CURRENT_PROGRAM,&program);
        BufferBinding guard(GL_SHADER_STORAGE_BUFFER,GL_SHADER_STORAGE_BUFFER_BINDING);
        auto storage=[](GLuint slot) { return IndexedBinding(GL_SHADER_STORAGE_BUFFER,slot,
            GL_SHADER_STORAGE_BUFFER_BINDING,GL_SHADER_STORAGE_BUFFER_START,GL_SHADER_STORAGE_BUFFER_SIZE); };
        auto a=storage(0), b=storage(1), c=storage(2);
        ParticleCommand draws[Emitters];
        for(size_t i=0;i<jobs.size();++i) draws[i].Base=jobs[i].Range.x;
        glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT|GL_SHADER_STORAGE_BARRIER_BIT);
        glNamedBufferSubData(indirect.Id,0,jobs.size()*sizeof(ParticleCommand),draws);
        glNamedBufferSubData(params.Id,0,jobs.size_bytes(),jobs.data());
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,live.Id);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER,1,indirect.Id);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER,2,params.Id);
        glUseProgram(compute.Id);
        glDispatchCompute((jobs[0].Range.w+127)/128,1,1);
        glMemoryBarrier(GL_COMMAND_BARRIER_BIT|GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT);
        glUseProgram(program);
    }
    void Draw(uint32_t emitter) override {
        GLint old;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&old);
        BufferBinding guard(GL_DRAW_INDIRECT_BUFFER,GL_DRAW_INDIRECT_BUFFER_BINDING);
        glBindVertexArray(array);
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER,indirect.Id);
        glDrawElementsIndirect(GL_TRIANGLES,GL_UNSIGNED_INT,reinterpret_cast<void*>(sizeof(ParticleCommand)*emitter));
        glBindVertexArray(old);
        FrameProfiler::Get().RecordDraw(0);
    }
};
class GLStream final : public GpuDrawStream {
    Buffer Vertices, Indices, Objects, Commands, Pyramid, View;
    Program BuildDepth{GpuPyramidKernel()}, Cull{GpuCullKernel()};
    GLuint Array = 0;
    GLint64 MaxBlock = 0;
    GLint MaxGroups = 0;
    std::shared_ptr<std::vector<std::shared_ptr<Buffer>>> StatsPool = std::make_shared<std::vector<std::shared_ptr<Buffer>>>();

  public:
    GLStream() {
        glGetInteger64v(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &MaxBlock);
        glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, 0, &MaxGroups);
        glGenVertexArrays(1, &Array);
        BufferBinding guard(GL_COPY_WRITE_BUFFER, GL_COPY_WRITE_BUFFER_BINDING);
        glBindBuffer(GL_COPY_WRITE_BUFFER, Pyramid.Id);
        glBufferData(GL_COPY_WRITE_BUFFER, 1365 * sizeof(float), nullptr, GL_DYNAMIC_COPY);
        glBindBuffer(GL_COPY_WRITE_BUFFER, View.Id);
        glBufferData(GL_COPY_WRITE_BUFFER, sizeof(GpuCullView), nullptr, GL_DYNAMIC_DRAW);
    }
    ~GLStream() override {
        glDeleteVertexArrays(1, &Array);
    }
    bool Supports(size_t n, size_t v, size_t i) const override {
        return n <= size_t(MaxBlock) / sizeof(GpuObject) && (n + 63) / 64 <= size_t(MaxGroups) && v <= INT32_MAX &&
               i <= UINT32_MAX;
    }
    void Pack(std::span<const GpuGeometry> meshes, size_t nv, size_t ni) override {
        BufferBinding r(GL_COPY_READ_BUFFER, GL_COPY_READ_BUFFER_BINDING),
            w(GL_COPY_WRITE_BUFFER, GL_COPY_WRITE_BUFFER_BINDING);
        glBindBuffer(GL_COPY_WRITE_BUFFER, Vertices.Id);
        glBufferData(GL_COPY_WRITE_BUFFER, nv * sizeof(Vertex), nullptr, GL_STATIC_DRAW);
        glBindBuffer(GL_COPY_WRITE_BUFFER, Indices.Id);
        glBufferData(GL_COPY_WRITE_BUFFER, ni * 4, nullptr, GL_STATIC_DRAW);
        for (auto &mesh : meshes) {
            const auto source = mesh.Geometry.lock();
            auto &m = *source;
            const auto &vb = m.GetVertexArray()->GetVertexBuffers().front();
            glBindBuffer(GL_COPY_READ_BUFFER, static_cast<OpenGLVertexBuffer *>(vb.get())->NativeBuffer());
            glBindBuffer(GL_COPY_WRITE_BUFFER, Vertices.Id);
            glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, size_t(mesh.BaseVertex) * sizeof(Vertex),
                                size_t(m.GetVertexCount()) * sizeof(Vertex));
            for (unsigned l = 0; l < m.GetLodCount(); ++l) {
                glBindBuffer(GL_COPY_READ_BUFFER,
                             static_cast<OpenGLIndexBuffer *>(m.GetLodBuffer(l).get())->NativeBuffer());
                glBindBuffer(GL_COPY_WRITE_BUFFER, Indices.Id);
                glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, size_t(mesh.First[l]) * 4,
                                    size_t(mesh.Count[l]) * 4);
            }
        }
    }
    void Resize(size_t n) override {
        GLint oldArray;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &oldArray);
        BufferBinding a(GL_ARRAY_BUFFER, GL_ARRAY_BUFFER_BINDING),
            w(GL_COPY_WRITE_BUFFER, GL_COPY_WRITE_BUFFER_BINDING);
        glBindBuffer(GL_COPY_WRITE_BUFFER, Objects.Id);
        glBufferData(GL_COPY_WRITE_BUFFER, n * sizeof(GpuObject), nullptr, GL_DYNAMIC_DRAW);
        glBindBuffer(GL_COPY_WRITE_BUFFER, Commands.Id);
        glBufferData(GL_COPY_WRITE_BUFFER, n * 20, nullptr, GL_DYNAMIC_COPY);
        glBindVertexArray(Array);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, Indices.Id);
        glBindBuffer(GL_ARRAY_BUFFER, Vertices.Id);
        for (unsigned i = 0; i < 3; ++i) {
            glEnableVertexAttribArray(i);
            glVertexAttribPointer(i, i == 2 ? 2 : 3, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                                  reinterpret_cast<void *>(i * 3 * sizeof(float)));
        }
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3,4,GL_FLOAT,GL_FALSE,sizeof(Vertex),reinterpret_cast<void*>(offsetof(Vertex,Tangent)));
        glEnableVertexAttribArray(14);
        glVertexAttribPointer(14,2,GL_FLOAT,GL_FALSE,sizeof(Vertex),reinterpret_cast<void*>(offsetof(Vertex,TexCoord2)));
        glBindBuffer(GL_ARRAY_BUFFER, Objects.Id);
        for (unsigned i = 4; i <= 11; ++i) {
            glEnableVertexAttribArray(i);
            const auto offset = reinterpret_cast<void *>(size_t(i - 4) * 16);
            if (i == 11)
                glVertexAttribIPointer(i, 4, GL_INT, sizeof(GpuObject), offset);
            else
                glVertexAttribPointer(i, 4, GL_FLOAT, GL_FALSE, sizeof(GpuObject), offset);
            glVertexAttribDivisor(i, 1);
        }
        glBindVertexArray(oldArray);
    }
    void Update(size_t first, std::span<const GpuObject> span) override {
        BufferBinding w(GL_COPY_WRITE_BUFFER, GL_COPY_WRITE_BUFFER_BINDING);
        glBindBuffer(GL_COPY_WRITE_BUFFER, Objects.Id);
        glBufferSubData(GL_COPY_WRITE_BUFFER, first * sizeof(GpuObject), span.size_bytes(), span.data());
    }
    GpuCountReadback Dispatch(const GpuCullView &view) override {
        GLint program;
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        BufferBinding s(GL_SHADER_STORAGE_BUFFER, GL_SHADER_STORAGE_BUFFER_BINDING),
            u(GL_UNIFORM_BUFFER, GL_UNIFORM_BUFFER_BINDING);
        auto storage = [](unsigned slot) {
            return IndexedBinding(GL_SHADER_STORAGE_BUFFER, slot, GL_SHADER_STORAGE_BUFFER_BINDING,
                                  GL_SHADER_STORAGE_BUFFER_START, GL_SHADER_STORAGE_BUFFER_SIZE);
        };
        auto a = storage(0), b = storage(1), c = storage(2), d = storage(4);
        IndexedBinding e(GL_UNIFORM_BUFFER, 3, GL_UNIFORM_BUFFER_BINDING, GL_UNIFORM_BUFFER_START,
                         GL_UNIFORM_BUFFER_SIZE);
        std::shared_ptr<Buffer> stats;
        if (!StatsPool->empty()) {
            stats = std::move(StatsPool->back());
            StatsPool->pop_back();
        } else {
            stats = std::make_shared<Buffer>();
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, stats->Id);
            glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(GpuCullCounts), nullptr, GL_STREAM_READ);
        }
        GpuCullCounts zero{};
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, stats->Id);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(zero), &zero);
        glBindBuffer(GL_UNIFORM_BUFFER, View.Id);
        glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof(view), &view);
        glBindBufferBase(GL_UNIFORM_BUFFER, 3, View.Id);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, Objects.Id);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, Commands.Id);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, Pyramid.Id);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, stats->Id);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
        glUseProgram(BuildDepth.Id);
        glDispatchCompute(1, 1, 1);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
        glUseProgram(Cull.Id);
        glDispatchCompute((view.Info.z + 63) / 64, 1, 1);
        glMemoryBarrier(GL_COMMAND_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);
        glUseProgram(program);
        struct Fence {
            GLsync Sync = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            ~Fence() {
                glDeleteSync(Sync);
            }
        };
        auto fence = std::make_shared<Fence>();
        std::weak_ptr<std::vector<std::shared_ptr<Buffer>>> poolWeak = StatsPool;
        return [stats, fence, poolWeak](bool wait) -> std::optional<GpuCullCounts> {
            if (!wait && glClientWaitSync(fence->Sync, 0, 0) == GL_TIMEOUT_EXPIRED)
                return {};
            GpuCullCounts result;
            BufferBinding r(GL_COPY_READ_BUFFER, GL_COPY_READ_BUFFER_BINDING);
            glBindBuffer(GL_COPY_READ_BUFFER, stats->Id);
            glGetBufferSubData(GL_COPY_READ_BUFFER, 0, sizeof(result), &result);
            if (auto pool = poolWeak.lock(); pool && pool->size() < 16)
                pool->push_back(stats);
            return result;
        };
    }
    uint32_t Draw(uint32_t first, uint32_t count) override {
        GLint oldArray;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &oldArray);
        BufferBinding d(GL_DRAW_INDIRECT_BUFFER, GL_DRAW_INDIRECT_BUFFER_BINDING);
        glBindVertexArray(Array);
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, Commands.Id);
        glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_INT, reinterpret_cast<void *>(size_t(first) * 20), count,
                                    0);
        glBindVertexArray(oldArray);
        FrameProfiler::Get().RecordDraw(0);
        return 1;
    }
};
} // namespace
std::shared_ptr<ParticleStream> CreateGLParticles() {
    return GLAD_GL_VERSION_4_5 ? std::make_shared<GLParticles>() : nullptr;
}
Ref<LightGridCompute> CreateOpenGLLightGrid() {
    return GLAD_GL_VERSION_4_5 ? std::make_shared<GLGrid>() : nullptr;
}
Ref<GpuDrawStream> CreateOpenGLDrawStream() {
    return GLAD_GL_VERSION_4_5 ? std::make_shared<GLStream>() : nullptr;
}

bool DispatchOpenGLLightmapCompute(const GpuLightmapComputeJob& job, std::vector<glm::vec4>& outRadiance, std::string* outReason) {
    if (!GLAD_GL_VERSION_4_5 || !glDispatchCompute || !glfwGetCurrentContext()) {
        if (outReason) *outReason = "OpenGL 4.5 compute context not active on current thread; fell back to CPU.";
        return false;
    }
    if (!job.Texels || job.Texels->empty()) {
        if (outReason) *outReason = "Empty lightmap texel buffer.";
        return false;
    }
    try {
        Program lightmapProg(GetGpuLightmapComputeShaderSource());

        const uint32_t texelCount = static_cast<uint32_t>(job.Texels->size());
        outRadiance.assign(texelCount, glm::vec4(0.0f));

        BufferBinding storage(GL_SHADER_STORAGE_BUFFER, GL_SHADER_STORAGE_BUFFER_BINDING);
        IndexedBinding s0(GL_SHADER_STORAGE_BUFFER, 0, GL_SHADER_STORAGE_BUFFER_BINDING, GL_SHADER_STORAGE_BUFFER_START, GL_SHADER_STORAGE_BUFFER_SIZE);
        IndexedBinding s1(GL_SHADER_STORAGE_BUFFER, 1, GL_SHADER_STORAGE_BUFFER_BINDING, GL_SHADER_STORAGE_BUFFER_START, GL_SHADER_STORAGE_BUFFER_SIZE);
        IndexedBinding s2(GL_SHADER_STORAGE_BUFFER, 2, GL_SHADER_STORAGE_BUFFER_BINDING, GL_SHADER_STORAGE_BUFFER_START, GL_SHADER_STORAGE_BUFFER_SIZE);
        IndexedBinding s3(GL_SHADER_STORAGE_BUFFER, 3, GL_SHADER_STORAGE_BUFFER_BINDING, GL_SHADER_STORAGE_BUFFER_START, GL_SHADER_STORAGE_BUFFER_SIZE);
        IndexedBinding s4(GL_SHADER_STORAGE_BUFFER, 4, GL_SHADER_STORAGE_BUFFER_BINDING, GL_SHADER_STORAGE_BUFFER_START, GL_SHADER_STORAGE_BUFFER_SIZE);
        IndexedBinding s5(GL_SHADER_STORAGE_BUFFER, 5, GL_SHADER_STORAGE_BUFFER_BINDING, GL_SHADER_STORAGE_BUFFER_START, GL_SHADER_STORAGE_BUFFER_SIZE);

        Buffer bNodes, bTris, bLights, bTexels, bOut, bCfg;
        auto upload = [](GLuint id, const void* data, size_t bytes, GLenum usage) {
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, id);
            const size_t safeBytes = std::max<size_t>(bytes, 16);
            static const uint8_t zero[16]{};
            glBufferData(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(safeBytes), bytes ? data : zero, usage);
        };
        upload(bNodes.Id, job.Nodes ? job.Nodes->data() : nullptr, job.Nodes ? job.Nodes->size() * sizeof(GpuBvhNodeStd430) : 0, GL_STATIC_DRAW);
        upload(bTris.Id, job.Triangles ? job.Triangles->data() : nullptr, job.Triangles ? job.Triangles->size() * sizeof(GpuBakeTriStd430) : 0, GL_STATIC_DRAW);
        upload(bLights.Id, job.Lights ? job.Lights->data() : nullptr, job.Lights ? job.Lights->size() * sizeof(GpuBakeLightStd430) : 0, GL_STATIC_DRAW);
        upload(bTexels.Id, job.Texels->data(), job.Texels->size() * sizeof(GpuBakeTexelStd430), GL_STATIC_DRAW);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, bOut.Id);
        glBufferData(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(outRadiance.size() * sizeof(glm::vec4)), nullptr, GL_STREAM_READ);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, bCfg.Id);
        glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(GpuBakeConfigStd430), &job.Config, GL_STREAM_DRAW);

        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, bNodes.Id);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, bTris.Id);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, bLights.Id);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, bTexels.Id);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, bOut.Id);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, bCfg.Id);

        GLint prevProg = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
        glUseProgram(lightmapProg.Id);

        const uint32_t batchSize = std::max<uint32_t>(64u, job.TileBatchTexels);
        GpuBakeConfigStd430 cfg = job.Config;
        for (uint32_t offset = 0; offset < texelCount; offset += batchSize) {
            if (job.CancelFlag && job.CancelFlag->load(std::memory_order_relaxed)) {
                glUseProgram(prevProg);
                if (outReason) *outReason = "GPU lightmap bake canceled.";
                return false;
            }
            const uint32_t count = std::min(batchSize, texelCount - offset);
            cfg.Params.z = offset;
            cfg.Params.w = count;
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, bCfg.Id);
            glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(cfg), &cfg);
            glDispatchCompute((count + 63u) / 64u, 1, 1);
            glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
        }
        glUseProgram(prevProg);
        glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, bOut.Id);
        glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, static_cast<GLsizeiptr>(outRadiance.size() * sizeof(glm::vec4)), outRadiance.data());

        if (outReason) *outReason = "OpenGL 4.5 Compute Shader (BVH tile-batched)";
        return true;
    } catch (const std::exception& ex) {
        if (outReason) *outReason = std::string("OpenGL compute lightmapper failed: ") + ex.what();
        return false;
    }
}
} // namespace TomCat
#endif
