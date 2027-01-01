#include <PostProcess/SsgiEffect.hpp>
#include <Rendering/RenderSubsystem.hpp>
#include <Core/Log.hpp>
#include <glm/gtc/matrix_inverse.hpp>

#include <DiligentCore/Graphics/GraphicsEngine/interface/RenderDevice.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/DeviceContext.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Shader.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/PipelineState.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Buffer.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Texture.h>
#include <DiligentCore/Common/interface/RefCntAutoPtr.hpp>
#include <DiligentCore/Common/interface/BasicMath.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace D = Diligent;

EE_NAMESPACE_POSTPROCESS_BEGIN
using namespace EnderEngine::Rendering;

// ---------------------------------------------------------------------------
// SSGI: screen-space diffuse global illumination.
//
// One thread per half-resolution pixel. From the reconstructed world position a few
// cosine-weighted hemisphere rays are marched in world space and projected back to the screen;
// when the ray point lands behind the depth already stored at that pixel we have hit
// previously shaded geometry, whose colour is accumulated as bounce light. Rays that leave
// the screen or reach the sky contribute nothing (the sky term is already the ambient light).
// The result is depth-aware blurred and then temporally accumulated (reprojected with the
// previous frame's view-projection, validated against the previous frame's depth).
// ---------------------------------------------------------------------------
static const char* g_SsgiCS = R"(
Texture2D<float>    g_Depth   : register(t0);
Texture2D<float4>   g_Normal  : register(t1);
Texture2D<float4>   g_Color   : register(t2);
RWTexture2D<float4> g_Out     : register(u0);
RWTexture2D<float>  g_OutDepth : register(u1);   // half-res copy of this frame's depth (history check)

cbuffer SsgiCB : register(b0)
{
    float4x4 g_InvVP;    // inverse view-projection (transposed buffer: row-vector mul)
    float4x4 g_VP;       // view-projection
    float4   g_Dim;      // xy = full-resolution size
    float4   g_CamPos;   // xyz = camera position
    float4   g_Params;   // x = max ray length (world), y = frame index
};

float Ign(float2 p) { return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715)))); }

[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
    const uint2 outDim = uint2(g_Dim.x * 0.5, g_Dim.y * 0.5);
    if (id.x >= outDim.x || id.y >= outDim.y) return;

    const int2 fp = int2(id) * 2;                       // full-resolution pixel for this cell
    const float depth = g_Depth.Load(int3(fp, 0));
    g_OutDepth[id] = depth;
    if (depth >= 1.0) { g_Out[id] = float4(0, 0, 0, 0); return; }
    const float4 n4 = g_Normal.Load(int3(fp, 0));
    if (dot(n4.xyz, n4.xyz) < 0.01) { g_Out[id] = float4(0, 0, 0, 0); return; }

    const float2 uv = (float2(fp) + 0.5) / g_Dim.xy;
    const float4 c = mul(float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), depth, 1.0), g_InvVP);
    const float3 wp = c.xyz / max(c.w, 1e-6);
    const float3 N = normalize(n4.xyz);

    const float3 up = abs(N.y) < 0.99 ? float3(0, 1, 0) : float3(1, 0, 0);
    const float3 T = normalize(cross(up, N));
    const float3 B = cross(N, T);

    const float rnd = Ign(float2(fp) + float2(g_Params.y * 5.588238, g_Params.y * 3.17));
    const int kRays = 4;
    const int kSteps = 16;
    const float radius = g_Params.x;
    const float stepLen = radius / (float)kSteps;
    const int2 dimI = int2(g_Dim.xy) - 1;

    float3 sum = 0.0;
    float wsum = 0.0;

    for (int r = 0; r < kRays; ++r)
    {
        // Cosine-weighted hemisphere direction, stratified per ray and rotated per frame.
        const float u1 = frac(rnd + (float)r * 0.6180339887);
        const float u2 = frac(rnd * 1.3247180 + (float)r * 0.7548776662);
        const float phi = u1 * 6.2831853;
        const float ct = sqrt(1.0 - u2);
        const float st = sqrt(u2);
        const float3 dir = normalize(T * (cos(phi) * st) + B * (sin(phi) * st) + N * ct);
        const float3 origin = wp + N * max(0.01, 0.001 * radius);

        for (int s = 1; s <= kSteps; ++s)
        {
            const float t = stepLen * ((float)s + rnd * 0.9);
            const float3 p = origin + dir * t;
            const float4 clip = mul(float4(p, 1.0), g_VP);
            if (clip.w <= 0.0) break;
            const float2 su = clip.xy / clip.w * float2(0.5, -0.5) + 0.5;
            if (su.x < 0.0 || su.x > 1.0 || su.y < 0.0 || su.y > 1.0) break;
            const int2 sp = clamp(int2(su * g_Dim.xy), int2(0, 0), dimI);
            const float sd = g_Depth.Load(int3(sp, 0));
            if (sd >= 1.0) continue;                      // sky: no surface to bounce from
            const float pz = clip.z / clip.w;
            if (pz > sd + 0.0002)                         // ray point is behind the stored surface -> hit
            {
                const float fade = saturate(1.0 - t / radius);
                const float w = fade * fade;
                sum += g_Color.Load(int3(sp, 0)).rgb * w;
                wsum += w;
                break;
            }
        }
    }

    g_Out[id] = (wsum > 0.0) ? float4(sum / wsum, 1.0) : float4(0, 0, 0, 1.0);
}
)";

