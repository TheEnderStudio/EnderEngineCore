#include <PostProcess/PostFXShared.hpp>
#include <Rendering/RenderSubsystem.hpp>
#include <Core/Log.hpp>

#include <DiligentFX/PostProcess/Common/interface/PostFXContext.hpp>
namespace Diligent { namespace HLSL {
#include <Shaders/Common/public/BasicStructures.fxh>
} }

#include <DiligentCore/Graphics/GraphicsEngine/interface/RenderDevice.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/DeviceContext.h>
#include <DiligentCore/Common/interface/RefCntAutoPtr.hpp>

#include <cmath>

namespace D = Diligent;

EE_NAMESPACE_POSTPROCESS_BEGIN

namespace {

D::float4x4 toFxMatrix(const Mat4& m) {
	D::float4x4 r;
	for (int row = 0; row < 4; ++row)
		for (int col = 0; col < 4; ++col) r[row][col] = m[col][row];
	return r;
}

/// @brief Fills the DiligentFX camera structure from the engine's matrices.
D::HLSL::CameraAttribs makeFxCamera(const Mat4& view, const Mat4& proj, const Vec3& position,
	const Vec2& jitterNDC, UInt32 width, UInt32 height, UInt32 frameIndex,
	F32 focalLengthMm, F32 fStop, F32 focusDistance) {
	D::HLSL::CameraAttribs cam{};
	cam.f4Position = D::float4(position.x, position.y, position.z, 1.0f);
	cam.f4ViewportSize = D::float4((float)width, (float)height,
		width > 0 ? 1.0f / (float)width : 0.0f, height > 0 ? 1.0f / (float)height : 0.0f);
	// glm::perspective is right-handed with clip.w = -viewZ, while DiligentFX's
	// depth->view helpers assume w = viewZ (positive view depth):
	//   viewZ = H[3][2] / (depth - H[2][2]),  x = viewZ * ndc.x / H[0][0].
	// Rebuild the matrix in that convention (same coefficients, mirrored view z).
	// glm stores [col][row]; the HLSL-visible row-vector matrix is H = M^T.
	const F32 nearPlane = proj[3][2] / (proj[2][2] - 1.0f);
	const F32 farPlane = proj[3][2] / (proj[2][2] + 1.0f);
	Mat4 viewF = view;
	for (int col = 0; col < 4; ++col) viewF[col][2] = -viewF[col][2];
	Mat4 projF(0.0f);
	projF[0][0] = proj[0][0];
	projF[1][1] = proj[1][1];
	projF[2][2] = -proj[2][2];   // H[2][2] = +(f+n)/(f-n)
	projF[2][3] = 1.0f;          // H[2][3] = 1  -> clip.w = viewZ
	projF[3][2] = proj[3][2];    // H[3][2] = -2fn/(f-n) -> z = H[3][2]/(d - H[2][2]) > 0
	projF[2][0] = jitterNDC.x;   // H[2][0] -> clip.x += viewZ * jitter
	projF[2][1] = jitterNDC.y;

	cam.fNearPlaneZ = nearPlane;
	cam.fFarPlaneZ = farPlane;
	cam.fHandness = 1.0f;
	cam.fFocalLength = focalLengthMm;
	cam.fFStop = fStop;
	cam.fFocusDistance = focusDistance;
	cam.uiFrameIndex = frameIndex;
	cam.f2Jitter = D::float2(jitterNDC.x, jitterNDC.y);

	const Mat4 viewProj = projF * viewF;
	cam.mView = toFxMatrix(viewF);
	cam.mProj = toFxMatrix(projF);
	cam.mViewProj = toFxMatrix(viewProj);
	cam.mViewInv = toFxMatrix(glm::inverse(viewF));
	cam.mProjInv = toFxMatrix(glm::inverse(projF));
	cam.mViewProjInv = toFxMatrix(glm::inverse(viewProj));
	return cam;
}

} // namespace

struct PostFXShared::Impl {
	EnderEngine::Rendering::RenderSubsystem* renderer = nullptr;
	Uptr<D::PostFXContext> context;
	bool ready = false;
	// Previous frame's camera, kept here so callers only hand over the current frame.
	Mat4 prevView = Mat4(1.0f);
	Mat4 prevProj = Mat4(1.0f);
	Vec2 prevJitter = Vec2(0.0f);
	bool hasPrev = false;

	D::IRenderDevice* device() const {
		return renderer ? static_cast<D::IRenderDevice*>(renderer->getDevice()) : nullptr;
	}
	D::IDeviceContext* ctx() const {
		return renderer ? static_cast<D::IDeviceContext*>(renderer->getContext()) : nullptr;
	}
};

PostFXShared::PostFXShared() : m_impl(std::make_unique<Impl>()) {}
PostFXShared::~PostFXShared() = default;

bool PostFXShared::initialize(EnderEngine::Rendering::RenderSubsystem* renderer) {
	auto& p = *m_impl;
	auto* dev = renderer ? static_cast<D::IRenderDevice*>(renderer->getDevice()) : nullptr;
	if (!dev) return false;
	p.renderer = renderer;
	D::PostFXContext::CreateInfo ci;
	ci.EnableAsyncCreation = false;
	ci.PackMatrixRowMajor = false;
	p.context = std::make_unique<D::PostFXContext>(dev, ci);
	p.ready = p.context != nullptr;
	if (p.ready) EInfo("PostFX: shared context ready");
	return p.ready;
}

void PostFXShared::shutdown() {
	auto& p = *m_impl;
	p.context.reset();
	p.ready = false;
}

void* PostFXShared::raw() const { return m_impl->context.get(); }

void PostFXShared::beginFrame(const FrameData& d) {
	auto& p = *m_impl;
	auto* dev = p.device();
	auto* ctx = p.ctx();
	if (!p.ready || !dev || !ctx || !d.depthSRV) return;

	D::PostFXContext::FrameDesc desc{};
	desc.Index = d.frameIndex;
	desc.Width = desc.OutputWidth = d.width;
	desc.Height = desc.OutputHeight = d.height;
	p.context->PrepareResources(dev, desc, D::PostFXContext::FEATURE_FLAG_NONE);

	const D::HLSL::CameraAttribs camCurr = makeFxCamera(d.view, d.proj, d.cameraPos, d.jitterNDC,
		d.width, d.height, d.frameIndex, d.focalLengthMm, d.fStop, d.focusDistance);
	const D::HLSL::CameraAttribs camPrev = p.hasPrev
		? makeFxCamera(p.prevView, p.prevProj, d.cameraPos, p.prevJitter, d.width, d.height,
			d.frameIndex > 0 ? d.frameIndex - 1 : 0, d.focalLengthMm, d.fStop, d.focusDistance)
		: camCurr;

	D::PostFXContext::RenderAttributes ca{};
	ca.pDevice = dev;
	ca.pStateCache = nullptr;
	ca.pDeviceContext = ctx;
	ca.pCurrDepthBufferSRV = static_cast<D::ITextureView*>(d.depthSRV);
	ca.pPrevDepthBufferSRV = static_cast<D::ITextureView*>(d.depthSRV);
	ca.pMotionVectorsSRV = static_cast<D::ITextureView*>(d.motionSRV);
	ca.pCurrCamera = &camCurr;
	ca.pPrevCamera = &camPrev;
	p.context->Execute(ca);

	// Remember this frame for the next one's reprojection.
	p.prevView = d.view;
	p.prevProj = d.proj;
	p.prevJitter = d.jitterNDC;
	p.hasPrev = true;
}

EE_NAMESPACE_POSTPROCESS_END
