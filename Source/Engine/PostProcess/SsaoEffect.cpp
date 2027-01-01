#include <PostProcess/SsaoEffect.hpp>
#include <PostProcess/PostFXShared.hpp>
#include <Rendering/RenderSubsystem.hpp>
#include <Core/Log.hpp>

#include <DiligentFX/PostProcess/Common/interface/PostFXContext.hpp>
#include <DiligentFX/PostProcess/ScreenSpaceAmbientOcclusion/interface/ScreenSpaceAmbientOcclusion.hpp>

namespace Diligent { namespace HLSL {
#include <Shaders/Common/public/BasicStructures.fxh>
#include <Shaders/PostProcess/ScreenSpaceAmbientOcclusion/public/ScreenSpaceAmbientOcclusionStructures.fxh>
} }

#include <DiligentCore/Graphics/GraphicsEngine/interface/RenderDevice.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/DeviceContext.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Shader.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/PipelineState.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Buffer.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Texture.h>
#include <DiligentCore/Common/interface/RefCntAutoPtr.hpp>

#include <algorithm>
#include <cstring>

namespace D = Diligent;

EE_NAMESPACE_POSTPROCESS_BEGIN
using namespace EnderEngine::Rendering;

// Composite pass: out = input * lerp(1, ao, strength). AO is DiligentFX's single-channel result.
static const char* g_SsaoCompositeVS = R"(
struct VSOut { float4 Pos : SV_POSITION; float2 UV : TEXCOORD0; };
VSOut main(uint vid : SV_VertexID) {
    VSOut o;
    float2 uv = float2((vid << 1) & 2, vid & 2);
    o.Pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    o.UV = uv;
    return o;
}
)";

static const char* g_SsaoCompositePS = R"(
Texture2D<float4> g_Input : register(t0);
Texture2D<float4> g_Ao    : register(t1);
SamplerState      g_Input_sampler : register(s0);
cbuffer SsaoApplyCB : register(b0) { float g_SsaoStrength; float3 _pad; };
struct PSIn { float4 Pos : SV_POSITION; float2 UV : TEXCOORD0; };
float4 main(PSIn i) : SV_TARGET {
    const float ao = g_Ao.SampleLevel(g_Input_sampler, i.UV, 0).x;
    float3 c = g_Input.Sample(g_Input_sampler, i.UV).rgb;
    c *= lerp(1.0, ao, g_SsaoStrength);
    return float4(c, 1.0);
}
)";

struct SsaoEffect::Impl {
	RenderSubsystem* renderer = nullptr;
	PostFXShared* shared = nullptr;
	bool enabled = false;
	F32  strength = 1.0f;
	F32  radius = 2.0f;
	F32  stability = 0.6f;
	bool ready = false;

	Uptr<D::ScreenSpaceAmbientOcclusion> ssao;
	D::HLSL::ScreenSpaceAmbientOcclusionAttribs attribs{};

	UInt32 width = 0, height = 0;
	bool resetPending = true;

	// Composite pass resources (own).
	D::RefCntAutoPtr<D::IShader> shVS, shPS;
	D::RefCntAutoPtr<D::IPipelineState> psoComp;
	D::RefCntAutoPtr<D::IShaderResourceBinding> srbComp;
	D::RefCntAutoPtr<D::IBuffer> cbComp;
	D::RefCntAutoPtr<D::ITexture> outTex;
	D::RefCntAutoPtr<D::ITextureView> outSRV, outRTV;

	D::IRenderDevice* device() const {
		return renderer ? static_cast<D::IRenderDevice*>(renderer->getDevice()) : nullptr;
	}
	D::IDeviceContext* ctx() const {
		return renderer ? static_cast<D::IDeviceContext*>(renderer->getContext()) : nullptr;
	}
};

SsaoEffect::SsaoEffect() : m_impl(std::make_unique<Impl>()) {}
SsaoEffect::~SsaoEffect() = default;

void SsaoEffect::attachToRenderer(RenderSubsystem* r) { m_impl->renderer = r; }
void SsaoEffect::setPostFX(PostFXShared* s) { m_impl->shared = s; }

void SsaoEffect::setEnabled(bool e) {
	auto& p = *m_impl;
	if (p.enabled == e) return;
	p.enabled = e;
	p.resetPending = true;
}
bool SsaoEffect::enabled() const { return m_impl->enabled; }
void SsaoEffect::setStrength(F32 s) { m_impl->strength = std::clamp(s, 0.0f, 1.0f); }
F32 SsaoEffect::strength() const { return m_impl->strength; }
void SsaoEffect::setRadius(F32 r) { m_impl->radius = std::max(r, 0.01f); }
F32 SsaoEffect::radius() const { return m_impl->radius; }
void SsaoEffect::setTemporalStability(F32 s) { m_impl->stability = std::clamp(s, 0.0f, 0.98f); }
F32 SsaoEffect::temporalStability() const { return m_impl->stability; }
void SsaoEffect::resetHistory() { m_impl->resetPending = true; }