// Depth-aware 5x5 blur of the half-resolution GI (keeps the bounce light from crossing edges).
static const char* g_SsgiBlurCS = R"(
Texture2D<float4>   g_In    : register(t0);
Texture2D<float>    g_Depth : register(t1);
RWTexture2D<float4> g_Out   : register(u0);

cbuffer BlurCB : register(b0) { float4 g_Dim; };   // xy = full-resolution size

[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
    const uint2 dim = uint2(g_Dim.x * 0.5, g_Dim.y * 0.5);
    if (id.x >= dim.x || id.y >= dim.y) return;

    const float cd = g_Depth.Load(int3(int2(id) * 2, 0));
    float3 sum = 0.0;
    float wsum = 0.0;
    for (int y = -2; y <= 2; ++y)
    for (int x = -2; x <= 2; ++x)
    {
        const int2 p = int2(id) + int2(x, y);
        if (p.x < 0 || p.y < 0 || p.x >= (int)dim.x || p.y >= (int)dim.y) continue;
        const float d = g_Depth.Load(int3(p * 2, 0));
        float w = exp(-(float)(x * x + y * y) / 4.5);
        w /= 1.0 + abs(d - cd) * 2000.0;
        sum += g_In.Load(int3(p, 0)).rgb * w;
        wsum += w;
    }
    g_Out[id] = (wsum > 0.0) ? float4(sum / wsum, 1.0) : float4(0, 0, 0, 1.0);
}
)";

// Temporal accumulation: reproject the previous frame's GI with the previous view-projection and
// blend it with this frame's blurred result. The previous frame's (half-res) depth validates the
// tap so disoccluded pixels fall back to the current sample instead of ghosting.
static const char* g_SsgiTemporalCS = R"(
Texture2D<float4>   g_Cur       : register(t0);
Texture2D<float4>   g_Hist      : register(t1);
Texture2D<float>    g_CurDepth  : register(t2);
Texture2D<float>    g_PrevDepth : register(t3);
RWTexture2D<float4> g_Out       : register(u0);

cbuffer TemporalCB : register(b0)
{
    float4x4 g_CurInvVP;
    float4x4 g_PrevVP;
    float4   g_Dim;      // xy = full-resolution size
    float4   g_Params;   // x = history weight, y = 1 when a history exists
};

[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
    const uint2 dim = uint2(g_Dim.x * 0.5, g_Dim.y * 0.5);
    if (id.x >= dim.x || id.y >= dim.y) return;

    const float4 cur = g_Cur.Load(int3(id, 0));
    float4 outc = cur;
    if (g_Params.y > 0.5)
    {
        const int2 fp = int2(id) * 2;
        const float d = g_CurDepth.Load(int3(fp, 0));
        if (d < 1.0)
        {
            const float2 uv = (float2(fp) + 0.5) / g_Dim.xy;
            const float4 c = mul(float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), d, 1.0), g_CurInvVP);
            const float3 wp = c.xyz / max(c.w, 1e-6);
            const float4 cp = mul(float4(wp, 1.0), g_PrevVP);
            if (cp.w > 0.0)
            {
                const float2 up = cp.xy / cp.w * float2(0.5, -0.5) + 0.5;
                if (up.x >= 0.0 && up.x <= 1.0 && up.y >= 0.0 && up.y <= 1.0)
                {
                    const int2 pp = clamp(int2(up * float2(dim)), int2(0, 0), int2(dim) - 1);
                    const float prevD = g_PrevDepth.Load(int3(pp, 0));
                    const float prevZ = cp.z / cp.w;
                    if (prevD < 1.0 && abs(prevD - prevZ) < 0.01)
                    {
                        const float4 h = g_Hist.Load(int3(pp, 0));
                        outc = lerp(cur, h, g_Params.x);
                    }
                }
            }
        }
    }
    g_Out[id] = outc;
}
)";

