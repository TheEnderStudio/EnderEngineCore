#include <PostProcess/TemporalAAEffect.hpp>
#include <PostProcess/PostFXShared.hpp>
#include <Rendering/RenderSubsystem.hpp>
#include <Core/Log.hpp>
#include <glm/gtc/matrix_inverse.hpp>

#include <Engine/Core/Types.hpp>

#include <DiligentFX/PostProcess/Common/interface/PostFXContext.hpp>
#include <DiligentFX/PostProcess/TemporalAntiAliasing/interface/TemporalAntiAliasing.hpp>

namespace Diligent {
namespace HLSL {
// CameraAttribs / TemporalAntiAliasingAttribs live in the .fxh files; PostFXContext only
// forward-declares the camera, so both are pulled in here, inside the HLSL namespace - the same
// way DiligentFX's own headers do it.
#include <Shaders/Common/public/BasicStructures.fxh>
#include <Shaders/PostProcess/TemporalAntiAliasing/public/TemporalAntiAliasingStructures.fxh>
} // namespace HLSL
} // namespace Diligent

#include <DiligentCore/Graphics/GraphicsEngine/interface/RenderDevice.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/DeviceContext.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Shader.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/PipelineState.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Buffer.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Texture.h>

#include <DiligentCore/Common/interface/RefCntAutoPtr.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace D = Diligent;

EE_NAMESPACE_POSTPROCESS_BEGIN
using namespace EnderEngine::Rendering;

namespace {

// Camera-motion velocity buffer: the only part of the resolve this subsystem writes itself.
//
// The convention is the NDC-space delta (currNDC - prevNDC), which is what DiligentFX's TAA
// shader expects, and the jitter is deliberately excluded - the effect adds it back from the
// camera attributes.
static const char* g_MotionVectorCS = R"(
Texture2D<float>    g_Depth : register(t0);
RWTexture2D<float2> g_Out   : register(u0);

cbuffer MV : register(b0)
{
    float4x4 g_InvViewProjJittered; // the projection the depth was rendered with
    float4x4 g_CurrVP;              // unjittered, this frame
    float4x4 g_PrevVP;              // unjittered, previous frame
};

[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
    uint2 dim;
    g_Out.GetDimensions(dim.x, dim.y);
    if (id.x >= dim.x || id.y >= dim.y) return;

    const float2 uv = (float2(id) + 0.5) / float2(dim);
    const float depth = g_Depth.Load(int3(id, 0)).x;
    if (depth >= 1.0)
    {
        g_Out[id] = float2(0.0, 0.0); // background: nothing to reproject
        return;
    }

    // Matrices are stored transposed for the DiligentFX convention: multiply vector-first.
    const float4 clip = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), depth, 1.0);
    const float4 worldH = mul(clip, g_InvViewProjJittered);
    const float3 world = worldH.xyz / max(worldH.w, 1e-6);

    const float4 curr = mul(float4(world, 1.0), g_CurrVP);
    const float4 prev = mul(float4(world, 1.0), g_PrevVP);
    if (curr.w <= 1e-5 || prev.w <= 1e-5)
    {
        g_Out[id] = float2(0.0, 0.0);
        return;
    }
    g_Out[id] = curr.xy / curr.w - prev.xy / prev.w;
}
)";

D::float4x4 toFxMatrix(const Mat4& m) {
	D::float4x4 r;
	for (int row = 0; row < 4; ++row)
		for (int col = 0; col < 4; ++col) r[row][col] = m[col][row];
	return r;
}

} // namespace

struct TemporalAAEffect::Impl {
	Rendering::RenderSubsystem* renderer = nullptr;
	bool enabled = false;
	F32  stability = 0.7f;
	bool ready = false;

	// DiligentFX objects (the resolve implementation lives in DiligentFX.lib).
	PostFXShared* shared = nullptr;
	Uptr<D::TemporalAntiAliasing> taa;
	D::HLSL::TemporalAntiAliasingAttribs attribs{};

	// The velocity buffer and its pass.
	D::RefCntAutoPtr<D::ITexture> motionTex;
	D::RefCntAutoPtr<D::ITextureView> motionSRV, motionUAV;
	D::RefCntAutoPtr<D::IPipelineState> motionPso;
	D::RefCntAutoPtr<D::IShaderResourceBinding> motionSrb;
	D::RefCntAutoPtr<D::IShader> motionShader;
	D::RefCntAutoPtr<D::IBuffer> motionCB;