void SsaoEffect::shutdown() {
	auto& p = *m_impl;
	if (auto* context = p.ctx()) context->WaitForIdle();
	p.ssao.reset();
	p.srbComp.Release(); p.psoComp.Release(); p.shVS.Release(); p.shPS.Release(); p.cbComp.Release();
	p.outTex.Release(); p.outSRV.Release(); p.outRTV.Release();
	p.ready = false;
	p.width = p.height = 0;
}

Result<void, CoreError> SsaoEffect::initialize() {
	auto& p = *m_impl;
	auto* dev = p.device();
	auto* ctx = p.ctx();
	if (!dev || !ctx || !p.renderer) { EError("SSAO: no renderer attached"); return CoreError::OperationFailed; }
	if (p.ready) return {};

	D::ScreenSpaceAmbientOcclusion::CreateInfo tci;
	tci.EnableAsyncCreation = false;
	p.ssao = std::make_unique<D::ScreenSpaceAmbientOcclusion>(dev, tci);
	if (!p.ssao) { EError("SSAO: DiligentFX object could not be created"); return CoreError::OperationFailed; }
	p.attribs = D::HLSL::ScreenSpaceAmbientOcclusionAttribs{};
	// Spell the DiligentFX defaults out: they come from the fxh's DEFAULT_VALUE macros, and a
	// zero RadiusMultiplier would make the sample radius (EffectRadius * RadiusMultiplier) zero,
	// which leaves the AO at ~1 everywhere - the pass runs but occludes nothing.
	p.attribs.EffectRadius = p.radius;
	p.attribs.EffectFalloffRange = 0.615f;
	p.attribs.RadiusMultiplier = 1.457f;
	p.attribs.DepthMIPSamplingOffset = 3.3f;
	p.attribs.TemporalStabilityFactor = p.stability;
	p.attribs.SpatialReconstructionRadius = 4.0f;
	p.attribs.ResetAccumulation = 1;
	p.attribs.AlphaInterpolation = 1.0f;

	// Composite pass: colour * lerp(1, ao, strength).
	{
		D::ShaderCreateInfo sci; sci.Desc.ShaderType = D::SHADER_TYPE_VERTEX; sci.Desc.Name = "SsaoApplyVS";
		sci.EntryPoint = "main"; sci.SourceLanguage = D::SHADER_SOURCE_LANGUAGE_HLSL;
		sci.Desc.UseCombinedTextureSamplers = true;
		sci.Source = g_SsaoCompositeVS; sci.SourceLength = (D::Uint32)strlen(g_SsaoCompositeVS);
		dev->CreateShader(sci, &p.shVS);
		sci.Desc.ShaderType = D::SHADER_TYPE_PIXEL; sci.Desc.Name = "SsaoApplyPS";
		sci.Source = g_SsaoCompositePS; sci.SourceLength = (D::Uint32)strlen(g_SsaoCompositePS);
		dev->CreateShader(sci, &p.shPS);
		if (!p.shVS || !p.shPS || p.shVS->GetStatus() != D::SHADER_STATUS_READY || p.shPS->GetStatus() != D::SHADER_STATUS_READY) {
			EError("SSAO: apply shader failed to compile"); return CoreError::OperationFailed;
		}
		D::GraphicsPipelineStateCreateInfo ci;
		ci.PSODesc.Name = "SsaoApplyPSO"; ci.PSODesc.PipelineType = D::PIPELINE_TYPE_GRAPHICS;
		ci.pVS = p.shVS; ci.pPS = p.shPS;
		ci.GraphicsPipeline.NumRenderTargets = 1;
		ci.GraphicsPipeline.RTVFormats[0] = D::TEX_FORMAT_RGBA16_FLOAT;
		ci.GraphicsPipeline.PrimitiveTopology = D::PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		ci.GraphicsPipeline.RasterizerDesc.CullMode = D::CULL_MODE_NONE;
		ci.GraphicsPipeline.DepthStencilDesc.DepthEnable = false;
		ci.GraphicsPipeline.SmplDesc.Count = 1;
		D::ShaderResourceVariableDesc vars[] = {
			{D::SHADER_TYPE_PIXEL, "g_Input", D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE},
			{D::SHADER_TYPE_PIXEL, "g_Ao", D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE},
		};
		ci.PSODesc.ResourceLayout.Variables = vars; ci.PSODesc.ResourceLayout.NumVariables = 2;
		ci.PSODesc.ResourceLayout.DefaultVariableType = D::SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
		D::SamplerDesc smp; smp.MinFilter = D::FILTER_TYPE_LINEAR; smp.MagFilter = D::FILTER_TYPE_LINEAR; smp.MipFilter = D::FILTER_TYPE_LINEAR;
		smp.AddressU = D::TEXTURE_ADDRESS_CLAMP; smp.AddressV = D::TEXTURE_ADDRESS_CLAMP; smp.AddressW = D::TEXTURE_ADDRESS_CLAMP;
		D::ImmutableSamplerDesc im[] = {{D::SHADER_TYPE_PIXEL, "g_Input", smp}};
		ci.PSODesc.ResourceLayout.ImmutableSamplers = im; ci.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
		dev->CreateGraphicsPipelineState(ci, &p.psoComp);
		if (!p.psoComp) { EError("SSAO: apply PSO creation failed"); return CoreError::OperationFailed; }
		D::BufferDesc bd; bd.Name = "SsaoApplyCB"; bd.Size = 16; bd.BindFlags = D::BIND_UNIFORM_BUFFER;
		bd.Usage = D::USAGE_DYNAMIC; bd.CPUAccessFlags = D::CPU_ACCESS_WRITE;
		dev->CreateBuffer(bd, nullptr, &p.cbComp);
		if (!p.cbComp) { EError("SSAO: apply CB creation failed"); return CoreError::OperationFailed; }
		if (auto* v = p.psoComp->GetStaticVariableByName(D::SHADER_TYPE_PIXEL, "SsaoApplyCB")) v->Set(p.cbComp);
		p.psoComp->CreateShaderResourceBinding(&p.srbComp, true);
	}

	p.ready = true;
	EInfo("SSAO effect: ready (IPostEffect layer)");
	return {};
}

