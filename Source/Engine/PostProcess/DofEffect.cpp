#include <PostProcess/DofEffect.hpp>
#include <PostProcess/PostFXShared.hpp>
#include <Rendering/RenderSubsystem.hpp>
#include <Core/Log.hpp>

#include <DiligentFX/PostProcess/Common/interface/PostFXContext.hpp>
#include <DiligentFX/PostProcess/DepthOfField/interface/DepthOfField.hpp>

namespace Diligent { namespace HLSL {
#include <Shaders/Common/public/BasicStructures.fxh>
#include <Shaders/PostProcess/DepthOfField/public/DepthOfFieldStructures.fxh>
} }

#include <DiligentCore/Graphics/GraphicsEngine/interface/RenderDevice.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/DeviceContext.h>
#include <DiligentCore/Common/interface/RefCntAutoPtr.hpp>

#include <cmath>
#include <cstring>

namespace D = Diligent;

// Automatic focus: reads the depth at the screen centre (a 5x5 patch, nearest valid sample) and
// stores it as raw depth bits in a 4-byte buffer that is copied to a staging buffer for the CPU.
static const char* g_FocusDepthCS = R"(
Texture2D<float> g_Depth : register(t0);
RWByteAddressBuffer g_FocusOut : register(u0);

[numthreads(1,1,1)]
void main()
{
    uint w, h;
    g_Depth.GetDimensions(w, h);
    const int2 c = int2(w / 2, h / 2);
    float best = 1.0;
    for (int y = -2; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x)
        {
            const int2 p = clamp(c + int2(x, y), int2(0, 0), int2((int)w - 1, (int)h - 1));
            const float d = g_Depth.Load(int3(p, 0)).x;
            best = min(best, d);
        }
    g_FocusOut.Store(0, asuint(best));
}
)";

EE_NAMESPACE_POSTPROCESS_BEGIN
using namespace EnderEngine::Rendering;

struct DofEffect::Impl {
	RenderSubsystem* renderer = nullptr;
	PostFXShared* shared = nullptr;
	bool enabled = false;
	bool ready = false;

	F32 focusDistance = 8.0f;
	F32 fStop = 2.8f;
	F32 focalLengthMm = 50.0f;
	F32 maxCoc = 0.01f;

	bool autoFocus = false;
	F32 autoFocusDist = 0.0f; // 0 = no measurement yet
	D::RefCntAutoPtr<D::IShader> focusShader;
	D::RefCntAutoPtr<D::IPipelineState> focusPso;
	D::RefCntAutoPtr<D::IShaderResourceBinding> focusSrb;
	D::RefCntAutoPtr<D::IBuffer> focusBuf, focusStaging;

	Uptr<D::DepthOfField> dof;
	D::HLSL::DepthOfFieldAttribs attribs{};

	F32 lastMs = 0.0f;

	D::IRenderDevice* device() const {
		return renderer ? static_cast<D::IRenderDevice*>(renderer->getDevice()) : nullptr;
	}
	D::IDeviceContext* ctx() const {
		return renderer ? static_cast<D::IDeviceContext*>(renderer->getContext()) : nullptr;
	}
};

DofEffect::DofEffect() : m_impl(std::make_unique<Impl>()) {}
DofEffect::~DofEffect() = default;

void DofEffect::attachToRenderer(RenderSubsystem* r) { m_impl->renderer = r; }
void DofEffect::setPostFX(PostFXShared* s) { m_impl->shared = s; }

void DofEffect::setEnabled(bool e) { m_impl->enabled = e; }
bool DofEffect::enabled() const { return m_impl->enabled; }
void DofEffect::setFocusDistance(F32 d) { m_impl->focusDistance = std::max(d, 0.05f); }
F32 DofEffect::focusDistance() const { return m_impl->focusDistance; }
void DofEffect::setFStop(F32 f) { m_impl->fStop = std::clamp(f, 0.7f, 64.0f); }
F32 DofEffect::fStop() const { return m_impl->fStop; }
void DofEffect::setFocalLength(F32 mm) { m_impl->focalLengthMm = std::clamp(mm, 5.0f, 500.0f); }
F32 DofEffect::focalLength() const { return m_impl->focalLengthMm; }
void DofEffect::setMaxCircleOfConfusion(F32 coc) { m_impl->maxCoc = std::max(coc, 0.0f); }
F32 DofEffect::maxCircleOfConfusion() const { return m_impl->maxCoc; }
void DofEffect::resetHistory() {}
F32 DofEffect::lastRenderMs() const { return m_impl->lastMs; }