	UInt32 width = 0, height = 0;
	UInt32 frameIndex = 0;
	Vec2   jitterPixels = Vec2(0.0f);
	Vec2   jitterNDC = Vec2(0.0f);
	Vec2   prevJitterNDC = Vec2(0.0f);
	Mat4   prevView = Mat4(1.0f);
	Mat4   prevProj = Mat4(1.0f);
	bool   hasPrevCamera = false;
	bool   resetPending = true;
	F32    lastMs = 0.0f;

	D::IRenderDevice* device() const {
		return renderer ? static_cast<D::IRenderDevice*>(renderer->getDevice()) : nullptr;
	}
	D::IDeviceContext* ctx() const {
		return renderer ? static_cast<D::IDeviceContext*>(renderer->getContext()) : nullptr;
	}

	bool createMotionResources();
	bool ensureTargets(UInt32 w, UInt32 h);
	D::HLSL::CameraAttribs makeCamera(const Mat4& view, const Mat4& proj, const Vec3& position,
		const Vec2& jitterNDC, UInt32 index) const;
};

D::HLSL::CameraAttribs TemporalAAEffect::Impl::makeCamera(const Mat4& view, const Mat4& proj,
	const Vec3& position, const Vec2& jitterNDCIn, UInt32 index) const {
	D::HLSL::CameraAttribs cam{};
	cam.f4Position = D::float4(position.x, position.y, position.z, 1.0f);
	cam.f4ViewportSize = D::float4((float)width, (float)height,
		width > 0 ? 1.0f / (float)width : 0.0f, height > 0 ? 1.0f / (float)height : 0.0f);
	cam.fNearPlaneZ = 0.1f;
	cam.fFarPlaneZ = 1000.0f;
	// The engine projects with a left-handed, "NDC y up" transform: handness -1 keeps
	// DiligentFX's reprojection in the same space, and a wrong value here shows up as the whole
	// image slowly sliding instead of a sharp still image.
	cam.fHandness = -1.0f;
	cam.uiFrameIndex = index;
	cam.f2Jitter = D::float2(jitterNDCIn.x, jitterNDCIn.y);

	const Mat4 viewProj = proj * view;
	cam.mView = toFxMatrix(view);
	cam.mProj = toFxMatrix(proj);
	cam.mViewProj = toFxMatrix(viewProj);
	cam.mViewInv = toFxMatrix(glm::inverse(view));
	cam.mProjInv = toFxMatrix(glm::inverse(proj));
	cam.mViewProjInv = toFxMatrix(glm::inverse(viewProj));
	return cam;
}

bool TemporalAAEffect::Impl::createMotionResources() {
	auto* dev = device();
	if (!dev) return false;

	D::ShaderCreateInfo ci;
	ci.Desc.Name = "MotionVectorCS";
	ci.Desc.ShaderType = D::SHADER_TYPE_COMPUTE;
	ci.EntryPoint = "main";
	ci.SourceLanguage = D::SHADER_SOURCE_LANGUAGE_HLSL;
	ci.Source = g_MotionVectorCS;
	ci.SourceLength = static_cast<D::Uint32>(strlen(g_MotionVectorCS));
	dev->CreateShader(ci, &motionShader);
	if (!motionShader || motionShader->GetStatus() != D::SHADER_STATUS_READY) {
		EError("TAA: motion vector shader failed");
		return false;
	}

	D::ComputePipelineStateCreateInfo pci;
	pci.PSODesc.Name = "MotionVectorPSO";
	pci.PSODesc.PipelineType = D::PIPELINE_TYPE_COMPUTE;
	pci.PSODesc.ResourceLayout.DefaultVariableType = D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;
	pci.pCS = motionShader;
	dev->CreateComputePipelineState(pci, &motionPso);
	if (!motionPso) { EError("TAA: motion vector PSO failed"); return false; }
	motionPso->CreateShaderResourceBinding(&motionSrb, true);

	D::BufferDesc bd;
	bd.Name = "MotionVectorCB";
	bd.Size = 16 * 12; // three 4x4 matrices
	bd.BindFlags = D::BIND_UNIFORM_BUFFER;
	bd.Usage = D::USAGE_DYNAMIC;
	bd.CPUAccessFlags = D::CPU_ACCESS_WRITE;
	dev->CreateBuffer(bd, nullptr, &motionCB);
	if (!motionCB) { EError("TAA: motion vector CB failed"); return false; }
	if (motionSrb) {
		if (auto* v = motionSrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "MV")) v->Set(motionCB);
	}
	return true;
}

