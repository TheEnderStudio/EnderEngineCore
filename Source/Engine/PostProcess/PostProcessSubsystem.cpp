#include <PostProcess/PostProcessSubsystem.hpp>
#include <Rendering/RenderSelfCheck.hpp>
#include <Core/Log.hpp>
#include "DepthNormalPass.hpp"
#include <PostProcess/PostFXShared.hpp>
#include <PostProcess/TemporalAAEffect.hpp>
#include <PostProcess/DofEffect.hpp>
#include <Rendering/RenderSubsystem.hpp>
#include <glm/gtc/matrix_inverse.hpp>

#include <DiligentCore/Graphics/GraphicsEngine/interface/RenderDevice.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/DeviceContext.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/SwapChain.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/PipelineState.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Texture.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Shader.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/GraphicsTypes.h>
#include <DiligentCore/Common/interface/RefCntAutoPtr.hpp>

namespace D = Diligent;

EE_NAMESPACE_POSTPROCESS_BEGIN

static const char* g_FS_VS = R"(
struct VSOut { float4 Pos : SV_POSITION; float2 UV : TEXCOORD0; };
VSOut main(uint vid : SV_VertexID) {
    VSOut o; float2 uv = float2((vid << 1) & 2, vid & 2);
    o.Pos = float4(uv * float2(2.0,-2.0) + float2(-1.0,1.0), 0.0, 1.0); o.UV = uv; return o;
}
)";

// Auto exposure: one thread group reduces the HDR image to an average luminance, adapts it
// towards a target over time and writes the resulting exposure into a 1x1 texture that the
// tone map multiplies in. No CPU readback: the previous exposure lives in a 1x1 texture, which
// is ping-ponged by the caller.
static const char* g_AutoExposureCS = R"(
Texture2D<float4>   g_HDR        : register(t0);
SamplerState        g_Sampler    : register(s0);
Texture2D<float>    g_PrevExposure : register(t1);
RWTexture2D<float>  g_OutExposure  : register(u0);

cbuffer AE : register(b0)
{
    float2 g_Dim;        // source size
    float  g_Dt;         // frame time, seconds
    float  g_Key;        // target middle-grey level
    float  g_SpeedUp;    // adaptation speed when the image gets darker (exposure rises)
    float  g_SpeedDown;  // adaptation speed when the image gets brighter
    float  g_MinExposure;
    float  g_MaxExposure;
    float  g_Bias;       // user exposure compensation, in stops
    float  g_HasHistory; // 1 = adapt from the previous frame, 0 = snap to the target (enable / reset)
};

groupshared float g_Lum[1024];

