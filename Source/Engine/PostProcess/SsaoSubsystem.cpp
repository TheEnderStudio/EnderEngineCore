#include <PostProcess/SsaoSubsystem.hpp>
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

#include <cmath>
#include <cstring>

namespace D = Diligent;

EE_NAMESPACE_POSTPROCESS_BEGIN
using namespace EnderEngine::Rendering;

namespace {

// Normals from the depth buffer. The forward raster path has no normal target, so this pass
// reconstructs a world-space normal per pixel from the neighbouring depth values. One-sided
// differences are chosen per axis from whichever neighbour is nearer, which keeps the normal
// from smearing across silhouettes.
static const char* g_DepthNormalCS = R"(
Texture2D<float>    g_Depth  : register(t0);
RWTexture2D<float4> g_Normal : register(u0);

cbuffer NCB : register(b0)
{
    float4x4 g_InvVP;     // inverse of the (jittered) projection the depth came from
    float4   g_Dim;       // xy = size
    float4   g_CamPos;
};

float3 WorldAt(int2 p)
{
    const float d = g_Depth.Load(int3(p, 0)).x;
    const float2 uv = (float2(p) + 0.5) / g_Dim.xy;
    // The CB holds the D^T buffer (toFxMatrix), which DiligentFX's own shaders consume as
    // mul(vector, matrix). This shader is ours, so it must use the same row-vector order.
    const float4 c = mul(float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), d, 1.0), g_InvVP);
    return c.xyz / max(c.w, 1e-6);
}

[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
    uint2 dim;
    g_Normal.GetDimensions(dim.x, dim.y);
    if (id.x >= dim.x || id.y >= dim.y) return;

    const int2 p = int2(id);
    if (g_Depth.Load(int3(p, 0)).x >= 1.0) { g_Normal[id] = float4(0.0, 0.0, 0.0, 1.0); return; }

    const int2 pr = int2(min(p.x + 1, (int)dim.x - 1), p.y);
    const int2 pl = int2(max(p.x - 1, 0), p.y);
    const int2 pu = int2(p.x, min(p.y - 1, (int)dim.y - 1));
    const int2 pd = int2(p.x, max(p.y + 1, 0));
    const float3 c  = WorldAt(p);
    const float3 wr = WorldAt(pr), wl = WorldAt(pl), wu = WorldAt(pu), wd = WorldAt(pd);

    // Use the nearer neighbour on each axis: the farther one may be across an edge.
    const float3 dx = (length(wr - c) < length(wl - c)) ? (wr - c) : (c - wl);
    const float3 dy = (length(wu - c) < length(wd - c)) ? (wu - c) : (c - wd);
    float3 n = normalize(cross(dx, dy));
    if (dot(n, c - g_CamPos.xyz) > 0.0) n = -n; // face the camera
    g_Normal[id] = float4(n, 1.0);
}
)";

D::float4x4 toFxMatrix(const Mat4& m) {
	D::float4x4 r;
	for (int row = 0; row < 4; ++row)
		for (int col = 0; col < 4; ++col) r[row][col] = m[col][row];
	return r;
}

} // namespace

struct SsaoSubsystem::Impl {
	RenderSubsystem* renderer = nullptr;
	PostFXShared* shared = nullptr;
	bool enabled = false;
	F32  strength = 1.0f;
	F32  radius = 2.0f;
	F32  stability = 0.6f;
	bool ready = false;

	Uptr<D::ScreenSpaceAmbientOcclusion> ssao;
	D::HLSL::ScreenSpaceAmbientOcclusionAttribs attribs{};

	D::RefCntAutoPtr<D::ITexture> normalTex;
	D::RefCntAutoPtr<D::ITextureView> normalSRV, normalUAV;
	D::RefCntAutoPtr<D::IPipelineState> normalPso;
	D::RefCntAutoPtr<D::IShaderResourceBinding> normalSrb;
	D::RefCntAutoPtr<D::IShader> normalShader;
	D::RefCntAutoPtr<D::IBuffer> normalCb;

	UInt32 width = 0, height = 0;
	bool resetPending = true;
	F32 lastMs = 0.0f;

	D::IRenderDevice* device() const {
		return renderer ? static_cast<D::IRenderDevice*>(renderer->getDevice()) : nullptr;
	}
	D::IDeviceContext* ctx() const {
		return renderer ? static_cast<D::IDeviceContext*>(renderer->getContext()) : nullptr;
	}
	bool ensureTargets(UInt32 w, UInt32 h);
};