namespace {

D::float4x4 toFxMatrix(const Mat4& m) {
	D::float4x4 r;
	for (int row = 0; row < 4; ++row)
		for (int col = 0; col < 4; ++col) r[row][col] = m[col][row];
	return r;
}

} // namespace

static const char* g_SsgiCompositeVS = R"(
struct VSOut { float4 Pos : SV_POSITION; float2 UV : TEXCOORD0; };
VSOut main(uint vid : SV_VertexID) {
    VSOut o;
    float2 uv = float2((vid << 1) & 2, vid & 2);
    o.Pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    o.UV = uv;
    return o;
}
)";

static const char* g_SsgiCompositePS = R"(
Texture2D<float4> g_Input : register(t0);
Texture2D<float4> g_Ssgi  : register(t1);   // accumulated indirect radiance
SamplerState      g_Input_sampler : register(s0);
cbuffer SsgiApplyCB : register(b0) { float g_SsgiStrength; float3 _pad; };
struct PSIn { float4 Pos : SV_POSITION; float2 UV : TEXCOORD0; };
float4 main(PSIn i) : SV_TARGET {
    float3 c = g_Input.Sample(g_Input_sampler, i.UV).rgb;
    c += g_Ssgi.SampleLevel(g_Input_sampler, i.UV, 0).rgb * g_SsgiStrength;
    return float4(c, 1.0);
}
)";
struct SsgiEffect::Impl {
	RenderSubsystem* renderer = nullptr;
	PostFXShared* shared = nullptr;
	bool enabled = false;
	F32  strength = 0.35f;
	F32  radius = 0.5f;
	F32  stability = 0.9f;        // history weight of the temporal accumulation
	bool ready = false;

	D::RefCntAutoPtr<D::IPipelineState> psoMain, psoBlur, psoTemporal;
	D::RefCntAutoPtr<D::IShaderResourceBinding> srbMain, srbBlur, srbTemporal;
	D::RefCntAutoPtr<D::IShader> shMain, shBlur, shTemporal;
	D::RefCntAutoPtr<D::IBuffer> cbMain, cbBlur, cbTemporal;
	D::RefCntAutoPtr<D::ITexture> traceTex, blurTex;
	D::RefCntAutoPtr<D::ITextureView> traceUAV, traceSRV, blurUAV, blurSRV;
	// Temporal history: ping-ponged accumulated GI + the half-res depth of the frame it came from.
	D::RefCntAutoPtr<D::ITexture> histTex[2], depthHist[2];
	D::RefCntAutoPtr<D::ITextureView> histSRV[2], histUAV[2], depthHistSRV[2], depthHistUAV[2];
	UInt32 w = 0, h = 0;          // half-resolution size the textures were made for
	UInt32 frameCounter = 0;
	bool hasPrev = false;
	bool resetPending = true;
	Mat4 prevVP = Mat4(1.0f);
	F32 lastMs = 0.0f;

	// Composite pass (additive): out = input + gi * strength.
	D::RefCntAutoPtr<D::IShader> shCompVS, shCompPS;
	D::RefCntAutoPtr<D::IPipelineState> psoComp;
	D::RefCntAutoPtr<D::IShaderResourceBinding> srbComp;
	D::RefCntAutoPtr<D::IBuffer> cbComp;
	D::RefCntAutoPtr<D::ITexture> outTex;
	D::RefCntAutoPtr<D::ITextureView> outSRV, outRTV;
	UInt32 outW = 0, outH = 0;
	D::IRenderDevice* device() const {
		return renderer ? static_cast<D::IRenderDevice*>(renderer->getDevice()) : nullptr;
	}
	D::IDeviceContext* ctx() const {
		return renderer ? static_cast<D::IDeviceContext*>(renderer->getContext()) : nullptr;
	}
};

SsgiEffect::SsgiEffect() : m_impl(std::make_unique<Impl>()) {}
SsgiEffect::~SsgiEffect() = default;