[numthreads(32, 32, 1)]
void main(uint3 dtid : SV_DispatchThreadID, uint3 gtid : SV_GroupThreadID)
{
    // Every thread samples a 4x4 grid inside its own cell: 1024 threads * 16 samples covers the
    // frame uniformly without looping over individual pixels.
    const float2 cell = 1.0 / 32.0;
    const float2 base = float2(gtid.xy) * cell;
    float sumLog = 0.0;
    [unroll]
    for (int y = 0; y < 4; ++y)
    {
        [unroll]
        for (int x = 0; x < 4; ++x)
        {
            const float2 uv = base + (float2(x, y) + 0.5) / 4.0 * cell;
            const float3 c = g_HDR.SampleLevel(g_Sampler, uv, 0).rgb;
            // Log luminance: the average has to be perceptual, and a bright light source must not
            // dominate the whole frame the way a linear average would let it.
            const float lum = max(dot(c, float3(0.2126, 0.7152, 0.0722)), 1e-4);
            sumLog += log(lum);
        }
    }
    const uint idx = gtid.y * 32 + gtid.x;
    g_Lum[idx] = sumLog;

    GroupMemoryBarrierWithGroupSync();
    for (uint stride = 512; stride > 0; stride >>= 1)
    {
        if (idx < stride) g_Lum[idx] += g_Lum[idx + stride];
        GroupMemoryBarrierWithGroupSync();
    }

    if (idx == 0)
    {
        // The reduction holds the sum of LOG values over all 32*32 threads, each of which
        // accumulated 4*4 = 16 samples: the total is 16384 logs, not 1024. Dividing by the
        // thread count overestimated the mean log luminance 16x, which pushed exp() to ~0 and
        // the target exposure to the upper clamp on every frame.
        const float avgLog = g_Lum[0] / 16384.0;
        const float avgLum = exp(avgLog);
        // "Target exposure" so that the average lands on the key value.
        const float target = clamp(g_Key / max(avgLum, 1e-4), g_MinExposure, g_MaxExposure) * exp2(g_Bias);
        // First frame after enabling/resetting the pass: the ping-pong target holds no valid
        // previous exposure, so snap to the target instead of adapting from uninitialised memory.
        float prev = target;
        if (g_HasHistory > 0.5) prev = g_PrevExposure.Load(int3(0, 0, 0)).x;
        // Exponential adaptation: darkening and brightening eye adaptation have different rates,
        // which is what makes stepping into a dark room feel gradual rather than instant.
        const float speed = (target > prev) ? g_SpeedUp : g_SpeedDown;
        const float blend = 1.0 - exp(-max(g_Dt, 0.0) * max(speed, 0.01));
        g_OutExposure[uint2(0, 0)] = lerp(prev, target, saturate(blend));
    }
}
)";
static const char* g_ToneMapPS = R"(
Texture2D g_HDR : register(t0); SamplerState g_HDR_sampler : register(s0);
// Volumetric scattering: rgb = in-scattering, a = transmittance (Rendering::VolumetricSubsystem).
Texture2D g_Fog : register(t2);
// 1x1 exposure from the auto exposure pass (see g_AutoExposureCS). g_FogParams.z selects it;
// when off the fallback 1x1 white texture makes the multiplier exactly 1.
Texture2D<float> g_AutoExposure : register(t3);
cbuffer PP : register(b0) { uint g_Mode; float g_Exp; float g_Gamma; float g_Vig; float g_Sat; float g_Contrast; float g_BloomI; float g_BloomT; float g_BloomR; float4 g_FogParams; float4 g_SsrParams; float4 g_SsgiParams; };
float3 Reinhard(float3 c) { return c/(1.0+c); }
float3 Uncharted2(float3 c) { float3 a=c*(c*0.15+0.025)+0.004; float3 b=c*(c*0.15+0.5)+1.0; return a/b; }
float3 ACES(float3 c) { float3 a=c*(c*2.51+0.03); float3 b=c*(c*2.43+0.59)+0.14; return saturate(a/b); }
struct PSIn { float4 Pos : SV_POSITION; float2 UV : TEXCOORD0; };
float4 main(PSIn i) : SV_TARGET {
    // Fog first, bloom second: the scattering is part of the scene's radiance, so the
    // scene behind it is attenuated and the in-scattered light is added before the bloom
    // contribution (which was already computed from the unfogged HDR target).
    // Manual exposure times the automatic one (which is 1 when the pass is off), so the slider
    // stays a bias on top of the adaptation instead of fighting it.
    const float autoExposure = (g_FogParams.z > 0.5) ? g_AutoExposure.Load(int3(0, 0, 0)) : 1.0;
    float3 scene = g_HDR.Sample(g_HDR_sampler,i.UV).rgb * g_Exp * autoExposure;
    if (g_FogParams.x > 0.5) {
        const float4 fog = g_Fog.Sample(g_HDR_sampler, i.UV);
        // Debug views (VolumetricConfig::debugMode): replace the image with the medium's own
        // terms and skip the tone curve, so they can be read as linear values.
        if (g_FogParams.y > 0.5) {
            if (g_FogParams.y > 3.5) return float4(fog.rgb, 1.0);              // spot shadow term
            if (g_FogParams.y < 1.5) return float4(fog.rgb, 1.0);              // in-scattering
            if (g_FogParams.y < 2.5) return float4(fog.a, fog.a, fog.a, 1.0);  // transmittance
            return float4(fog.rgb * 0.5 + fog.a, 1.0);                         // both, tinted
        }
        scene = scene * fog.a + fog.rgb;
    }
    float3 c = scene;   // bloom is applied by the BloomEffect layer in the post-process stack
    if(g_Mode==1)c=Reinhard(c);else if(g_Mode==2)c=Uncharted2(c);else if(g_Mode==3)c=ACES(c);
    float lum=dot(c,float3(0.299,0.587,0.114)); c=lerp(float3(lum,lum,lum),c,g_Sat);
    c = (c - 0.5) * g_Contrast + 0.5;
    c=pow(max(c,0.0),1.0/g_Gamma);
    float2 uv=i.UV*2.0-1.0; c*=saturate(1.0-dot(uv,uv)*g_Vig);
    return float4(c,1.0);
}
)";

struct PostProcessSubsystem::Impl {
	D::RefCntAutoPtr<D::IRenderDevice>  dev;
	D::RefCntAutoPtr<D::IDeviceContext> ctx;
	D::RefCntAutoPtr<D::ISwapChain>     sc;

	D::RefCntAutoPtr<D::ITexture>       hdrTex, resTex;
	D::RefCntAutoPtr<D::ITextureView>   hdrRTV, hdrSRV, resRTV, resSRV;