void DofEffect::setAutoFocus(bool enable) {
	auto& p = *m_impl;
	p.autoFocus = enable;
	if (enable) p.autoFocusDist = 0.0f; // start from the next measurement
}
bool DofEffect::autoFocus() const { return m_impl->autoFocus; }

F32 DofEffect::effectiveFocusDistance() const {
	const auto& p = *m_impl;
	return (p.autoFocus && p.autoFocusDist > 0.0f) ? p.autoFocusDist : p.focusDistance;
}

void DofEffect::pollAutoFocus(const Mat4& proj) {
	auto& p = *m_impl;
	if (!p.autoFocus || !p.ready || !p.focusStaging) return;
	auto* ctx = p.ctx();
	if (!ctx) return;
	void* data = nullptr;
	ctx->MapBuffer(p.focusStaging, D::MAP_READ, D::MAP_FLAG_DO_NOT_WAIT, data);
	if (!data) return;
	F32 depth = 1.0f;
	memcpy(&depth, data, sizeof(F32));
	ctx->UnmapBuffer(p.focusStaging, D::MAP_READ);
	if (!(depth > 0.0f) || depth >= 1.0f - 1.0e-6f) return; // sky / nothing under the centre
	// Our projection (glm perspective, RH, NDC z in [-1,1] stored in [0,1] by the viewport) maps
	// depth to a positive view-space distance: viewZ = m[3][2] / (depth + m[2][2]).
	const F32 linear = proj[3][2] / (depth + proj[2][2]);
	if (!(linear > 0.05f) || !std::isfinite(linear)) return;
	p.autoFocusDist = p.autoFocusDist <= 0.0f ? linear : p.autoFocusDist + (linear - p.autoFocusDist) * 0.15f;
}

Result<void, CoreError> DofEffect::initialize() {
	auto& p = *m_impl;
	auto* dev = p.device();
	if (!dev || !p.renderer) { EError("DOF: no renderer attached"); return CoreError::OperationFailed; }

	D::DepthOfField::CreateInfo ci;
	ci.EnableAsyncCreation = false;
	p.dof = std::make_unique<D::DepthOfField>(dev, ci);
	if (!p.dof) { EError("DOF: DiligentFX object could not be created"); return CoreError::OperationFailed; }

	// DiligentFX defaults, spelled out explicitly (DEFAULT_VALUE macros are not guaranteed in C++).
	p.attribs = D::HLSL::DepthOfFieldAttribs{};
	p.attribs.MaxCircleOfConfusion = p.maxCoc;
	p.attribs.TemporalStabilityFactor = 0.9375f;
	p.attribs.BokehKernelRingCount = 5;
	p.attribs.BokehKernelRingDensity = 7;
	p.attribs.AlphaInterpolation = 1.0f;
	p.attribs.Padding0 = 0.0f;
	p.attribs.Padding1 = 0.0f;
	p.attribs.Padding2 = 0.0f;

	// Autofocus: the tiny compute that reads the centre depth and its 4-byte readback buffers.
	{
		D::ShaderCreateInfo sci;
		sci.Desc.Name = "FocusDepthCS"; sci.Desc.ShaderType = D::SHADER_TYPE_COMPUTE; sci.EntryPoint = "main";
		sci.SourceLanguage = D::SHADER_SOURCE_LANGUAGE_HLSL; sci.Source = g_FocusDepthCS; sci.SourceLength = (D::Uint32)strlen(g_FocusDepthCS);
		dev->CreateShader(sci, &p.focusShader);
		if (p.focusShader) {
			D::ComputePipelineStateCreateInfo pci;
			pci.PSODesc.Name = "FocusDepthPSO"; pci.PSODesc.PipelineType = D::PIPELINE_TYPE_COMPUTE;
			pci.PSODesc.ResourceLayout.DefaultVariableType = D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;
			pci.pCS = p.focusShader;
			dev->CreateComputePipelineState(pci, &p.focusPso);
		}
		if (p.focusPso) p.focusPso->CreateShaderResourceBinding(&p.focusSrb, true);
		{ D::BufferDesc bd; bd.Name = "FocusDepthBuf"; bd.Size = 4; bd.BindFlags = D::BIND_UNORDERED_ACCESS; bd.Mode = D::BUFFER_MODE_RAW; bd.Usage = D::USAGE_DEFAULT; dev->CreateBuffer(bd, nullptr, &p.focusBuf); }
		{ D::BufferDesc bd; bd.Name = "FocusDepthStaging"; bd.Size = 4; bd.Usage = D::USAGE_STAGING; bd.CPUAccessFlags = D::CPU_ACCESS_READ; dev->CreateBuffer(bd, nullptr, &p.focusStaging); }
	}

	p.ready = true;
	EInfo("DOF: ready (DiligentFX depth of field)");
	return {};
}

