#include <PostProcess/SsrEffect.hpp>
#include <PostProcess/PostFXShared.hpp>
#include <Rendering/RenderSubsystem.hpp>
#include <Core/Log.hpp>

#include <DiligentFX/PostProcess/Common/interface/PostFXContext.hpp>
#include <DiligentFX/PostProcess/ScreenSpaceReflection/interface/ScreenSpaceReflection.hpp>

namespace Diligent { namespace HLSL {
#include <Shaders/Common/public/BasicStructures.fxh>
#include <Shaders/PostProcess/ScreenSpaceReflection/public/ScreenSpaceReflectionStructures.fxh>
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

// Composite: out = input + reflection.rgb * reflection.a * strength.
static const char* g_SsrCompositeVS = R"(
struct VSOut { float4 Pos : SV_POSITION; float2 UV : TEXCOORD0; };
VSOut main(uint vid : SV_VertexID) {
    VSOut o;
    float2 uv = float2((vid << 1) & 2, vid & 2);
    o.Pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    o.UV = uv;
    return o;
}
)";

static const char* g_SsrCompositePS = R"(
Texture2D<float4> g_Input : register(t0);
Texture2D<float4> g_Ssr   : register(t1);   // rgb = radiance, a = confidence
SamplerState      g_Input_sampler : register(s0);
cbuffer SsrApplyCB : register(b0) { float g_SsrStrength; float3 _pad; };
struct PSIn { float4 Pos : SV_POSITION; float2 UV : TEXCOORD0; };
float4 main(PSIn i) : SV_TARGET {
    const float3 c = g_Input.Sample(g_Input_sampler, i.UV).rgb;
    const float4 r = g_Ssr.SampleLevel(g_Input_sampler, i.UV, 0);
    return float4(c + r.rgb * r.a * g_SsrStrength, 1.0);
}
)";

struct SsrEffect::Impl {
	RenderSubsystem* renderer = nullptr;
	PostFXShared* shared = nullptr;
	bool enabled = false;
	F32  strength = 0.75f;
	F32  roughnessThreshold = 0.4f;
	F32  temporalStability = 1.0f;
	bool ready = false;

	Uptr<D::ScreenSpaceReflection> ssr;
	D::HLSL::ScreenSpaceReflectionAttribs attribs{};

	/// Screen-space roughness the forward pass writes (R16_FLOAT, R = roughness).
	D::RefCntAutoPtr<D::ITexture> materialTex;
	D::RefCntAutoPtr<D::ITextureView> materialRTV, materialSRV;
	UInt32 materialW = 0, materialH = 0;

	// Composite pass resources (own output).
	D::RefCntAutoPtr<D::IShader> shVS, shPS;
	D::RefCntAutoPtr<D::IPipelineState> psoComp;
	D::RefCntAutoPtr<D::IShaderResourceBinding> srbComp;
	D::RefCntAutoPtr<D::IBuffer> cbComp;
	D::RefCntAutoPtr<D::ITexture> outTex;
	D::RefCntAutoPtr<D::ITextureView> outSRV, outRTV;
	UInt32 outW = 0, outH = 0;

	D::IRenderDevice* device() const {
		return renderer ? static_cast<D::IRenderDevice*>(renderer->getDevice()) : nullptr;
	}
	D::IDeviceContext* ctx() const {
		return renderer ? static_cast<D::IDeviceContext*>(renderer->getContext()) : nullptr;
	}
};

SsrEffect::SsrEffect() : m_impl(std::make_unique<Impl>()) {}
SsrEffect::~SsrEffect() = default;

void SsrEffect::attachToRenderer(RenderSubsystem* r) { m_impl->renderer = r; }
void SsrEffect::setPostFX(PostFXShared* s) { m_impl->shared = s; }