	D::RefCntAutoPtr<D::IPipelineState> psoTM;
	D::RefCntAutoPtr<D::IShaderResourceBinding> srbTM;
	/// Kept for the startup binding check (EE_RENDER_SELF_CHECK): it enumerates the shaders'
	/// resource lists and compares them with what the SRBs actually hold.
	D::RefCntAutoPtr<D::IShader> shaderVS, shaderTM;
	bool selfChecked = false;
	D::RefCntAutoPtr<D::IBuffer>        cbTM;
	/// Volumetric scattering input for the composite (rgb = in-scattering, a = transmittance).
	D::ITextureView* fogSRV = nullptr;
	bool fogEnabled = false;
	/// 1x1 white texture bound to the auto exposure variable until the pass itself is wired, so
	/// the tone map's multiplier is exactly 1 and Diligent has a resource to bind.
	// Auto exposure: two 1x1 R32F textures, ping-ponged. One holds the previous frame's adapted
	// exposure, the other receives this frame's - no CPU readback, so the pass never stalls.
	D::RefCntAutoPtr<D::ITexture> expoTex[2];
	D::RefCntAutoPtr<D::ITextureView> expoSRV[2], expoUAV[2];
	UInt32 expoFlip = 0;
	bool   expoHasHistory = false;
	/// One-shot log: tells "the pass never ran" apart from "the target barely moved".
	bool   expoLogged = false;
	D::RefCntAutoPtr<D::IPipelineState> expoPso;
	D::RefCntAutoPtr<D::IShaderResourceBinding> expoSrb;
	D::RefCntAutoPtr<D::IShader> expoShader;
	D::RefCntAutoPtr<D::IBuffer> expoCb;
	D::RefCntAutoPtr<D::ITexture> whiteTex;
	D::RefCntAutoPtr<D::ITextureView> whiteSRV;
	/// VolumetricConfig::debugMode, uploaded to the composite (0 = composite normally).
	UInt32 fogDebugMode = 0;

	UInt32 w=0, h=0; PostProcessConfig cfg; bool ok=false;
	PostProcessStack stack;
	UInt32 effectFrameIndex = 0;
	// Frame context (the old PostFXChain's remainder): shared DiligentFX context inputs + normals.
	EnderEngine::Rendering::RenderSubsystem* ctxRenderer = nullptr;
	TemporalAAEffect* taa = nullptr;
	DofEffect* dof = nullptr;
	Uptr<DepthNormalPass> normals = std::make_unique<DepthNormalPass>();
	UInt32 lastCtxW = 0, lastCtxH = 0;
	void* lastNormalSRV = nullptr;
	void* lastMotionSRV = nullptr;
	void* effectDepthSRV = nullptr;
	Mat4 effectView = Mat4(1.0f);
	Mat4 effectProj = Mat4(1.0f);
	Vec3 effectCameraPos = Vec3(0.0f);
	Vec2 effectJitterNDC = Vec2(0.0f);

	D::RefCntAutoPtr<D::IShader> mkShader(const char* s, D::SHADER_TYPE t, const char* n) {
		D::ShaderCreateInfo ci; ci.Desc.ShaderType=t; ci.Desc.Name=n; ci.Desc.UseCombinedTextureSamplers=true;
		ci.EntryPoint="main"; ci.SourceLanguage=D::SHADER_SOURCE_LANGUAGE_HLSL; ci.Source=s; ci.SourceLength=(D::Uint32)strlen(s);
		D::RefCntAutoPtr<D::IShader> sh; dev->CreateShader(ci, &sh); return sh;
	}

	D::GraphicsPipelineStateCreateInfo basePSO(const char* name, D::IShader* vs, D::IShader* ps, int nvars, D::ShaderResourceVariableDesc* vars, D::ImmutableSamplerDesc* ims, int nims, UInt8 sampleCount = 1) {
		D::GraphicsPipelineStateCreateInfo ci;
		ci.PSODesc.Name=name; ci.PSODesc.PipelineType=D::PIPELINE_TYPE_GRAPHICS;
		ci.pVS=vs; ci.pPS=ps; ci.GraphicsPipeline.NumRenderTargets=1;
		ci.GraphicsPipeline.RTVFormats[0]=D::TEX_FORMAT_RGBA8_UNORM_SRGB;
		ci.GraphicsPipeline.PrimitiveTopology=D::PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
		ci.GraphicsPipeline.RasterizerDesc.CullMode=D::CULL_MODE_NONE;
		ci.GraphicsPipeline.DepthStencilDesc.DepthEnable=false;
		ci.GraphicsPipeline.SmplDesc.Count = sampleCount;
		ci.PSODesc.ResourceLayout.DefaultVariableType=D::SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
		ci.PSODesc.ResourceLayout.Variables=vars; ci.PSODesc.ResourceLayout.NumVariables=nvars;
		ci.PSODesc.ResourceLayout.ImmutableSamplers=ims; ci.PSODesc.ResourceLayout.NumImmutableSamplers=nims;
		return ci;
	}

