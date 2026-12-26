#include "tcpch.h"
#include "TomCat/Renderer/GpuScene.h"
#include "ParticleStream.h"
#include "TomCat/Renderer/RendererAPI.h"

namespace TomCat {
#ifndef TC_PLATFORM_WEB
std::shared_ptr<ParticleStream> CreateGLParticles();
std::shared_ptr<ParticleStream> CreateVKParticles();
Ref<GpuDrawStream> CreateOpenGLDrawStream();
Ref<GpuDrawStream> CreateVulkanDrawStream();
#endif
std::shared_ptr<ParticleStream> ParticleStream::Create() {
#ifndef TC_PLATFORM_WEB

    if (RendererAPI::GetAPI()==RendererAPI::API::OpenGL) return CreateGLParticles();
    if (RendererAPI::GetAPI()==RendererAPI::API::Vulkan) return CreateVKParticles();
#endif
    return {};
}
Ref<GpuDrawStream> GpuDrawStream::Create() {
#ifndef TC_PLATFORM_WEB
    if (RendererAPI::GetAPI() == RendererAPI::API::OpenGL)
        return CreateOpenGLDrawStream();
    if (RendererAPI::GetAPI() == RendererAPI::API::Vulkan)
        return CreateVulkanDrawStream();
#endif
    return {};
}

// Only certified interiors of solid faces contribute to depth. Uncovered tiles
// retain far depth. Each coarser pyramid texel stores the maximum of four children.
const char *GpuPyramidKernel() {
    return R"GLSL(#version 450
layout(local_size_x=64) in;
layout(std430,binding=2) writeonly buffer Pyramid { float depth[]; };
layout(std140,binding=3) uniform View { mat4 vp; uvec4 info; vec4 rects[16]; vec4 depths[16]; };
shared float tiles[1365];
void main() {
    uint id=gl_LocalInvocationID.x;
    for(uint i=id;i<1024u;i+=64u) {
        vec2 lo=vec2(i%32u,i/32u)/32.0, hi=lo+1.0/32.0;
        float z=1.0;
        for(int j=0;j<16;j++) if(all(greaterThanEqual(lo,rects[j].xy)) && all(lessThanEqual(hi,rects[j].zw))) z=min(z,depths[j].x);
        tiles[i]=z;
    }
    barrier();
    uint src=0u,dst=1024u;
    for(uint n=16u;n>=1u;n/=2u) {
        for(uint i=id;i<n*n;i+=64u) {
            uint a=src+(i/n)*4u*n+(i%n)*2u;
            tiles[dst+i]=max(max(tiles[a],tiles[a+1u]),max(tiles[a+2u*n],tiles[a+2u*n+1u]));
        }
        barrier(); src=dst;dst+=n*n;
    }
    for(uint i=id;i<1365u;i+=64u) depth[i]=tiles[i];
}
)GLSL";
}
const char *GpuCullKernel() {
    return R"GLSL(#version 450
layout(local_size_x=64) in;
struct Object { mat4 model; vec4 color,params,emission; ivec4 entity; vec4 center,extent; uvec4 first,count,draw; };
struct Command { uint count, instances, firstIndex; int baseVertex; uint firstInstance; };
layout(std430,binding=0) readonly buffer Objects { Object items[]; };
layout(std430,binding=1) writeonly buffer Commands { Command commands[]; };
layout(std430,binding=2) readonly buffer Pyramid { float depth[]; };
layout(std140,binding=3) uniform View { mat4 vp; uvec4 info; vec4 rects[16]; vec4 depths[16]; };
layout(std430,binding=4) buffer Stats { uint visible, triangles, lods[4]; };
bool culled(vec4 center,vec3 extent,out uint lod,uint levels) {
    lod=0u;
    mat4 rows=transpose(vp);
    vec4 c=vp*vec4(center.xyz,1);
    vec4 r=vec4(dot(abs(rows[0].xyz),extent),dot(abs(rows[1].xyz),extent),dot(abs(rows[2].xyz),extent),dot(abs(rows[3].xyz),extent));
    for(int j=0;j<3;j++)
        if(c.w+c[j]+dot(abs(rows[3].xyz+rows[j].xyz),extent)<0 || c.w-c[j]+dot(abs(rows[3].xyz-rows[j].xyz),extent)<0) return true;
    if(c.w<=r.w+1e-5) return false;
    vec3 ndc=c.xyz/c.w;
    vec3 spread=(r.xyz+abs(ndc)*r.w)/(c.w-r.w);
    if(levels>1u) {
        float radius=length(extent), rw=radius*length(rows[3].xyz);
        if(c.w>rw) {
            vec2 size=radius*vec2(length(rows[0].xyz),length(rows[1].xyz));
            size=(size+abs(ndc.xy)*rw)/(c.w-rw);
            if(all(lessThan(size*vec2(info.xy),vec2(.25)))) return true;
            lod=min(levels-1u,size.y<.08?3u:size.y<.2?2u:size.y<.4?1u:0u);
        }
    }
    vec2 guard=1.0/vec2(info.xy);
    vec2 lo=clamp((ndc.xy-spread.xy)*.5+.5-guard,0,1);
    vec2 hi=clamp((ndc.xy+spread.xy)*.5+.5+guard,0,1);
    uint n=32u,offset=0u;
    while(n>1u && any(greaterThan((hi-lo)*float(n),vec2(1)))) {offset+=n*n;n/=2u;}
    uvec2 a=min(uvec2(lo*float(n)),uvec2(n-1u)),b=min(uvec2(hi*float(n)),uvec2(n-1u));
    float z=max(max(depth[offset+a.y*n+a.x],depth[offset+b.y*n+a.x]),max(depth[offset+a.y*n+b.x],depth[offset+b.y*n+b.x]));
    return ndc.z-spread.z>z+1e-4;
}
void main(){
    uint i=gl_GlobalInvocationID.x;
    if(i>=info.z)return;
    Object o=items[i];
    uint l=0u;
    bool draw=(info.w==0u || o.draw.z!=0u);
    if(draw && o.draw.w!=0u) draw=!culled(o.center,o.extent.xyz,l,o.draw.y);
    commands[i]=Command(o.count[l],draw?1u:0u,o.first[l],int(o.draw.x),i);
    if(draw){atomicAdd(visible,1u);atomicAdd(triangles,o.count[l]/3u);atomicAdd(lods[l],1u);}
}
)GLSL";
}
} // namespace TomCat