void SsgiEffect::attachToRenderer(RenderSubsystem* r) { m_impl->renderer = r; }
void SsgiEffect::setPostFX(PostFXShared* s) { m_impl->shared = s; }

void SsgiEffect::setEnabled(bool e) {
	auto& p = *m_impl;
	if (p.enabled == e) return;
	p.enabled = e;
	p.resetPending = true;
}
bool SsgiEffect::enabled() const { return m_impl->enabled; }
void SsgiEffect::setStrength(F32 s) { m_impl->strength = std::clamp(s, 0.0f, 3.0f); }
F32 SsgiEffect::strength() const { return m_impl->strength; }
void SsgiEffect::setRadius(F32 r) { m_impl->radius = std::max(r, 0.05f); }
F32 SsgiEffect::radius() const { return m_impl->radius; }
void SsgiEffect::setTemporalStability(F32 s) { m_impl->stability = std::clamp(s, 0.0f, 0.98f); }
F32 SsgiEffect::temporalStability() const { return m_impl->stability; }
void SsgiEffect::resetHistory() { m_impl->resetPending = true; }
F32 SsgiEffect::lastRenderMs() const { return m_impl->lastMs; }

Result<void, CoreError> SsgiEffect::initialize() {
	auto& p = *m_impl;
	auto* dev = p.device();
	if (!dev) { EError("SSGI: no renderer attached"); return CoreError::OperationFailed; }

	D::ShaderCreateInfo sci;
	sci.Desc.ShaderType = D::SHADER_TYPE_COMPUTE;
	sci.EntryPoint = "main";
	sci.SourceLanguage = D::SHADER_SOURCE_LANGUAGE_HLSL;

	sci.Desc.Name = "SsgiCS"; sci.Source = g_SsgiCS; sci.SourceLength = (D::Uint32)strlen(g_SsgiCS);
	dev->CreateShader(sci, &p.shMain);
	if (!p.shMain || p.shMain->GetStatus() != D::SHADER_STATUS_READY) { EError("SSGI: main shader failed to compile"); return CoreError::OperationFailed; }
	sci.Desc.Name = "SsgiBlurCS"; sci.Source = g_SsgiBlurCS; sci.SourceLength = (D::Uint32)strlen(g_SsgiBlurCS);
	dev->CreateShader(sci, &p.shBlur);
	if (!p.shBlur || p.shBlur->GetStatus() != D::SHADER_STATUS_READY) { EError("SSGI: blur shader failed to compile"); return CoreError::OperationFailed; }
	sci.Desc.Name = "SsgiTemporalCS"; sci.Source = g_SsgiTemporalCS; sci.SourceLength = (D::Uint32)strlen(g_SsgiTemporalCS);
	dev->CreateShader(sci, &p.shTemporal);
	if (!p.shTemporal || p.shTemporal->GetStatus() != D::SHADER_STATUS_READY) { EError("SSGI: temporal shader failed to compile"); return CoreError::OperationFailed; }

	D::ComputePipelineStateCreateInfo ci;
	ci.PSODesc.PipelineType = D::PIPELINE_TYPE_COMPUTE;
	ci.PSODesc.ResourceLayout.DefaultVariableType = D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;
	ci.PSODesc.Name = "SsgiPSO"; ci.pCS = p.shMain;
	dev->CreateComputePipelineState(ci, &p.psoMain);
	ci.PSODesc.Name = "SsgiBlurPSO"; ci.pCS = p.shBlur;
	dev->CreateComputePipelineState(ci, &p.psoBlur);
	ci.PSODesc.Name = "SsgiTemporalPSO"; ci.pCS = p.shTemporal;
	dev->CreateComputePipelineState(ci, &p.psoTemporal);
	if (!p.psoMain || !p.psoBlur || !p.psoTemporal) { EError("SSGI: PSO creation failed"); return CoreError::OperationFailed; }
	p.psoMain->CreateShaderResourceBinding(&p.srbMain, true);
	p.psoBlur->CreateShaderResourceBinding(&p.srbBlur, true);
	p.psoTemporal->CreateShaderResourceBinding(&p.srbTemporal, true);

	D::BufferDesc bd;
	bd.Name = "SsgiCB"; bd.Size = 176; bd.BindFlags = D::BIND_UNIFORM_BUFFER; bd.Usage = D::USAGE_DYNAMIC; bd.CPUAccessFlags = D::CPU_ACCESS_WRITE;
	dev->CreateBuffer(bd, nullptr, &p.cbMain);
	bd.Name = "SsgiBlurCB"; bd.Size = 16;
	dev->CreateBuffer(bd, nullptr, &p.cbBlur);
	bd.Name = "SsgiTemporalCB"; bd.Size = 160;
	dev->CreateBuffer(bd, nullptr, &p.cbTemporal);
	if (!p.cbMain || !p.cbBlur || !p.cbTemporal) { EError("SSGI: constant buffer creation failed"); return CoreError::OperationFailed; }

	// Composite pass resources: additive composite of the GI radiance back onto the input colour.
	{
		D::ShaderCreateInfo sci2; sci2.Desc.ShaderType = D::SHADER_TYPE_VERTEX; sci2.Desc.Name = "SsgiApplyVS";
		sci2.EntryPoint = "main"; sci2.SourceLanguage = D::SHADER_SOURCE_LANGUAGE_HLSL;
		sci2.Desc.UseCombinedTextureSamplers = true;
		sci2.Source = g_SsgiCompositeVS; sci2.SourceLength = (D::Uint32)strlen(g_SsgiCompositeVS);
		dev->CreateShader(sci2, &p.shCompVS);
		sci2.Desc.ShaderType = D::SHADER_TYPE_PIXEL; sci2.Desc.Name = "SsgiApplyPS";
		sci2.Source = g_SsgiCompositePS; sci2.SourceLength = (D::Uint32)strlen(g_SsgiCompositePS);
		dev->CreateShader(sci2, &p.shCompPS);
		if (!p.shCompVS || !p.shCompPS || p.shCompVS->GetStatus() != D::SHADER_STATUS_READY || p.shCompPS->GetStatus() != D::SHADER_STATUS_READY) {
			EError("SSGI: apply shader failed to compile"); return CoreError::OperationFailed;
		}
		D::GraphicsPipelineStateCreateInfo pci; pci.PSODesc.Name = "SsgiApplyPSO"; pci.PSODesc.PipelineType = D::PIPELINE_TYPE_GRAPHICS;
		pci.pVS = p.shCompVS; pci.pPS = p.shCompPS;
		pci.GraphicsPipeline.NumRenderTargets = 1;
		pci.GraphicsPipeline.RTVFormats[0] = D::TEX_FORMAT_RGBA16_FLOAT;
		pci.GraphicsPipeline.PrimitiveTopology = D::PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		pci.GraphicsPipeline.RasterizerDesc.CullMode = D::CULL_MODE_NONE;
		pci.GraphicsPipeline.DepthStencilDesc.DepthEnable = false;
		pci.GraphicsPipeline.SmplDesc.Count = 1;
		D::ShaderResourceVariableDesc vars[] = {
			{D::SHADER_TYPE_PIXEL, "g_Input", D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE},
			{D::SHADER_TYPE_PIXEL, "g_Ssgi", D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE},
		};
		pci.PSODesc.ResourceLayout.Variables = vars; pci.PSODesc.ResourceLayout.NumVariables = 2;
		pci.PSODesc.ResourceLayout.DefaultVariableType = D::SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
		D::SamplerDesc smp; smp.MinFilter = D::FILTER_TYPE_LINEAR; smp.MagFilter = D::FILTER_TYPE_LINEAR; smp.MipFilter = D::FILTER_TYPE_LINEAR;
		smp.AddressU = D::TEXTURE_ADDRESS_CLAMP; smp.AddressV = D::TEXTURE_ADDRESS_CLAMP; smp.AddressW = D::TEXTURE_ADDRESS_CLAMP;
		D::ImmutableSamplerDesc ims[] = {{D::SHADER_TYPE_PIXEL, "g_Input", smp}};
		pci.PSODesc.ResourceLayout.ImmutableSamplers = ims; pci.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
		dev->CreateGraphicsPipelineState(pci, &p.psoComp);
		if (!p.psoComp) { EError("SSGI: apply PSO creation failed"); return CoreError::OperationFailed; }
		D::BufferDesc cbd; cbd.Name = "SsgiApplyCB"; cbd.Size = 16; cbd.BindFlags = D::BIND_UNIFORM_BUFFER;
		cbd.Usage = D::USAGE_DYNAMIC; cbd.CPUAccessFlags = D::CPU_ACCESS_WRITE;
		dev->CreateBuffer(cbd, nullptr, &p.cbComp);
		if (!p.cbComp) { EError("SSGI: apply CB creation failed"); return CoreError::OperationFailed; }
		if (auto* v = p.psoComp->GetStaticVariableByName(D::SHADER_TYPE_PIXEL, "SsgiApplyCB")) v->Set(p.cbComp);
		p.psoComp->CreateShaderResourceBinding(&p.srbComp, true);
	}
	p.ready = true;
	EInfo("SSGI: ready (half-res screen-space diffuse GI, 4 rays x 16 steps + bilateral blur + temporal accumulation)");
	return {};
}

