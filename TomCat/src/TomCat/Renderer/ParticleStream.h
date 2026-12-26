#pragma once
#include <glm/glm.hpp>
#include <memory>
#include <span>

namespace TomCat {
struct alignas(16) ParticleJob {
    glm::vec4 OriginAge, Motion, Shape, Timing;
    glm::uvec4 Range; // packed particle offset, capacity, emitter count, total capacity
    bool operator==(const ParticleJob&) const = default;
};
struct ParticleCommand { uint32_t Indices=6, Live=0, First=0, Vertex=0, Base=0; };
static_assert(sizeof(ParticleCommand)==20 && sizeof(ParticleJob)==80);
class ParticleStream {
public:
    static constexpr uint32_t Capacity=100000, Emitters=256;
    virtual ~ParticleStream()=default;
    virtual void Simulate(std::span<const ParticleJob> jobs)=0;
    virtual void Draw(uint32_t emitter)=0;
    static std::shared_ptr<ParticleStream> Create();
protected:
    static constexpr float Quad[]={-.5f,-.5f,.5f,-.5f,.5f,.5f,-.5f,.5f};
    static constexpr uint32_t Indices[]={0,1,2,0,2,3};
    static constexpr const char* Kernel=R"GLSL(#version 450
layout(local_size_x=128) in;
struct Job { vec4 originAge, motion, shape, timing; uvec4 range; };
struct Command { uint indices, live, first, vertex, base; };
struct Particle { vec4 positionLife, tangent; };
layout(std430,binding=0) writeonly buffer Results { Particle particles[]; };
layout(std430,binding=1) buffer Draws { Command commands[]; };
layout(std430,binding=2) readonly buffer Parameters { Job jobs[]; };
void main() {
    uint index=gl_GlobalInvocationID.x;
    if(index>=jobs[0].range.w) return;
    uint lo=0u, hi=jobs[0].range.z;
    while(lo+1u<hi) {
        uint mid=(lo+hi)/2u;
        if(jobs[mid].range.x<=index) lo=mid; else hi=mid;
    }
    Job j=jobs[lo];
    uint i=index-j.range.x;
    float t=j.originAge.w-j.timing.y*float(i);
    if(t<0. || t>=j.timing.x) return;
    float a=6.283185307*(j.shape.x+float(i)/float(j.range.y));
    float y=j.shape.z>0.5 ? (float((i*40503u)&65535u)/32768.-1.) : 0.;
    float r=sqrt(max(0.,1.-y*y))*j.motion.x;
    vec3 v=vec3(sin(a)*r,j.motion.y+(j.shape.z>0.5?y*j.motion.x:float(i%3u)),cos(a)*r);
    float drag=j.motion.w;
    float decay=drag>.001 ? exp(-drag*t):1.;
    vec3 g=vec3(0.,j.motion.z*t,0.);
    vec3 pos=j.originAge.xyz+v*(drag>.001?(1.-decay)/drag:t)+.5*g*t;
    // Synchronous bursts have no holes. One lane can publish the entire active range.
    uint slot=j.range.x;
    if(j.timing.y==0.) {
        if(i==0u) commands[lo].live=j.range.y;
        slot+=i;
    } else slot+=atomicAdd(commands[lo].live,1u);
    particles[slot].positionLife=vec4(pos,t/j.timing.x);
    particles[slot].tangent=vec4(v*decay+g,0.);
}
)GLSL";
};
}
