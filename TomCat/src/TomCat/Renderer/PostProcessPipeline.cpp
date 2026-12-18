#include "tcpch.h"
#include "TomCat/Renderer/PostProcessPipeline.h"
#include "TomCat/Renderer/RenderCommand.h"
#include "TomCat/Renderer/RenderGraph.h"
#include "TomCat/Renderer/Renderer3D.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace TomCat {

	namespace {

		Scope<PostProcessPipeline> s_DefaultPipeline;

		constexpr const char* kFullscreenVertexShader = R"(#version 450 core
layout(location=0) out vec2 v_UV;
void main(){vec2 p=vec2((gl_VertexIndex<<1)&2,gl_VertexIndex&2);v_UV=p;gl_Position=vec4(p*2.0-1.0,0,1);}
)";

		constexpr const char* kColorGradeFragmentShader = R"(#version 450 core
layout(location=0) in vec2 v_UV;
layout(location=0) out vec4 o_Color;
layout(binding=0) uniform sampler2D u_Source;
layout(std140,binding=2) uniform ColorGrade { vec4 u_Grade; };
void main(){
    vec4 color=texture(u_Source,v_UV);
    vec3 rgb=color.rgb*exp2(u_Grade.x);
    float luma=dot(rgb,vec3(.2126,.7152,.0722));
    rgb=mix(vec3(luma),rgb,u_Grade.y);
    vec2 d=v_UV*2.0-1.0;
    rgb*=1.0-u_Grade.z*smoothstep(.2,1.4,dot(d,d));
    o_Color=vec4(rgb,color.a);
}
)";

		constexpr const char* kPaletteSwapFragmentShader = R"(#version 450 core
layout(location=0) in vec2 v_UV;
layout(location=0) out vec4 o_Color;
layout(binding=0) uniform sampler2D u_Source;
layout(std140,binding=2) uniform PaletteSwap {
    vec4 u_OldDark,u_OldLight,u_OldPrimary,u_OldSecondary;
    vec4 u_NewDark,u_NewLight,u_NewPrimary,u_NewSecondary;
    vec4 u_Parameters;
};
void main(){
    vec4 color=texture(u_Source,v_UV);
    vec4 replaced=color;
    vec4 tolerance=vec4(max(u_Parameters.x,0.0));
    if (all(lessThanEqual(abs(color-u_OldDark),tolerance))) replaced=u_NewDark;
    if (all(lessThanEqual(abs(color-u_OldLight),tolerance))) replaced=u_NewLight;
    if (all(lessThanEqual(abs(color-u_OldPrimary),tolerance))) replaced=u_NewPrimary;
    if (all(lessThanEqual(abs(color-u_OldSecondary),tolerance))) replaced=u_NewSecondary;
    o_Color=replaced;
}
)";

		constexpr const char* kMaskTransitionFragmentShader = R"(#version 450 core