	void createAllPSOs() {
		auto vs = mkShader(g_FS_VS, D::SHADER_TYPE_VERTEX, "FS_VS");
	shaderVS = vs;
		{
		const char* psSrc = g_ToneMapPS;
		const char* psName = "ToneMapPS";
		auto ps = mkShader(psSrc, D::SHADER_TYPE_PIXEL, psName);
		shaderTM = ps;
			// Every per-frame texture has to be listed MUTABLE: the layout's default is STATIC
		// (basePSO), and a STATIC variable is owned by the PSO, so GetVariableByName() does
		// not return it and the Set() in execute() silently does nothing - Diligent then
		// reports "No resource is bound to variable 'g_Fog'" at every draw. The custom
		// shader variant keeps the same list, so it is safe to declare all three.
		D::ShaderResourceVariableDesc vv[] = {
			{D::SHADER_TYPE_PIXEL,"g_HDR",D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE},
			{D::SHADER_TYPE_PIXEL,"g_Fog",D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE},
	{D::SHADER_TYPE_PIXEL,"g_AutoExposure",D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE},
		};
			D::SamplerDesc smp; smp.MinFilter=D::FILTER_TYPE_LINEAR; smp.MagFilter=D::FILTER_TYPE_LINEAR;
			D::ImmutableSamplerDesc im[] = {{D::SHADER_TYPE_PIXEL,"g_HDR",smp}};
			psoTM.Release();
		auto ci = basePSO("ToneMapPSO",vs,ps,EE_ARRAY_SIZE(vv),vv,im,EE_ARRAY_SIZE(im));
			dev->CreateGraphicsPipelineState(ci, &psoTM);
			if (!psoTM) { EError("Failed to create ToneMap PSO"); return; }
			D::BufferDesc bd; bd.Name="ppCB"; bd.Size=96; bd.BindFlags=D::BIND_UNIFORM_BUFFER; bd.Usage=D::USAGE_DYNAMIC; bd.CPUAccessFlags=D::CPU_ACCESS_WRITE;
			cbTM.Release();
		dev->CreateBuffer(bd,nullptr,&cbTM);
			auto* sv = psoTM->GetStaticVariableByName(D::SHADER_TYPE_PIXEL,"PP");
			if (sv) sv->Set(cbTM);
			srbTM.Release();
		psoTM->CreateShaderResourceBinding(&srbTM,true);
		}
		
	}

	void makeTex(D::RefCntAutoPtr<D::ITexture>& t, D::RefCntAutoPtr<D::ITextureView>& r, D::RefCntAutoPtr<D::ITextureView>& s, UInt8 sampleCount, D::TEXTURE_FORMAT fmt) {
		if(w==0||h==0) return;
		D::TextureDesc td; td.Type=D::RESOURCE_DIM_TEX_2D; td.Width=w; td.Height=h;
		td.Format=fmt; td.BindFlags=D::BIND_SHADER_RESOURCE|D::BIND_RENDER_TARGET;
		td.SampleCount = sampleCount;
		r.Release(); s.Release(); t.Release(); dev->CreateTexture(td,nullptr,&t);
		r=t->GetDefaultView(D::TEXTURE_VIEW_RENDER_TARGET); s=t->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
	}

	void createTextures() {
		UInt8 msaaSamples = cfg.sampleCount;
		if (msaaSamples < 1) msaaSamples = 1;
		// HDR target and its single-sample resolve use RGBA16_FLOAT so that
		// bright reflections/highlights are not clamped to 8-bit before tone
		// mapping. Bloom intermediates stay 8-bit.
		makeTex(hdrTex,hdrRTV,hdrSRV, msaaSamples, D::TEX_FORMAT_RGBA16_FLOAT);
		makeTex(resTex,resRTV,resSRV, 1, D::TEX_FORMAT_RGBA16_FLOAT);
		if(srbTM){auto*pv=srbTM->GetVariableByName(D::SHADER_TYPE_PIXEL,"g_HDR");if(pv)pv->Set(resSRV,D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);}
	}
};

PostProcessSubsystem::PostProcessSubsystem() : Subsystem("PostProcess"), m_impl(std::make_unique<Impl>()) {}
PostProcessSubsystem::~PostProcessSubsystem() = default;
void PostProcessSubsystem::setDevice(void* d) { m_impl->dev=static_cast<D::IRenderDevice*>(d); }
void PostProcessSubsystem::setSwapChain(void* s) { m_impl->sc=static_cast<D::ISwapChain*>(s); }
void PostProcessSubsystem::setContext(void* c) { m_impl->ctx=static_cast<D::IDeviceContext*>(c); }
void PostProcessSubsystem::setConfig(const PostProcessConfig& c) { m_impl->cfg=c; }
const PostProcessConfig& PostProcessSubsystem::config() const { return m_impl->cfg; }
void* PostProcessSubsystem::getHDRSRV() const { return m_impl->hdrSRV.RawPtr(); }

