#include <Rendering/ComputeSubsystem.hpp>
#include <Rendering/RenderSubsystem.hpp>
#include <Core/Log.hpp>
#include <vector>

#include <DiligentCore/Graphics/GraphicsEngine/interface/RenderDevice.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/DeviceContext.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Buffer.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Shader.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/PipelineState.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/ShaderResourceBinding.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Fence.h>
#include <DiligentCore/Common/interface/RefCntAutoPtr.hpp>

namespace D = Diligent;

EE_NAMESPACE_RENDERING_BEGIN

// ===================================================================
// Embedded compute shader: Frustum culling
// ===================================================================
static const char* g_CullingCS = R"(
struct CullingInstance {
    float4 boundSphere;
    uint drawIndex;
    float _p0, _p1, _p2;
};

// Mirrors IndirectDrawArgs in RenderTypes.hpp (32 bytes: D3D12's indexed draw
// arguments plus alignment padding).
struct IndirectDrawArgs {
    uint indexCount;
    uint instanceCount;
    uint firstIndex;
    uint baseVertex;
    uint startInstance;
    uint _p0, _p1, _p2;
};

cbuffer CullingCB : register(b0) {
    float4 g_FrustumPlanes[6];
    uint g_InstanceCount;
    uint g_IndexCount;
    uint g_FirstIndex;
    uint g_BaseVertex;
    uint g_MeshCount;
    uint _pad0, _pad1, _pad2;
    float4x4 g_CullViewProj;
    float4 g_CullCameraPos;
    float4 g_CullScreen;      // w, h, 1/w, 1/h
    float4 g_HiZParams;       // x = enabled, y = level0 width, z = level0 height, w = levels
    float4 g_HiZParams2;      // x = |proj[1][1]|, y = margin scale, z = margin pixels
};

StructuredBuffer<CullingInstance>    g_Input    : register(t0);
ByteAddressBuffer                    g_HiZ      : register(t1);
RWStructuredBuffer<uint>             g_Visible  : register(u0);
RWStructuredBuffer<uint>             g_Indices  : register(u1);
RWStructuredBuffer<uint>             g_Counter  : register(u2);
RWStructuredBuffer<IndirectDrawArgs> g_DrawArgs : register(u3);

[numthreads(64, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    uint i = tid.x;
    if (i >= g_InstanceCount) return;
    float4 s = g_Input[i].boundSphere;
    bool visible = true;
    [unroll]
    for (int p = 0; p < 6; p++) {
        float4 plane = g_FrustumPlanes[p];
        float d = dot(plane.xyz, s.xyz) + plane.w;
        if (d < -s.w) { visible = false; break; }
    }
    if (visible && g_HiZParams.x > 0.5 && g_HiZParams.w > 0.0) {
        // Hi-Z occlusion: project the sphere, pick the HZB level whose texel covers the
        // screen rectangle, and reject only when the sphere's nearest depth is behind the
        // farthest (max) depth of every covered HZB texel.
        float4 cc = mul(g_CullViewProj, float4(s.xyz, 1.0));
        if (cc.w > 1e-4) {
            float2 ndc = cc.xy / cc.w;
            float2 px = (ndc * float2(0.5, -0.5) + 0.5) * g_CullScreen.xy;
            float rp = s.w * g_HiZParams2.x / cc.w * 0.5 * g_CullScreen.y * g_HiZParams2.y + g_HiZParams2.z;
            float2 rmin = max(px - rp, float2(0.0, 0.0));
            float2 rmax = min(px + rp, g_CullScreen.xy - 1.0);
            if (rmax.x > rmin.x && rmax.y > rmin.y) {
                float3 toCenter = normalize(s.xyz - g_CullCameraPos.xyz);
                float3 nearest = s.xyz - toCenter * s.w;
                float4 cn = mul(g_CullViewProj, float4(nearest, 1.0));
                float dNear = cn.z / max(cn.w, 1e-4);

                uint w0 = (uint)g_HiZParams.y;
                uint h0 = (uint)g_HiZParams.z;
                uint levels = (uint)g_HiZParams.w;
                float rectSize = max(rmax.x - rmin.x, rmax.y - rmin.y);
                uint lvl = 0;
                float cell = 2.0;
                while (lvl + 1 < levels && cell < rectSize) { lvl++; cell *= 2.0; }
                uint lw = max(1u, w0 >> lvl);
                uint lh = max(1u, h0 >> lvl);
                uint off = 0;
                for (uint li = 0; li < lvl; ++li) off += max(1u, w0 >> li) * max(1u, h0 >> li) * 4u;
                int2 c0 = int2(floor(rmin / cell));
                int2 c1 = int2(floor(rmax / cell));
                float hizMax = 0.0;
                for (int yy = c0.y; yy <= c1.y; ++yy)
                    for (int xx = c0.x; xx <= c1.x; ++xx) {
                        uint2 c = uint2(clamp(xx, 0, (int)lw - 1), clamp(yy, 0, (int)lh - 1));
                        hizMax = max(hizMax, asfloat(g_HiZ.Load(off + (c.y * lw + c.x) * 4u)));
                    }
                if (dNear > hizMax) visible = false;
            }
        }
    }
    g_Visible[i] = visible ? 1 : 0;
    if (visible) {
        uint idx; InterlockedAdd(g_Counter[0], 1, idx);
        g_Indices[idx] = i;
        // Publish the visible count straight into this frame's indirect draw
        // arguments - one entry per drawn mesh, all carrying the same count
        // because they share the compacted instance list. Writing it here means
        // the CPU never has to read the count back, which used to cost a full
        // device synchronisation every frame.
        for (uint m = 0; m < g_MeshCount; ++m) {
            uint prev;
            InterlockedAdd(g_DrawArgs[m].instanceCount, 1, prev);
        }
    }
}
)";