layout(location=0) in vec2 v_UV;
layout(location=0) out vec4 o_Color;
layout(binding=0) uniform sampler2D u_Source;
layout(binding=1) uniform sampler2D u_Mask;
layout(std140,binding=2) uniform MaskTransition {
    vec4 u_Parameters;
    vec4 u_Cover;
};
void main(){
    vec4 source=texture(u_Source,v_UV);
    float masked=texture(u_Mask,v_UV).a;
    float cover=u_Parameters.x<=0.0 ? 0.0 : step(masked,u_Parameters.x);
    float progress = u_Parameters.x;
    if (u_Parameters.y > 0.5) {
        vec2 size = vec2(textureSize(u_Source, 0));
        vec2 p = (v_UV - 0.5) * vec2(size.x / size.y, 1.0);
        float angle = progress * 6.2831853;
        float c = cos(angle), s = sin(angle);
        vec2 uv = mat2(c,-s,s,c) * p / max(0.0001,2.0*(1.0-progress)) + 0.5;
        cover = progress >= 1.0 || any(lessThan(uv,vec2(0))) || any(greaterThan(uv,vec2(1))) ? 1.0 : 1.0-texture(u_Mask,uv).a;
    }
    o_Color=mix(source,u_Cover,cover);
}
)";

		bool IsFiniteVec4(const glm::vec4& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y)
				&& std::isfinite(value.z) && std::isfinite(value.w);
		}

	} // namespace

	void PostProcessPipeline::PassResources::Reset()
	{
		ShaderProgram.reset();
		ParametersBuffer.reset();
		CopyTarget.reset();
	}

	PostProcessPipeline::PostProcessPipeline(RendererAPI& rendererAPI)
		: m_RendererAPI(rendererAPI)
	{
	}

	PostProcessPipeline::~PostProcessPipeline()
	{
		Release();
	}

	void PostProcessPipeline::ResetTemporalHistory()
	{
		for (auto& [key, slot] : m_HistorySlots)
		{
			slot.HasTemporal = false;
			slot.HasVolFog = false;
			slot.PingPong = 0;
			slot.Extent = { 0, 0 };
		}
	}

	void PostProcessPipeline::ResetTemporalHistory(uint64_t cameraKey)
	{
		auto it = m_HistorySlots.find(cameraKey);
		if (it != m_HistorySlots.end())
		{
			it->second.HasTemporal = false;
			it->second.HasVolFog = false;
			it->second.PingPong = 0;
			it->second.Extent = { 0, 0 };
		}
	}

	void PostProcessPipeline::Release()
	{
        m_HDRShaders={}; m_HDRParameters.reset(); m_AO.reset(); m_FilteredAO.reset(); m_Tone.reset(); m_Stylized.reset();
        m_HistorySlots.clear(); m_HistoryTick = 0; m_VolFogComposite.reset();
        m_BloomDown={}; m_BloomUp={}; m_WhiteAO.reset(); m_BlackBloom.reset();
		m_ColorGrade.Reset();
		m_PaletteSwap.Reset();
		m_MaskTransition.Reset();
	}

	bool PostProcessPipeline::ExecutePass(PassResources& pass,
		const char* shaderName,
		const char* fragmentSource,
		TextureFilterMode copyFilter,
		const void* uniformData,
		uint32_t uniformSize,
		const Ref<Texture2D>& auxiliaryTexture)
	{
		if (!shaderName || !fragmentSource)
			return false;
		if (uniformSize > 0 && !uniformData)
			return false;

		Scope<RenderState> state = m_RendererAPI.CaptureState();

		if (!pass.ShaderProgram)
			pass.ShaderProgram = Shader::Create(shaderName, kFullscreenVertexShader, fragmentSource);
		if (!pass.ShaderProgram)
			return false;

		if (uniformSize > 0)
		{
			if (!pass.ParametersBuffer)
				pass.ParametersBuffer = UniformBuffer::Create(uniformSize, ParametersUniformBinding);
			if (!pass.ParametersBuffer)
				return false;
		}

		if (!pass.CopyTarget)
			pass.CopyTarget = m_RendererAPI.CreateColorTargetCopy(copyFilter);
		if (!pass.CopyTarget || !pass.CopyTarget->CaptureCurrentTarget())
			return false;

		pass.CopyTarget->Bind(0);
		if (auxiliaryTexture)
			auxiliaryTexture->Bind(1);

		pass.ShaderProgram->Bind();
		if (uniformSize > 0)
			pass.ParametersBuffer->SetData(uniformData, uniformSize);

		m_RendererAPI.DrawFullscreenColorPass();
		return true;
	}

    void PostProcessPipeline::Apply3D(RenderState& target, const glm::mat4& vp,const glm::mat4& inverseVP,
        float exposure,float saturation,float bloomStrength,float aoStrength,
        const Stylized3DSettings& stylized)
    {
        TC_PROFILE_SCOPE("HDR 3D post-processing");
        const auto size=m_RendererAPI.GetViewportSize();
        if(!size.x || !size.y) return;
        // Per-camera/viewport isolated temporal history slot (evicts least-recently-used beyond kMaxHistorySlots).
        ++m_HistoryTick;
        if (!m_HistorySlots.contains(stylized.CameraHistoryKey) && m_HistorySlots.size() >= kMaxHistorySlots) {
            auto oldest = std::min_element(m_HistorySlots.begin(), m_HistorySlots.end(),
                [](const auto& a, const auto& b) { return a.second.LastUsedTick < b.second.LastUsedTick; });
            if (oldest != m_HistorySlots.end()) m_HistorySlots.erase(oldest);
        }
        auto& hist = m_HistorySlots[stylized.CameraHistoryKey];
        hist.LastUsedTick = m_HistoryTick;
        if (hist.Extent != size || hist.AntiAliasingMode != stylized.AntiAliasingMode) {
            hist.HasTemporal = false;
            hist.HasVolFog = false;
            hist.PingPong = 0;
            hist.Extent = size;
            hist.AntiAliasingMode = stylized.AntiAliasingMode;
        }
        const bool useVolFog = stylized.VolumetricFogEnabled && stylized.VolFogDensity > 0.0f;
        const bool useTAA = stylized.AntiAliasingMode == 1 || stylized.AntiAliasingMode == 2;
        const bool useTSR = stylized.AntiAliasingMode == 2;
        const glm::mat4 prevVP = (hist.HasTemporal || hist.HasVolFog) ? hist.PrevVP : vp;

        struct Params {
            glm::mat4 VP, InverseVP, PrevVP;
            glm::vec4 Settings;
            glm::vec4 FogColorStart;
            glm::vec4 OutlineColorThick;
            glm::vec4 StylizedParams; // x=fogEnabled, y=fogEnd, z=outlineDepthSens, w=outlineNormalSens
            glm::vec4 CameraPosition;
            glm::vec4 VolFogAlbedoDensity; // rgb=albedo, w=density
            glm::vec4 VolFogParams;        // x=anisotropy, y=maxDist, z=temporalBlend, w=historyValid
            glm::vec4 LightDirIntensity;   // xyz=lightDir, w=frameIndex
            glm::vec4 LightColorTemp;      // rgb=lightCol, w=taaBlend
            glm::vec4 TemporalParams;      // x=taaValid, y=tsrSharpness, z=aaMode, w=0
        } params{
            vp, inverseVP, prevVP,
            { exposure, saturation, bloomStrength, aoStrength },
            { stylized.FogColor.r, stylized.FogColor.g, stylized.FogColor.b, stylized.FogStart },
            { stylized.OutlineColor.r, stylized.OutlineColor.g, stylized.OutlineColor.b, stylized.OutlineEnabled ? std::max(0.5f, stylized.OutlineThickness) : 0.0f },
            { stylized.FogEnabled ? 1.0f : 0.0f, std::max(stylized.FogEnd, stylized.FogStart + 0.01f), stylized.OutlineDepthSensitivity, stylized.OutlineNormalSensitivity },
            { stylized.CameraPosition.x, stylized.CameraPosition.y, stylized.CameraPosition.z, 1.0f },
            { stylized.VolFogAlbedo.r, stylized.VolFogAlbedo.g, stylized.VolFogAlbedo.b, std::max(0.0f, stylized.VolFogDensity) },
            { std::clamp(stylized.VolFogAnisotropy, -0.9f, 0.9f), std::max(0.1f, stylized.VolFogMaxDistance),
              std::clamp(stylized.VolFogTemporalBlend, 0.0f, 0.97f), hist.HasVolFog ? 1.0f : 0.0f },
            { stylized.PrimaryLightDir.x, stylized.PrimaryLightDir.y, stylized.PrimaryLightDir.z, static_cast<float>(stylized.FrameIndex & 255u) },
            { stylized.PrimaryLightColor.r, stylized.PrimaryLightColor.g, stylized.PrimaryLightColor.b, std::clamp(stylized.TemporalBlend, 0.0f, 0.97f) },
            { hist.HasTemporal ? 1.0f : 0.0f, useTSR ? std::clamp(stylized.Sharpness, 0.0f, 1.0f) : 0.0f, static_cast<float>(stylized.AntiAliasingMode), 0.0f }
        };
        if(!m_HDRParameters) m_HDRParameters=UniformBuffer::Create(sizeof(params),2);
        m_HDRParameters->SetData(&params,sizeof(params));
        auto resize=[](Ref<Framebuffer>& fb,glm::uvec2 extent,FramebufferTextureFormat format) {
            if(!fb) {
                FramebufferSpecification spec;spec.Width=extent.x;spec.Height=extent.y;spec.Attachments={format};
                fb=Framebuffer::Create(spec);
            } else if(fb->GetSpecification().Width!=extent.x || fb->GetSpecification().Height!=extent.y)
                fb->Resize(extent.x,extent.y);
        };
        const bool useAO = aoStrength > 0.f;
        const bool useBloom = bloomStrength > 0.f;
        const bool useStylized = stylized.FogEnabled || stylized.OutlineEnabled;
        const auto half = glm::max(glm::uvec2(1), (size+1u)/2u);
        resize(m_Tone, size, FramebufferTextureFormat::RGBA8);
        static const char* common=R"GLSL(#version 450 core
layout(location=0) in vec2 v_UV;layout(location=0) out vec4 color;
layout(std140,binding=2) uniform HDRParams {
 mat4 vp,invVP,prevVP;
 vec4 settings;
 vec4 fogColorStart;
 vec4 outlineColorThick;
 vec4 stylizedParams;
 vec4 cameraPosition;
 vec4 volFogAlbedoDensity;
 vec4 volFogParams;
 vec4 lightDirFrame;
 vec4 lightColorTemp;
 vec4 temporalParams;
};
vec2 bounded(sampler2D t,vec2 uv){vec2 h=0.5/vec2(textureSize(t,0));return clamp(uv,h,1.0-h);}
vec3 rgb(sampler2D t,vec2 uv){return texture(t,bounded(t,uv)).rgb;}
float luma(vec3 c){return dot(c,vec3(.2126,.7152,.0722));}
vec3 rgbToYCoCg(vec3 c){return vec3(.25*c.r+.5*c.g+.25*c.b, .5*c.r-.5*c.b, -.25*c.r+.5*c.g-.25*c.b);}
vec3 yCoCgToRgb(vec3 y){return vec3(y.x+y.y-y.z, y.x+y.z, y.x-y.y-y.z);}
)GLSL";
        static const char* bodies[]={
R"GLSL(layout(binding=1) uniform sampler2D depthTex;
vec3 position(vec2 uv,float d){vec4 p=invVP*vec4(uv*2.-1.,d*2.-1.,1);return p.xyz/p.w;}
void main(){
 float d=texture(depthTex,v_UV).r;vec3 p=position(v_UV,d);
 vec3 n=cross(dFdx(p),dFdy(p));float n2=dot(n,n);
 if(d>=.999999 || n2<1e-15){color=vec4(1,d,0,1);return;}
 n*=inversesqrt(n2);
 if(dot(n,position(v_UV,0.)-p)<0.) n=-n;
 vec3 t=normalize(cross(abs(n.z)<.99?vec3(0,0,1):vec3(0,1,0),n)),b=cross(n,t);
 ivec2 tile=ivec2(gl_FragCoord.xy)%4;
 float offset=6.2831853*fract((float(tile.x+4*tile.y)+.5)*.618034), occ=0.;
 for(int i=0;i<16;i++){
  float f=(float(i)+.5)/16.,a=float(i)*2.399963+offset;
  vec3 dir=(t*cos(a)+b*sin(a))*sqrt(f)+n*sqrt(1.-f);
  vec3 q=p+dir*mix(.04,.65,f*f);
  vec4 c=vp*vec4(q,1);if(c.w<=0.)continue;
  vec3 uvz=c.xyz/c.w*.5+.5;if(any(lessThan(uvz,vec3(0)))||any(greaterThan(uvz,vec3(1))))continue;
  float surface=texture(depthTex,uvz.xy).r;
  if(surface>=uvz.z) continue;
  vec3 nearest=position(uvz.xy,surface);
  if(dot(nearest-p,n)>.012) occ+=1.-smoothstep(.1,.65,length(nearest-p));
 }
 color=vec4(1.-settings.w*occ/16.,d,0,1);
})GLSL",
R"GLSL(layout(binding=0) uniform sampler2D sourceTex;
void main(){vec2 px=1./vec2(textureSize(sourceTex,0));float center=rgb(sourceTex,v_UV).g,sum=0.,w=0.;
 if(center>=1.){color=vec4(1.,center,0,1);return;}
 for(int y=-2;y<=2;y++)for(int x=-2;x<=2;x++){
 vec2 v=rgb(sourceTex,v_UV+vec2(x,y)*px).rg;
 float k=exp(-.28*float(x*x+y*y)-abs(center-v.y)*1000.);sum+=k*v.x;w+=k;
 }color=vec4(sum/w,center,0,1);})GLSL",
