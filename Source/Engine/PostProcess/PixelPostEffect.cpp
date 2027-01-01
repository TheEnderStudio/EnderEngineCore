#include <PostProcess/PixelPostEffect.hpp>
#include <Rendering/RenderSubsystem.hpp>
#include <Core/Log.hpp>

#include <DiligentCore/Graphics/GraphicsEngine/interface/RenderDevice.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/DeviceContext.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Shader.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/PipelineState.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Buffer.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Texture.h>
#include <DiligentCore/Common/interface/RefCntAutoPtr.hpp>

#include <cstring>

namespace D = Diligent;

EE_NAMESPACE_POSTPROCESS_BEGIN
using namespace EnderEngine::Rendering;

// Full-screen triangle generated from SV_VertexID; same convention as the tone-map pass.
static const char* g_PostEffectVS = R"(
struct VSOut { float4 Pos : SV_POSITION; float2 UV : TEXCOORD0; };
VSOut main(uint vid : SV_VertexID) {
    VSOut o;
    float2 uv = float2((vid << 1) & 2, vid & 2);
    o.Pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    o.UV = uv;
    return o;
}
)";

struct PixelPostEffect::Impl {
	String name;
	RenderSubsystem* renderer = nullptr;
	const char* pixelSource = nullptr;
	UInt32 paramsSize = 0;
	bool enabled = true;
	bool ready = false;

	D::RefCntAutoPtr<D::IShader> vs, ps;
	D::RefCntAutoPtr<D::IPipelineState> pso;
	D::RefCntAutoPtr<D::IShaderResourceBinding> srb;
	D::RefCntAutoPtr<D::IBuffer> cb;
	D::RefCntAutoPtr<D::ITexture> outTex;
	D::RefCntAutoPtr<D::ITextureView> outSRV, outRTV;
	UInt32 w = 0, h = 0;
	Vector<UInt8> params;

	D::IRenderDevice* device() const {
		return renderer ? static_cast<D::IRenderDevice*>(renderer->getDevice()) : nullptr;
	}
	D::IDeviceContext* ctx() const {
		return renderer ? static_cast<D::IDeviceContext*>(renderer->getContext()) : nullptr;
	}
};

PixelPostEffect::PixelPostEffect(const char* name, const char* pixelSource, UInt32 paramsSize)
	: m_impl(std::make_unique<Impl>()) {
	m_impl->name = name ? name : "PixelPostEffect";
	m_impl->pixelSource = pixelSource ? pixelSource : "";
	m_impl->paramsSize = paramsSize;
	if (paramsSize > 0) m_impl->params.resize(paramsSize, 0);
}

PixelPostEffect::~PixelPostEffect() = default;

const char* PixelPostEffect::name() const { return m_impl->name.c_str(); }
bool PixelPostEffect::enabled() const { return m_impl->enabled; }
void PixelPostEffect::setEnabled(bool enable) { m_impl->enabled = enable; }
void PixelPostEffect::attachToRenderer(RenderSubsystem* renderer) { m_impl->renderer = renderer; }

void PixelPostEffect::shutdown() {
	auto& p = *m_impl;
	if (auto* context = p.ctx()) context->WaitForIdle();
	p.srb.Release(); p.pso.Release(); p.vs.Release(); p.ps.Release(); p.cb.Release();
	p.outTex.Release(); p.outSRV.Release(); p.outRTV.Release();
	p.ready = false;
	p.w = p.h = 0;
}