bool SsaoSubsystem::Impl::ensureTargets(UInt32 w, UInt32 h) {
	auto* dev = device();
	if (!dev || w == 0 || h == 0) return false;
	if (normalTex && width == w && height == h) return true;
	D::TextureDesc td;
	td.Name = "SsaoNormals";
	td.Type = D::RESOURCE_DIM_TEX_2D;
	td.Width = w;
	td.Height = h;
	td.Format = D::TEX_FORMAT_RGBA16_FLOAT;
	td.BindFlags = D::BIND_SHADER_RESOURCE | D::BIND_UNORDERED_ACCESS;
	td.Usage = D::USAGE_DEFAULT;
	normalTex.Release(); normalSRV.Release(); normalUAV.Release();
	dev->CreateTexture(td, nullptr, &normalTex);
	if (!normalTex) return false;
	normalSRV = normalTex->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
	normalUAV = normalTex->GetDefaultView(D::TEXTURE_VIEW_UNORDERED_ACCESS);
	width = w; height = h;
	resetPending = true;
	return normalSRV && normalUAV;
}

SsaoSubsystem::SsaoSubsystem() : Subsystem("Ssao"), m_impl(std::make_unique<Impl>()) {}
SsaoSubsystem::~SsaoSubsystem() = default;

void SsaoSubsystem::attachToRenderer(RenderSubsystem* r) { m_impl->renderer = r; }
void SsaoSubsystem::setPostFX(PostFXShared* s) { m_impl->shared = s; }

void SsaoSubsystem::setEnabled(bool e) {
	auto& p = *m_impl;
	if (p.enabled == e) return;
	p.enabled = e;
	p.resetPending = true;
}
bool SsaoSubsystem::enabled() const { return m_impl->enabled; }
void SsaoSubsystem::setStrength(F32 s) { m_impl->strength = std::clamp(s, 0.0f, 1.0f); }
F32 SsaoSubsystem::strength() const { return m_impl->strength; }
void SsaoSubsystem::setRadius(F32 r) { m_impl->radius = std::max(r, 0.01f); }
F32 SsaoSubsystem::radius() const { return m_impl->radius; }
void SsaoSubsystem::setTemporalStability(F32 s) { m_impl->stability = std::clamp(s, 0.0f, 0.98f); }
F32 SsaoSubsystem::temporalStability() const { return m_impl->stability; }
void SsaoSubsystem::resetHistory() { m_impl->resetPending = true; }
F32 SsaoSubsystem::lastRenderMs() const { return m_impl->lastMs; }
void* SsaoSubsystem::debugNormalsSRV() const { return m_impl->normalSRV.RawPtr(); }

Result<void, CoreError> SsaoSubsystem::onInitialize() {
	auto& p = *m_impl;
	auto* dev = p.device();
	auto* ctx = p.ctx();
	if (!dev || !ctx || !p.renderer) { EError("SSAO: no renderer attached"); return CoreError::OperationFailed; }

	D::ShaderCreateInfo ci;
	ci.Desc.Name = "DepthNormalCS";
	ci.Desc.ShaderType = D::SHADER_TYPE_COMPUTE;
	ci.EntryPoint = "main";
	ci.SourceLanguage = D::SHADER_SOURCE_LANGUAGE_HLSL;
	ci.Source = g_DepthNormalCS;
	ci.SourceLength = static_cast<D::Uint32>(strlen(g_DepthNormalCS));
	dev->CreateShader(ci, &p.normalShader);
	if (!p.normalShader || p.normalShader->GetStatus() != D::SHADER_STATUS_READY) {
		EError("SSAO: normal reconstruction shader failed");
		return CoreError::OperationFailed;
	}
	D::ComputePipelineStateCreateInfo pci;
	pci.PSODesc.Name = "DepthNormalPSO";
	pci.PSODesc.PipelineType = D::PIPELINE_TYPE_COMPUTE;
	pci.PSODesc.ResourceLayout.DefaultVariableType = D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;
	pci.pCS = p.normalShader;
	dev->CreateComputePipelineState(pci, &p.normalPso);
	if (!p.normalPso) { EError("SSAO: normal reconstruction PSO failed"); return CoreError::OperationFailed; }
	p.normalPso->CreateShaderResourceBinding(&p.normalSrb, true);
	D::BufferDesc bd;
	bd.Name = "DepthNormalCB";
	bd.Size = 16 * 6; // matrix + two float4
	bd.BindFlags = D::BIND_UNIFORM_BUFFER;
	bd.Usage = D::USAGE_DYNAMIC;
	bd.CPUAccessFlags = D::CPU_ACCESS_WRITE;
	dev->CreateBuffer(bd, nullptr, &p.normalCb);
	if (p.normalCb && p.normalSrb) {
		if (auto* v = p.normalSrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "NCB")) v->Set(p.normalCb);
	}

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
	p.ready = true;
	EInfo("SSAO: ready (DiligentFX screen-space ambient occlusion)");
	return {};
}

