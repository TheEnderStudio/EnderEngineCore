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


	UInt32 width = 0, height = 0;
	bool resetPending = true;
	F32 lastMs = 0.0f;

	D::IRenderDevice* device() const {
		return renderer ? static_cast<D::IRenderDevice*>(renderer->getDevice()) : nullptr;
	}
	D::IDeviceContext* ctx() const {
		return renderer ? static_cast<D::IDeviceContext*>(renderer->getContext()) : nullptr;
	}
};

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

Result<void, CoreError> SsaoSubsystem::onInitialize() {
	auto& p = *m_impl;
	auto* dev = p.device();
	auto* ctx = p.ctx();
	if (!dev || !ctx || !p.renderer) { EError("SSAO: no renderer attached"); return CoreError::OperationFailed; }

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
	p.ready = false;
	p.width = p.height = 0;
}

void* SsaoSubsystem::render(const SsaoInput& in) {
	auto& p = *m_impl;
	if (!p.enabled || !p.ready || !in.depthSRV || !p.shared || !p.shared->raw()) return nullptr;
	auto* dev = p.device();
	auto* ctx = p.ctx();
	if (!dev || !ctx) return nullptr;

	// Normals come from the chain's shared DepthNormalPass; without them there is nothing to AO.
	if (!in.normalSRV) return nullptr;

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
	ra.pNormalBufferSRV = static_cast<D::ITextureView*>(in.normalSRV);
	ra.pSSAOAttribs = &p.attribs;
	p.ssao->Execute(ra);
	p.resetPending = false;

	return p.ssao->GetAmbientOcclusionSRV();
}

EE_NAMESPACE_POSTPROCESS_END