void SsrEffect::setEnabled(bool e) {
	auto& p = *m_impl;
	if (p.enabled == e) return;
	p.enabled = e;
	p.materialW = p.materialH = 0;   // force the roughness target to be re-created
}
bool SsrEffect::enabled() const { return m_impl->enabled; }
void SsrEffect::setStrength(F32 s) { m_impl->strength = std::clamp(s, 0.0f, 1.0f); }
F32 SsrEffect::strength() const { return m_impl->strength; }
void SsrEffect::setRoughnessThreshold(F32 t) { m_impl->roughnessThreshold = std::clamp(t, 0.0f, 1.0f); }
F32 SsrEffect::roughnessThreshold() const { return m_impl->roughnessThreshold; }
void SsrEffect::setTemporalStability(F32 s) { m_impl->temporalStability = std::clamp(s, 0.0f, 1.0f); }
F32 SsrEffect::temporalStability() const { return m_impl->temporalStability; }
void SsrEffect::resetHistory() {}

void* SsrEffect::materialRTV() const { return m_impl->materialRTV.RawPtr(); }
void* SsrEffect::materialSRV() const { return m_impl->materialSRV.RawPtr(); }

void SsrEffect::prepare(UInt32 width, UInt32 height) {
	auto& p = *m_impl;
	auto* dev = p.device();
	if (!dev || width == 0 || height == 0) return;
	if (p.materialTex && p.materialW == width && p.materialH == height) return;
	// SSR runs on single-sample inputs only; with MSAA on the scene pass has no roughness target.
	if (p.renderer->msaaSamples() > 1) { p.materialW = p.materialH = 0; return; }
	D::TextureDesc td;
	td.Name = "SsrRoughness";
	td.Type = D::RESOURCE_DIM_TEX_2D;
	td.Width = width;
	td.Height = height;
	td.Format = D::TEX_FORMAT_R16_FLOAT;
	td.BindFlags = D::BIND_RENDER_TARGET | D::BIND_SHADER_RESOURCE;
	td.Usage = D::USAGE_DEFAULT;
	p.materialTex.Release(); p.materialRTV.Release(); p.materialSRV.Release();
	dev->CreateTexture(td, nullptr, &p.materialTex);
	if (!p.materialTex) return;
	p.materialRTV = p.materialTex->GetDefaultView(D::TEXTURE_VIEW_RENDER_TARGET);
	p.materialSRV = p.materialTex->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
	p.materialW = width; p.materialH = height;
}

void SsrEffect::shutdown() {
	auto& p = *m_impl;
	if (auto* context = p.ctx()) context->WaitForIdle();
	p.ssr.reset();
	p.materialTex.Release(); p.materialRTV.Release(); p.materialSRV.Release();
	p.srbComp.Release(); p.psoComp.Release(); p.shVS.Release(); p.shPS.Release(); p.cbComp.Release();
	p.outTex.Release(); p.outSRV.Release(); p.outRTV.Release();
	p.materialW = p.materialH = 0; p.outW = p.outH = 0;
	p.ready = false;
}

