// Included inside Renderer3D's private namespace. All passes read a completed
// attachment and write a different target. RG stores min depth and coverage.
struct ScreenLighting
{
    Ref<Framebuffer> OpaqueMRT;
    Ref<Framebuffer> Normals, Depth[5], Raw, Filtered, Reflection, SSGIRaw, SSGIFiltered;
    Ref<UniformBuffer> CompositeUBO;
    std::array<Ref<Shader>, 8> Programs;
    int DepthLevels = 3;
    glm::uvec2 FailedSize{};
    bool FailedAO = false;

    bool CanRun(glm::uvec2 size, bool ultra, bool ao) const {
        if (!size.x || !size.y || size.x > Framebuffer::MaxFramebufferSize || size.y > Framebuffer::MaxFramebufferSize)
            return false;
        if (size == FailedSize && ao == FailedAO) return false;
        return FitsScreenLightingBudget(size.x, size.y, ultra, ao);
    }

    void Release()
    {
        OpaqueMRT.reset();
        Normals.reset();
        for (auto& fb : Depth) fb.reset();
        Raw.reset(); Filtered.reset(); Reflection.reset();
        SSGIRaw.reset(); SSGIFiltered.reset();
    }

    bool EnsureOpaqueMRT(glm::uvec2 size)
    {
        using Format = FramebufferTextureFormat;
        if (!OpaqueMRT) {
            FramebufferSpecification spec;
            spec.Width = size.x; spec.Height = size.y;
            spec.Attachments = { Format::RGBA16F, Format::RED_INTEGER, Format::RGBA16F, Format::RGBA8, Format::Depth };
            OpaqueMRT = Framebuffer::Create(spec);
        } else if (OpaqueMRT->GetSpecification().Width != size.x || OpaqueMRT->GetSpecification().Height != size.y) {
            if (!OpaqueMRT->Resize(size.x, size.y)) return false;
        }
        return OpaqueMRT && OpaqueMRT->GetSpecification().Width == size.x && OpaqueMRT->GetSpecification().Height == size.y;
    }