void DofEffect::shutdown() {
	auto& p = *m_impl;
	if (auto* context = p.ctx()) context->WaitForIdle();
	p.dof.reset();
	p.focusSrb.Release(); p.focusPso.Release(); p.focusShader.Release();
	p.focusBuf.Release(); p.focusStaging.Release();
	p.ready = false;
}

void* DofEffect::render(const DofInput& in) {
	auto& p = *m_impl;
	if (!p.enabled || !p.ready || !p.shared || !p.shared->raw()) return nullptr;
	if (!in.colorSRV || !in.depthSRV) return nullptr;
	auto* dev = p.device();
	auto* ctx = p.ctx();
	if (!dev || !ctx) return nullptr;

	D::PostFXContext* fx = static_cast<D::PostFXContext*>(p.shared->raw());
	p.dof->PrepareResources(dev, ctx, fx, D::DepthOfField::FEATURE_FLAG_NONE);
	p.attribs.MaxCircleOfConfusion = p.maxCoc;

	D::DepthOfField::RenderAttributes ra{};
	ra.pDevice = dev;
	ra.pDeviceContext = ctx;
	ra.pPostFXContext = fx;
	ra.pColorBufferSRV = static_cast<D::ITextureView*>(in.colorSRV);
	ra.pDepthBufferSRV = static_cast<D::ITextureView*>(in.depthSRV);
	ra.pDOFAttribs = &p.attribs;
	p.dof->Execute(ra);

	// Autofocus: sample this frame's centre depth, hand it to the CPU through a staging buffer
	// (consumed by pollAutoFocus() at the start of the next frame - one frame of lag).
	if (p.autoFocus && p.focusPso && p.focusSrb && p.focusBuf && p.focusStaging) {
		if (auto* v = p.focusSrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Depth"))
			v->Set(static_cast<D::ITextureView*>(in.depthSRV), D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
		if (auto* v = p.focusSrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_FocusOut"))
			v->Set(p.focusBuf->GetDefaultView(D::BUFFER_VIEW_UNORDERED_ACCESS));
		ctx->SetPipelineState(p.focusPso);
		ctx->CommitShaderResources(p.focusSrb, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
		D::DispatchComputeAttribs da; da.ThreadGroupCountX = 1; da.ThreadGroupCountY = 1; da.ThreadGroupCountZ = 1;
		ctx->DispatchCompute(da);
		ctx->CopyBuffer(p.focusBuf, 0, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
			p.focusStaging, 0, 4, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	}

	return p.dof->GetDepthOfFieldTextureSRV();
}

void* DofEffect::process(const PostEffectFrame& frame, void* inputSRV) {
	auto& p = *m_impl;
	if (!p.enabled || !p.ready || !inputSRV || !frame.depthSRV) return inputSRV;
	DofInput di{};
	di.colorSRV = inputSRV;
	di.depthSRV = frame.depthSRV;
	di.width = frame.width;
	di.height = frame.height;
	void* out = render(di);
	return out ? out : inputSRV;
}
EE_NAMESPACE_POSTPROCESS_END