void SsaoEffect::onResize(UInt32 width, UInt32 height) {
	auto& p = *m_impl;
	p.outTex.Release(); p.outSRV.Release(); p.outRTV.Release();
	p.width = width; p.height = height;
	auto* dev = p.device();
	if (!dev || width == 0 || height == 0) return;
	D::TextureDesc td; td.Name = "SsaoEffectOut"; td.Type = D::RESOURCE_DIM_TEX_2D;
	td.Width = width; td.Height = height; td.Format = D::TEX_FORMAT_RGBA16_FLOAT;
	td.BindFlags = D::BIND_SHADER_RESOURCE | D::BIND_RENDER_TARGET; td.Usage = D::USAGE_DEFAULT;
	dev->CreateTexture(td, nullptr, &p.outTex);
	if (p.outTex) {
		p.outSRV = p.outTex->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
		p.outRTV = p.outTex->GetDefaultView(D::TEXTURE_VIEW_RENDER_TARGET);
	}
}

void* SsaoEffect::process(const PostEffectFrame& frame, void* inputSRV) {
	auto& p = *m_impl;
	if (!p.enabled || !p.ready || !inputSRV) return inputSRV;
	if (!p.shared || !p.shared->raw()) return inputSRV;
	if (!frame.depthSRV || !frame.normalSRV) return inputSRV;
	auto* dev = p.device(); auto* ctx = p.ctx();
	if (!dev || !ctx) return inputSRV;
	if (frame.width != p.width || frame.height != p.height) onResize(frame.width, frame.height);
	if (!p.outTex || !p.outSRV || !p.outRTV) return inputSRV;

	// DiligentFX SSAO on the shared context (TAA already fed it this frame's cameras/depth).
	D::PostFXContext* fx = static_cast<D::PostFXContext*>(p.shared->raw());
	p.ssao->PrepareResources(dev, ctx, fx, D::ScreenSpaceAmbientOcclusion::FEATURE_FLAG_NONE);
	p.attribs.EffectRadius = p.radius;
	p.attribs.TemporalStabilityFactor = p.stability;
	p.attribs.ResetAccumulation = p.resetPending ? 1 : 0;

	D::ScreenSpaceAmbientOcclusion::RenderAttributes ra{};
	ra.pDevice = dev;
	ra.pDeviceContext = ctx;
	ra.pPostFXContext = fx;
	ra.pDepthBufferSRV = static_cast<D::ITextureView*>(frame.depthSRV);
	ra.pNormalBufferSRV = static_cast<D::ITextureView*>(frame.normalSRV);
	ra.pSSAOAttribs = &p.attribs;
	p.ssao->Execute(ra);
	p.resetPending = false;

	D::ITextureView* ao = p.ssao->GetAmbientOcclusionSRV();
	if (!ao) return inputSRV;

	// Composite: input * lerp(1, ao, strength) -> outTex.
	{ float b[4] = { p.strength, 0.0f, 0.0f, 0.0f }; void* m = nullptr; ctx->MapBuffer(p.cbComp, D::MAP_WRITE, D::MAP_FLAG_DISCARD, m); if (m) { memcpy(m, b, 16); ctx->UnmapBuffer(p.cbComp, D::MAP_WRITE); } }
	if (auto* v = p.srbComp->GetVariableByName(D::SHADER_TYPE_PIXEL, "g_Input")) v->Set(static_cast<D::ITextureView*>(inputSRV), D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	if (auto* v = p.srbComp->GetVariableByName(D::SHADER_TYPE_PIXEL, "g_Ao")) v->Set(ao, D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	auto* rtv = p.outRTV.RawPtr();
	ctx->SetRenderTargets(1, &rtv, nullptr, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	ctx->SetPipelineState(p.psoComp);
	ctx->CommitShaderResources(p.srbComp, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	D::DrawAttribs da; da.NumVertices = 3; da.Flags = D::DRAW_FLAG_VERIFY_ALL;
	ctx->Draw(da);

	return p.outSRV.RawPtr();
}

EE_NAMESPACE_POSTPROCESS_END
