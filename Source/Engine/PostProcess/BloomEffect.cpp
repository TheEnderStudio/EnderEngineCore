#include <PostProcess/BloomEffect.hpp>
#include <Rendering/RenderSubsystem.hpp>
#include <Core/Log.hpp>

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

static const char* g_BloomVS = R"(
struct VSOut { float4 Pos : SV_POSITION; float2 UV : TEXCOORD0; };
VSOut main(uint vid : SV_VertexID) {
    VSOut o;
    float2 uv = float2((vid << 1) & 2, vid & 2);
    o.Pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    o.UV = uv;
    return o;
}
)";

static const char* g_BloomBrightPS = R"(
Texture2D g_In : register(t0); SamplerState g_In_sampler : register(s0);
cbuffer BP : register(b0) { float g_Thresh; float3 _pad; };
struct PSIn { float4 Pos : SV_POSITION; float2 UV : TEXCOORD0; };
float4 main(PSIn i) : SV_TARGET { float3 c=g_In.Sample(g_In_sampler,i.UV).rgb; float br=dot(c,float3(0.299,0.587,0.114)); return float4(c*saturate((br-g_Thresh)/max(0.001,1.0-g_Thresh)),1.0); }
)";

static const char* g_BloomBlurPS = R"(
Texture2D g_In : register(t0); SamplerState g_In_sampler : register(s0);
cbuffer BP : register(b0) { float2 g_TS; float2 _p; };   // one-tap step in UV (direction * spacing)
struct PSIn { float4 Pos : SV_POSITION; float2 UV : TEXCOORD0; };
float4 main(PSIn i) : SV_TARGET {
    // 9-tap Gaussian along one axis (sigma = 2 taps). Run once horizontally and once vertically
    // per iteration; the caller ping-pongs bloomTex <-> blurTex.
    static const float w[5] = { 0.2270270, 0.1945946, 0.1216216, 0.0540540, 0.0162162 };
    float3 c = g_In.Sample(g_In_sampler, i.UV).rgb * w[0];
    for (int k = 1; k < 5; ++k) {
        c += g_In.Sample(g_In_sampler, i.UV + g_TS * (float)k).rgb * w[k];
        c += g_In.Sample(g_In_sampler, i.UV - g_TS * (float)k).rgb * w[k];
    }
    return float4(c, 1.0);
}
)";

static const char* g_BloomCompositePS = R"(
Texture2D g_Input : register(t0); Texture2D g_Bloom : register(t1); SamplerState g_Input_sampler : register(s0);
cbuffer CompCB : register(b0) { float g_BloomIntensity; float3 _pad; };
struct PSIn { float4 Pos : SV_POSITION; float2 UV : TEXCOORD0; };
float4 main(PSIn i) : SV_TARGET {
    float3 c = g_Input.Sample(g_Input_sampler, i.UV).rgb;
    c += g_Bloom.Sample(g_Input_sampler, i.UV).rgb * g_BloomIntensity;
    return float4(c, 1.0);
}
)";

struct BloomEffect::Impl {
	RenderSubsystem* renderer = nullptr;
	bool enabled = true;
	bool ready = false;
	F32 threshold = 0.8f;
	F32 intensity = 0.3f;
	F32 radius = 2.0f;

	D::RefCntAutoPtr<D::IShader> vs, shBright, shBlur, shComp;
	D::RefCntAutoPtr<D::IPipelineState> psoBright, psoBlur, psoComp;
	D::RefCntAutoPtr<D::IShaderResourceBinding> srbBright, srbBlur, srbComp;
	D::RefCntAutoPtr<D::IBuffer> cbBright, cbBlur, cbComp;
	D::RefCntAutoPtr<D::ITexture> bloomTex, blurTex, outTex;
	D::RefCntAutoPtr<D::ITextureView> bloomRTV, bloomSRV, blurRTV, blurSRV, outRTV, outSRV;
	UInt32 w = 0, h = 0;

	D::IRenderDevice* device() const {
		return renderer ? static_cast<D::IRenderDevice*>(renderer->getDevice()) : nullptr;
	}
	D::IDeviceContext* ctx() const {
		return renderer ? static_cast<D::IDeviceContext*>(renderer->getContext()) : nullptr;
	}
};

BloomEffect::BloomEffect() : m_impl(std::make_unique<Impl>()) {}
BloomEffect::~BloomEffect() = default;