// Hi-Z occlusion culling: hierarchical depth buffer in ONE raw buffer, levels concatenated.
// Level 0 is half the screen (2x2 max of the depth texture); every further level is a 2x2 max
// of the previous one. MAX (farthest) keeps the coarse levels conservative.
static const char* g_HiZCS = R"(
cbuffer HiZCB : register(b0) {
    uint g_SrcOffset;
    uint g_DstOffset;
    uint g_DstW;
    uint g_DstH;
    uint g_SrcW;
    uint g_SrcH;
    uint g_FromDepth;
    uint _pad;
};
Texture2D<float> g_Depth : register(t0);
RWByteAddressBuffer g_HiZ : register(u0);

float LoadSrc(uint2 p) {
    if (g_FromDepth != 0) {
        uint dw, dh;
        g_Depth.GetDimensions(dw, dh);
        uint2 c = min(p, uint2(dw - 1, dh - 1));
        return g_Depth.Load(int3(c, 0));
    }
    uint2 c = min(p, uint2(g_SrcW - 1, g_SrcH - 1));
    return asfloat(g_HiZ.Load(g_SrcOffset + (c.y * g_SrcW + c.x) * 4u));
}

[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID) {
    if (id.x >= g_DstW || id.y >= g_DstH) return;
    uint2 b0 = id * 2u;
    float m = max(max(LoadSrc(b0), LoadSrc(b0 + uint2(1, 0))),
                  max(LoadSrc(b0 + uint2(0, 1)), LoadSrc(b0 + uint2(1, 1))));
    g_HiZ.Store(g_DstOffset + (id.y * g_DstW + id.x) * 4u, asuint(m));
}
)";
struct ComputeSubsystem::Impl {
	RenderSubsystem* renderer = nullptr;
	bool ok = false;

	// Culling pipeline
	D::RefCntAutoPtr<D::IPipelineState> cullingPSO;
	D::RefCntAutoPtr<D::IShaderResourceBinding> cullingSRB;

	// ---- Hi-Z occlusion culling ----
	D::RefCntAutoPtr<D::IBuffer> hizBuf, hizCB;
	D::RefCntAutoPtr<D::IPipelineState> hizPSO;
	D::RefCntAutoPtr<D::IShaderResourceBinding> hizSRB;
	UInt32 hizW0 = 0, hizH0 = 0, hizLevels = 0;
	bool   hizEnabled = false;
	F32    hizMarginScale = 1.1f;
	F32    hizMarginPx = 1.0f;
	bool   hizValid = false;
	Mat4   cullViewProj = Mat4(1.0f);
	Vec3   cullCamPos = Vec3(0.0f);
	UInt32 cullScreenW = 0, cullScreenH = 0;
	F32    cullProjScaleY = 1.0f;