R"GLSL(layout(binding=0) uniform sampler2D sourceTex;
void main(){vec3 sum=vec3(0);float weight=0.;vec2 px=1./vec2(textureSize(sourceTex,0));
 for(int y=0;y<2;y++)for(int x=0;x<2;x++){
 vec3 c=rgb(sourceTex,v_UV+(vec2(x,y)-.5)*px);
 if(settings.z<0.)c*=max(luma(c)-1.,0.)/max(luma(c),.0001);
 float k=1./(1.+luma(c));sum+=k*c;weight+=k;}
 color=vec4(sum/weight,1);})GLSL",
R"GLSL(layout(binding=0) uniform sampler2D sourceTex;layout(binding=1) uniform sampler2D coarse;
void main(){vec2 px=1./vec2(textureSize(coarse,0));vec3 tent=vec3(0);
 for(int y=-1;y<=1;y++)for(int x=-1;x<=1;x++)
 tent+=float((2-abs(x))*(2-abs(y)))*rgb(coarse,v_UV+vec2(x,y)*px);
 color=vec4(rgb(sourceTex,v_UV)+tent/16.,1);})GLSL",
R"GLSL(layout(binding=0) uniform sampler2D sourceTex;layout(binding=1) uniform sampler2D bloom;
layout(binding=2) uniform sampler2D ao;
void main(){vec4 scene=texture(sourceTex,v_UV);vec3 c=max(vec3(0),(scene.rgb*rgb(ao,v_UV).r+rgb(bloom,v_UV)*settings.z)*settings.x);
 c=clamp((c*(2.51*c+.03))/(c*(2.43*c+.59)+.14),0.,1.);
 c=mix(vec3(luma(c)),c,settings.y);color=vec4(pow(clamp(c,0.,1.),vec3(1./2.2)),scene.a);})GLSL",