bool BloomEffect::enabled() const { return m_impl->enabled; }
void BloomEffect::setEnabled(bool enable) { m_impl->enabled = enable; }
void BloomEffect::attachToRenderer(RenderSubsystem* renderer) { m_impl->renderer = renderer; }
void BloomEffect::setThreshold(F32 v) { m_impl->threshold = std::max(v, 0.0f); }
F32 BloomEffect::threshold() const { return m_impl->threshold; }
void BloomEffect::setIntensity(F32 v) { m_impl->intensity = std::clamp(v, 0.0f, 8.0f); }
F32 BloomEffect::intensity() const { return m_impl->intensity; }
void BloomEffect::setRadius(F32 v) { m_impl->radius = std::clamp(v, 0.0f, 16.0f); }
F32 BloomEffect::radius() const { return m_impl->radius; }

void BloomEffect::shutdown() {
	auto& p = *m_impl;
	if (auto* context = p.ctx()) context->WaitForIdle();
	p.srbBright.Release(); p.srbBlur.Release(); p.srbComp.Release();
	p.psoBright.Release(); p.psoBlur.Release(); p.psoComp.Release();
	p.vs.Release(); p.shBright.Release(); p.shBlur.Release(); p.shComp.Release();
	p.cbBright.Release(); p.cbBlur.Release(); p.cbComp.Release();
	p.bloomTex.Release(); p.blurTex.Release(); p.outTex.Release();
	p.bloomRTV.Release(); p.bloomSRV.Release(); p.blurRTV.Release(); p.blurSRV.Release(); p.outRTV.Release(); p.outSRV.Release();
	p.ready = false;
	p.w = p.h = 0;
}

Result<void, CoreError> BloomEffect::initialize() {
	auto& p = *m_impl;
	auto* dev = p.device();
	auto* ctx = p.ctx();
	if (!dev || !ctx) { EError("Bloom: no renderer attached"); return CoreError::OperationFailed; }
	if (p.ready) return {};

	auto mkShader = [&](const char* src, const char* nm, D::SHADER_TYPE type) -> D::RefCntAutoPtr<D::IShader> {
		D::ShaderCreateInfo sci; sci.Desc.ShaderType = type; sci.Desc.Name = nm;
		sci.EntryPoint = "main"; sci.SourceLanguage = D::SHADER_SOURCE_LANGUAGE_HLSL;
		sci.Desc.UseCombinedTextureSamplers = true;
		sci.Source = src; sci.SourceLength = (D::Uint32)strlen(src);
		D::RefCntAutoPtr<D::IShader> s;
		dev->CreateShader(sci, &s);
		if (!s || s->GetStatus() != D::SHADER_STATUS_READY) EError("Bloom: shader '{}' failed to compile", nm);
		return s;
	};
	p.vs = mkShader(g_BloomVS, "BloomVS", D::SHADER_TYPE_VERTEX);
	p.shBright = mkShader(g_BloomBrightPS, "BloomBrightPS", D::SHADER_TYPE_PIXEL);
	p.shBlur = mkShader(g_BloomBlurPS, "BloomBlurPS", D::SHADER_TYPE_PIXEL);
	p.shComp = mkShader(g_BloomCompositePS, "BloomCompositePS", D::SHADER_TYPE_PIXEL);
	if (!p.vs || !p.shBright || !p.shBlur || !p.shComp) return CoreError::OperationFailed;

	D::SamplerDesc smp;
	smp.MinFilter = D::FILTER_TYPE_LINEAR; smp.MagFilter = D::FILTER_TYPE_LINEAR; smp.MipFilter = D::FILTER_TYPE_LINEAR;
	smp.AddressU = D::TEXTURE_ADDRESS_CLAMP; smp.AddressV = D::TEXTURE_ADDRESS_CLAMP; smp.AddressW = D::TEXTURE_ADDRESS_CLAMP;

	auto mkPSO = [&](const char* nm, D::IShader* ps, int nvars, D::ShaderResourceVariableDesc* vars,
	                 D::ImmutableSamplerDesc* ims, int nims, D::IPipelineState** out) {
		D::GraphicsPipelineStateCreateInfo ci;
		ci.PSODesc.Name = nm; ci.PSODesc.PipelineType = D::PIPELINE_TYPE_GRAPHICS;
		ci.pVS = p.vs; ci.pPS = ps;
		ci.GraphicsPipeline.NumRenderTargets = 1;
		ci.GraphicsPipeline.RTVFormats[0] = D::TEX_FORMAT_RGBA16_FLOAT;
		ci.GraphicsPipeline.PrimitiveTopology = D::PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		ci.GraphicsPipeline.RasterizerDesc.CullMode = D::CULL_MODE_NONE;
		ci.GraphicsPipeline.DepthStencilDesc.DepthEnable = false;
		ci.GraphicsPipeline.SmplDesc.Count = 1;
		ci.PSODesc.ResourceLayout.Variables = vars; ci.PSODesc.ResourceLayout.NumVariables = nvars;
		ci.PSODesc.ResourceLayout.ImmutableSamplers = ims; ci.PSODesc.ResourceLayout.NumImmutableSamplers = nims;
		ci.PSODesc.ResourceLayout.DefaultVariableType = D::SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
		dev->CreateGraphicsPipelineState(ci, out);
		return *out != nullptr;
	};

	D::ShaderResourceVariableDesc vvIn[] = { {D::SHADER_TYPE_PIXEL, "g_In", D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE} };
	D::ImmutableSamplerDesc imIn[] = { {D::SHADER_TYPE_PIXEL, "g_In", smp} };
	if (!mkPSO("BloomBrightPSO", p.shBright, 1, vvIn, imIn, 1, &p.psoBright)) { EError("Bloom: bright PSO failed"); return CoreError::OperationFailed; }
	if (!mkPSO("BloomBlurPSO", p.shBlur, 1, vvIn, imIn, 1, &p.psoBlur)) { EError("Bloom: blur PSO failed"); return CoreError::OperationFailed; }

	D::ShaderResourceVariableDesc vvComp[] = {
		{D::SHADER_TYPE_PIXEL, "g_Input", D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE},
		{D::SHADER_TYPE_PIXEL, "g_Bloom", D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE},
	};
	D::ImmutableSamplerDesc imComp[] = { {D::SHADER_TYPE_PIXEL, "g_Input", smp} };
	if (!mkPSO("BloomCompositePSO", p.shComp, 2, vvComp, imComp, 1, &p.psoComp)) { EError("Bloom: composite PSO failed"); return CoreError::OperationFailed; }

	D::BufferDesc bd; bd.Size = 16; bd.BindFlags = D::BIND_UNIFORM_BUFFER; bd.Usage = D::USAGE_DYNAMIC; bd.CPUAccessFlags = D::CPU_ACCESS_WRITE;
	bd.Name = "BloomBrightCB"; dev->CreateBuffer(bd, nullptr, &p.cbBright);
	bd.Name = "BloomBlurCB"; dev->CreateBuffer(bd, nullptr, &p.cbBlur);
	bd.Name = "BloomCompositeCB"; dev->CreateBuffer(bd, nullptr, &p.cbComp);
	if (!p.cbBright || !p.cbBlur || !p.cbComp) { EError("Bloom: CB creation failed"); return CoreError::OperationFailed; }
	if (auto* v = p.psoBright->GetStaticVariableByName(D::SHADER_TYPE_PIXEL, "BP")) v->Set(p.cbBright);
	if (auto* v = p.psoBlur->GetStaticVariableByName(D::SHADER_TYPE_PIXEL, "BP")) v->Set(p.cbBlur);
	if (auto* v = p.psoComp->GetStaticVariableByName(D::SHADER_TYPE_PIXEL, "CompCB")) v->Set(p.cbComp);
	p.psoBright->CreateShaderResourceBinding(&p.srbBright, true);
	p.psoBlur->CreateShaderResourceBinding(&p.srbBlur, true);
	p.psoComp->CreateShaderResourceBinding(&p.srbComp, true);

	p.ready = true;
	EInfo("Bloom effect: ready (IPostEffect layer)");
	return {};
}