	// Fence for GPU→CPU sync
	D::RefCntAutoPtr<D::IFence> fence;
	D::Uint64 nextFenceValue = 1;

	// Helper: get Diligent device
	D::IRenderDevice* device() const {
		return renderer ? static_cast<D::IRenderDevice*>(renderer->getDevice()) : nullptr;
	}
	D::IDeviceContext* ctx() const {
		return renderer ? static_cast<D::IDeviceContext*>(renderer->getContext()) : nullptr;
	}
};

ComputeSubsystem::ComputeSubsystem() : Subsystem("Compute"), m_impl(std::make_unique<Impl>()) {}
ComputeSubsystem::~ComputeSubsystem() = default;

void ComputeSubsystem::attachToRenderer(RenderSubsystem* r) { m_impl->renderer = r; m_impl->ok = r != nullptr; }
bool ComputeSubsystem::isReady() const { return m_impl->ok; }

void* ComputeSubsystem::createStructuredBuffer(UInt32 count, UInt32 stride, bool bindUAV) {
	auto* dev = m_impl->device(); if (!dev) return nullptr;
	D::BufferDesc bd;
	bd.Name = "CS_StructuredBuf";
	bd.Usage = D::USAGE_DEFAULT;
	bd.BindFlags = D::BIND_SHADER_RESOURCE;
	if (bindUAV) bd.BindFlags |= D::BIND_UNORDERED_ACCESS;
	bd.Mode = D::BUFFER_MODE_STRUCTURED;
	bd.ElementByteStride = stride;
	bd.Size = static_cast<D::Uint64>(count) * stride;
	D::RefCntAutoPtr<D::IBuffer> buf;
	dev->CreateBuffer(bd, nullptr, &buf);
	return buf.Detach();
}

void* ComputeSubsystem::createIndirectArgsBuffer(UInt32 maxDrawCount) {
	auto* dev = m_impl->device(); if (!dev) return nullptr;
	D::BufferDesc bd;
	bd.Name = "CS_IndirectArgs";
	bd.Usage = D::USAGE_DEFAULT;
	bd.BindFlags = D::BIND_INDIRECT_DRAW_ARGS | D::BIND_UNORDERED_ACCESS;
	bd.Mode = D::BUFFER_MODE_STRUCTURED;
	bd.ElementByteStride = sizeof(IndirectDrawArgs);
	bd.Size = static_cast<D::Uint64>(maxDrawCount) * sizeof(IndirectDrawArgs);
	D::RefCntAutoPtr<D::IBuffer> buf;
	dev->CreateBuffer(bd, nullptr, &buf);
	return buf.Detach();
}

void* ComputeSubsystem::createConstantBuffer(UInt32 size, bool dynamic) {
	auto* dev = m_impl->device(); if (!dev) return nullptr;
	D::BufferDesc bd;
	bd.Name = "CS_ConstBuf";
	bd.Size = size;
	bd.BindFlags = D::BIND_UNIFORM_BUFFER;
	if (dynamic) { bd.Usage = D::USAGE_DYNAMIC; bd.CPUAccessFlags = D::CPU_ACCESS_WRITE; }
	else bd.Usage = D::USAGE_DEFAULT;
	D::RefCntAutoPtr<D::IBuffer> buf;
	dev->CreateBuffer(bd, nullptr, &buf);
	return buf.Detach();
}

void* ComputeSubsystem::createStagingBuffer(UInt32 size) {
	auto* dev = m_impl->device(); if (!dev) return nullptr;
	D::BufferDesc bd;
	bd.Name = "CS_StagingBuf";
	bd.Usage = D::USAGE_STAGING;
	bd.CPUAccessFlags = D::CPU_ACCESS_READ;
	bd.Size = size;
	D::RefCntAutoPtr<D::IBuffer> buf;
	dev->CreateBuffer(bd, nullptr, &buf);
	return buf.Detach();
}