void SsgiEffect::shutdown() {
	auto& p = *m_impl;
	if (auto* context = p.ctx()) context->WaitForIdle();
	p.traceTex.Release(); p.blurTex.Release();
	p.traceUAV.Release(); p.traceSRV.Release(); p.blurUAV.Release(); p.blurSRV.Release();
	for (int i = 0; i < 2; ++i) {
		p.histTex[i].Release(); p.depthHist[i].Release();
		p.histSRV[i].Release(); p.histUAV[i].Release(); p.depthHistSRV[i].Release(); p.depthHistUAV[i].Release();
	}
	p.psoMain.Release(); p.psoBlur.Release(); p.psoTemporal.Release();
	p.srbMain.Release(); p.srbBlur.Release(); p.srbTemporal.Release();
	p.shMain.Release(); p.shBlur.Release(); p.shTemporal.Release();
	p.cbMain.Release(); p.cbBlur.Release(); p.cbTemporal.Release();
	p.srbComp.Release(); p.psoComp.Release(); p.shCompVS.Release(); p.shCompPS.Release(); p.cbComp.Release();
	p.outTex.Release(); p.outSRV.Release(); p.outRTV.Release();
	p.outW = p.outH = 0;
	p.ready = false;
	p.w = p.h = 0;
	p.hasPrev = false; p.resetPending = true;
}