void BloomEffect::onResize(UInt32 width, UInt32 height) {
	auto& p = *m_impl;
	p.bloomTex.Release(); p.blurTex.Release(); p.outTex.Release();
	p.bloomRTV.Release(); p.bloomSRV.Release(); p.blurRTV.Release(); p.blurSRV.Release(); p.outRTV.Release(); p.outSRV.Release();
	p.w = width; p.h = height;
	auto* dev = p.device();
	if (!dev || width == 0 || height == 0) return;
	D::TextureDesc td; td.Type = D::RESOURCE_DIM_TEX_2D; td.Width = width; td.Height = height;
	td.Format = D::TEX_FORMAT_RGBA16_FLOAT; td.BindFlags = D::BIND_SHADER_RESOURCE | D::BIND_RENDER_TARGET; td.Usage = D::USAGE_DEFAULT;
	td.Name = "BloomBright"; dev->CreateTexture(td, nullptr, &p.bloomTex);
	td.Name = "BloomBlur"; dev->CreateTexture(td, nullptr, &p.blurTex);
	td.Name = "BloomOut"; dev->CreateTexture(td, nullptr, &p.outTex);
	if (!p.bloomTex || !p.blurTex || !p.outTex) { EError("Bloom: texture creation failed ({}x{})", width, height); return; }
	p.bloomRTV = p.bloomTex->GetDefaultView(D::TEXTURE_VIEW_RENDER_TARGET);
	p.bloomSRV = p.bloomTex->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
	p.blurRTV = p.blurTex->GetDefaultView(D::TEXTURE_VIEW_RENDER_TARGET);
	p.blurSRV = p.blurTex->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
	p.outRTV = p.outTex->GetDefaultView(D::TEXTURE_VIEW_RENDER_TARGET);
	p.outSRV = p.outTex->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
}

