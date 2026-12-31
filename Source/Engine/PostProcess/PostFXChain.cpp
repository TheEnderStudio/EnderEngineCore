#include <PostProcess/PostFXChain.hpp>
#include <PostProcess/PostFXShared.hpp>
#include <PostProcess/PostProcessSubsystem.hpp>
#include <PostProcess/SsaoSubsystem.hpp>
#include <PostProcess/SsrSubsystem.hpp>
#include <PostProcess/SsgiSubsystem.hpp>
#include <PostProcess/DofSubsystem.hpp>
#include <PostProcess/TemporalAASubsystem.hpp>
#include <Rendering/RenderSubsystem.hpp>
#include "DepthNormalPass.hpp"

namespace D = Diligent;

#include <glm/gtc/matrix_inverse.hpp>

EE_NAMESPACE_POSTPROCESS_BEGIN

PostFXChain::PostFXChain() : m_normals(std::make_unique<DepthNormalPass>()) {}
PostFXChain::~PostFXChain() = default;

void PostFXChain::resetHistory() {
	if (m_taa) m_taa->resetHistory();
	if (m_ssao) m_ssao->resetHistory();
	if (m_ssr) m_ssr->resetHistory();
	if (m_ssgi) m_ssgi->resetHistory();
	if (m_dof) m_dof->resetHistory();
}

void PostFXChain::render(const PostFXFrame& frame) {
	if (!m_post) return;
	const UInt32 frameIndex = m_frameIndex++;
	void* depth = frame.depthSRV;

	// Resize: the histories were reprojected against the old size/depth, so they are dropped
	// here rather than leaving each effect to notice on its own.
	if (frame.width != m_lastWidth || frame.height != m_lastHeight) {
		m_lastWidth = frame.width;
		m_lastHeight = frame.height;
		resetHistory();
	}

	// The motion vector texture is created on demand; the shared context requires it, so make
	// sure it exists for this frame's size before beginFrame.
	if (m_taa) m_taa->prepare(frame.width, frame.height);
	PostFXShared* fx = m_taa ? m_taa->postFX() : nullptr;

	// Autofocus reads last frame's centre depth before the camera data is built.
	if (m_dof) m_dof->pollAutoFocus(frame.proj);

	// ---- shared context: fed once per frame, from the same depth both effects reproject ----
	if (fx && depth) {
		PostFXShared::FrameData fd{};
		fd.depthSRV = depth;
		fd.motionSRV = m_taa->motionVectorSRV();
		fd.view = frame.view;
		fd.proj = frame.proj;
		fd.cameraPos = frame.cameraPos;
		fd.jitterNDC = frame.jitterNDC;
		fd.width = frame.width;
		fd.height = frame.height;
		fd.frameIndex = frameIndex;
		// Lens parameters for the camera-dependent effects (depth of field).
		fd.focalLengthMm = m_dof ? m_dof->focalLength() : 50.0f;
		fd.fStop = m_dof ? m_dof->fStop() : 2.8f;
		fd.focusDistance = m_dof ? m_dof->effectiveFocusDistance() : 8.0f;
		fx->beginFrame(fd);
	}

	// ---- shared world normals from depth: computed once, read by SSAO (and SSR later) ----
	void* normalSRV = nullptr;
	if (m_renderer && depth) {
		auto* dev = static_cast<D::IRenderDevice*>(m_renderer->getDevice());
		auto* ctx = static_cast<D::IDeviceContext*>(m_renderer->getContext());
		if (dev && ctx && m_normals->ensure(dev, frame.width, frame.height)) {
			m_normals->render(ctx, depth, glm::inverse(frame.proj * frame.view), frame.cameraPos,
				frame.width, frame.height);
			normalSRV = m_normals->srv();
		}
	}

	// ---- TAA: resolves the HDR scene into its own buffer; the tone map then reads that ----
	void* resolvedColor = frame.sceneSRV;
	if (m_taa && m_taa->enabled() && frame.sceneSRV && depth) {
		TemporalAAInput in{};
		in.colorSRV = frame.sceneSRV;
		in.depthSRV = depth;
		in.width = frame.width;
		in.height = frame.height;
		in.view = frame.view;
		in.proj = frame.proj;
		in.cameraPos = frame.cameraPos;
		in.jitterNDC = frame.jitterNDC;
		in.jitteredViewProjInv = glm::inverse(frame.proj * frame.view);
		in.frameIndex = frameIndex;
		resolvedColor = m_taa->render(in);
	}
	else {
		resolvedColor = frame.sceneSRV;
	}

	// ---- DOF: blurs the resolved scene by the lens' depth of field; the tone map reads this ----
	if (m_dof && m_dof->enabled() && resolvedColor && depth) {
		DofInput di{};
		di.colorSRV = resolvedColor;
		di.depthSRV = depth;
		di.width = frame.width;
		di.height = frame.height;
		if (void* dof = m_dof->render(di)) resolvedColor = dof;
	}
	m_post->setSceneSourceSRV(resolvedColor == frame.sceneSRV ? nullptr : resolvedColor);

	// ---- SSAO: needs the shared context only (already fed above), not TAA being on ----------
	if (m_ssao && m_ssao->enabled() && depth && fx && normalSRV) {
		SsaoInput si{};
		si.depthSRV = depth;
		si.normalSRV = normalSRV;
		si.viewProjInv = glm::inverse(frame.proj * frame.view);
		si.cameraPos = frame.cameraPos;
		si.width = frame.width;
		si.height = frame.height;
		si.frameIndex = frameIndex;
		void* ao = m_ssao->render(si);
		m_post->setSsaoInput(ao, m_ssao->strength());
		m_post->setSsaoNormalSRV(normalSRV);
	}
	else {
		m_post->setSsaoInput(nullptr, 0.0f);
		m_post->setSsaoNormalSRV(nullptr);
	}
	// ---- SSR: after TAA so it reflects the resolved scene; its radiance is added in the tone map
	if (m_ssr && m_ssr->enabled() && depth && normalSRV && m_taa && resolvedColor) {
		SsrInput si{};
		si.colorSRV = resolvedColor;
		si.depthSRV = depth;
		si.normalSRV = normalSRV;
		si.motionSRV = m_taa->motionVectorSRV();
		si.width = frame.width;
		si.height = frame.height;
		void* radiance = m_ssr->render(si);
		m_post->setSsrInput(radiance, m_ssr->strength());
	}
	else {
		m_post->setSsrInput(nullptr, 0.0f);
	}

	// ---- SSGI: diffuse bounce light from the resolved scene, added in the tone map ----------
	if (m_ssgi && m_ssgi->enabled() && depth && normalSRV && resolvedColor) {
		SsgiInput gi{};
		gi.colorSRV = resolvedColor;
		gi.depthSRV = depth;
		gi.normalSRV = normalSRV;
		gi.viewProj = frame.proj * frame.view;
		gi.viewProjInv = glm::inverse(frame.proj * frame.view);
		gi.cameraPos = frame.cameraPos;
		gi.width = frame.width;
		gi.height = frame.height;
		gi.frameIndex = frameIndex;
		void* ind = m_ssgi->render(gi);
		m_post->setSsgiInput(ind, m_ssgi->strength());
	}
	else {
		m_post->setSsgiInput(nullptr, 0.0f);
	}
}
EE_NAMESPACE_POSTPROCESS_END
