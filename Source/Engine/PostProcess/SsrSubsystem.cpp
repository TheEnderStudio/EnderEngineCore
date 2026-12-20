#include <PostProcess/SsrSubsystem.hpp>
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
#include <DiligentCore/Graphics/GraphicsEngine/interface/Texture.h>
#include <DiligentCore/Common/interface/RefCntAutoPtr.hpp>

#include <cmath>

namespace D = Diligent;

EE_NAMESPACE_POSTPROCESS_BEGIN
using namespace EnderEngine::Rendering;

struct SsrSubsystem::Impl {
	RenderSubsystem* renderer = nullptr;
	PostFXShared* shared = nullptr;
	bool enabled = false;
	F32  strength = 0.75f;
	F32  roughnessThreshold = 0.4f;
	F32  temporalStability = 1.0f; ///< surfaces rougher than this spawn no rays
	bool ready = false;

	Uptr<D::ScreenSpaceReflection> ssr;
	D::HLSL::ScreenSpaceReflectionAttribs attribs{};

	/// Screen-space roughness the forward pass writes (R16_FLOAT, R = roughness).
	D::RefCntAutoPtr<D::ITexture> materialTex;
	D::RefCntAutoPtr<D::ITextureView> materialRTV, materialSRV;
	UInt32 width = 0, height = 0;
	F32 lastMs = 0.0f;

	D::IRenderDevice* device() const {
		return renderer ? static_cast<D::IRenderDevice*>(renderer->getDevice()) : nullptr;
	}
	D::IDeviceContext* ctx() const {
		return renderer ? static_cast<D::IDeviceContext*>(renderer->getContext()) : nullptr;
	}
};

SsrSubsystem::SsrSubsystem() : Subsystem("Ssr"), m_impl(std::make_unique<Impl>()) {}
SsrSubsystem::~SsrSubsystem() = default;

void SsrSubsystem::attachToRenderer(RenderSubsystem* r) { m_impl->renderer = r; }
void SsrSubsystem::setPostFX(PostFXShared* s) { m_impl->shared = s; }

void SsrSubsystem::setEnabled(bool e) {
	auto& p = *m_impl;
	if (p.enabled == e) return;
	p.enabled = e;
	p.width = p.height = 0; // force the roughness target to be re-created
}
bool SsrSubsystem::enabled() const { return m_impl->enabled; }
void SsrSubsystem::setStrength(F32 s) { m_impl->strength = std::clamp(s, 0.0f, 1.0f); }
F32 SsrSubsystem::strength() const { return m_impl->strength; }
void SsrSubsystem::setRoughnessThreshold(F32 t) { m_impl->roughnessThreshold = std::clamp(t, 0.0f, 1.0f); }
F32 SsrSubsystem::roughnessThreshold() const { return m_impl->roughnessThreshold; }
void SsrSubsystem::setTemporalStability(F32 s) { m_impl->temporalStability = std::clamp(s, 0.0f, 1.0f); }
F32 SsrSubsystem::temporalStability() const { return m_impl->temporalStability; }
void SsrSubsystem::resetHistory() {}
F32 SsrSubsystem::lastRenderMs() const { return m_impl->lastMs; }

void* SsrSubsystem::materialRTV() const { return m_impl->materialRTV.RawPtr(); }
void* SsrSubsystem::materialSRV() const { return m_impl->materialSRV.RawPtr(); }

void SsrSubsystem::prepare(UInt32 width, UInt32 height) {
	auto& p = *m_impl;
	auto* dev = p.device();
	if (!dev || width == 0 || height == 0) return;
	if (p.materialTex && p.width == width && p.height == height) return;
	// SSR runs on single-sample inputs only; with MSAA on the scene pass has no roughness target.
	if (p.renderer->msaaSamples() > 1) { p.width = p.height = 0; return; }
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
	p.width = width; p.height = height;
}

Result<void, CoreError> SsrSubsystem::onInitialize() {
	auto& p = *m_impl;
	auto* dev = p.device();
	if (!dev || !p.renderer) { EError("SSR: no renderer attached"); return CoreError::OperationFailed; }

	D::ScreenSpaceReflection::CreateInfo ci;
	ci.EnableAsyncCreation = false;
	p.ssr = std::make_unique<D::ScreenSpaceReflection>(dev, ci);
	if (!p.ssr) { EError("SSR: DiligentFX object could not be created"); return CoreError::OperationFailed; }

	// Spell the DiligentFX defaults out explicitly (see SsaoSubsystem for why).
	p.attribs = D::HLSL::ScreenSpaceReflectionAttribs{};
	p.attribs.DepthBufferThickness = 0.025f;
	p.attribs.RoughnessThreshold = p.roughnessThreshold;
	p.attribs.TemporalRadianceStabilityFactor = p.temporalStability;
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

	p.ready = true;
	EInfo("SSR: ready (DiligentFX screen-space reflection)");
	return {};
}

void SsrSubsystem::onShutdown() {
	auto& p = *m_impl;
	if (auto* context = p.ctx()) context->WaitForIdle();
	p.ssr.reset();
	p.materialTex.Release(); p.materialRTV.Release(); p.materialSRV.Release();
	p.width = p.height = 0;
	p.ready = false;
}

void* SsrSubsystem::render(const SsrInput& in) {
	auto& p = *m_impl;
	if (!p.enabled || !p.ready || !p.shared || !p.shared->raw()) return nullptr;
	if (!in.colorSRV || !in.depthSRV || !in.normalSRV || !in.motionSRV) return nullptr;
	if (!p.materialSRV || in.width != p.width || in.height != p.height) return nullptr;
	auto* dev = p.device();
	auto* ctx = p.ctx();
	if (!dev || !ctx) return nullptr;

	D::PostFXContext* fx = static_cast<D::PostFXContext*>(p.shared->raw());
	p.ssr->PrepareResources(dev, ctx, fx, D::ScreenSpaceReflection::FEATURE_FLAG_NONE);
	p.attribs.RoughnessThreshold = p.roughnessThreshold;
	p.attribs.TemporalRadianceStabilityFactor = p.temporalStability;

	D::ScreenSpaceReflection::RenderAttributes ra{};
	ra.pDevice = dev;
	ra.pDeviceContext = ctx;
	ra.pPostFXContext = fx;
	ra.pColorBufferSRV = static_cast<D::ITextureView*>(in.colorSRV);
	ra.pDepthBufferSRV = static_cast<D::ITextureView*>(in.depthSRV);
	ra.pNormalBufferSRV = static_cast<D::ITextureView*>(in.normalSRV);
	ra.pMaterialBufferSRV = p.materialSRV;
	ra.pMotionVectorsSRV = static_cast<D::ITextureView*>(in.motionSRV);
	ra.pSSRAttribs = &p.attribs;
	p.ssr->Execute(ra);

	return p.ssr->GetSSRRadianceSRV();
}

EE_NAMESPACE_POSTPROCESS_END