void ComputeSubsystem::readback(void* stagingBuf, void* gpuBuf, UInt32 size, void* dst) {
	auto* ctx = m_impl->ctx(); if (!ctx || !stagingBuf || !gpuBuf || !dst) return;
	auto* stg = static_cast<D::IBuffer*>(stagingBuf);
	auto* gpu = static_cast<D::IBuffer*>(gpuBuf);
	ctx->CopyBuffer(gpu, 0, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
	                stg, 0, size, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	ctx->WaitForIdle();
	D::PVoid pData = nullptr;
	ctx->MapBuffer(stg, D::MAP_READ, D::MAP_FLAG_DO_NOT_WAIT, pData);
	if (pData) {
		memcpy(dst, pData, size);
		ctx->UnmapBuffer(stg, D::MAP_READ);
	}
}

ComputeSRV ComputeSubsystem::getBufferSRV(ComputeBuf buf) {
	if (!buf) return nullptr;
	return static_cast<D::IBuffer*>(buf)->GetDefaultView(D::BUFFER_VIEW_SHADER_RESOURCE);
}

FrustumPlanes ComputeSubsystem::computeFrustumPlanes(const Mat4& vp) {
	FrustumPlanes r;
	r.planes[0] = Vec4(vp[0][3] + vp[0][0], vp[1][3] + vp[1][0], vp[2][3] + vp[2][0], vp[3][3] + vp[3][0]);
	r.planes[1] = Vec4(vp[0][3] - vp[0][0], vp[1][3] - vp[1][0], vp[2][3] - vp[2][0], vp[3][3] - vp[3][0]);
	r.planes[2] = Vec4(vp[0][3] + vp[0][1], vp[1][3] + vp[1][1], vp[2][3] + vp[2][1], vp[3][3] + vp[3][1]);
	r.planes[3] = Vec4(vp[0][3] - vp[0][1], vp[1][3] - vp[1][1], vp[2][3] - vp[2][1], vp[3][3] - vp[3][1]);
	r.planes[4] = Vec4(vp[0][2], vp[1][2], vp[2][2], vp[3][2]);
	r.planes[5] = Vec4(vp[0][3] - vp[0][2], vp[1][3] - vp[1][2], vp[2][3] - vp[2][2], vp[3][3] - vp[3][2]);
	for (int i = 0; i < 6; i++) {
		F32 l = sqrtf(r.planes[i].x * r.planes[i].x + r.planes[i].y * r.planes[i].y + r.planes[i].z * r.planes[i].z);
		if (l > 0.0001f) { r.planes[i].x /= l; r.planes[i].y /= l; r.planes[i].z /= l; r.planes[i].w /= l; }
	}
	return r;
}

void ComputeSubsystem::updateCullingCB(void* cullingCB, const FrustumPlanes& fp, UInt32 instanceCount, UInt32 indexCount, UInt32 firstIndex, UInt32 baseVertex, UInt32 meshCount) {
	auto* ctx = m_impl->ctx(); if (!ctx || !cullingCB) return;
	auto* buf = static_cast<D::IBuffer*>(cullingCB);
	D::PVoid d = nullptr; ctx->MapBuffer(buf, D::MAP_WRITE, D::MAP_FLAG_DISCARD, d);
	if (d) {
		// Layout must match CullingCB in g_CullingCS: 6 planes, then the counts,
		// then the mesh count, padded out to a 16-byte multiple.
		struct { float p[6][4]; UInt32 cnt, icnt, fidx, bvtx, meshes, _pad[3]; float viewProj[16]; float camPos[4]; float screen[4]; float hiz[4]; float hiz2[4]; } cb;
		for (int i = 0; i < 6; i++)
			for (int j = 0; j < 4; j++) cb.p[i][j] = fp.planes[i][j];
		cb.cnt = instanceCount; cb.icnt = indexCount; cb.fidx = firstIndex; cb.bvtx = baseVertex;
		cb.meshes = meshCount;
		cb._pad[0] = cb._pad[1] = cb._pad[2] = 0;
		{
			auto& im = *m_impl;
			memcpy(cb.viewProj, &im.cullViewProj[0][0], 64);
			cb.camPos[0] = im.cullCamPos.x; cb.camPos[1] = im.cullCamPos.y; cb.camPos[2] = im.cullCamPos.z; cb.camPos[3] = 1.0f;
			cb.screen[0] = (float)im.cullScreenW; cb.screen[1] = (float)im.cullScreenH;
			cb.screen[2] = im.cullScreenW ? 1.0f / (float)im.cullScreenW : 0.0f;
			cb.screen[3] = im.cullScreenH ? 1.0f / (float)im.cullScreenH : 0.0f;
			cb.hiz[0] = (im.hizEnabled && im.hizValid) ? 1.0f : 0.0f;
			cb.hiz[1] = (float)im.hizW0; cb.hiz[2] = (float)im.hizH0; cb.hiz[3] = (float)im.hizLevels;
			cb.hiz2[0] = im.cullProjScaleY; cb.hiz2[1] = im.hizMarginScale; cb.hiz2[2] = im.hizMarginPx; cb.hiz2[3] = 0.0f;
		}
		memcpy(d, &cb, sizeof(cb)); ctx->UnmapBuffer(buf, D::MAP_WRITE);
	}
}

void ComputeSubsystem::updateCullingCB(void* cullingCB, const FrustumPlanes& fp, UInt32 instanceCount) {
	updateCullingCB(cullingCB, fp, instanceCount, 0, 0, 0, 0);
}

Result<void, CoreError> ComputeSubsystem::initCullingPipeline() {
	auto& p = *m_impl;
	auto* dev = p.device(); if (!dev) return CoreError::OperationFailed;

	// Create compute shader
	D::ShaderCreateInfo sci;
	sci.Desc.ShaderType = D::SHADER_TYPE_COMPUTE;
	sci.Desc.Name = "FrustumCullingCS";
	sci.EntryPoint = "main";
	sci.SourceLanguage = D::SHADER_SOURCE_LANGUAGE_HLSL;
	sci.Source = g_CullingCS;
	sci.SourceLength = static_cast<D::Uint32>(strlen(g_CullingCS));
	D::RefCntAutoPtr<D::IShader> cs;
	dev->CreateShader(sci, &cs);
	if (!cs || cs->GetStatus() != D::SHADER_STATUS_READY) {
		EError("Compute: failed to create culling shader");
		return CoreError::OperationFailed;
	}

	// Create compute PSO
	D::ComputePipelineStateCreateInfo ci;
	ci.PSODesc.Name = "FrustumCullingPSO";
	ci.PSODesc.PipelineType = D::PIPELINE_TYPE_COMPUTE;
	ci.PSODesc.ResourceLayout.DefaultVariableType = D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;
	ci.pCS = cs;
	dev->CreateComputePipelineState(ci, &p.cullingPSO);
	if (!p.cullingPSO) {
		EError("Compute: failed to create culling PSO");
		return CoreError::OperationFailed;
	}

	p.cullingPSO->CreateShaderResourceBinding(&p.cullingSRB, true);
	{ // placeholder HZB so g_HiZ is always bound (the test is off until buildHiZ() runs)
		D::BufferDesc bd; bd.Name = "HiZDummy"; bd.Size = 16; bd.BindFlags = D::BIND_SHADER_RESOURCE; bd.Mode = D::BUFFER_MODE_RAW; bd.Usage = D::USAGE_DEFAULT;
		dev->CreateBuffer(bd, nullptr, &p.hizBuf);
	}
	p.ok = true;
	EInfo("Compute: frustum culling pipeline ready");
	return {};
}

void ComputeSubsystem::updateBuffer(void* buf, const void* data, UInt32 size) {
	auto* ctx = m_impl->ctx(); if (!ctx || !buf || !data || size == 0) return;
	// Recorded as an ordinary copy in the current command list: Diligent services
	// it from the frame's upload heap, so there is no per-call GPU allocation and
	// no device stall. The write lands in command-list order, ahead of anything
	// submitted after it.
	//
	// This used to create a staging buffer per call, copy through it, and then
	// call WaitForIdle(): a full CPU/GPU serialisation point, several times per
	// frame, plus a GPU buffer created and destroyed each time.
	ctx->UpdateBuffer(static_cast<D::IBuffer*>(buf), 0, size, data,
		D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
}

void ComputeSubsystem::dispatchCullingCompact(void* instanceBuf, void* cullingCB, void* visibleMask,
                                              void* indicesBuf, void* counterBuf, void* drawArgsBuf, UInt32 instanceCount) {
	auto& p = *m_impl;
	if (!p.ok || !p.cullingPSO || !instanceBuf || !cullingCB || !visibleMask) return;
	auto* ctx = p.ctx();
	auto* srb = p.cullingSRB.RawPtr();
	if (auto* v = srb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Input"))
		v->Set(static_cast<D::IBuffer*>(instanceBuf)->GetDefaultView(D::BUFFER_VIEW_SHADER_RESOURCE));
	if (auto* v = srb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_HiZ"))
		v->Set(p.hizBuf ? p.hizBuf->GetDefaultView(D::BUFFER_VIEW_SHADER_RESOURCE) : nullptr, D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	if (auto* v = srb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "CullingCB"))
		v->Set(static_cast<D::IBuffer*>(cullingCB));
	if (auto* v = srb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Visible"))
		v->Set(static_cast<D::IBuffer*>(visibleMask)->GetDefaultView(D::BUFFER_VIEW_UNORDERED_ACCESS));
	if (auto* v = srb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Indices"))
		v->Set(indicesBuf ? static_cast<D::IBuffer*>(indicesBuf)->GetDefaultView(D::BUFFER_VIEW_UNORDERED_ACCESS) : nullptr);
	if (auto* v = srb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Counter"))
		v->Set(counterBuf ? static_cast<D::IBuffer*>(counterBuf)->GetDefaultView(D::BUFFER_VIEW_UNORDERED_ACCESS) : nullptr);
	// The shader publishes the visible count into these arguments, so the CPU no
	// longer needs to read it back before submitting the draw.
	if (auto* v = srb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_DrawArgs"))
		v->Set(drawArgsBuf ? static_cast<D::IBuffer*>(drawArgsBuf)->GetDefaultView(D::BUFFER_VIEW_UNORDERED_ACCESS) : nullptr);
	ctx->SetPipelineState(p.cullingPSO);
	ctx->CommitShaderResources(srb, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	D::DispatchComputeAttribs da;
	da.ThreadGroupCountX = (instanceCount + 63) / 64;
	ctx->DispatchCompute(da);
}

Result<void, CoreError> ComputeSubsystem::onInitialize() {
	if (!m_impl->renderer) {
		EError("Compute: no renderer attached");
		return CoreError::OperationFailed;
	}
	return initCullingPipeline();
}

void ComputeSubsystem::onShutdown() {
	m_impl->cullingPSO.Release();
	m_impl->cullingSRB.Release();
	m_impl->fence.Release();
	m_impl->ok = false;
}


void ComputeSubsystem::setCullingView(const Mat4& viewProj, const Vec3& cameraPos, UInt32 screenW, UInt32 screenH, F32 projScaleY) {
	auto& p = *m_impl;
	p.cullViewProj = viewProj;
	p.cullCamPos = cameraPos;
	p.cullScreenW = screenW; p.cullScreenH = screenH;
	p.cullProjScaleY = projScaleY;
}
void ComputeSubsystem::setHiZEnabled(bool enable) { m_impl->hizEnabled = enable; }
void ComputeSubsystem::setHiZMargin(F32 scaleMul, F32 extraPixels) { m_impl->hizMarginScale = scaleMul; m_impl->hizMarginPx = extraPixels; }
bool ComputeSubsystem::hiZEnabled() const { return m_impl->hizEnabled; }
bool ComputeSubsystem::hiZReady() const { return m_impl->hizValid; }

void ComputeSubsystem::buildHiZ(void* depthSRV, UInt32 width, UInt32 height) {
	auto& p = *m_impl;
	auto* dev = p.device(); auto* ctx = p.ctx();
	if (!dev || !ctx || !depthSRV || width < 4 || height < 4) return;

	if (!p.hizPSO) {
		D::ShaderCreateInfo sci; sci.Desc.ShaderType = D::SHADER_TYPE_COMPUTE; sci.Desc.Name = "HiZCS"; sci.EntryPoint = "main";
		sci.SourceLanguage = D::SHADER_SOURCE_LANGUAGE_HLSL; sci.Source = g_HiZCS; sci.SourceLength = (D::Uint32)strlen(g_HiZCS);
		D::RefCntAutoPtr<D::IShader> cs; dev->CreateShader(sci, &cs);
		if (!cs || cs->GetStatus() != D::SHADER_STATUS_READY) { EError("Compute: Hi-Z shader failed"); return; }
		D::ComputePipelineStateCreateInfo ci; ci.PSODesc.Name = "HiZPSO"; ci.PSODesc.PipelineType = D::PIPELINE_TYPE_COMPUTE;
		ci.PSODesc.ResourceLayout.DefaultVariableType = D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE; ci.pCS = cs;
		dev->CreateComputePipelineState(ci, &p.hizPSO);
		if (!p.hizPSO) { EError("Compute: Hi-Z PSO failed"); return; }
		p.hizPSO->CreateShaderResourceBinding(&p.hizSRB, true);
		D::BufferDesc cbd; cbd.Name = "HiZCB"; cbd.Size = 32; cbd.BindFlags = D::BIND_UNIFORM_BUFFER; cbd.Usage = D::USAGE_DYNAMIC; cbd.CPUAccessFlags = D::CPU_ACCESS_WRITE;
		dev->CreateBuffer(cbd, nullptr, &p.hizCB);
	}

	UInt32 w0 = width >> 1, h0 = height >> 1; if (w0 < 1) w0 = 1; if (h0 < 1) h0 = 1;
	UInt32 levels = 1;
	for (UInt32 w = w0, h = h0; w > 1 || h > 1; ) { w = w > 1 ? w >> 1 : 1; h = h > 1 ? h >> 1 : 1; levels++; }
	UInt64 total = 0;
	for (UInt32 i = 0; i < levels; ++i) {
		UInt32 wi = w0 >> i; if (wi < 1) wi = 1;
		UInt32 hi = h0 >> i; if (hi < 1) hi = 1;
		total += (UInt64)wi * hi * 4u;
	}

	if (p.hizBuf && (p.hizW0 != w0 || p.hizH0 != h0 || p.hizLevels != levels)) p.hizBuf.Release();
	if (!p.hizBuf) {
		D::BufferDesc bd; bd.Name = "HiZBuffer"; bd.Size = total; bd.BindFlags = D::BIND_SHADER_RESOURCE | D::BIND_UNORDERED_ACCESS; bd.Mode = D::BUFFER_MODE_RAW; bd.Usage = D::USAGE_DEFAULT;
		dev->CreateBuffer(bd, nullptr, &p.hizBuf);
		if (!p.hizBuf) { EError("Compute: Hi-Z buffer creation failed"); return; }
	}
	p.hizW0 = w0; p.hizH0 = h0; p.hizLevels = levels;
	p.hizValid = false;

	auto* hizUAV = p.hizBuf->GetDefaultView(D::BUFFER_VIEW_UNORDERED_ACCESS);
	UInt64 dstOff = 0;
	for (UInt32 lvl = 0; lvl < levels; ++lvl) {
		UInt32 dw = w0 >> lvl; if (dw < 1) dw = 1;
		UInt32 dh = h0 >> lvl; if (dh < 1) dh = 1;
		UInt32 sw = lvl > 0 ? (w0 >> (lvl - 1)) : 1; if (sw < 1) sw = 1;
		UInt32 sh = lvl > 0 ? (h0 >> (lvl - 1)) : 1; if (sh < 1) sh = 1;
		struct HiZCBData { UInt32 srcOff, dstOff, dstW, dstH, srcW, srcH, fromDepth, pad; } cd;
		cd.srcOff = 0; cd.dstOff = (UInt32)dstOff; cd.dstW = dw; cd.dstH = dh; cd.srcW = sw; cd.srcH = sh; cd.fromDepth = lvl == 0 ? 1u : 0u; cd.pad = 0;
		void* m = nullptr; ctx->MapBuffer(p.hizCB, D::MAP_WRITE, D::MAP_FLAG_DISCARD, m);
		if (m) { memcpy(m, &cd, sizeof(cd)); ctx->UnmapBuffer(p.hizCB, D::MAP_WRITE); }
		if (auto* v = p.hizSRB->GetVariableByName(D::SHADER_TYPE_COMPUTE, "HiZCB")) v->Set(p.hizCB);
		if (auto* v = p.hizSRB->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Depth")) v->Set(static_cast<D::ITextureView*>(depthSRV), D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
		if (auto* v = p.hizSRB->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_HiZ")) v->Set(hizUAV, D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
		ctx->SetPipelineState(p.hizPSO);
		ctx->CommitShaderResources(p.hizSRB, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
		D::DispatchComputeAttribs da; da.ThreadGroupCountX = (dw + 7) / 8; da.ThreadGroupCountY = (dh + 7) / 8; da.ThreadGroupCountZ = 1;
		ctx->DispatchCompute(da);
		dstOff += (UInt64)dw * dh * 4u;
	}
	p.hizValid = true;
}
EE_NAMESPACE_RENDERING_END