Result<void, CoreError> SsrEffect::initialize() {
	auto& p = *m_impl;
	auto* dev = p.device();
	if (!dev || !p.renderer) { EError("SSR: no renderer attached"); return CoreError::OperationFailed; }
	if (p.ready) return {};

	D::ScreenSpaceReflection::CreateInfo ci;
	ci.EnableAsyncCreation = false;
	p.ssr = std::make_unique<D::ScreenSpaceReflection>(dev, ci);
	if (!p.ssr) { EError("SSR: DiligentFX object could not be created"); return CoreError::OperationFailed; }

	// Spell the DiligentFX defaults out explicitly (see SsaoEffect for why).
	p.attribs = D::HLSL::ScreenSpaceReflectionAttribs{};
	p.attribs.DepthBufferThickness = 0.025f;
	p.attribs.RoughnessThreshold = p.roughnessThreshold;
	p.attribs.MostDetailedMip = 0;
	p.attribs.IsRoughnessPerceptual = true;
	p.attribs.RoughnessChannel = 0;
	p.attribs.MaxTraversalIntersections = 128;
	p.attribs.GGXImportanceSampleBias = 0.3f;
	p.attribs.SpatialReconstructionRadius = 4.0f;
	p.attribs.TemporalRadianceStabilityFactor = 1.0f;
	p.attribs.TemporalVarianceStabilityFactor = 0.9f;
	p.attribs.BilateralCleanupSpatialSigmaFactor = 0.9f;
	p.attribs.AlphaInterpolation = 1.0f;

	// Composite pass.
	{
		D::ShaderCreateInfo sci; sci.Desc.ShaderType = D::SHADER_TYPE_VERTEX; sci.Desc.Name = "SsrApplyVS";
		sci.EntryPoint = "main"; sci.SourceLanguage = D::SHADER_SOURCE_LANGUAGE_HLSL;
		sci.Desc.UseCombinedTextureSamplers = true;
		sci.Source = g_SsrCompositeVS; sci.SourceLength = (D::Uint32)strlen(g_SsrCompositeVS);
		dev->CreateShader(sci, &p.shVS);
		sci.Desc.ShaderType = D::SHADER_TYPE_PIXEL; sci.Desc.Name = "SsrApplyPS";
		sci.Source = g_SsrCompositePS; sci.SourceLength = (D::Uint32)strlen(g_SsrCompositePS);
		dev->CreateShader(sci, &p.shPS);
		if (!p.shVS || !p.shPS || p.shVS->GetStatus() != D::SHADER_STATUS_READY || p.shPS->GetStatus() != D::SHADER_STATUS_READY) {
			EError("SSR: apply shader failed to compile"); return CoreError::OperationFailed;
		}
		D::GraphicsPipelineStateCreateInfo pci;
		pci.PSODesc.Name = "SsrApplyPSO"; pci.PSODesc.PipelineType = D::PIPELINE_TYPE_GRAPHICS;
		pci.pVS = p.shVS; pci.pPS = p.shPS;
		pci.GraphicsPipeline.NumRenderTargets = 1;
		pci.GraphicsPipeline.RTVFormats[0] = D::TEX_FORMAT_RGBA16_FLOAT;
		pci.GraphicsPipeline.PrimitiveTopology = D::PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		pci.GraphicsPipeline.RasterizerDesc.CullMode = D::CULL_MODE_NONE;
		pci.GraphicsPipeline.DepthStencilDesc.DepthEnable = false;
		pci.GraphicsPipeline.SmplDesc.Count = 1;
		D::ShaderResourceVariableDesc vars[] = {
			{D::SHADER_TYPE_PIXEL, "g_Input", D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE},
			{D::SHADER_TYPE_PIXEL, "g_Ssr", D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE},
		};
		pci.PSODesc.ResourceLayout.Variables = vars; pci.PSODesc.ResourceLayout.NumVariables = 2;
		pci.PSODesc.ResourceLayout.DefaultVariableType = D::SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
		D::SamplerDesc smp; smp.MinFilter = D::FILTER_TYPE_LINEAR; smp.MagFilter = D::FILTER_TYPE_LINEAR; smp.MipFilter = D::FILTER_TYPE_LINEAR;
		smp.AddressU = D::TEXTURE_ADDRESS_CLAMP; smp.AddressV = D::TEXTURE_ADDRESS_CLAMP; smp.AddressW = D::TEXTURE_ADDRESS_CLAMP;
		D::ImmutableSamplerDesc im[] = {{D::SHADER_TYPE_PIXEL, "g_Input", smp}};
		pci.PSODesc.ResourceLayout.ImmutableSamplers = im; pci.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
		dev->CreateGraphicsPipelineState(pci, &p.psoComp);
		if (!p.psoComp) { EError("SSR: apply PSO creation failed"); return CoreError::OperationFailed; }
		D::BufferDesc bd; bd.Name = "SsrApplyCB"; bd.Size = 16; bd.BindFlags = D::BIND_UNIFORM_BUFFER;
		bd.Usage = D::USAGE_DYNAMIC; bd.CPUAccessFlags = D::CPU_ACCESS_WRITE;
		dev->CreateBuffer(bd, nullptr, &p.cbComp);
		if (!p.cbComp) { EError("SSR: apply CB creation failed"); return CoreError::OperationFailed; }
		if (auto* v = p.psoComp->GetStaticVariableByName(D::SHADER_TYPE_PIXEL, "SsrApplyCB")) v->Set(p.cbComp);
		p.psoComp->CreateShaderResourceBinding(&p.srbComp, true);
	}

	p.ready = true;
	EInfo("SSR effect: ready (IPostEffect layer)");
	return {};
}