    void EnsureProgram(int i, bool ultra)
    {
        if (Programs[i]) return;
        static constexpr auto vertex = R"(#version 450 core
layout(location=0) out vec2 uv;
void main(){vec2 p=vec2((gl_VertexIndex<<1)&2,gl_VertexIndex&2);uv=p;gl_Position=vec4(p*2.-1.,0,1);}
)";
        static constexpr auto common = R"(#version 450 core
layout(location=0) in vec2 uv;
layout(location=0) out vec4 o;
layout(std140,binding=0) uniform Camera { mat4 vp; mat4 invVP; vec4 eye; };
layout(std140,binding=3) uniform CompositeParams { vec4 u_Params; };
layout(binding=0) uniform sampler2D scene;
layout(binding=1) uniform sampler2D depth;
layout(binding=2) uniform sampler2D geometry;
layout(binding=3) uniform sampler2D level1;
layout(binding=4) uniform sampler2D level2;
layout(binding=5) uniform sampler2D level3;
layout(binding=6) uniform sampler2D level4;
layout(binding=7) uniform sampler2D level5;
layout(binding=8) uniform sampler2D specRough;
layout(binding=9) uniform sampler2D indirectDiff;
layout(binding=10) uniform sampler2D aoTex;
layout(binding=11) uniform sampler2D reflTex;
layout(binding=12) uniform sampler2D prefilterTex;
layout(binding=13) uniform sampler2D ssgiTex;
vec3 world(vec2 at,float d) {
 vec4 h=invVP*vec4(at*2.-1.,d*2.-1.,1.);
 return h.xyz/h.w;
}
float metric(vec3 p) {
 vec3 axis=normalize(world(vec2(.5),.8)-world(vec2(.5),0.));
 return dot(p-world(vec2(.5),0.),axis)+.001;
}
vec3 normalAt(vec2 p) { return texture(geometry,clamp(p,vec2(.001),vec2(.999))).xyz; }
bool outside(vec2 p) { return any(lessThanEqual(p,vec2(0)))||any(greaterThanEqual(p,vec2(1))); }
)";
        static const char* body[] = {
// 0: Reconstruct geometric normals + linear metric depth
R"(
void main(){
 float d=texture(depth,uv).r;
 if(d>=.999999){o=vec4(0);return;}
 vec3 p=world(uv,d);
 vec2 px=1./vec2(textureSize(depth,0));
 vec3 dp[2];
 for(int i=0;i<2;++i){
  vec2 off=i==0?vec2(px.x,0):vec2(0,px.y);
  vec3 a=world(uv+off,texture(depth,uv+off).r)-p;
  vec3 b=p-world(uv-off,texture(depth,uv-off).r);
  dp[i]=dot(a,a)<dot(b,b)?a:b;
 }
 vec3 n=cross(dp[0],dp[1]);
 n=dot(n,n)>1e-15?normalize(n):vec3(0);
 if(dot(n,eye.xyz-p)<0.) n=-n;
 o=vec4(n,min(metric(p),65000.));
})",
// 1: Hierarchical min-depth pyramid downsample
R"(
void main(){
 ivec2 start=ivec2(gl_FragCoord.xy)*2, extent=textureSize(scene,0);
 float nearest=65504.;
 bool fromNormals=extent.x==textureSize(depth,0).x && extent.y==textureSize(depth,0).y;
 for(int y=0;y<2;++y) for(int x=0;x<2;++x){
  ivec2 at=start+ivec2(x,y);
  if(any(greaterThanEqual(at,extent))) continue;
  vec4 t=texelFetch(scene,at,0);
  float d=fromNormals?t.a:t.r;
  if(d>0.) nearest=min(nearest,d);
 }
 o=vec4(nearest,0,0,1);
})",
// 2: GTAO (optimized horizon sampling with squared-distance early-out)
R"(
void main(){
 vec4 g=texture(geometry,uv);
 if(g.w<=0. || dot(g.xyz,g.xyz)<.2){o=vec4(1,0,0,1);return;}
 float centerDepth=texture(depth,uv).r;
 vec3 n=normalize(g.xyz), p=world(uv,centerDepth);
 vec3 v=normalize(world(uv,0.)-p);
 vec2 pixel=1./vec2(textureSize(depth,0));
 vec3 dxWorld=world(uv+vec2(pixel.x,0),centerDepth)-p;
 float radius=clamp(.8*inversesqrt(max(dot(dxWorld,dxWorld),1e-8)),2.,96.);
 float jitter=fract(dot(floor(uv/pixel),vec2(.75487766,.56984029)));
 float visibility=0.;
 for(int i=0;i<SLICES;++i){
  float a=3.14159265*(float(i)+jitter)/float(SLICES);
  vec2 dir=vec2(cos(a),sin(a))*pixel;
  vec3 tangent=world(uv+dir,centerDepth)-p;
  vec3 plane=normalize(cross(tangent,v));
  vec3 projected=n-plane*dot(n,plane);
  float lenSq=dot(projected,projected);
  if(lenSq<1e-6) continue;
  float len=sqrt(lenSq);
  float angle=acos(clamp(dot(projected/len,v),-1.,1.))*sign(dot(projected,tangent));
  for(int side=-1;side<=1;side+=2){
   float best=-1.;
   vec2 stepDir=dir*float(side);
   for(int j=1;j<=STEPS;++j){
    vec2 at=uv+stepDir*max(1.,radius*(float(j)-.5*jitter)/float(STEPS));
    if(outside(at)) break;
    float z=texture(depth,at).r;
    if(z>=.999999) continue;
    vec3 d=world(at,z)-p;
    float r2=dot(d,d);
    if(r2<4e-6 || r2>.64) continue;
    float invR=inversesqrt(r2);
    float r=r2*invR;
    float h=dot(d,v)*invR-.025;
    best=max(best,mix(h,-1.,smoothstep(.45,.8,r)));
   }
   float horizon=float(side)*min(acos(clamp(best,-1.,1.)),1.5707963+float(side)*angle);
   visibility+=len*.25*(cos(angle)+2.*horizon*sin(angle)-cos(2.*horizon-angle));
  }
 }
 o=vec4(clamp(visibility/float(SLICES),0.,1.),g.w,0,1);
})",
// 3: Fast bilateral GTAO filter (early depth reject + power-of-2 normal weight)
R"(
void main(){
 vec4 g=texture(geometry,uv);
 if(g.w<=0.){o=vec4(1);return;}
 vec2 px=1./vec2(textureSize(scene,0));
 float invDepthScale=40./max(1.,g.w);
 float sum=0.,weight=0.;
 for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x){
  vec2 at=clamp(uv+vec2(x,y)*px,.5*px,1.-.5*px);
  vec2 raw=texture(scene,at).rg;
  float dz=abs(raw.y-g.w)*invDepthScale;
  if(dz>6.) continue;
  float dn=max(dot(g.xyz,normalAt(at)),0.);
  dn*=dn; dn*=dn; dn*=dn;
  float w=exp(-dz)*dn/(1.+float(x*x+y*y));
  sum+=raw.x*w;weight+=w;
 }
 o=vec4(weight>.0001?sum/weight:1.,g.w,0,1);
})",
// 4: Adaptive SSR with pre-trace roughness & material validity culling + 5-level Hi-Z
R"(
void main(){
 o=vec4(0);
 vec4 sr=texture(specRough,uv);
 float rough=sr.a;
 float ssrMask=1.-smoothstep(.15,.75,rough);
 if(rough<=0. || ssrMask<=.001) return;
 vec4 g=texture(geometry,uv);
 if(g.w<=0. || dot(g.xyz,g.xyz)<.5) return;
 vec3 p=world(uv,texture(depth,uv).r), n=normalize(g.xyz);
 vec3 ray=reflect(normalize(p-world(uv,0.)),n);
 if(dot(ray,n)<=0.) return;
 vec3 start=p+n*.025;
 float t=.04, prev=0.;
 int maxSteps=int(mix(float(RAYS_MIN),float(RAYS),ssrMask)+.5);
 for(int i=0;i<maxSteps;++i){
  vec3 q=start+t*ray;
  vec4 clip=vp*vec4(q,1);
  if(clip.w<=0.||abs(clip.z)>=clip.w) break;
  vec2 at=clip.xy/clip.w*.5+.5;
  if(outside(at)) break;
  float z=metric(q);
  float stepSize=.04+t*.055;
  if(z<texture(level5,at).r-.6){prev=t;t+=stepSize*8.;continue;}
  if(z<texture(level4,at).r-.4){prev=t;t+=stepSize*6.;continue;}
  if(z<texture(level3,at).r-.3){prev=t;t+=stepSize*4.;continue;}
  if(z<texture(level2,at).r-.15){prev=t;t+=stepSize*2.;continue;}
  if(z>=texture(level1,at).r-.02){
   float gap=z-texture(geometry,at).w;
   if(gap>0. && gap<.12+stepSize && dot(normalAt(at),ray)<-.02){
    for(int j=0;j<4;++j){
     float mid=(prev+t)*.5;
     vec3 samplePoint=start+mid*ray;
     vec4 h=vp*vec4(samplePoint,1);
     vec2 coord=h.xy/h.w*.5+.5;
     if(metric(samplePoint)>texture(geometry,coord).w){t=mid;at=coord;}else prev=mid;
    }
    vec2 edge=min(at,1.-at);
    float confidence=smoothstep(0.,.08,min(edge.x,edge.y))*(1.-smoothstep(6.,20.,t));
    o=vec4(texture(scene,at).rgb,confidence);
    return;
   }
  }
  prev=t;t+=stepSize;
 }
})",
// 5: Single-pass Fullscreen GTAO + SSR + SSGI Composite (zero second opaque draw)
R"(
void main(){
 vec4 baseColor=texture(scene,uv);
 vec4 indDiff=texture(indirectDiff,uv);
 float debugMode=u_Params.x;
 if(indDiff.a<.5){o=baseColor;return;}
 vec4 aoVal=texture(aoTex,uv);
 vec4 refl=texture(reflTex,uv);
 vec4 giVal=u_Params.w>.001 ? texture(ssgiTex,uv) : vec4(0);
 if(debugMode>=2.){
  vec3 visual=debugMode==2.?aoVal.xyz*.5+.5:debugMode==3.?vec3(min(aoVal.x/30.,1.)):
     debugMode==6.?vec3(refl.w):debugMode==7.?giVal.rgb:vec3(aoVal.r);
  o=vec4(visual,1);
  return;
 }
 float occlusion=clamp(1.-(1.-aoVal.r)*max(0.,u_Params.y),0.,1.);
 vec3 result=baseColor.rgb-indDiff.rgb*(1.-occlusion);
 vec4 sr=texture(specRough,uv);
 if(u_Params.w>.001){
  float dielec=clamp(1.-max(sr.r,max(sr.g,sr.b))*.65,.25,1.);
  result+=giVal.rgb*(u_Params.w*dielec*occlusion);
 }
 if(refl.a>.001){
  float rough=sr.a;
  float w=refl.a*(1.-smoothstep(.15,.75,rough));
  if(w>.001){
   vec3 envSpec=vec3(0);
   if(u_Params.z>0.){
    float d=texture(depth,uv).r;
    vec3 p=world(uv,d);
    vec4 g=texture(geometry,uv);
    vec3 n=dot(g.xyz,g.xyz)>1e-6?normalize(g.xyz):vec3(0,1,0);
    vec3 v=normalize(eye.xyz-p);
    vec3 r=reflect(-v,n);
    const float PI=3.14159265359;
    vec2 ruv=vec2(atan(r.z,r.x)/(2.*PI)+.5,asin(clamp(r.y,-1.,1.))/PI+.5);
    envSpec=textureLod(prefilterTex,ruv,rough*4.).rgb*u_Params.z;
   }
   result=max(vec3(0),result+(refl.rgb-envSpec)*sr.rgb*w);
  }
 }
 o=vec4(result,baseColor.a);
})",
// 6: Real-time Screen-Space Global Illumination (SSGI diffuse multi-ray march)
R"(
void main(){
 o=vec4(0);
 vec4 g=texture(geometry,uv);
 if(g.w<=0. || dot(g.xyz,g.xyz)<.25) return;
 float centerDepth=texture(depth,uv).r;
 if(centerDepth>=.999999) return;
 vec3 p=world(uv,centerDepth), n=normalize(g.xyz);
 vec3 up=abs(n.y)<.99 ? vec3(0,1,0) : vec3(1,0,0);
 vec3 tAxis=normalize(cross(up,n));
 vec3 bAxis=cross(n,tAxis);
 vec2 px=1./vec2(textureSize(depth,0));
 float jitter=fract(dot(floor(uv/px),vec2(.75487766,.56984029)));
 vec3 bounceSum=vec3(0);
 float validRays=0.;
 for(int i=0;i<SSGI_DIRS;++i){
  float fi=(float(i)+jitter)/float(SSGI_DIRS);
  float phi=6.2831853*fi;
  float cosT=.35+.55*fract(fi*1.6180339+.37);
  float sinT=sqrt(max(0.,1.-cosT*cosT));
  vec3 ray=normalize(tAxis*(cos(phi)*sinT)+bAxis*(sin(phi)*sinT)+n*cosT);
  vec3 start=p+n*.03;
  float t=.08;
  for(int s=0;s<SSGI_STEPS;++s){
   vec3 q=start+ray*t;
   vec4 clip=vp*vec4(q,1);
   if(clip.w<=0. || abs(clip.z)>=clip.w) break;
   vec2 at=clip.xy/clip.w*.5+.5;
   if(outside(at)) break;
   float z=metric(q);
   float stepSize=.08+t*.18;
   if(z<texture(level4,at).r-.5){t+=stepSize*4.;continue;}
   if(z<texture(level2,at).r-.2){t+=stepSize*2.;continue;}
   float surfaceZ=texture(geometry,at).w;
   float gap=z-surfaceZ;
   if(surfaceZ>0. && gap>0. && gap<.35+stepSize){
    vec3 hitN=normalAt(at);
    float facing=max(dot(hitN,-ray),.15);
    float distFade=1.-smoothstep(2.5,9.0,t);
    vec2 edge=min(at,1.-at);
    float edgeFade=smoothstep(0.,.06,min(edge.x,edge.y));
    vec3 rad=min(texture(scene,at).rgb,vec3(4.0));
    bounceSum+=rad*(facing*distFade*edgeFade);
    break;
   }
   t+=stepSize;
  }
  validRays+=1.;
 }
 o=vec4(bounceSum/max(1.,validRays),g.w);
})",
// 7: Edge-preserving bilateral denoise for SSGI
R"(
void main(){
 vec4 g=texture(geometry,uv);
 if(g.w<=0.){o=vec4(0);return;}
 vec2 px=1./vec2(textureSize(scene,0));
 float invDepthScale=25./max(1.,g.w);
 vec3 sum=vec3(0);
 float weight=0.;
 for(int y=-2;y<=2;++y)for(int x=-2;x<=2;++x){
  vec2 at=clamp(uv+vec2(x,y)*px,.5*px,1.-.5*px);
  vec4 raw=texture(scene,at);
  float dz=abs(raw.a-g.w)*invDepthScale;
  if(dz>5.) continue;
  float dn=max(dot(g.xyz,normalAt(at)),0.);
  dn*=dn; dn*=dn;
  float w=exp(-dz)*dn/(1.+float(x*x+y*y)*.5);
  sum+=raw.rgb*w;
  weight+=w;
 }
 o=vec4(weight>.0001?sum/weight:vec3(0),1.);
})"};
        std::string defines = ultra
            ? "\n#define SLICES 4\n#define STEPS 6\n#define RAYS 64\n#define RAYS_MIN 16\n#define SSGI_DIRS 6\n#define SSGI_STEPS 10\n"
            : "\n#define SLICES 3\n#define STEPS 4\n#define RAYS 32\n#define RAYS_MIN 8\n#define SSGI_DIRS 4\n#define SSGI_STEPS 6\n";
        Programs[i] = Shader::Create(
            "TomCat.ScreenLighting." + std::to_string(i) + (ultra ? ".Ultra" : ".High"),
            vertex, std::string(common) + defines + body[i]);
        if (!Programs[i]) throw std::runtime_error("Screen lighting shader unavailable");
    }

    void Evaluate(const Ref<Framebuffer>& opaqueMRT, bool ultra, bool ao, bool realtimeGI = false)
    {
        auto& api = RenderCommand::GetRendererAPI();
        const glm::uvec2 size{ opaqueMRT->GetSpecification().Width, opaqueMRT->GetSpecification().Height };
        auto work = ultra ? size : (size + 1u) / 2u;
        if (!ao) { Raw.reset(); Filtered.reset(); }
        if (!realtimeGI) { SSGIRaw.reset(); SSGIFiltered.reset(); }
        DepthLevels = ScreenLightingDepthLevels(size.x, size.y);
        for (int i = DepthLevels; i < 5; ++i) Depth[i].reset();
        auto saved = RenderCommand::CaptureState();

        auto pass = [&](int i, Ref<Framebuffer>& dst, glm::uvec2 extent, FramebufferTextureFormat format) {
            if (!dst) {
                FramebufferSpecification spec;
                spec.Width = extent.x; spec.Height = extent.y; spec.Attachments = { format };
                dst = Framebuffer::Create(spec);
            } else if (dst->GetSpecification().Width != extent.x || dst->GetSpecification().Height != extent.y) {
                if (!dst->Resize(extent.x, extent.y)) throw std::runtime_error("Screen target resize failed");
            }
            if (!dst || dst->GetSpecification().Width != extent.x || dst->GetSpecification().Height != extent.y)
                throw std::runtime_error("Invalid screen lighting target");
            dst->Bind();
            EnsureProgram(i, ultra);
            Programs[i]->Bind();
            api.DrawFullscreenColorPass();
        };

        using Format = FramebufferTextureFormat;
        {
            RenderCommand::ScopedGpuPass gpuPass("GPU ScreenNormalsDepth");
            opaqueMRT->BindColorAttachmentIndex(0, 0);
            opaqueMRT->BindDepthAttachment(1);
            pass(0, Normals, size, Format::RGBA16F);
            auto extent = size;
            for (int i = 0; i < DepthLevels; ++i) {
                (i ? Depth[i - 1] : Normals)->BindColorAttachment(0);
                extent = (extent + 1u) / 2u;
                pass(1, Depth[i], extent, Format::RG16F);
            }
        }
        Normals->BindColorAttachment(2);
        if (ao) {
            RenderCommand::ScopedGpuPass gpuPass("GPU GTAO");
            pass(2, Raw, work, Format::RG16F);
            Raw->BindColorAttachment(0);
            pass(3, Filtered, size, Format::RG16F);
        }
        {
            RenderCommand::ScopedGpuPass gpuPass("GPU SSR");
            opaqueMRT->BindColorAttachmentIndex(0, 0);
            opaqueMRT->BindDepthAttachment(1);
            Normals->BindColorAttachment(2);
            for (int i = 0; i < 5; ++i)
                Depth[std::min(i, DepthLevels - 1)]->BindColorAttachment(3 + i);
            opaqueMRT->BindColorAttachmentIndex(8, 3);
            pass(4, Reflection, work, Format::RGBA16F);
        }
        if (realtimeGI) {
            RenderCommand::ScopedGpuPass gpuPass("GPU SSGI");
            opaqueMRT->BindColorAttachmentIndex(0, 0);
            opaqueMRT->BindDepthAttachment(1);
            Normals->BindColorAttachment(2);
            for (int i = 0; i < 5; ++i)
                Depth[std::min(i, DepthLevels - 1)]->BindColorAttachment(3 + i);
            pass(6, SSGIRaw, work, Format::RGBA16F);
            SSGIRaw->BindColorAttachment(0);
            Normals->BindColorAttachment(2);
            pass(7, SSGIFiltered, work, Format::RGBA16F);
        }
    }

    void RunTargetPass(int i, const Ref<Framebuffer>& dst, bool ultra)
    {
        if (!dst) throw std::runtime_error("RenderGraph transient target unavailable");
        dst->Bind();
        EnsureProgram(i, ultra);
        Programs[i]->Bind();
        RenderCommand::GetRendererAPI().DrawFullscreenColorPass();
    }

    void CompositeTargets(const Ref<Framebuffer>& opaqueMRT, RenderState& target,
                          const Ref<Framebuffer>& normalsTarget,
                          const Ref<Framebuffer>& depthDebugTarget,
                          const Ref<Framebuffer>& aoRawTarget,
                          const Ref<Framebuffer>& aoFilteredTarget,
                          const Ref<Framebuffer>& reflTarget,
                          const Ref<Framebuffer>& ssgiFilteredTarget,
                          bool ultra, int debugView, float aoStrength, float ambientIntensity,
                          const Ref<Framebuffer>& prefilter, const Ref<Texture2D>& whiteTexture,
                          float realtimeGIIntensity = 0.0f)
    {
        RenderCommand::ScopedGpuPass gpuPass("GPU ScreenComposite");
        if (!CompositeUBO)
            CompositeUBO = UniformBuffer::Create(sizeof(glm::vec4), 3);
        const float giWeight = (ssgiFilteredTarget && realtimeGIIntensity > 0.0f) ? realtimeGIIntensity : 0.0f;
        const glm::vec4 params{ float(debugView), std::max(0.0f, aoStrength), std::max(0.0f, ambientIntensity), giWeight };
        CompositeUBO->SetData(&params, sizeof(params));

        target.RestoreTarget();
        opaqueMRT->BindColorAttachmentIndex(0, 0);
        opaqueMRT->BindDepthAttachment(1);
        normalsTarget->BindColorAttachment(2);
        opaqueMRT->BindColorAttachmentIndex(8, 3);
        opaqueMRT->BindColorAttachmentIndex(9, 2);
        auto aoTarget = debugView == 2 ? normalsTarget
                      : debugView == 3 ? depthDebugTarget
                      : debugView == 4 ? aoRawTarget
                      : aoFilteredTarget;
        if (aoTarget) aoTarget->BindColorAttachment(10);
        else whiteTexture->Bind(10);
        reflTarget->BindColorAttachment(11);
        if (prefilter) prefilter->BindColorAttachment(12);
        else whiteTexture->Bind(12);
        if (ssgiFilteredTarget && giWeight > 0.0f) ssgiFilteredTarget->BindColorAttachment(13);
        else whiteTexture->Bind(13);

        EnsureProgram(5, ultra);
        Programs[5]->Bind();
        RenderCommand::DrawFullscreenColorPass();
    }

    void Composite(const Ref<Framebuffer>& opaqueMRT, RenderState& target,
                   bool ultra, int debugView, float aoStrength, float ambientIntensity,
                   const Ref<Framebuffer>& prefilter, const Ref<Texture2D>& whiteTexture,
                   float realtimeGIIntensity = 0.0f)
    {
        CompositeTargets(opaqueMRT, target, Normals, Depth[std::min(2, DepthLevels - 1)],
                         Raw, Filtered, Reflection, SSGIFiltered,
                         ultra, debugView, aoStrength, ambientIntensity,
                         prefilter, whiteTexture, realtimeGIIntensity);
    }
};