R"GLSL(layout(binding=0) uniform sampler2D sourceTex;
void main(){vec2 px=1./vec2(textureSize(sourceTex,0));vec4 center=texture(sourceTex,v_UV);vec3 c=center.rgb;
 float nw=luma(rgb(sourceTex,v_UV-px)),ne=luma(rgb(sourceTex,v_UV+px*vec2(1,-1)));
 float sw=luma(rgb(sourceTex,v_UV+px*vec2(-1,1))),se=luma(rgb(sourceTex,v_UV+px));
 float lo=min(luma(c),min(min(nw,ne),min(sw,se))),hi=max(luma(c),max(max(nw,ne),max(sw,se)));
 if(hi-lo<max(.0312,hi*.125)){color=center;return;}
 vec2 dir=vec2(sw+se-nw-ne,nw+sw-ne-se);
 dir=clamp(dir/(min(abs(dir.x),abs(dir.y))+max(.0078125,(nw+ne+sw+se)/32.)),-8.,8.)*px;
 vec3 a=.5*(rgb(sourceTex,v_UV-dir/6.)+rgb(sourceTex,v_UV+dir/6.));
 vec3 b=.5*a+.25*(rgb(sourceTex,v_UV-.5*dir)+rgb(sourceTex,v_UV+.5*dir));
 color=vec4(luma(b)<lo||luma(b)>hi?a:b,center.a);})GLSL",
