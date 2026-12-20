#include "DepthNormalPass.hpp"

#include <DiligentCore/Common/interface/RefCntAutoPtr.hpp>
#include <DiligentCore/Common/interface/BasicMath.hpp>

#include <cmath>
#include <cstring>

namespace D = Diligent;

EE_NAMESPACE_POSTPROCESS_BEGIN

namespace {

// World-space normals reconstructed from the depth buffer. The forward raster path has no
// normal target, so this pass derives one per pixel from the neighbouring depth values, using
// the nearer neighbour on each axis to avoid smearing across silhouettes.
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
    // The CB holds the transposed buffer (toFxMatrix), which DiligentFX's own shaders consume
    // as mul(vector, matrix): this shader is ours and must use the same row-vector order.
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

    // The nearer neighbour on each axis: the farther one may be across an edge.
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

bool DepthNormalPass::ensure(D::IRenderDevice* device, UInt32 width, UInt32 height) {
	if (!device || width == 0 || height == 0) return false;
	if (m_tex && m_width == width && m_height == height) return true;

	if (!m_pso) {
		D::ShaderCreateInfo ci;
		ci.Desc.Name = "DepthNormalCS";
		ci.Desc.ShaderType = D::SHADER_TYPE_COMPUTE;
		ci.EntryPoint = "main";
		ci.SourceLanguage = D::SHADER_SOURCE_LANGUAGE_HLSL;
		ci.Source = g_DepthNormalCS;
		ci.SourceLength = static_cast<D::Uint32>(strlen(g_DepthNormalCS));
		device->CreateShader(ci, &m_shader);
		if (!m_shader || m_shader->GetStatus() != D::SHADER_STATUS_READY) return false;
		D::ComputePipelineStateCreateInfo pci;
		pci.PSODesc.Name = "DepthNormalPSO";
		pci.PSODesc.PipelineType = D::PIPELINE_TYPE_COMPUTE;
		pci.PSODesc.ResourceLayout.DefaultVariableType = D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;
		pci.pCS = m_shader;
		device->CreateComputePipelineState(pci, &m_pso);
		if (!m_pso) return false;
		m_pso->CreateShaderResourceBinding(&m_srb, true);
		D::BufferDesc bd;
		bd.Name = "DepthNormalCB";
		bd.Size = 16 * 6;
		bd.BindFlags = D::BIND_UNIFORM_BUFFER;
		bd.Usage = D::USAGE_DYNAMIC;
		bd.CPUAccessFlags = D::CPU_ACCESS_WRITE;
		device->CreateBuffer(bd, nullptr, &m_cb);
		if (!m_cb || !m_srb) return false;
		if (auto* v = m_srb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "NCB")) v->Set(m_cb);
	}

	D::TextureDesc td;
	td.Name = "SceneNormalsFromDepth";
	td.Type = D::RESOURCE_DIM_TEX_2D;
	td.Width = width;
	td.Height = height;
	td.Format = D::TEX_FORMAT_RGBA16_FLOAT;
	td.BindFlags = D::BIND_SHADER_RESOURCE | D::BIND_UNORDERED_ACCESS;
	td.Usage = D::USAGE_DEFAULT;
	m_tex.Release(); m_srv.Release(); m_uav.Release();
	device->CreateTexture(td, nullptr, &m_tex);
	if (!m_tex) return false;
	m_srv = m_tex->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
	m_uav = m_tex->GetDefaultView(D::TEXTURE_VIEW_UNORDERED_ACCESS);
	m_width = width; m_height = height;
	return m_srv && m_uav;
}

void DepthNormalPass::render(D::IDeviceContext* ctx, void* depthSRV, const Mat4& viewProjInv,
	const Vec3& cameraPos, UInt32 width, UInt32 height) {
	if (!ctx || !depthSRV || !m_pso || !m_srb) return;
	struct NCB { D::float4x4 invVP; D::float4 dim; D::float4 cam; } cb;
	cb.invVP = toFxMatrix(viewProjInv);
	cb.dim = D::float4((float)width, (float)height, 0.0f, 0.0f);
	cb.cam = D::float4(cameraPos.x, cameraPos.y, cameraPos.z, 1.0f);
	void* mapped = nullptr;
	ctx->MapBuffer(m_cb, D::MAP_WRITE, D::MAP_FLAG_DISCARD, mapped);
	if (mapped) { memcpy(mapped, &cb, sizeof(cb)); ctx->UnmapBuffer(m_cb, D::MAP_WRITE); }
	if (auto* v = m_srb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Depth"))
		v->Set(static_cast<D::ITextureView*>(depthSRV), D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	if (auto* v = m_srb->GetVariableByName(D::SHADER_TYPE_COMPUTE, "g_Normal"))
		v->Set(m_uav, D::SET_SHADER_RESOURCE_FLAG_ALLOW_OVERWRITE);
	ctx->SetPipelineState(m_pso);
	ctx->CommitShaderResources(m_srb, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
	D::DispatchComputeAttribs da;
	da.ThreadGroupCountX = (width + 7) / 8;
	da.ThreadGroupCountY = (height + 7) / 8;
	da.ThreadGroupCountZ = 1;
	ctx->DispatchCompute(da);
}

void DepthNormalPass::shutdown() {
	m_tex.Release(); m_srv.Release(); m_uav.Release();
	m_pso.Release(); m_srb.Release(); m_shader.Release(); m_cb.Release();
	m_width = m_height = 0;
}

EE_NAMESPACE_POSTPROCESS_END