void SsrEffect::onResize(UInt32 width, UInt32 height) {
	auto& p = *m_impl;
	p.outTex.Release(); p.outSRV.Release(); p.outRTV.Release();
	p.outW = width; p.outH = height;
	auto* dev = p.device();
	if (!dev || width == 0 || height == 0) return;
	D::TextureDesc td; td.Name = "SsrEffectOut"; td.Type = D::RESOURCE_DIM_TEX_2D;
	td.Width = width; td.Height = height; td.Format = D::TEX_FORMAT_RGBA16_FLOAT;
	td.BindFlags = D::BIND_SHADER_RESOURCE | D::BIND_RENDER_TARGET; td.Usage = D::USAGE_DEFAULT;
	dev->CreateTexture(td, nullptr, &p.outTex);
	if (p.outTex) {
		p.outSRV = p.outTex->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
		p.outRTV = p.outTex->GetDefaultView(D::TEXTURE_VIEW_RENDER_TARGET);
	}
}

void* SsrEffect::process(const PostEffectFrame& frame, void* inputSRV) {
	auto& p = *m_impl;
	if (!p.enabled || !p.ready || !inputSRV) return inputSRV;
	if (!p.shared || !p.shared->raw()) return inputSRV;
	if (!frame.depthSRV || !frame.normalSRV || !frame.motionSRV) return inputSRV;
	if (!p.materialSRV || frame.width != p.materialW || frame.height != p.materialH) return inputSRV;
	auto* dev = p.device(); auto* ctx = p.ctx();
	if (!dev || !ctx) return inputSRV;
	if (frame.width != p.outW || frame.height != p.outH) onResize(frame.width, frame.height);
	if (!p.outTex || !p.outSRV || !p.outRTV) return inputSRV;

	D::PostFXContext* fx = static_cast<D::PostFXContext*>(p.shared->raw());
	p.ssr->PrepareResources(dev, ctx, fx, D::ScreenSpaceReflection::FEATURE_FLAG_NONE);
	p.attribs.RoughnessThreshold = p.roughnessThreshold;
	p.attribs.TemporalRadianceStabilityFactor = p.temporalStability;

	D::ScreenSpaceReflection::RenderAttributes ra{};
	ra.pDevice = dev;
	ra.pDeviceContext = ctx;
	ra.pPostFXContext = fx;
	ra.pColorBufferSRV = static_cast<D::ITextureView*>(inputSRV);
	ra.pDepthBufferSRV = static_cast<D::ITextureView*>(frame.depthSRV);
	ra.pNormalBufferSRV = static_cast<D::ITextureView*>(frame.normalSRV);
	ra.pMaterialBufferSRV = p.materialSRV;
	ra.pMotionVectorsSRV = static_cast<D::ITextureView*>(frame.motionSRV);
	ra.pSSRAttribs = &p.attribs;
	p.ssr->Execute(ra);

	D::ITextureView* refl = p.ssr->GetSSRRadianceSRV();
	if (!refl) return inputSRV;

	// Composite: input + radiance * confidence * strength -> outTex.
	{ float b[4] = { p.strength, 0.0f, 0.0f, 0.0f }; void* m = nullptr; ctx->MapBuffer(p.cbComp, D::MAP_WRITE, D::MAP_FLAG_DISCARD, m); if (m) { memcpy(m, b, 16); ctx->UnmapBuffer(p.cbComp, D::MAP_WRITE); } }
	if (auto* v = p.srbComp->GetVariableByName(D::SHADER_TYPE_PIXEL, "g_Input")) v->Set(static_cast<D::ITextureView*>(inputSRV), D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	if (auto* v = p.srbComp->GetVariableByName(D::SHADER_TYPE_PIXEL, "g_Ssr")) v->Set(refl, D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	auto* rtv = p.outRTV.RawPtr();
	ctx->SetRenderTargets(1, &rtv, nullptr, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	ctx->SetPipelineState(p.psoComp);
	ctx->CommitShaderResources(p.srbComp, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	D::DrawAttribs da; da.NumVertices = 3; da.Flags = D::DRAW_FLAG_VERIFY_ALL;
	ctx->Draw(da);

	return p.outSRV.RawPtr();
}

EE_NAMESPACE_POSTPROCESS_END