bool TemporalAAEffect::Impl::ensureTargets(UInt32 w, UInt32 h) {
	auto* dev = device();
	if (!dev || w == 0 || h == 0) return false;
	if (motionTex && width == w && height == h) return true;

	D::TextureDesc td;
	td.Name = "MotionVectors";
	td.Type = D::RESOURCE_DIM_TEX_2D;
	td.Width = w;
	td.Height = h;
	td.Format = D::TEX_FORMAT_RG16_FLOAT;
	td.BindFlags = D::BIND_SHADER_RESOURCE | D::BIND_UNORDERED_ACCESS;
	td.Usage = D::USAGE_DEFAULT;
	motionTex.Release();
	motionSRV.Release();
	motionUAV.Release();
	dev->CreateTexture(td, nullptr, &motionTex);
	if (!motionTex) return false;
	motionSRV = motionTex->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
	motionUAV = motionTex->GetDefaultView(D::TEXTURE_VIEW_UNORDERED_ACCESS);

	width = w;
	height = h;
	hasPrevCamera = false;
	resetPending = true;
	return motionSRV && motionUAV;
}

TemporalAAEffect::TemporalAAEffect() : m_impl(std::make_unique<Impl>()) {}
TemporalAAEffect::~TemporalAAEffect() = default;

void TemporalAAEffect::attachToRenderer(RenderSubsystem* r) { m_impl->renderer = r; }
void TemporalAAEffect::setPostFX(PostFXShared* shared) { m_impl->shared = shared; }
PostFXShared* TemporalAAEffect::postFX() const { return m_impl->shared; }
void* TemporalAAEffect::motionVectorSRV() const { return m_impl->motionSRV.RawPtr(); }
void TemporalAAEffect::prepare(UInt32 width, UInt32 height) { m_impl->ensureTargets(width, height); }

void TemporalAAEffect::setEnabled(bool enable) {
	auto& p = *m_impl;
	if (p.enabled == enable) return;
	p.enabled = enable;
	p.resetPending = true; // switching on must not blend a stale history
}

bool TemporalAAEffect::enabled() const { return m_impl->enabled; }
void TemporalAAEffect::setStability(F32 s) { m_impl->stability = std::clamp(s, 0.0f, 0.99f); }
F32 TemporalAAEffect::stability() const { return m_impl->stability; }
void TemporalAAEffect::resetHistory() { m_impl->resetPending = true; }
F32 TemporalAAEffect::lastResolveMs() const { return m_impl->lastMs; }

Vec2 TemporalAAEffect::nextJitterPixels() {
	auto& p = *m_impl;
	if (p.taa) {
		const D::float2 j = p.taa->GetJitterOffset(0);
		p.jitterPixels = Vec2(j.x, j.y);
	}
	return p.jitterPixels;
}

Result<void, CoreError> TemporalAAEffect::initialize() {
	auto& p = *m_impl;
	auto* dev = p.device();
	auto* ctx = p.ctx();
	if (!dev || !ctx || !p.renderer) {
		EError("TAA: no renderer/device attached");
		return CoreError::OperationFailed;
	}
	if (!p.createMotionResources()) return CoreError::OperationFailed;

	// DiligentFX's effects share a render state cache and a PostFXContext (which owns the
	// blue noise, the depth-copy helpers and the camera constant buffer).
	// No RenderStateCache: it is an optional PSO/state cache hint, and pulling it in links
	// GraphicsTools objects that reference xxhash and the GL backend, which this build does not
	// need otherwise.
	D::TemporalAntiAliasing::CreateInfo tci;
	tci.EnableAsyncCreation = false;
	p.taa = std::make_unique<D::TemporalAntiAliasing>(dev, tci);
	if (!p.taa) {
		EError("TAA: DiligentFX objects could not be created");
		return CoreError::OperationFailed;
	}
	p.attribs = D::HLSL::TemporalAntiAliasingAttribs{};
	p.ready = true;
	EInfo("TAA: ready (DiligentFX temporal anti-aliasing)");
	return {};
}

void TemporalAAEffect::shutdown() {
	auto& p = *m_impl;
	// The DiligentFX effects own GPU resources; make sure none of their work is still in flight
	// when they are destroyed.
	if (auto* context = p.ctx()) context->WaitForIdle();
	p.taa.reset();
	p.motionSrb.Release();
	p.motionPso.Release();
	p.motionShader.Release();
	p.motionCB.Release();
	p.motionTex.Release();
	p.motionSRV.Release();
	p.motionUAV.Release();
	p.ready = false;
	p.width = p.height = 0;
	p.hasPrevCamera = false;
}