void SsaoSubsystem::onShutdown() {
	auto& p = *m_impl;
	if (auto* context = p.ctx()) context->WaitForIdle();
	p.ssao.reset();
	p.normalSrb.Release(); p.normalPso.Release(); p.normalShader.Release(); p.normalCb.Release();
	p.normalTex.Release(); p.normalSRV.Release(); p.normalUAV.Release();
	p.ready = false;
	p.width = p.height = 0;
}

void* SsaoSubsystem::render(const SsaoInput& in) {
	auto& p = *m_impl;
	if (!p.enabled || !p.ready || !in.depthSRV || !p.shared || !p.shared->raw()) return nullptr;
	if (!p.ensureTargets(in.width, in.height)) return nullptr;
	auto* dev = p.device();
	auto* ctx = p.ctx();
	if (!dev || !ctx) return nullptr;

	// 1) normals from depth
	{
		struct NCB { D::float4x4 invVP; D::float4 dim; D::float4 cam; } cb;
		cb.invVP = toFxMatrix(in.viewProjInv);
		cb.dim = D::float4((float)in.width, (float)in.height, 0.0f, 0.0f);
		cb.cam = D::float4(in.cameraPos.x, in.cameraPos.y, in.cameraPos.z, 1.0f);
		void* mapped = nullptr;
		ctx->MapBuffer(p.normalCb, D::MAP_WRITE, D::MAP_FLAG_DISCARD, mapped);
		if (mapped) { memcpy(mapped, &cb, sizeof(cb)); ctx->UnmapBuffer(p.normalCb, D::MAP_WRITE); }
		if (auto* v = p.normalSrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Depth"))
			v->Set(static_cast<D::ITextureView*>(in.depthSRV), D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
		if (auto* v = p.normalSrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Normal"))
			v->Set(p.normalUAV, D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
		ctx->SetPipelineState(p.normalPso);
		ctx->CommitShaderResources(p.normalSrb, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
		D::DispatchComputeAttribs da;
		da.ThreadGroupCountX = (in.width + 7) / 8;
		da.ThreadGroupCountY = (in.height + 7) / 8;
		da.ThreadGroupCountZ = 1;
		ctx->DispatchCompute(da);
	}

	// 2) DiligentFX SSAO on the shared context (TAA already fed it this frame's cameras/depth)
	D::PostFXContext* fx = static_cast<D::PostFXContext*>(p.shared->raw());
	p.ssao->PrepareResources(dev, ctx, fx, D::ScreenSpaceAmbientOcclusion::FEATURE_FLAG_NONE);
	p.attribs.EffectRadius = p.radius;
	// Temporal accumulation is the main source of screen-space ghosting; it is a knob so it can be
	// turned down when the normals/depth are noisy (they are reconstructed, not written).
	p.attribs.TemporalStabilityFactor = p.stability;
	p.attribs.ResetAccumulation = p.resetPending ? 1 : 0;

	D::ScreenSpaceAmbientOcclusion::RenderAttributes ra{};
	ra.pDevice = dev;
	ra.pDeviceContext = ctx;
	ra.pPostFXContext = fx;
	ra.pDepthBufferSRV = static_cast<D::ITextureView*>(in.depthSRV);
	ra.pNormalBufferSRV = p.normalSRV;
	ra.pSSAOAttribs = &p.attribs;
	p.ssao->Execute(ra);
	p.resetPending = false;

	return p.ssao->GetAmbientOcclusionSRV();
}

EE_NAMESPACE_POSTPROCESS_END