void* PostProcessSubsystem::getSceneSRV() const {
	const auto& p = *m_impl;
	// The same choice the tone map makes: the resolve target when MSAA is on, the HDR target
	// otherwise. Anything that reads the scene later (TAA, a screenshot) needs this one.
	if (p.cfg.sampleCount > 1 && p.resSRV) return p.resSRV.RawPtr();
	return p.hdrSRV.RawPtr();
}
void* PostProcessSubsystem::getHDRRTV() const { return m_impl->hdrRTV.RawPtr(); }
void* PostProcessSubsystem::getBackBufferRTV() const { return m_impl->sc ? m_impl->sc->GetCurrentBackBufferRTV() : nullptr; }

void PostProcessSubsystem::resize(UInt32 ww, UInt32 wh) {
	if(ww==m_impl->w&&wh==m_impl->h) return;
	m_impl->w=ww; m_impl->h=wh;
	if(ww>0&&wh>0) m_impl->createTextures();
}

void PostProcessSubsystem::execute() {
	auto& p = *m_impl; if (!p.ok || !p.hdrRTV) return;
	// Resolve MSAA HDR to single-sample before the stack runs.
	if (p.cfg.sampleCount > 1 && p.hdrTex && p.resTex) {
		D::ResolveTextureSubresourceAttribs ra;
		p.ctx->ResolveTextureSubresource(p.hdrTex.RawPtr(), p.resTex.RawPtr(), ra);
	}
	// ---- frame context (the old PostFXChain's remainder): prepare the shared DiligentFX
	// context and the world normals once per frame; the layers read them from PostEffectFrame.
	void* depth = p.effectDepthSRV;
	const UInt32 frameIndex = p.effectFrameIndex++;
	if (p.w != p.lastCtxW || p.h != p.lastCtxH) {
		p.lastCtxW = p.w; p.lastCtxH = p.h;
		if (p.taa) p.taa->resetHistory();
		if (p.dof) p.dof->resetHistory();
	}
	if (p.taa) p.taa->prepare(p.w, p.h);
	PostFXShared* fx = p.taa ? p.taa->postFX() : nullptr;
	if (p.dof) p.dof->pollAutoFocus(p.effectProj);
	p.lastNormalSRV = nullptr;
	p.lastMotionSRV = nullptr;
	if (fx && depth) {
		PostFXShared::FrameData fd{};
		fd.depthSRV = depth;
		fd.motionSRV = p.taa ? p.taa->motionVectorSRV() : nullptr;
		p.lastMotionSRV = fd.motionSRV;
		fd.view = p.effectView; fd.proj = p.effectProj; fd.cameraPos = p.effectCameraPos;
		fd.jitterNDC = p.effectJitterNDC;
		fd.width = p.w; fd.height = p.h; fd.frameIndex = frameIndex;
		fd.focalLengthMm = p.dof ? p.dof->focalLength() : 50.0f;
		fd.fStop = p.dof ? p.dof->fStop() : 6.0f;
		fd.focusDistance = p.dof ? p.dof->effectiveFocusDistance() : 8.0f;
		fx->beginFrame(fd);
	}
	if (p.ctxRenderer && depth) {
		auto* dev = static_cast<D::IRenderDevice*>(p.ctxRenderer->getDevice());
		auto* ctx = static_cast<D::IDeviceContext*>(p.ctxRenderer->getContext());
		if (dev && ctx && p.normals->ensure(dev, p.w, p.h)) {
			p.normals->render(ctx, depth, glm::inverse(p.effectProj * p.effectView), p.effectCameraPos, p.w, p.h);
			p.lastNormalSRV = p.normals->srv();
		}
	}
	// Raw scene colour handed to the first layer: the resolved target when MSAA is on.
	D::ITextureView* sceneSRV = (p.cfg.sampleCount > 1) ? p.resSRV.RawPtr() : p.hdrSRV.RawPtr();
	PostEffectFrame ef{};
	ef.width = p.w; ef.height = p.h;
	ef.frameIndex = frameIndex;
	ef.deltaTime = p.cfg.autoExposure.deltaTime;
	ef.depthSRV = depth;
	ef.normalSRV = p.lastNormalSRV;
	ef.motionSRV = p.lastMotionSRV;
	ef.view = p.effectView;
	ef.proj = p.effectProj;
	ef.cameraPos = p.effectCameraPos;
	ef.jitterNDC = p.effectJitterNDC;
	p.stack.run(ef, sceneSRV);
}
void PostProcessSubsystem::toneMapPass(const PostEffectFrame& frame, void* inputSRV) {
	auto&p=*m_impl; if(!p.ok||!p.hdrRTV) return;
	(void)frame;
	bool autoExpoOn = false;
	auto* rtvP = p.sc->GetCurrentBackBufferRTV();
		// ---- auto exposure ------------------------------------------------------
	// One 32x32 group reduces the HDR image to an average log-luminance, adapts it over time and
	// writes the exposure into a 1x1 texture the tone map multiplies in. The previous value is
	// read from the other 1x1 texture (ping-pong), so nothing is read back to the CPU.
	if (p.cfg.autoExposure.enabled && p.cfg.sampleCount <= 1 && getSceneSRV()) {
		if (!p.expoPso) {
			D::ShaderCreateInfo sci;
			sci.Desc.Name = "AutoExposureCS";
			sci.Desc.ShaderType = D::SHADER_TYPE_COMPUTE;
			sci.EntryPoint = "main";
			sci.SourceLanguage = D::SHADER_SOURCE_LANGUAGE_HLSL;
			sci.Source = g_AutoExposureCS;
			sci.SourceLength = static_cast<D::Uint32>(strlen(g_AutoExposureCS));
			p.dev->CreateShader(sci, &p.expoShader);
			if (p.expoShader && p.expoShader->GetStatus() == D::SHADER_STATUS_READY) {
				D::ComputePipelineStateCreateInfo pci;
				pci.PSODesc.Name = "AutoExposurePSO";
				pci.PSODesc.PipelineType = D::PIPELINE_TYPE_COMPUTE;
				pci.PSODesc.ResourceLayout.DefaultVariableType = D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;
				D::ImmutableSamplerDesc im[] = { { D::SHADER_TYPE_COMPUTE, "g_Sampler", D::SamplerDesc{} } };
				pci.PSODesc.ResourceLayout.ImmutableSamplers = im;
				pci.PSODesc.ResourceLayout.NumImmutableSamplers = EE_ARRAY_SIZE(im);
				pci.pCS = p.expoShader;
				p.dev->CreateComputePipelineState(pci, &p.expoPso);
				if (p.expoPso) p.expoPso->CreateShaderResourceBinding(&p.expoSrb, true);
				D::BufferDesc bd;
				bd.Name = "AutoExposureCB";
				bd.Size = 64;
				bd.BindFlags = D::BIND_UNIFORM_BUFFER;
				bd.Usage = D::USAGE_DYNAMIC;
				bd.CPUAccessFlags = D::CPU_ACCESS_WRITE;
				p.dev->CreateBuffer(bd, nullptr, &p.expoCb);
				for (int i = 0; i < 2; ++i) {
					D::TextureDesc td;
					td.Name = "AutoExposure";
					td.Type = D::RESOURCE_DIM_TEX_2D;
					td.Width = td.Height = 1;
					td.Format = D::TEX_FORMAT_R32_FLOAT;
					td.BindFlags = D::BIND_SHADER_RESOURCE | D::BIND_UNORDERED_ACCESS;
					td.Usage = D::USAGE_DEFAULT;
					p.dev->CreateTexture(td, nullptr, &p.expoTex[i]);
					if (p.expoTex[i]) {
						p.expoSRV[i] = p.expoTex[i]->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
						p.expoUAV[i] = p.expoTex[i]->GetDefaultView(D::TEXTURE_VIEW_UNORDERED_ACCESS);
					}
				}
				if (p.expoSrb) {
					if (auto* v = p.expoSrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "AE")) v->Set(p.expoCb);
				}
			}
		}
		if (p.expoSrb && p.expoSRV[1] && p.expoUAV[1]) {
			const UInt32 prev = p.expoFlip;
			const UInt32 curr = p.expoFlip ^ 1u;
		struct AECB {
			float dimX, dimY, dt, key;
			float speedUp, speedDown, minExp, maxExp;
			float bias, hasHistory, pad1, pad2;
		} cb;
			cb.dimX = (float)p.w; cb.dimY = (float)p.h;
			cb.dt = p.cfg.autoExposure.deltaTime;
			cb.key = p.cfg.autoExposure.key;
			cb.speedUp = p.cfg.autoExposure.speedUp;
			cb.speedDown = p.cfg.autoExposure.speedDown;
			cb.minExp = p.cfg.autoExposure.minExposure;
		cb.maxExp = p.cfg.autoExposure.maxExposure;
		cb.bias = p.cfg.autoExposure.bias;
		cb.hasHistory = p.expoHasHistory ? 1.0f : 0.0f;
		cb.pad1 = cb.pad2 = 0.0f;
			void* mapped = nullptr;
			p.ctx->MapBuffer(p.expoCb, D::MAP_WRITE, D::MAP_FLAG_DISCARD, mapped);
			if (mapped) { memcpy(mapped, &cb, sizeof(cb)); p.ctx->UnmapBuffer(p.expoCb, D::MAP_WRITE); }
			if (auto* v = p.expoSrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_HDR"))
				v->Set(static_cast<D::ITextureView*>(inputSRV), D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
			if (auto* v = p.expoSrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_PrevExposure"))
				v->Set(p.expoSRV[prev], D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
			if (auto* v = p.expoSrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_OutExposure"))
				v->Set(p.expoUAV[curr], D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
			p.ctx->SetPipelineState(p.expoPso);
			p.ctx->CommitShaderResources(p.expoSrb, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
			D::DispatchComputeAttribs da;
			da.ThreadGroupCountX = da.ThreadGroupCountY = da.ThreadGroupCountZ = 1;
			p.ctx->DispatchCompute(da);
			if (auto* pv = p.srbTM ? p.srbTM->GetVariableByName(D::SHADER_TYPE_PIXEL, "g_AutoExposure") : nullptr)
				pv->Set(p.expoSRV[curr], D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
			p.expoFlip = curr;
			p.expoHasHistory = true;
			autoExpoOn = true;
			if (!p.expoLogged) {
				p.expoLogged = true;
				EInfo("Auto exposure: active | key={:.3f} bias={:.2f} EV speedUp={:.2f} speedDown={:.2f}",
					p.cfg.autoExposure.key, p.cfg.autoExposure.bias, p.cfg.autoExposure.speedUp, p.cfg.autoExposure.speedDown);
			}
		}
	}
// Volumetric scattering is composited in the tone-mapping shader, so it has to be bound
	// on every path through this function - including the post-processing-disabled
	// passthrough below, which otherwise draws with the variable unbound and makes Diligent
	// report "No resource is bound to variable 'g_Fog'" every frame. When volumes are off the
	// flag in the CB is 0 and the shader never samples it, so the HDR colour serves as the
	// stand-in binding.
	// The stand-in has to be *single-sample*: g_Fog is declared as Texture2D, and with MSAA on
	// the HDR texture's own SRV is multisampled, which Diligent rejects at bind time
	// ("single-sample texture is expected"). The resolved HDR target is the right fallback.
	// Auto exposure fallback: when the pass did not run this frame (disabled, MSAA, or no scene
	// view yet), bind the 1x1 white texture so the shader's multiplier is exactly 1. Diligent
	// still needs *some* resource bound to satisfy the variable.
	if (!p.whiteSRV) {
		D::TextureDesc wd;
		wd.Name = "AutoExposureWhite";
		wd.Type = D::RESOURCE_DIM_TEX_2D;
		wd.Width = wd.Height = 1;
		wd.Format = D::TEX_FORMAT_R32_FLOAT;
		wd.BindFlags = D::BIND_SHADER_RESOURCE;
		wd.Usage = D::USAGE_IMMUTABLE;
		const float one = 1.0f;
		D::TextureSubResData sub;
		sub.pData = &one;
		sub.Stride = sizeof(float);
		D::TextureData data;
		data.pSubResources = &sub;
		data.NumSubresources = 1;
		p.dev->CreateTexture(wd, &data, &p.whiteTex);
		if (p.whiteTex) p.whiteSRV = p.whiteTex->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
	}
	if (!autoExpoOn) {
		// Fallback only: the pass already bound this frame's 1x1 exposure above. Binding the
		// white texture unconditionally here overwrote it every frame, which is why the bias
		// slider and the adaptation had no visible effect at all.
		if (auto* pv = p.srbTM ? p.srbTM->GetVariableByName(D::SHADER_TYPE_PIXEL, "g_AutoExposure") : nullptr) {
			if (p.whiteSRV) pv->Set(p.whiteSRV, D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
		}
	}
	if (auto* pv = p.srbTM ? p.srbTM->GetVariableByName(D::SHADER_TYPE_PIXEL, "g_Fog") : nullptr) {
		// With MSAA the resolved target is the only single-sample view; if it is not there yet
		// the bind is skipped rather than handing Diligent a multisampled view.
		D::ITextureView* fallback = p.cfg.sampleCount > 1 ? p.resSRV.RawPtr() : p.hdrSRV;
		D::ITextureView* fog = (p.fogEnabled && p.fogSRV) ? p.fogSRV : fallback;
		if (fog) pv->Set(fog, D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	}
	if(!p.cfg.enabled) {
		// Passthrough: copy HDR target to swap chain without effects
		p.ctx->SetRenderTargets(1, &rtvP, nullptr, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
		p.ctx->SetPipelineState(p.psoTM);
		{ void*m=nullptr; p.ctx->MapBuffer(p.cbTM, D::MAP_WRITE, D::MAP_FLAG_DISCARD, m);
		  if(m){float b[24]={0,1.0f,2.2f,0,1.0f,1.0f,0,0,0,0,0,0,0,0,0,0,0,0,0,0}; memcpy(m,b,80); p.ctx->UnmapBuffer(p.cbTM, D::MAP_WRITE);} }
	p.ctx->CommitShaderResources(p.srbTM, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	D::DrawAttribs da; da.NumVertices=3; da.Flags=D::DRAW_FLAG_VERIFY_ALL; p.ctx->Draw(da);
		return;
	}
	D::ITextureView* sceneSRV = static_cast<D::ITextureView*>(inputSRV);
	if (p.srbTM) {
		auto* pv = p.srbTM->GetVariableByName(D::SHADER_TYPE_PIXEL, "g_HDR");
		if (pv) pv->Set(sceneSRV, D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	}

	// Startup self-check (EE_RENDER_SELF_CHECK): after the first full binding pass, verify that
	// every resource the tone-mapping shader declares is actually bound. This is the check
	// that would have caught g_Fog being absent from the resource layout - the failure mode
	// was a stream of Diligent errors per draw and no fog, with nothing pointing at the cause.
	if (!p.selfChecked) {
		p.selfChecked = true;
		// The shaders are passed as opaque handles: the self-check header does not expose the
		// backend types.
		void* shaders[] = { p.shaderVS.RawPtr(), p.shaderTM.RawPtr() };
		Rendering::checkShaderBindings("ToneMapPSO", p.psoTM.RawPtr(), p.srbTM.RawPtr(), shaders, 2);
		Rendering::checkResourceAvailable("post-process", "HDR colour SRV", p.hdrSRV.RawPtr());
	}


{ void*m=nullptr; p.ctx->MapBuffer(p.cbTM,D::MAP_WRITE,D::MAP_FLAG_DISCARD,m);
		if(m){float b[24]={(float)(UInt32)p.cfg.toneMap.mode,p.cfg.toneMap.exposure,p.cfg.toneMap.gamma,p.cfg.toneMap.vignette,p.cfg.toneMap.saturation,p.cfg.toneMap.contrast,p.cfg.bloom.intensity,p.cfg.bloom.threshold,p.cfg.bloom.radius,0,0,0,(p.fogEnabled?1.0f:0.0f),(float)p.fogDebugMode,(autoExpoOn?1.0f:0.0f),0.0f,0.0f,0.0f,0.0f,0.0f,0.0f,0.0f,0.0f}; memcpy(m,b,96); p.ctx->UnmapBuffer(p.cbTM,D::MAP_WRITE);} }
	p.ctx->SetRenderTargets(1,&rtvP,nullptr,D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	p.ctx->SetPipelineState(p.psoTM); p.ctx->CommitShaderResources(p.srbTM,D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	D::DrawAttribs da; da.NumVertices=3; da.Flags=D::DRAW_FLAG_VERIFY_ALL; p.ctx->Draw(da);
}

PostProcessStack& PostProcessSubsystem::stack() { return m_impl->stack; }
void PostProcessSubsystem::setEffectFrameInputs(void* depthSRV, const Mat4& view, const Mat4& proj, const Vec3& cameraPos, const Vec2& jitterNDC) {
	auto& p = *m_impl;
	p.effectDepthSRV = depthSRV;
	p.effectView = view; p.effectProj = proj; p.effectCameraPos = cameraPos; p.effectJitterNDC = jitterNDC;
}

void PostProcessSubsystem::setFrameContext(EnderEngine::Rendering::RenderSubsystem* renderer, TemporalAAEffect* taa, DofEffect* dof) {
	auto& p = *m_impl;
	p.ctxRenderer = renderer; p.taa = taa; p.dof = dof;
}

void PostProcessSubsystem::setDeltaTime(F32 dt) {
	// The exposure adaptation runs on the GPU, so the frame time has to be handed in as data.
	if (dt > 0.0f) m_impl->cfg.autoExposure.deltaTime = std::clamp(dt, 0.001f, 0.5f);
}

void PostProcessSubsystem::resetAutoExposure() { m_impl->expoHasHistory = false; }
void PostProcessSubsystem::setDebugView(PostDebugView view) { m_impl->fogDebugMode = (UInt32)view; }

void PostProcessSubsystem::setFogInput(void* scatteringSRV, bool enabled, UInt32 debugMode) {
	m_impl->fogSRV = enabled ? static_cast<D::ITextureView*>(scatteringSRV) : nullptr;
	m_impl->fogEnabled = enabled && scatteringSRV != nullptr;
	m_impl->fogDebugMode = enabled ? debugMode : 0u;
}

void PostProcessSubsystem::present() {
	if (m_impl->ok && m_impl->sc) m_impl->sc->Present(1);
}

Result<void,CoreError> PostProcessSubsystem::onInitialize() {
	if(!m_impl->dev||!m_impl->ctx){EError("PostProcess: no dev/ctx");return CoreError::OperationFailed;}
	m_impl->createAllPSOs(); if(m_impl->w>0) m_impl->createTextures();
	m_impl->ok=true; EInfo("PostProcess ready (tone map + bloom)"); return {};
}
void PostProcessSubsystem::onShutdown() {
	// Drain first: this subsystem also owns a reference to the immediate context, and if it is
	// the last one the device context is finalized right here - which is only safe once the
	// queue is idle.
	if (m_impl->ctx) m_impl->ctx->WaitForIdle();
	m_impl->ok = false;
	m_impl->dev.Release();
	m_impl->ctx.Release();
}
void PostProcessSubsystem::onUpdate(F64) {}
bool PostProcessSubsystem::onRecover() { onShutdown(); return onInitialize().isOk(); }

EE_NAMESPACE_POSTPROCESS_END