void* TemporalAAEffect::render(const TemporalAAInput& in) {
	auto& p = *m_impl;
	if (!p.enabled || !p.ready || !in.colorSRV || !in.depthSRV) return in.colorSRV;
	if (!p.ensureTargets(in.width, in.height)) return in.colorSRV;
	auto* dev = p.device();
	auto* ctx = p.ctx();
	if (!dev || !ctx) return in.colorSRV;

	// 1) camera-motion velocity buffer
	{
		struct MotionCBData {
			D::float4x4 invViewProjJittered;
			D::float4x4 currVP;
			D::float4x4 prevVP;
		} cb;
		cb.invViewProjJittered = toFxMatrix(in.jitteredViewProjInv);
		cb.currVP = toFxMatrix(in.proj * in.view);
		cb.prevVP = toFxMatrix(p.hasPrevCamera ? (p.prevProj * p.prevView) : (in.proj * in.view));
		void* mapped = nullptr;
		ctx->MapBuffer(p.motionCB, D::MAP_WRITE, D::MAP_FLAG_DISCARD, mapped);
		if (mapped) {
			memcpy(mapped, &cb, sizeof(cb));
			ctx->UnmapBuffer(p.motionCB, D::MAP_WRITE);
		}
		if (auto* v = p.motionSrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Depth"))
			v->Set(static_cast<D::ITextureView*>(in.depthSRV), D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
		if (auto* v = p.motionSrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Out"))
			v->Set(p.motionUAV, D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
		ctx->SetPipelineState(p.motionPso);
		ctx->CommitShaderResources(p.motionSrb, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
		D::DispatchComputeAttribs da;
		da.ThreadGroupCountX = (in.width + 7) / 8;
		da.ThreadGroupCountY = (in.height + 7) / 8;
		da.ThreadGroupCountZ = 1;
		ctx->DispatchCompute(da);
	}

	// 2) the shared PostFX context was already fed this frame (PostFXShared::beginFrame in the
	// pipeline), so the resolve can run directly.
	if (!p.shared) return in.colorSRV;

	// 3) the resolve itself
	p.taa->PrepareResources(dev, ctx, static_cast<D::PostFXContext*>(p.shared->raw()),
		D::TemporalAntiAliasing::FEATURE_FLAG_YCOCG_COLOR_SPACE, 0);
	p.attribs.TemporalStabilityFactor = p.stability;
	p.attribs.ResetAccumulation = p.resetPending ? 1 : 0;

	D::TemporalAntiAliasing::RenderAttributes ta{};
	ta.pDevice = dev;
	ta.pStateCache = nullptr;
	ta.pDeviceContext = ctx;
	ta.pPostFXContext = static_cast<D::PostFXContext*>(p.shared->raw());
	ta.pColorBufferSRV = static_cast<D::ITextureView*>(in.colorSRV);
	ta.pTAAAttribs = &p.attribs;
	ta.AccumulationBufferIdx = 0;
	p.taa->Execute(ta);

	void* resolved = p.taa->GetAccumulatedFrameSRV(false, 0);

	// 4) remember this frame for the next step's reprojection
	p.prevView = in.view;
	p.prevProj = in.proj;
	p.prevJitterNDC = p.jitterNDC;
	p.hasPrevCamera = true;
	p.resetPending = false;
	p.frameIndex = in.frameIndex + 1;

	return resolved ? resolved : in.colorSRV;
}

void* TemporalAAEffect::process(const PostEffectFrame& frame, void* inputSRV) {
	auto& p = *m_impl;
	if (!p.enabled || !p.ready || !inputSRV || !frame.depthSRV) return inputSRV;
	TemporalAAInput in{};
	in.colorSRV = inputSRV;
	in.depthSRV = frame.depthSRV;
	in.width = frame.width;
	in.height = frame.height;
	in.view = frame.view;
	in.proj = frame.proj;
	in.cameraPos = frame.cameraPos;
	in.jitterNDC = frame.jitterNDC;
	in.jitteredViewProjInv = glm::inverse(frame.proj * frame.view);
	in.frameIndex = frame.frameIndex;
	void* out = render(in);
	return out ? out : inputSRV;
}
EE_NAMESPACE_POSTPROCESS_END