void* BloomEffect::process(const PostEffectFrame& frame, void* inputSRV) {
	auto& p = *m_impl;
	if (!p.ready || !inputSRV) return inputSRV;
	if (frame.width != p.w || frame.height != p.h) onResize(frame.width, frame.height);
	if (!p.bloomTex || !p.blurTex || !p.outTex) return inputSRV;
	auto* ctx = p.ctx();
	if (!ctx) return inputSRV;

	D::DrawAttribs da; da.NumVertices = 3; da.Flags = D::DRAW_FLAG_VERIFY_ALL;

	// ---- bright pass: input -> bloomTex ----
	{ float b[4] = { p.threshold, 0.0f, 0.0f, 0.0f }; void* m = nullptr; ctx->MapBuffer(p.cbBright, D::MAP_WRITE, D::MAP_FLAG_DISCARD, m); if (m) { memcpy(m, b, 16); ctx->UnmapBuffer(p.cbBright, D::MAP_WRITE); } }
	if (auto* v = p.srbBright->GetVariableByName(D::SHADER_TYPE_PIXEL, "g_In")) v->Set(static_cast<D::ITextureView*>(inputSRV), D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	{ auto* rtv = p.bloomRTV.RawPtr(); ctx->SetRenderTargets(1, &rtv, nullptr, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION); }
	ctx->SetPipelineState(p.psoBright);
	ctx->CommitShaderResources(p.srbBright, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	ctx->Draw(da);

	// ---- separable Gaussian: H (bloom -> blur) then V (blur -> bloom), two iterations ----
	auto setBlurInput = [&](D::ITextureView* srv) {
		if (auto* v = p.srbBlur->GetVariableByName(D::SHADER_TYPE_PIXEL, "g_In")) v->Set(srv, D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	};
	const int iterations = 2;
	for (int it = 0; it < iterations; ++it) {
		setBlurInput(p.bloomSRV);
		{ float ts[2] = { p.radius / (float)frame.width, 0.0f }; void* m = nullptr; ctx->MapBuffer(p.cbBlur, D::MAP_WRITE, D::MAP_FLAG_DISCARD, m); if (m) { memcpy(m, ts, 8); ctx->UnmapBuffer(p.cbBlur, D::MAP_WRITE); } }
		{ auto* rtvH = p.blurRTV.RawPtr(); ctx->SetRenderTargets(1, &rtvH, nullptr, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION); }
		ctx->SetPipelineState(p.psoBlur);
		ctx->CommitShaderResources(p.srbBlur, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
		ctx->Draw(da);

		setBlurInput(p.blurSRV);
		{ float ts[2] = { 0.0f, p.radius / (float)frame.height }; void* m = nullptr; ctx->MapBuffer(p.cbBlur, D::MAP_WRITE, D::MAP_FLAG_DISCARD, m); if (m) { memcpy(m, ts, 8); ctx->UnmapBuffer(p.cbBlur, D::MAP_WRITE); } }
		{ auto* rtvV = p.bloomRTV.RawPtr(); ctx->SetRenderTargets(1, &rtvV, nullptr, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION); }
		ctx->CommitShaderResources(p.srbBlur, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
		ctx->Draw(da);
	}

	// ---- composite: out = input + bloom * intensity ----
	{ float b[4] = { p.intensity, 0.0f, 0.0f, 0.0f }; void* m = nullptr; ctx->MapBuffer(p.cbComp, D::MAP_WRITE, D::MAP_FLAG_DISCARD, m); if (m) { memcpy(m, b, 16); ctx->UnmapBuffer(p.cbComp, D::MAP_WRITE); } }
	if (auto* v = p.srbComp->GetVariableByName(D::SHADER_TYPE_PIXEL, "g_Input")) v->Set(static_cast<D::ITextureView*>(inputSRV), D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	if (auto* v = p.srbComp->GetVariableByName(D::SHADER_TYPE_PIXEL, "g_Bloom")) v->Set(p.bloomSRV, D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	{ auto* rtv = p.outRTV.RawPtr(); ctx->SetRenderTargets(1, &rtv, nullptr, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION); }
	ctx->SetPipelineState(p.psoComp);
	ctx->CommitShaderResources(p.srbComp, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	ctx->Draw(da);

	return p.outSRV.RawPtr();
}

EE_NAMESPACE_POSTPROCESS_END