Result<void, CoreError> PixelPostEffect::initialize() {
	auto& p = *m_impl;
	auto* dev = p.device();
	auto* ctx = p.ctx();
	if (!dev || !ctx) { EError("PixelPostEffect '{}': no renderer attached", p.name); return CoreError::OperationFailed; }
	if (p.ready) return {};

	{
		D::ShaderCreateInfo sci; sci.Desc.ShaderType = D::SHADER_TYPE_VERTEX; sci.Desc.Name = "PixelPostEffectVS";
		sci.EntryPoint = "main"; sci.SourceLanguage = D::SHADER_SOURCE_LANGUAGE_HLSL;
		sci.Desc.UseCombinedTextureSamplers = true;
		sci.Source = g_PostEffectVS; sci.SourceLength = (D::Uint32)strlen(g_PostEffectVS);
		dev->CreateShader(sci, &p.vs);
		if (!p.vs || p.vs->GetStatus() != D::SHADER_STATUS_READY) { EError("PixelPostEffect '{}': vertex shader failed", p.name); return CoreError::OperationFailed; }
	}
	{
		D::ShaderCreateInfo sci; sci.Desc.ShaderType = D::SHADER_TYPE_PIXEL; sci.Desc.Name = "PixelPostEffectPS";
		sci.EntryPoint = "main"; sci.SourceLanguage = D::SHADER_SOURCE_LANGUAGE_HLSL;
		sci.Desc.UseCombinedTextureSamplers = true;
		sci.Source = p.pixelSource; sci.SourceLength = (D::Uint32)strlen(p.pixelSource);
		dev->CreateShader(sci, &p.ps);
		if (!p.ps || p.ps->GetStatus() != D::SHADER_STATUS_READY) { EError("PixelPostEffect '{}': pixel shader failed to compile", p.name); return CoreError::OperationFailed; }
	}

	D::GraphicsPipelineStateCreateInfo ci;
	ci.PSODesc.Name = "PixelPostEffectPSO";
	ci.PSODesc.PipelineType = D::PIPELINE_TYPE_GRAPHICS;
	ci.pVS = p.vs; ci.pPS = p.ps;
	ci.GraphicsPipeline.NumRenderTargets = 1;
	ci.GraphicsPipeline.RTVFormats[0] = D::TEX_FORMAT_RGBA16_FLOAT;   // HDR colour; the tone map runs after the stack
	ci.GraphicsPipeline.PrimitiveTopology = D::PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	ci.GraphicsPipeline.RasterizerDesc.CullMode = D::CULL_MODE_NONE;
	ci.GraphicsPipeline.DepthStencilDesc.DepthEnable = false;
	ci.GraphicsPipeline.SmplDesc.Count = 1;

	D::ShaderResourceVariableDesc vars[] = {
		{ D::SHADER_TYPE_PIXEL, "g_Input", D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE },
	};
	ci.PSODesc.ResourceLayout.Variables = vars;
	ci.PSODesc.ResourceLayout.NumVariables = 1;
	ci.PSODesc.ResourceLayout.DefaultVariableType = D::SHADER_RESOURCE_VARIABLE_TYPE_STATIC;

	D::SamplerDesc smp;
	smp.MinFilter = D::FILTER_TYPE_LINEAR; smp.MagFilter = D::FILTER_TYPE_LINEAR; smp.MipFilter = D::FILTER_TYPE_LINEAR;
	smp.AddressU = D::TEXTURE_ADDRESS_CLAMP; smp.AddressV = D::TEXTURE_ADDRESS_CLAMP; smp.AddressW = D::TEXTURE_ADDRESS_CLAMP;
	D::ImmutableSamplerDesc im[] = { { D::SHADER_TYPE_PIXEL, "g_Input", smp } };
	ci.PSODesc.ResourceLayout.ImmutableSamplers = im;
	ci.PSODesc.ResourceLayout.NumImmutableSamplers = 1;

	dev->CreateGraphicsPipelineState(ci, &p.pso);
	if (!p.pso) { EError("PixelPostEffect '{}': PSO creation failed", p.name); return CoreError::OperationFailed; }

	if (p.paramsSize > 0) {
		D::BufferDesc bd; bd.Name = "PixelPostEffectParams"; bd.Size = p.paramsSize;
		bd.BindFlags = D::BIND_UNIFORM_BUFFER; bd.Usage = D::USAGE_DYNAMIC; bd.CPUAccessFlags = D::CPU_ACCESS_WRITE;
		dev->CreateBuffer(bd, nullptr, &p.cb);
		if (!p.cb) { EError("PixelPostEffect '{}': params buffer creation failed", p.name); return CoreError::OperationFailed; }
		if (auto* v = p.pso->GetStaticVariableByName(D::SHADER_TYPE_PIXEL, "EffectParams")) v->Set(p.cb);
	}
	p.pso->CreateShaderResourceBinding(&p.srb, true);

	p.ready = true;
	EInfo("PostEffect '{}': ready ({} parameter bytes)", p.name, p.paramsSize);
	return {};
}

Result<void, CoreError> PixelPostEffect::rebuild() {
	shutdown();
	return initialize();
}

void PixelPostEffect::setParams(const void* data, UInt32 size) {
	auto& p = *m_impl;
	if (p.paramsSize == 0 || !data) return;
	const UInt32 n = size < p.paramsSize ? size : p.paramsSize;
	memcpy(p.params.data(), data, n);
}

void PixelPostEffect::onResize(UInt32 width, UInt32 height) {
	auto& p = *m_impl;
	p.outTex.Release(); p.outSRV.Release(); p.outRTV.Release();
	p.w = width; p.h = height;
	auto* dev = p.device();
	if (!dev || width == 0 || height == 0) return;
	D::TextureDesc td; td.Name = "PixelPostEffectOut"; td.Type = D::RESOURCE_DIM_TEX_2D;
	td.Width = width; td.Height = height; td.Format = D::TEX_FORMAT_RGBA16_FLOAT;
	td.BindFlags = D::BIND_SHADER_RESOURCE | D::BIND_RENDER_TARGET; td.Usage = D::USAGE_DEFAULT;
	dev->CreateTexture(td, nullptr, &p.outTex);
	if (p.outTex) {
		p.outSRV = p.outTex->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
		p.outRTV = p.outTex->GetDefaultView(D::TEXTURE_VIEW_RENDER_TARGET);
	}
}

void* PixelPostEffect::process(const PostEffectFrame& frame, void* inputSRV) {
	auto& p = *m_impl;
	if (!p.ready || !inputSRV) return inputSRV;
	if (frame.width != p.w || frame.height != p.h) onResize(frame.width, frame.height);
	if (!p.outTex || !p.outSRV || !p.outRTV) return inputSRV;
	auto* ctx = p.ctx();
	if (!ctx) return inputSRV;

	if (p.cb && p.paramsSize > 0) {
		void* m = nullptr;
		ctx->MapBuffer(p.cb, D::MAP_WRITE, D::MAP_FLAG_DISCARD, m);
		if (m) { memcpy(m, p.params.data(), p.paramsSize); ctx->UnmapBuffer(p.cb, D::MAP_WRITE); }
	}
	if (auto* v = p.srb->GetVariableByName(D::SHADER_TYPE_PIXEL, "g_Input"))
		v->Set(static_cast<D::ITextureView*>(inputSRV), D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);

	auto* rtv = p.outRTV.RawPtr();
	ctx->SetRenderTargets(1, &rtv, nullptr, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	ctx->SetPipelineState(p.pso);
	ctx->CommitShaderResources(p.srb, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	D::DrawAttribs da; da.NumVertices = 3; da.Flags = D::DRAW_FLAG_VERIFY_ALL;
	ctx->Draw(da);

	return p.outSRV.RawPtr();
}

EE_NAMESPACE_POSTPROCESS_END