R"GLSL(layout(binding=0) uniform sampler2D sourceTex;layout(binding=1) uniform sampler2D depthTex;
vec3 posAt(vec2 uv, out float rawD){
 rawD=texture(depthTex,bounded(depthTex,uv)).r;
 vec4 p=invVP*vec4(uv*2.-1.,rawD*2.-1.,1.);
 return abs(p.w)>1e-6 ? p.xyz/p.w : cameraPosition.xyz;
}
void main(){
 vec4 scene=texture(sourceTex,v_UV);
 vec3 c=scene.rgb;
 vec2 px=1./vec2(textureSize(depthTex,0));
 float dCenter=1.0;
 vec3 pCenter=posAt(v_UV, dCenter);
 float distCenter=length(pCenter-cameraPosition.xyz);
 if(stylizedParams.x>0.5 && dCenter<0.999999){
  float fog=clamp((distCenter-fogColorStart.w)/max(stylizedParams.y-fogColorStart.w,0.01),0.,1.);
  c=mix(c,fogColorStart.rgb,fog);
 }
 if(outlineColorThick.w>0.1){
  vec2 stepPx=px*outlineColorThick.w;
  float dL,dR,dD,dU;
  vec3 pL=posAt(v_UV+vec2(-stepPx.x,0.),dL);
  vec3 pR=posAt(v_UV+vec2( stepPx.x,0.),dR);
  vec3 pD=posAt(v_UV+vec2(0.,-stepPx.y),dD);
  vec3 pU=posAt(v_UV+vec2(0., stepPx.y),dU);
  float distL=dL<0.999999?length(pL-cameraPosition.xyz):1e4;
  float distR=dR<0.999999?length(pR-cameraPosition.xyz):1e4;
  float distD=dD<0.999999?length(pD-cameraPosition.xyz):1e4;
  float distU=dU<0.999999?length(pU-cameraPosition.xyz):1e4;
  float refDist=max(min(min(distL,distR),min(distD,distU)),0.5);
  float dxDist=abs(distR-distL)/refDist;
  float dyDist=abs(distU-distD)/refDist;
  float depthEdge=sqrt(dxDist*dxDist+dyDist*dyDist)*stylizedParams.z;
  float normalEdge=0.0;
  if(dCenter<0.999999 && dL<0.999999 && dR<0.999999 && dD<0.999999 && dU<0.999999){
   vec3 nA=cross(pR-pCenter,pU-pCenter);
   vec3 nB=cross(pL-pCenter,pD-pCenter);
   float lA=dot(nA,nA), lB=dot(nB,nB);
   if(lA>1e-12 && lB>1e-12){
    nA*=inversesqrt(lA); nB*=inversesqrt(lB);
    normalEdge=length(nA-nB)*stylizedParams.w;
   }
  }
  float edge=clamp(smoothstep(0.15,0.45,max(depthEdge,normalEdge)),0.,1.);
  c=mix(c,outlineColorThick.rgb,edge);
 }
 color=vec4(c,scene.a);
})GLSL",
// 7: Temporal Volumetric Fog Accumulation (reprojects previous-frame scattering + transmittance)
R"GLSL(layout(binding=0) uniform sampler2D prevFogTex;
layout(binding=1) uniform sampler2D depthTex;
void main(){
 float d=texture(depthTex,bounded(depthTex,v_UV)).r;
 vec4 pH=invVP*vec4(v_UV*2.-1.,d*2.-1.,1.);
 vec3 worldPos=abs(pH.w)>1e-6 ? pH.xyz/pH.w : cameraPosition.xyz;
 vec3 delta=worldPos-cameraPosition.xyz;
 float rawDist=length(delta);
 float maxDist=max(volFogParams.y,0.1);
 float dist=(d>=0.999999) ? maxDist : min(rawDist,maxDist);
 vec3 viewDir=rawDist>1e-4 ? delta/rawDist : vec3(0,0,-1);
 float g=volFogParams.x;
 vec3 lightDir=normalize(-lightDirFrame.xyz);
 float cosT=dot(viewDir,lightDir);
 float denom=max(1.0+g*g-2.0*g*cosT,0.05);
 float phase=(1.0-g*g)/(12.5663706*pow(denom,1.5));
 float jitter=fract(sin(dot(gl_FragCoord.xy+lightDirFrame.w,vec2(12.9898,78.233)))*43758.5453);
 float trans=1.0;
 vec3 scatter=vec3(0.0);
 const int STEPS=8;
 float stepLen=dist/float(STEPS);
 for(int i=0;i<STEPS;++i){
  float t=(float(i)+jitter)*stepLen;
  vec3 sp=cameraPosition.xyz+viewDir*t;
  float hFactor=exp(-max(0.0,sp.y)*0.04);
  float sigma=volFogAlbedoDensity.w*hFactor;
  float stepTrans=exp(-sigma*stepLen);
  vec3 inS=volFogAlbedoDensity.rgb*(vec3(0.35)+lightColorTemp.rgb*(0.25+phase*2.2))*(1.0-stepTrans);
  scatter+=trans*inS;
  trans*=stepTrans;
 }
 vec4 curr=vec4(scatter,trans);
 if(volFogParams.w>0.5){
  vec4 prevClip=prevVP*vec4(worldPos,1.0);
  if(prevClip.w>1e-4){
   vec2 prevUV=prevClip.xy/prevClip.w*0.5+0.5;
   if(all(greaterThanEqual(prevUV,vec2(0.0))) && all(lessThanEqual(prevUV,vec2(1.0)))){
    vec4 hist=texture(prevFogTex,bounded(prevFogTex,prevUV));
    float disocc=abs(hist.a-curr.a);
    float w=volFogParams.z*(1.0-smoothstep(0.15,0.45,disocc));
    curr=mix(curr,hist,w);
   }
  }
 }
 color=curr;
})GLSL",
// 8: Composite Temporal Volumetric Fog over tone-mapped color
R"GLSL(layout(binding=0) uniform sampler2D sourceTex;
layout(binding=1) uniform sampler2D fogTex;
void main(){
 vec4 scene=texture(sourceTex,v_UV);
 vec4 fog=texture(fogTex,bounded(fogTex,v_UV));
 vec3 outCol=scene.rgb*clamp(fog.a,0.0,1.0)+max(fog.rgb,vec3(0.0));
 color=vec4(clamp(outCol,0.0,1.0),scene.a);
})GLSL",
// 9: TAA / TSR Temporal Resolve (depth reprojection + 3x3 YCoCg variance clamp + optional TSR RCAS sharpen)
R"GLSL(layout(binding=0) uniform sampler2D currTex;
layout(binding=1) uniform sampler2D histTex;
layout(binding=2) uniform sampler2D depthTex;
void main(){
 vec2 px=1.0/vec2(textureSize(currTex,0));
 vec4 curr=texture(currTex,v_UV);
 vec3 m1=vec3(0.0), m2=vec3(0.0);
 for(int y=-1;y<=1;++y) for(int x=-1;x<=1;++x){
  vec3 c=rgbToYCoCg(rgb(currTex,v_UV+vec2(x,y)*px));
  m1+=c; m2+=c*c;
 }
 vec3 mean=m1/9.0;
 vec3 sigma=sqrt(max(m2/9.0-mean*mean,vec3(0.0)));
 float gamma=1.25;
 vec3 boxMin=mean-gamma*sigma;
 vec3 boxMax=mean+gamma*sigma;
 vec3 resolved=curr.rgb;
 if(temporalParams.x>0.5){
  float d=texture(depthTex,bounded(depthTex,v_UV)).r;
  vec4 pH=invVP*vec4(v_UV*2.-1.,d*2.-1.,1.);
  vec3 worldPos=abs(pH.w)>1e-6 ? pH.xyz/pH.w : cameraPosition.xyz;
  vec4 prevClip=prevVP*vec4(worldPos,1.0);
  if(prevClip.w>1e-4){
   vec2 prevUV=prevClip.xy/prevClip.w*0.5+0.5;
   if(all(greaterThanEqual(prevUV,vec2(0.0))) && all(lessThanEqual(prevUV,vec2(1.0)))){
    vec3 histY=clamp(rgbToYCoCg(rgb(histTex,prevUV)),boxMin,boxMax);
    vec3 histRgb=clamp(yCoCgToRgb(histY),0.0,1.0);
    resolved=mix(curr.rgb,histRgb,lightColorTemp.w);
   }
  }
 }
 if(temporalParams.y>0.01){
  vec3 n=rgb(currTex,v_UV+vec2(0,px.y)), s=rgb(currTex,v_UV-vec2(0,px.y));
  vec3 e=rgb(currTex,v_UV+vec2(px.x,0)), w=rgb(currTex,v_UV-vec2(px.x,0));
  vec3 minC=min(resolved,min(min(n,s),min(e,w)));
  vec3 maxC=max(resolved,max(max(n,s),max(e,w)));
  vec3 sharp=resolved+(resolved-0.25*(n+s+e+w))*temporalParams.y;
  resolved=clamp(sharp,minC,maxC);
 }
 color=vec4(clamp(resolved,0.0,1.0),curr.a);
})GLSL"};
        static const char* names[]={"SSAO","BilateralAO","BloomDown","BloomUp","ToneMap","FXAA","Stylized3D","TemporalVolFog","CompositeVolFog","TemporalAA"};
        auto draw=[&](size_t i,const Ref<Framebuffer>& destination) {
            if(destination) destination->Bind(); else target.RestoreTarget();
            if(!m_HDRShaders[i]) m_HDRShaders[i]=Shader::Create(std::string("TomCat.HDR.")+names[i],kFullscreenVertexShader,std::string(common)+bodies[i]);
            m_HDRShaders[i]->Bind();
            m_RendererAPI.DrawFullscreenColorPass();
        };
        // Persistent history and resized attachments are owned by this pipeline.
        // Capture input refs by value because graph execution follows setup.
        RenderGraph graph;
        std::unordered_map<Framebuffer*,RGResourceHandle> handles;
        const bool deferred = Renderer3D::IsUsingRenderGraph();
        const auto hdr = graph.ImportTexture("HDRSource",nullptr,{size.x,size.y});
        auto pass = [&](int index, Ref<Framebuffer> dest, bool needsHDR,
                        std::initializer_list<Ref<Framebuffer>> inputs, auto bind) {
            auto run = [&,bind,dest,index] { bind(); draw(index,dest); };
            if (!deferred) { run(); return; }
            graph.AddPass(names[index],[&](RGPassBuilder& builder) {
                if (needsHDR) builder.Read(hdr);
                for (const auto& src:inputs) {
                    if (!src) continue;
                    auto& h = handles[src.get()];
                    if (!h.IsValid()) h = graph.ImportTexture("PreviousHistory",src,{0,0,FramebufferTextureFormat::RGBA16F,1,true});
                    builder.Read(h);
                }
                auto& out = handles[dest.get()];
                if (!out.IsValid()) out = graph.ImportTexture(dest ? names[index] : "Display",dest);
                out = builder.Write(out);
                builder.SetExecute([run](const RGPassContext&) { run(); });
            });
        };
        if (useAO) {
            resize(m_AO, half, FramebufferTextureFormat::RG16F);
            resize(m_FilteredAO, half, FramebufferTextureFormat::RG16F);
            pass(0,m_AO,true,{},[&]{ target.BindHdrSource(0,1); });
            pass(1,m_FilteredAO,false,{m_AO},[&]{ m_AO->BindColorAttachment(0); });
        }
        if (useBloom) {
            auto extent = half;
            for (size_t i=0; i<m_BloomDown.size(); ++i) {
                resize(m_BloomDown[i], extent, FramebufferTextureFormat::RGBA16F);
                if (i<m_BloomUp.size()) resize(m_BloomUp[i], extent, FramebufferTextureFormat::RGBA16F);
                extent=glm::max(glm::uvec2(1),(extent+1u)/2u);
            }
            pass(2,m_BloomDown.front(),true,{},[&]{
                target.BindHdrSource(0,1);
                params.Settings.z=-1.f; m_HDRParameters->SetData(&params,sizeof(params));
            });
            for(size_t i=1;i<m_BloomDown.size();++i) {
                pass(2,m_BloomDown[i],false,{m_BloomDown[i-1]},[&,i]{
                    if (i==1) { params.Settings.z=bloomStrength; m_HDRParameters->SetData(&params,sizeof(params)); }
                    m_BloomDown[i-1]->BindColorAttachment(0);
                });
            }
            auto lower=m_BloomDown.back();
            for(size_t i=m_BloomUp.size();i-- > 0;) {
                pass(3,m_BloomUp[i],false,{m_BloomDown[i],lower},[&,i,lower]{
                    m_BloomDown[i]->BindColorAttachment(0); lower->BindColorAttachment(1);
                });
                lower=m_BloomUp[i];
            }
        }
        auto bindSolid = [](Ref<Texture2D>& texture, uint32_t rgba, uint32_t slot) {
            if (!texture) {
                texture = Texture2D::Create(1,1);
                texture->SetData(&rgba,sizeof(rgba));
            }
            texture->Bind(slot);
        };
        pass(4,m_Tone,true,{useBloom ? m_BloomUp.front() : nullptr,useAO ? m_FilteredAO : nullptr},[&]{
            target.BindHdrSource(0,1);
            if (useBloom) m_BloomUp.front()->BindColorAttachment(1);
            else bindSolid(m_BlackBloom, 0xff000000u, 1);
            if (useAO) m_FilteredAO->BindColorAttachment(2);
            else bindSolid(m_WhiteAO, 0xffffffffu, 2);
        });
        Ref<Framebuffer> currentSource = m_Tone;
        const uint32_t currIdx = hist.PingPong & 1u;
        const uint32_t prevIdx = 1u - currIdx;
        if (useVolFog) {
            resize(hist.VolFogHistory[0], half, FramebufferTextureFormat::RGBA16F);
            resize(hist.VolFogHistory[1], half, FramebufferTextureFormat::RGBA16F);
            resize(m_VolFogComposite, size, FramebufferTextureFormat::RGBA8);
            pass(7,hist.VolFogHistory[currIdx],true,{hist.HasVolFog ? hist.VolFogHistory[prevIdx] : nullptr},[&]{
                target.BindHdrSource(0, 1);
                if (hist.HasVolFog) hist.VolFogHistory[prevIdx]->BindColorAttachment(0);
                else bindSolid(m_BlackBloom, 0xffffffffu, 0);
            });
            pass(8,m_VolFogComposite,false,{currentSource,hist.VolFogHistory[currIdx]},[&,currentSource]{
                currentSource->BindColorAttachment(0);
                hist.VolFogHistory[currIdx]->BindColorAttachment(1);
            });
            currentSource = m_VolFogComposite;
        }
        if (useStylized) {
            resize(m_Stylized, size, FramebufferTextureFormat::RGBA8);
            pass(6,m_Stylized,true,{currentSource},[&,currentSource]{
                target.BindHdrSource(0, 1);
                currentSource->BindColorAttachment(0);
            });
            currentSource = m_Stylized;
        }
        if (useTAA) {
            resize(hist.TemporalHistory[0], size, FramebufferTextureFormat::RGBA8);
            resize(hist.TemporalHistory[1], size, FramebufferTextureFormat::RGBA8);
            pass(9,hist.TemporalHistory[currIdx],true,{currentSource,hist.HasTemporal ? hist.TemporalHistory[prevIdx] : nullptr},[&,currentSource]{
                target.BindHdrSource(0, 2);
                currentSource->BindColorAttachment(0);
                (hist.HasTemporal ? hist.TemporalHistory[prevIdx] : currentSource)->BindColorAttachment(1);
            });
            currentSource=hist.TemporalHistory[currIdx];
        }
        pass(5,nullptr,false,{currentSource},[currentSource]{ currentSource->BindColorAttachment(0); });
        if (deferred) {
            std::string reason;
            if (!graph.Compile(&reason) || !graph.Execute())
                throw std::runtime_error("HDR graph failed: "+reason);
        }
        hist.HasVolFog = useVolFog;
        hist.HasTemporal = useTAA;
        hist.PrevVP = vp;
        hist.PingPong = prevIdx;
    }

	void PostProcessPipeline::ApplyColorGrade(float exposure, float saturation, float vignette)
	{
		if (!std::isfinite(exposure) || !std::isfinite(saturation) || !std::isfinite(vignette))
			return;
		if (exposure == 0.0f && saturation == 1.0f && vignette == 0.0f)
			return;

		const glm::vec4 grade{
			std::clamp(exposure, -10.0f, 10.0f),
			std::clamp(saturation, 0.0f, 2.0f),
			std::clamp(vignette, 0.0f, 1.0f),
			0.0f
		};
		ExecutePass(m_ColorGrade, "TomCat.ColorGrade", kColorGradeFragmentShader,
			TextureFilterMode::Linear, &grade, static_cast<uint32_t>(sizeof(grade)));
	}

	void PostProcessPipeline::ApplyPaletteSwap(const glm::vec4 (&oldColors)[4],
		const glm::vec4 (&newColors)[4], float threshold)
	{
		for (int index = 0; index < 4; ++index)
		{
			if (!IsFiniteVec4(oldColors[index]) || !IsFiniteVec4(newColors[index]))
				return;
		}
		if (!std::isfinite(threshold))
			return;

		const std::array<glm::vec4, 9> payload = {
			oldColors[0], oldColors[1], oldColors[2], oldColors[3],
			newColors[0], newColors[1], newColors[2], newColors[3],
			glm::vec4(std::clamp(threshold, 0.0f, 1.0f), 0.0f, 0.0f, 0.0f)
		};
		// Exact palette matching requires undeformed source pixels.
		ExecutePass(m_PaletteSwap, "TomCat.PaletteSwap", kPaletteSwapFragmentShader,
			TextureFilterMode::Nearest, payload.data(),
			static_cast<uint32_t>(payload.size() * sizeof(glm::vec4)));
	}

	void PostProcessPipeline::ApplyMaskTransition(const Ref<Texture2D>& mask,
		float progress, const glm::vec4& coverColor, bool rotatingIris)
	{
		if (!mask || !mask->IsLoaded())
			return;
		if (!std::isfinite(progress) || !IsFiniteVec4(coverColor))
			return;

		// Progress 0 leaves the target untouched, matching the neutral grade.
		const float clampedProgress = std::clamp(progress, 0.0f, 1.0f);
		if (clampedProgress <= 0.0f)
			return;

		const std::array<glm::vec4, 2> payload = {
			glm::vec4(clampedProgress, rotatingIris ? 1.0f : 0.0f, 0.0f, 0.0f),
			coverColor
		};
		ExecutePass(m_MaskTransition, "TomCat.MaskTransition", kMaskTransitionFragmentShader,
			TextureFilterMode::Linear, payload.data(),
			static_cast<uint32_t>(payload.size() * sizeof(glm::vec4)), mask);
	}

	void PostProcessPipeline::Init()
	{
		s_DefaultPipeline.reset();
		if (RenderCommand::HasRendererAPI())
			s_DefaultPipeline = CreateScope<PostProcessPipeline>(RenderCommand::GetRendererAPI());
	}

	void PostProcessPipeline::Shutdown()
	{
		s_DefaultPipeline.reset();
	}

	PostProcessPipeline& PostProcessPipeline::Get()
	{
		if (!s_DefaultPipeline)
		{
			TC_Core_Assert(RenderCommand::HasRendererAPI(),
				"PostProcessPipeline requires an initialized RenderCommand/RendererAPI");
			s_DefaultPipeline = CreateScope<PostProcessPipeline>(RenderCommand::GetRendererAPI());
		}
		return *s_DefaultPipeline;
	}

}