void* SsgiEffect::render(const SsgiInput& in) {
	auto& p = *m_impl;
	if (!p.enabled || !p.ready || !in.colorSRV || !in.depthSRV || !in.normalSRV) return nullptr;
	auto* dev = p.device(); auto* ctx = p.ctx();
	if (!dev || !ctx || in.width < 2 || in.height < 2) return nullptr;

	const UInt32 hw = std::max(1u, in.width / 2), hh = std::max(1u, in.height / 2);
	if (!p.traceTex || p.w != hw || p.h != hh) {
		p.traceTex.Release(); p.blurTex.Release();
		p.traceUAV.Release(); p.traceSRV.Release(); p.blurUAV.Release(); p.blurSRV.Release();
		for (int i = 0; i < 2; ++i) {
			p.histTex[i].Release(); p.depthHist[i].Release();
			p.histSRV[i].Release(); p.histUAV[i].Release(); p.depthHistSRV[i].Release(); p.depthHistUAV[i].Release();
		}
		D::TextureDesc td;
		td.Type = D::RESOURCE_DIM_TEX_2D;
		td.Width = hw; td.Height = hh;
		td.Format = D::TEX_FORMAT_RGBA16_FLOAT;
		td.BindFlags = D::BIND_SHADER_RESOURCE | D::BIND_UNORDERED_ACCESS;
		td.Usage = D::USAGE_DEFAULT;
		td.Name = "SsgiTrace";
		dev->CreateTexture(td, nullptr, &p.traceTex);
		td.Name = "SsgiBlur";
		dev->CreateTexture(td, nullptr, &p.blurTex);
		for (int i = 0; i < 2; ++i) {
			td.Name = "SsgiHistory";
			dev->CreateTexture(td, nullptr, &p.histTex[i]);
		}
		td.Format = D::TEX_FORMAT_R32_FLOAT;
		for (int i = 0; i < 2; ++i) {
			td.Name = "SsgiDepthHistory";
			dev->CreateTexture(td, nullptr, &p.depthHist[i]);
		}
		if (!p.traceTex || !p.blurTex || !p.histTex[0] || !p.histTex[1] || !p.depthHist[0] || !p.depthHist[1]) {
			EError("SSGI: texture creation failed ({}x{})", hw, hh); return nullptr;
		}
		p.traceSRV = p.traceTex->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
		p.traceUAV = p.traceTex->GetDefaultView(D::TEXTURE_VIEW_UNORDERED_ACCESS);
		p.blurSRV = p.blurTex->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
		p.blurUAV = p.blurTex->GetDefaultView(D::TEXTURE_VIEW_UNORDERED_ACCESS);
		for (int i = 0; i < 2; ++i) {
			p.histSRV[i] = p.histTex[i]->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
			p.histUAV[i] = p.histTex[i]->GetDefaultView(D::TEXTURE_VIEW_UNORDERED_ACCESS);
			p.depthHistSRV[i] = p.depthHist[i]->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
			p.depthHistUAV[i] = p.depthHist[i]->GetDefaultView(D::TEXTURE_VIEW_UNORDERED_ACCESS);
		}
		p.w = hw; p.h = hh;
		p.hasPrev = false;
	}
	if (p.resetPending) { p.hasPrev = false; p.resetPending = false; }

	const UInt32 cur = p.frameCounter & 1u;
	const UInt32 prv = cur ^ 1u;

	// ---- main trace --------------------------------------------------------
	struct MainCB { D::float4x4 invVP; D::float4x4 vp; D::float4 dim; D::float4 cam; D::float4 params; } cb{};
	cb.invVP = toFxMatrix(in.viewProjInv);
	cb.vp = toFxMatrix(in.viewProj);
	cb.dim = D::float4((float)in.width, (float)in.height, 0.0f, 0.0f);
	cb.cam = D::float4(in.cameraPos.x, in.cameraPos.y, in.cameraPos.z, 1.0f);
	cb.params = D::float4(p.radius, (float)(in.frameIndex & 1023u), 0.0f, 0.0f);
	{
		void* m = nullptr;
		ctx->MapBuffer(p.cbMain, D::MAP_WRITE, D::MAP_FLAG_DISCARD, m);
		if (m) { memcpy(m, &cb, sizeof(cb)); ctx->UnmapBuffer(p.cbMain, D::MAP_WRITE); }
	}
	auto* srb = p.srbMain.RawPtr();
	if (auto* v = srb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "SsgiCB")) v->Set(p.cbMain);
	if (auto* v = srb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Depth")) v->Set(static_cast<D::ITextureView*>(in.depthSRV), D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	if (auto* v = srb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Normal")) v->Set(static_cast<D::ITextureView*>(in.normalSRV), D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	if (auto* v = srb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Color")) v->Set(static_cast<D::ITextureView*>(in.colorSRV), D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	if (auto* v = srb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Out")) v->Set(p.traceUAV, D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	if (auto* v = srb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_OutDepth")) v->Set(p.depthHistUAV[cur], D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	ctx->SetPipelineState(p.psoMain);
	ctx->CommitShaderResources(srb, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	D::DispatchComputeAttribs da;
	da.ThreadGroupCountX = (hw + 7) / 8; da.ThreadGroupCountY = (hh + 7) / 8; da.ThreadGroupCountZ = 1;
	ctx->DispatchCompute(da);

	// ---- depth-aware blur --------------------------------------------------
	{
		float b[4] = { (float)in.width, (float)in.height, 0.0f, 0.0f };
		void* m = nullptr;
		ctx->MapBuffer(p.cbBlur, D::MAP_WRITE, D::MAP_FLAG_DISCARD, m);
		if (m) { memcpy(m, b, sizeof(b)); ctx->UnmapBuffer(p.cbBlur, D::MAP_WRITE); }
	}
	auto* bsrb = p.srbBlur.RawPtr();
	if (auto* v = bsrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "BlurCB")) v->Set(p.cbBlur);
	if (auto* v = bsrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_In")) v->Set(p.traceSRV, D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	if (auto* v = bsrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Depth")) v->Set(static_cast<D::ITextureView*>(in.depthSRV), D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	if (auto* v = bsrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Out")) v->Set(p.blurUAV, D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	ctx->SetPipelineState(p.psoBlur);
	ctx->CommitShaderResources(bsrb, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	ctx->DispatchCompute(da);

	// ---- temporal accumulation (reproject the previous frame's GI) ----------
	{
		struct TemporalCB { D::float4x4 curInvVP; D::float4x4 prevVP; D::float4 dim; D::float4 params; } tcb{};
		tcb.curInvVP = toFxMatrix(in.viewProjInv);
		tcb.prevVP = toFxMatrix(p.prevVP);
		tcb.dim = D::float4((float)in.width, (float)in.height, 0.0f, 0.0f);
		tcb.params = D::float4(p.stability, p.hasPrev ? 1.0f : 0.0f, 0.0f, 0.0f);
		void* m = nullptr;
		ctx->MapBuffer(p.cbTemporal, D::MAP_WRITE, D::MAP_FLAG_DISCARD, m);
		if (m) { memcpy(m, &tcb, sizeof(tcb)); ctx->UnmapBuffer(p.cbTemporal, D::MAP_WRITE); }
	}
	auto* tsrb = p.srbTemporal.RawPtr();
	if (auto* v = tsrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "TemporalCB")) v->Set(p.cbTemporal);
	if (auto* v = tsrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Cur")) v->Set(p.blurSRV, D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	if (auto* v = tsrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Hist")) v->Set(p.histSRV[prv], D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	if (auto* v = tsrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_CurDepth")) v->Set(static_cast<D::ITextureView*>(in.depthSRV), D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	if (auto* v = tsrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_PrevDepth")) v->Set(p.depthHistSRV[prv], D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	if (auto* v = tsrb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Out")) v->Set(p.histUAV[cur], D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	ctx->SetPipelineState(p.psoTemporal);
	ctx->CommitShaderResources(tsrb, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	ctx->DispatchCompute(da);

	p.prevVP = in.viewProj;
	p.hasPrev = true;
	++p.frameCounter;

	return p.histSRV[cur].RawPtr();
}

void SsgiEffect::onResize(UInt32 width, UInt32 height) {
	auto& p = *m_impl;
	p.outTex.Release(); p.outSRV.Release(); p.outRTV.Release();
	p.outW = width; p.outH = height;
	auto* dev = p.device();
	if (!dev || width == 0 || height == 0) return;
	D::TextureDesc td; td.Name = "SsgiEffectOut"; td.Type = D::RESOURCE_DIM_TEX_2D;
	td.Width = width; td.Height = height; td.Format = D::TEX_FORMAT_RGBA16_FLOAT;
	td.BindFlags = D::BIND_SHADER_RESOURCE | D::BIND_RENDER_TARGET; td.Usage = D::USAGE_DEFAULT;
	dev->CreateTexture(td, nullptr, &p.outTex);
	if (p.outTex) {
		p.outSRV = p.outTex->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
		p.outRTV = p.outTex->GetDefaultView(D::TEXTURE_VIEW_RENDER_TARGET);
	}
}

void* SsgiEffect::process(const PostEffectFrame& frame, void* inputSRV) {
	auto& p = *m_impl;
	if (!p.enabled || !p.ready || !inputSRV) return inputSRV;
	if (!frame.depthSRV || !frame.normalSRV) return inputSRV;
	auto* ctx = p.ctx();
	if (!ctx) return inputSRV;
	if (frame.width != p.outW || frame.height != p.outH) onResize(frame.width, frame.height);
	if (!p.outTex || !p.outSRV || !p.outRTV) return inputSRV;

	SsgiInput in{};
	in.colorSRV = inputSRV;
	in.depthSRV = frame.depthSRV;
	in.normalSRV = frame.normalSRV;
	in.viewProj = frame.proj * frame.view;
	in.viewProjInv = glm::inverse(frame.proj * frame.view);
	in.cameraPos = frame.cameraPos;
	in.width = frame.width; in.height = frame.height;
	in.frameIndex = frame.frameIndex;
	void* gi = render(in);
	if (!gi) return inputSRV;

	{ float b[4] = { p.strength, 0.0f, 0.0f, 0.0f }; void* m = nullptr; ctx->MapBuffer(p.cbComp, D::MAP_WRITE, D::MAP_FLAG_DISCARD, m); if (m) { memcpy(m, b, 16); ctx->UnmapBuffer(p.cbComp, D::MAP_WRITE); } }
	if (auto* v = p.srbComp->GetVariableByName(D::SHADER_TYPE_PIXEL, "g_Input")) v->Set(static_cast<D::ITextureView*>(inputSRV), D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	if (auto* v = p.srbComp->GetVariableByName(D::SHADER_TYPE_PIXEL, "g_Ssgi")) v->Set(static_cast<D::ITextureView*>(gi), D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	auto* rtv = p.outRTV.RawPtr();
	ctx->SetRenderTargets(1, &rtv, nullptr, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	ctx->SetPipelineState(p.psoComp);
	ctx->CommitShaderResources(p.srbComp, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	D::DrawAttribs da; da.NumVertices = 3; da.Flags = D::DRAW_FLAG_VERIFY_ALL;
	ctx->Draw(da);

	return p.outSRV.RawPtr();
}
EE_NAMESPACE_POSTPROCESS_END
