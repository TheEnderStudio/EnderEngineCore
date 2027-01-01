#include <Rendering/Render2DSubsystem.hpp>
#include <Core/Log.hpp>

#include <DiligentCore/Graphics/GraphicsEngine/interface/RenderDevice.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/DeviceContext.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/PipelineState.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/PipelineResourceSignature.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Buffer.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Shader.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/ShaderResourceBinding.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/ShaderResourceVariable.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Texture.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/TextureView.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/GraphicsTypes.h>
#include <DiligentCore/Common/interface/RefCntAutoPtr.hpp>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

namespace D = Diligent;

EE_NAMESPACE_RENDERING_BEGIN

// The shader names g_VS2D / g_PS2DTex / g_PS2DSolid are referenced by Tools/msvalidate.ps1;
// keep the literals in this exact form.
static const char* g_VS2D = R"(
cbuffer Constants:register(b0){float4x4 g_Proj;};
struct VSIn{float2 Pos:ATTRIB0;float2 UV:ATTRIB1;float4 Col:ATTRIB2;};
struct VSOut{float4 Pos:SV_POSITION;float2 UV:TEXCOORD0;float4 Col:TEXCOORD1;};
VSOut main(VSIn i){VSOut o;o.Pos=mul(g_Proj,float4(i.Pos,0,1));o.UV=i.UV;o.Col=i.Col;return o;}
)";

static const char* g_PS2DTex = R"(
Texture2D g_Tex:register(t0);SamplerState g_Tex_sampler:register(s0);
struct PSIn{float4 Pos:SV_POSITION;float2 UV:TEXCOORD0;float4 Col:TEXCOORD1;};
float4 main(PSIn i):SV_TARGET{return g_Tex.Sample(g_Tex_sampler,i.UV)*i.Col;}
)";

static const char* g_PS2DSolid = R"(
struct PSIn{float4 Pos:SV_POSITION;float2 UV:TEXCOORD0;float4 Col:TEXCOORD1;};
float4 main(PSIn i):SV_TARGET{return i.Col;}
)";

namespace {

// ----------------------------------------------------------------------------
// Small value helpers (pure logic, no GPU state)
// ----------------------------------------------------------------------------

/// Integer pixel rectangle in target space. Canonical empty rect is all zeroes.
struct ClipRect2D {
	Int32 left = 0;
	Int32 top = 0;
	Int32 right = 0;
	Int32 bottom = 0;

	bool empty() const { return right <= left || bottom <= top; }
	bool operator==(const ClipRect2D& other) const {
		return left == other.left && top == other.top && right == other.right && bottom == other.bottom;
	}
};

/// Intersect two clips; collapses to the canonical empty rect when they do not overlap.
ClipRect2D intersectClip(const ClipRect2D& a, const ClipRect2D& b) {
	if (a.empty() || b.empty()) return ClipRect2D{};
	ClipRect2D out;
	out.left = std::max(a.left, b.left);
	out.top = std::max(a.top, b.top);
	out.right = std::min(a.right, b.right);
	out.bottom = std::min(a.bottom, b.bottom);
	if (out.empty()) return ClipRect2D{};
	return out;
}

/**
 * Convert a float clip rectangle (target pixels, top-left origin) to the integer scissor:
 * floor on the minimum edge and ceil on the maximum edge, clamped to the target. A rect with
 * non-positive or non-finite extents, or one that falls entirely outside the target, is empty.
 */
ClipRect2D clipRectToPixels(Vec2 pos, Vec2 size, UInt32 targetW, UInt32 targetH) {
	if (!(size.x > 0.0f) || !(size.y > 0.0f)) return ClipRect2D{};
	if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(size.x) || !std::isfinite(size.y)) {
		return ClipRect2D{};
	}
	const F32 maxX = static_cast<F32>(targetW);
	const F32 maxY = static_cast<F32>(targetH);
	const F32 l = std::clamp(std::floor(pos.x), 0.0f, maxX);
	const F32 t = std::clamp(std::floor(pos.y), 0.0f, maxY);
	const F32 r = std::clamp(std::ceil(pos.x + size.x), 0.0f, maxX);
	const F32 b = std::clamp(std::ceil(pos.y + size.y), 0.0f, maxY);
	ClipRect2D out;
	out.left = static_cast<Int32>(l);
	out.top = static_cast<Int32>(t);
	out.right = static_cast<Int32>(r);
	out.bottom = static_cast<Int32>(b);
	if (out.empty()) return ClipRect2D{};
	return out;
}

/// Exact matrix comparison: a state that is bit-identical does not flush the batch.
bool matrixEqual(const Mat4& a, const Mat4& b) {
	for (int col = 0; col < 4; ++col) {
		for (int row = 0; row < 4; ++row) {
			if (a[col][row] != b[col][row]) return false;
		}
	}
	return true;
}

bool isIdentityMatrix(const Mat4& m) {
	for (int col = 0; col < 4; ++col) {
		for (int row = 0; row < 4; ++row) {
			const F32 expected = (col == row) ? 1.0f : 0.0f;
			if (m[col][row] != expected) return false;
		}
	}
	return true;
}

/// Translate an engine colour format id (Render2DColorFormat) to the Diligent target format.
D::TEXTURE_FORMAT textureFormatFromColorFormat(UInt32 colorFormat) {
	switch (colorFormat) {
		case static_cast<UInt32>(Render2DColorFormat::RGBA8_UNORM_SRGB): return D::TEX_FORMAT_RGBA8_UNORM_SRGB;
		case static_cast<UInt32>(Render2DColorFormat::RGBA16_FLOAT): return D::TEX_FORMAT_RGBA16_FLOAT;
		default: return D::TEX_FORMAT_UNKNOWN;
	}
}

/// Map a Diligent target format back to the engine colour format id, or -1 when unsupported.
Int32 colorFormatFromTextureFormat(D::TEXTURE_FORMAT format) {
	if (format == D::TEX_FORMAT_RGBA8_UNORM_SRGB) return static_cast<Int32>(Render2DColorFormat::RGBA8_UNORM_SRGB);
	if (format == D::TEX_FORMAT_RGBA16_FLOAT) return static_cast<Int32>(Render2DColorFormat::RGBA16_FLOAT);
	return -1;
}

} // namespace

struct Render2DSubsystem::Impl {
	/// Batch capacity. A single drawGeometry() call that needs more is split across flushes.
	static constexpr UInt32 MaxVertices = 65536;
	static constexpr UInt32 MaxIndices = 98304;

	/// One cached pipeline state, keyed by (colorFormat, blend, textured/solid, sampleCount).
	struct PsoEntry {
		UInt32 colorFormat = 0;
		UInt32 sampleCount = 1;
		Render2DBlend blend = Render2DBlend::Straight;
		bool textured = false;
		bool failed = false;
		D::RefCntAutoPtr<D::IPipelineState> pso;
		D::RefCntAutoPtr<D::IShaderResourceBinding> solidSrb; ///< Solid PSOs have no mutable variables: one SRB reused forever.
	};

	/**
	 * Per-pass shader resource binding cache: one binding per (PSO, texture).
	 *
	 * A mutable texture variable can only be set once per SRB (overwriting it while the GPU may
	 * still read the binding is unsafe in D3D12/Vulkan), so every distinct texture gets its own
	 * SRB. Bindings are cached for the whole pass and released in endPass(), which also drops the
	 * SRB's reference to any texture the UI released during the pass.
	 */
	struct SrbEntry {
		PsoEntry* pso = nullptr;
		void* texture = nullptr;
		D::RefCntAutoPtr<D::IShaderResourceBinding> srb;
		D::IShaderResourceVariable* texVar = nullptr;
	};

	// GPU resources owned by the subsystem.
	D::RefCntAutoPtr<D::IRenderDevice> device;
	D::RefCntAutoPtr<D::IDeviceContext> ctx;
	D::RefCntAutoPtr<D::IShader> vs;
	D::RefCntAutoPtr<D::IShader> psTex;
	D::RefCntAutoPtr<D::IShader> psSolid;
	D::RefCntAutoPtr<D::IBuffer> cb;
	D::RefCntAutoPtr<D::IBuffer> vb;
	D::RefCntAutoPtr<D::IBuffer> ib;
	bool ok = false;

	Vector<Uptr<PsoEntry>> psoCache;
	Vector<Uptr<SrbEntry>> srbCache;

	// Pass state.
	bool inPass = false;
	D::RefCntAutoPtr<D::ITextureView> passRtv;
	UInt32 targetW = 0;
	UInt32 targetH = 0;
	UInt32 targetColorFormat = 0;
	UInt32 targetSampleCount = 1;
	bool projectionDirty = false;

	// State stacks. Entry 0 is always the full-target clip / identity transform.
	Vector<ClipRect2D> clipStack;
	Vector<Mat4> transformStack;
	Render2DBlend blendMode = Render2DBlend::Straight;

	// Pending batch: batchVerts.empty() means there is nothing queued.
	Vector<Vertex2D> batchVerts;
	Vector<UInt32> batchIndices;
	void* batchTexture = nullptr;
	Render2DBlend batchBlend = Render2DBlend::Straight;
	ClipRect2D batchClip{};
	Mat4 batchTransform = Mat4(1.0f);

	// One-shot diagnostics.
	bool warnedNoRtv = false;
	bool warnedNotReady = false;
	bool warnedNoPass = false;
	bool warnedClipUnderflow = false;
	bool warnedTransformUnderflow = false;
	bool warnedFormatMismatch = false;
	bool warnedSampleMismatch = false;
	bool warnedBadIndices = false;
	Int64 warnedBadColorFormat = -1;
	Int64 warnedUnsupportedRtvFormat = -1;

	// ------------------------------------------------------------------
	// Resource creation / lifetime
	// ------------------------------------------------------------------

	D::RefCntAutoPtr<D::IShader> makeShader(const char* source, D::SHADER_TYPE type, const char* name) {
		D::ShaderCreateInfo ci;
		ci.Desc.ShaderType = type;
		ci.Desc.Name = name;
		ci.Desc.UseCombinedTextureSamplers = true;
		ci.EntryPoint = "main";
		ci.SourceLanguage = D::SHADER_SOURCE_LANGUAGE_HLSL;
		ci.Source = source;
		ci.SourceLength = static_cast<D::Uint32>(std::strlen(source));
		D::RefCntAutoPtr<D::IShader> shader;
		if (device) device->CreateShader(ci, &shader);
		if (!shader) EError("Render2D: failed to create shader '{}'", name);
		return shader;
	}

	/// Drop every GPU object and all pass/batch state. Keeps device/context pointers.
	void releaseResources() {
		// Drop pending geometry and per-pass bindings before the PSOs/buffers go away.
		batchVerts.clear();
		batchIndices.clear();
		batchTexture = nullptr;
		batchBlend = Render2DBlend::Straight;
		batchClip = ClipRect2D{};
		batchTransform = Mat4(1.0f);
		clipStack.clear();
		transformStack.clear();
		blendMode = Render2DBlend::Straight;
		srbCache.clear();
		psoCache.clear();
		passRtv.Release();
		targetW = targetH = 0;
		targetColorFormat = 0;
		targetSampleCount = 1;
		projectionDirty = false;
		inPass = false;
		vs.Release();
		psTex.Release();
		psSolid.Release();
		cb.Release();
		vb.Release();
		ib.Release();
		ok = false;
	}

	Result<void, CoreError> initialize() {
		if (!device || !ctx) {
			EError("Render2D: setDevice() and setContext() must be called before initialize()");
			return CoreError::OperationFailed;
		}

		// Allow initialisation to be repeated after shutdown: drop any previous resources first.
		releaseResources();

		vs = makeShader(g_VS2D, D::SHADER_TYPE_VERTEX, "R2D_VS2D");
		psTex = makeShader(g_PS2DTex, D::SHADER_TYPE_PIXEL, "R2D_PS2DTex");
		psSolid = makeShader(g_PS2DSolid, D::SHADER_TYPE_PIXEL, "R2D_PS2DSolid");
		if (!vs || !psTex || !psSolid) {
			EError("Render2D: shader creation failed");
			releaseResources();
			return CoreError::OperationFailed;
		}

		{
			D::BufferDesc bd;
			bd.Name = "R2DCB";
			bd.Size = sizeof(Mat4);
			bd.BindFlags = D::BIND_UNIFORM_BUFFER;
			bd.Usage = D::USAGE_DYNAMIC;
			bd.CPUAccessFlags = D::CPU_ACCESS_WRITE;
			device->CreateBuffer(bd, nullptr, &cb);
		}
		{
			D::BufferDesc bd;
			bd.Name = "R2DVB";
			bd.Size = sizeof(Vertex2D) * MaxVertices;
			bd.BindFlags = D::BIND_VERTEX_BUFFER;
			bd.Usage = D::USAGE_DYNAMIC;
			bd.CPUAccessFlags = D::CPU_ACCESS_WRITE;
			device->CreateBuffer(bd, nullptr, &vb);
		}
		{
			D::BufferDesc bd;
			bd.Name = "R2DIB";
			bd.Size = sizeof(UInt32) * MaxIndices;
			bd.BindFlags = D::BIND_INDEX_BUFFER;
			bd.Usage = D::USAGE_DYNAMIC;
			bd.CPUAccessFlags = D::CPU_ACCESS_WRITE;
			device->CreateBuffer(bd, nullptr, &ib);
		}
		if (!cb || !vb || !ib) {
			EError("Render2D: failed to create the dynamic vertex/index/constant buffers");
			releaseResources();
			return CoreError::OperationFailed;
		}

		// Fresh diagnostics for the new lifetime.
		warnedNoRtv = warnedNotReady = warnedNoPass = false;
		warnedClipUnderflow = warnedTransformUnderflow = false;
		warnedFormatMismatch = warnedSampleMismatch = warnedBadIndices = false;
		warnedBadColorFormat = -1;
		warnedUnsupportedRtvFormat = -1;
		ok = true;
		EInfo("Render2D ready (pipeline states are created on demand)");
		return {};
	}

	void shutdown() {
		releaseResources();
		// The device and context are references to objects owned by the renderer; drop them so
		// shutdown() really releases everything Render2D holds.
		device.Release();
		ctx.Release();
	}

	// ------------------------------------------------------------------
	// Pipeline state / SRB cache
	// ------------------------------------------------------------------

	PsoEntry* findPso(UInt32 colorFormat, UInt32 sampleCount, Render2DBlend blend, bool textured) {
		for (auto& entry : psoCache) {
			if (entry->colorFormat == colorFormat && entry->sampleCount == sampleCount &&
				entry->blend == blend && entry->textured == textured) {
				return entry.get();
			}
		}
		return nullptr;
	}

	/**
	 * Create (or fetch) the PSO for one state combination. Failures are cached too so a bad
	 * combination logs once instead of every frame.
	 */
	PsoEntry* getOrCreatePso(UInt32 colorFormat, UInt32 sampleCount, Render2DBlend blend, bool textured) {
		if (PsoEntry* existing = findPso(colorFormat, sampleCount, blend, textured)) {
			return existing->failed ? nullptr : existing;
		}

		auto entry = std::make_unique<PsoEntry>();
		entry->colorFormat = colorFormat;
		entry->sampleCount = sampleCount;
		entry->blend = blend;
		entry->textured = textured;

		const D::TEXTURE_FORMAT rtvFormat = textureFormatFromColorFormat(colorFormat);
		if (rtvFormat == D::TEX_FORMAT_UNKNOWN) {
			EError("Render2D: cannot create a pipeline state for unsupported colorFormat {} (supported: 0 = RGBA8_UNORM_SRGB, 1 = RGBA16_FLOAT)", colorFormat);
			entry->failed = true;
			psoCache.push_back(std::move(entry));
			return nullptr;
		}
		if (!device || !vs || !psTex || !psSolid) {
			EError("Render2D: pipeline state requested before initialize()");
			entry->failed = true;
			psoCache.push_back(std::move(entry));
			return nullptr;
		}

		char name[64];
		std::snprintf(name, sizeof(name), "R2D_%s_%s_%s_%ux",
			textured ? "Tex" : "Solid",
			blend == Render2DBlend::Premultiplied ? "PM" : "SA",
			colorFormat == static_cast<UInt32>(Render2DColorFormat::RGBA16_FLOAT) ? "HDR" : "SRGB",
			static_cast<unsigned>(sampleCount));

		D::GraphicsPipelineStateCreateInfo ci;
		ci.PSODesc.Name = name;
		ci.PSODesc.PipelineType = D::PIPELINE_TYPE_GRAPHICS;
		ci.pVS = vs;
		ci.pPS = textured ? psTex : psSolid;
		ci.GraphicsPipeline.NumRenderTargets = 1;
		ci.GraphicsPipeline.RTVFormats[0] = rtvFormat;
		ci.GraphicsPipeline.DSVFormat = D::TEX_FORMAT_UNKNOWN;
		ci.GraphicsPipeline.SmplDesc.Count = static_cast<D::Uint8>(std::min<UInt32>(sampleCount, 255u));
		ci.GraphicsPipeline.PrimitiveTopology = D::PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		ci.GraphicsPipeline.RasterizerDesc.CullMode = D::CULL_MODE_NONE;
		ci.GraphicsPipeline.RasterizerDesc.ScissorEnable = true;
		ci.GraphicsPipeline.DepthStencilDesc.DepthEnable = false;
		ci.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = false;

		// Alpha blending. RGB: ONE / INV_SRC_ALPHA for premultiplied geometry, SRC_ALPHA /
		// INV_SRC_ALPHA for straight geometry. Alpha: the "over" operator (ONE / INV_SRC_ALPHA) in
		// both modes, so UI over an opaque target keeps alpha at 1 and premultiplied geometry over
		// a transparent target yields coverage (matches the reference premultiplied blend).
		auto& rt0 = ci.GraphicsPipeline.BlendDesc.RenderTargets[0];
		rt0.BlendEnable = true;
		rt0.SrcBlend = blend == Render2DBlend::Premultiplied ? D::BLEND_FACTOR_ONE : D::BLEND_FACTOR_SRC_ALPHA;
		rt0.DestBlend = D::BLEND_FACTOR_INV_SRC_ALPHA;
		rt0.SrcBlendAlpha = D::BLEND_FACTOR_ONE;
		rt0.DestBlendAlpha = D::BLEND_FACTOR_INV_SRC_ALPHA;

		static const D::LayoutElement layout[] = {
			{0, 0, 2, D::VT_FLOAT32, false, 0, sizeof(Vertex2D), D::INPUT_ELEMENT_FREQUENCY_PER_VERTEX},
			{1, 0, 2, D::VT_FLOAT32, false, 8, sizeof(Vertex2D), D::INPUT_ELEMENT_FREQUENCY_PER_VERTEX},
			{2, 0, 4, D::VT_FLOAT32, false, 16, sizeof(Vertex2D), D::INPUT_ELEMENT_FREQUENCY_PER_VERTEX},
		};
		ci.GraphicsPipeline.InputLayout.NumElements = EE_ARRAY_SIZE(layout);
		ci.GraphicsPipeline.InputLayout.LayoutElements = layout;

		ci.PSODesc.ResourceLayout.DefaultVariableType = D::SHADER_RESOURCE_VARIABLE_TYPE_STATIC;

		// The sampler is immutable and the same for every texture: bilinear, clamp-to-edge
		// (font atlases / images are sampled inside [0,1]; no mipmaps).
		static const D::SamplerDesc linearClamp = [] {
			D::SamplerDesc desc;
			desc.MinFilter = D::FILTER_TYPE_LINEAR;
			desc.MagFilter = D::FILTER_TYPE_LINEAR;
			desc.AddressU = D::TEXTURE_ADDRESS_CLAMP;
			desc.AddressV = D::TEXTURE_ADDRESS_CLAMP;
			desc.AddressW = D::TEXTURE_ADDRESS_CLAMP;
			return desc;
		}();
		if (textured) {
			static const D::ShaderResourceVariableDesc variables[] = {
				{D::SHADER_TYPE_PIXEL, "g_Tex", D::SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE},
			};
			static const D::ImmutableSamplerDesc samplers[] = {
				{D::SHADER_TYPE_PIXEL, "g_Tex", linearClamp},
			};
			ci.PSODesc.ResourceLayout.Variables = variables;
			ci.PSODesc.ResourceLayout.NumVariables = EE_ARRAY_SIZE(variables);
			ci.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
			ci.PSODesc.ResourceLayout.NumImmutableSamplers = EE_ARRAY_SIZE(samplers);
		}

		device->CreateGraphicsPipelineState(ci, &entry->pso);
		if (!entry->pso) {
			EError("Render2D: failed to create PSO '{}'", name);
			entry->failed = true;
			psoCache.push_back(std::move(entry));
			return nullptr;
		}

		// Bind the projection constant buffer to the static VS variable; every SRB created from
		// this PSO inherits it. The buffer is mapped with DISCARD once per pass.
		if (D::IShaderResourceVariable* constants = entry->pso->GetStaticVariableByName(D::SHADER_TYPE_VERTEX, "Constants")) {
			constants->Set(cb);
		}

		if (!textured) {
			// Solid PSOs have no mutable variables: one SRB is created once and reused.
			entry->pso->CreateShaderResourceBinding(&entry->solidSrb, true);
			if (!entry->solidSrb) {
				EError("Render2D: failed to create the SRB for PSO '{}'", name);
				entry->failed = true;
				psoCache.push_back(std::move(entry));
				return nullptr;
			}
		}

		psoCache.push_back(std::move(entry));
		return psoCache.back().get();
	}

	/// Fetch (or create) the per-pass SRB for a textured PSO and texture. The texture variable is
	/// set exactly once, on a fresh binding, so it is never overwritten while it may be in use.
	SrbEntry* getOrCreateSrb(PsoEntry* entry, void* texture) {
		for (auto& cached : srbCache) {
			if (cached->pso == entry && cached->texture == texture) return cached.get();
		}
		auto binding = std::make_unique<SrbEntry>();
		binding->pso = entry;
		binding->texture = texture;
		entry->pso->CreateShaderResourceBinding(&binding->srb, true);
		if (!binding->srb) {
			EError("Render2D: failed to create a shader resource binding");
			return nullptr;
		}
		if (entry->textured) {
			binding->texVar = binding->srb->GetVariableByName(D::SHADER_TYPE_PIXEL, "g_Tex");
			if (!binding->texVar) {
				EError("Render2D: the textured 2D pipeline state has no 'g_Tex' variable");
				return nullptr;
			}
			binding->texVar->Set(static_cast<D::ITextureView*>(texture));
		}
		srbCache.push_back(std::move(binding));
		return srbCache.back().get();
	}

	// ------------------------------------------------------------------
	// Pass lifecycle
	// ------------------------------------------------------------------

	/// Reset every piece of pass state and release the per-pass bindings.
	void resetPassState() {
		batchVerts.clear();
		batchIndices.clear();
		batchTexture = nullptr;
		batchBlend = Render2DBlend::Straight;
		batchClip = ClipRect2D{};
		batchTransform = Mat4(1.0f);
		clipStack.clear();
		transformStack.clear();
		blendMode = Render2DBlend::Straight;
		srbCache.clear();
		passRtv.Release();
		targetW = targetH = 0;
		targetColorFormat = 0;
		targetSampleCount = 1;
		projectionDirty = false;
		inPass = false;
	}

	void beginPass(const Render2DTargetDesc& target) {
		if (inPass) {
			// Switching targets implicitly ends the previous pass; make sure its geometry lands
			// on the old target first.
			flush();
			resetPassState();
		}

		if (!ok || !device || !ctx) {
			if (!warnedNotReady) {
				EWarn("Render2D: beginPass() ignored - the renderer is not initialized (setDevice/setContext/initialize)");
				warnedNotReady = true;
			}
			return;
		}
		if (!target.rtv) {
			if (!warnedNoRtv) {
				EWarn("Render2D: beginPass() ignored - the target has no RTV");
				warnedNoRtv = true;
			}
			return;
		}

		auto* rtv = static_cast<D::ITextureView*>(target.rtv);

		// Query the view for its real size/format/sample count. The RTV is the ground truth for
		// what the PSO has to match; width/height fall back to the texture when left at 0.
		UInt32 width = target.width;
		UInt32 height = target.height;
		D::TEXTURE_FORMAT actualFormat = D::TEX_FORMAT_UNKNOWN;
		UInt32 actualSamples = 0;
		if (D::ITexture* texture = rtv->GetTexture()) {
			const D::TextureDesc& desc = texture->GetDesc();
			actualFormat = desc.Format;
			actualSamples = desc.SampleCount > 0 ? static_cast<UInt32>(desc.SampleCount) : 1u;
			if (width == 0) width = static_cast<UInt32>(desc.Width);
			if (height == 0) height = static_cast<UInt32>(desc.Height);
		}

		if (textureFormatFromColorFormat(target.colorFormat) == D::TEX_FORMAT_UNKNOWN) {
			if (warnedBadColorFormat != static_cast<Int64>(target.colorFormat)) {
				EError("Render2D: beginPass() ignored - unsupported colorFormat {} (supported: 0 = RGBA8_UNORM_SRGB, 1 = RGBA16_FLOAT)", target.colorFormat);
				warnedBadColorFormat = static_cast<Int64>(target.colorFormat);
			}
			return;
		}
		if (width == 0 || height == 0) {
			EError("Render2D: beginPass() ignored - zero-sized target ({}x{})", width, height);
			return;
		}

		// Resolve the effective colour format. Only the two documented target formats exist; if
		// the RTV actually has one of them, it wins over a mismatched descriptor.
		UInt32 colorFormat = target.colorFormat;
		if (actualFormat != D::TEX_FORMAT_UNKNOWN && actualFormat != textureFormatFromColorFormat(target.colorFormat)) {
			const Int32 mapped = colorFormatFromTextureFormat(actualFormat);
			if (mapped < 0) {
				if (warnedUnsupportedRtvFormat != static_cast<Int64>(actualFormat)) {
					EError("Render2D: beginPass() ignored - the bound RTV format ({}) is not supported by the 2D renderer (supported: RGBA8_UNORM_SRGB, RGBA16_FLOAT)",
						static_cast<Int64>(actualFormat));
					warnedUnsupportedRtvFormat = static_cast<Int64>(actualFormat);
				}
				return;
			}
			if (!warnedFormatMismatch) {
				EWarn("Render2D: beginPass() colorFormat {} does not match the bound RTV format; using the RTV's format", target.colorFormat);
				warnedFormatMismatch = true;
			}
			colorFormat = static_cast<UInt32>(mapped);
		}

		// The PSO's sample count must match the target. Prefer the count the RTV reports.
		UInt32 sampleCount = target.sampleCount == 0 ? 1u : target.sampleCount;
		if (actualSamples != 0 && actualSamples != sampleCount) {
			if (!warnedSampleMismatch) {
				EWarn("Render2D: beginPass() sampleCount {} does not match the bound RTV's {}; using the RTV's count", target.sampleCount, actualSamples);
				warnedSampleMismatch = true;
			}
			sampleCount = actualSamples;
		}

		// Bind the target. No depth buffer: the 2D pipeline never tests or writes depth.
		D::ITextureView* renderTargets[] = { rtv };
		ctx->SetRenderTargets(1, renderTargets, nullptr, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

		// SetRenderTargets() already sizes the viewport from the RTV; set it explicitly so the
		// coordinate space is the one described by the target (width/height), never a stale one.
		D::Viewport viewport(static_cast<D::Float32>(width), static_cast<D::Float32>(height));
		ctx->SetViewports(1, &viewport, width, height);

		passRtv = rtv;
		targetW = width;
		targetH = height;
		targetColorFormat = colorFormat;
		targetSampleCount = sampleCount;
		projectionDirty = true;
		inPass = true;

		// Reset the state: full-target clip, identity transform, straight alpha.
		clipStack.clear();
		transformStack.clear();
		clipStack.push_back(ClipRect2D{ 0, 0, static_cast<Int32>(width), static_cast<Int32>(height) });
		transformStack.push_back(Mat4(1.0f));
		blendMode = Render2DBlend::Straight;
		batchTexture = nullptr;
		batchBlend = Render2DBlend::Straight;
		batchClip = clipStack.back();
		batchTransform = Mat4(1.0f);
	}

	void endPass() {
		if (!inPass) return;
		flush();
		resetPassState();
	}

	// ------------------------------------------------------------------
	// State
	// ------------------------------------------------------------------

	void setBlendMode(Render2DBlend blend) {
		if (blend == blendMode) return;
		if (!batchVerts.empty() && batchBlend != blend) flush();
		blendMode = blend;
	}

	void pushClip(Vec2 pos, Vec2 size) {
		if (!inPass) return;
		const ClipRect2D next = intersectClip(clipStack.back(), clipRectToPixels(pos, size, targetW, targetH));
		if (!batchVerts.empty() && !(batchClip == next)) flush();
		clipStack.push_back(next);
	}

	void popClip() {
		if (!inPass) return;
		if (clipStack.size() <= 1) {
			if (!warnedClipUnderflow) {
				EWarn("Render2D: popClip() ignored - there is no matching pushClip()");
				warnedClipUnderflow = true;
			}
			return;
		}
		const ClipRect2D next = clipStack[clipStack.size() - 2];
		if (!batchVerts.empty() && !(batchClip == next)) flush();
		clipStack.pop_back();
	}

	void pushTransform(const Mat4& transform) {
		if (!inPass) return;
		const Mat4 next = transformStack.back() * transform;
		if (!batchVerts.empty() && !matrixEqual(batchTransform, next)) flush();
		transformStack.push_back(next);
	}

	void popTransform() {
		if (!inPass) return;
		if (transformStack.size() <= 1) {
			if (!warnedTransformUnderflow) {
				EWarn("Render2D: popTransform() ignored - there is no matching pushTransform()");
				warnedTransformUnderflow = true;
			}
			return;
		}
		const Mat4& next = transformStack[transformStack.size() - 2];
		if (!batchVerts.empty() && !matrixEqual(batchTransform, next)) flush();
		transformStack.pop_back();
	}

	// ------------------------------------------------------------------
	// Batch submission
	// ------------------------------------------------------------------

	Vertex2D transformVertex(const Vertex2D& in, const Mat4& m) const {
		const Vec4 p = m * Vec4(in.pos.x, in.pos.y, 0.0f, 1.0f);
		Vertex2D out = in;
		if (p.w != 1.0f && p.w != 0.0f) {
			out.pos = Vec2(p.x / p.w, p.y / p.w);
		} else {
			out.pos = Vec2(p.x, p.y);
		}
		return out;
	}

	/// Submit the pending batch as one indexed draw call. Reuses the cached PSO and SRB.
	void flush() {
		if (batchVerts.empty()) return;

		// A batch can only be drawn inside a valid pass; never let it leak into a later one.
		if (!inPass || !ok || !ctx || !device || !passRtv) {
			batchVerts.clear();
			batchIndices.clear();
			return;
		}

		PsoEntry* entry = getOrCreatePso(targetColorFormat, targetSampleCount, batchBlend, batchTexture != nullptr);
		if (!entry) {
			batchVerts.clear();
			batchIndices.clear();
			return;
		}

		D::IShaderResourceBinding* srb = nullptr;
		if (batchTexture != nullptr) {
			SrbEntry* binding = getOrCreateSrb(entry, batchTexture);
			if (!binding) {
				batchVerts.clear();
				batchIndices.clear();
				return;
			}
			srb = binding->srb;
		} else {
			srb = entry->solidSrb;
		}

		// Projection: uploaded once per pass (the ortho matrix only depends on the target size).
		if (projectionDirty) {
			void* mapped = nullptr;
			ctx->MapBuffer(cb, D::MAP_WRITE, D::MAP_FLAG_DISCARD, mapped);
			if (!mapped) {
				EError("Render2D: failed to map the projection constant buffer");
				batchVerts.clear();
				batchIndices.clear();
				return;
			}
			const Mat4 projection = glm::ortho(0.0f, static_cast<F32>(targetW), static_cast<F32>(targetH), 0.0f);
			std::memcpy(mapped, &projection, sizeof(Mat4));
			ctx->UnmapBuffer(cb, D::MAP_WRITE);
			projectionDirty = false;
		}

		// One map per buffer per batch; the data is consumed at the draw call below.
		{
			void* mapped = nullptr;
			ctx->MapBuffer(vb, D::MAP_WRITE, D::MAP_FLAG_DISCARD, mapped);
			if (!mapped) {
				EError("Render2D: failed to map the vertex buffer");
				batchVerts.clear();
				batchIndices.clear();
				return;
			}
			std::memcpy(mapped, batchVerts.data(), batchVerts.size() * sizeof(Vertex2D));
			ctx->UnmapBuffer(vb, D::MAP_WRITE);
		}
		{
			void* mapped = nullptr;
			ctx->MapBuffer(ib, D::MAP_WRITE, D::MAP_FLAG_DISCARD, mapped);
			if (!mapped) {
				EError("Render2D: failed to map the index buffer");
				batchVerts.clear();
				batchIndices.clear();
				return;
			}
			std::memcpy(mapped, batchIndices.data(), batchIndices.size() * sizeof(UInt32));
			ctx->UnmapBuffer(ib, D::MAP_WRITE);
		}

		D::Uint64 vertexOffset = 0;
		D::IBuffer* vertexBuffers[] = { vb.RawPtr() };
		ctx->SetVertexBuffers(0, 1, vertexBuffers, &vertexOffset,
			D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION, D::SET_VERTEX_BUFFERS_FLAG_RESET);
		ctx->SetIndexBuffer(ib, 0, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
		ctx->SetPipelineState(entry->pso);

		const D::Rect scissor{ batchClip.left, batchClip.top, batchClip.right, batchClip.bottom };
		ctx->SetScissorRects(1, &scissor, targetW, targetH);

		if (srb) ctx->CommitShaderResources(srb, D::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

		D::DrawIndexedAttribs draw;
		draw.IndexType = D::VT_UINT32;
		draw.NumIndices = static_cast<D::Uint32>(batchIndices.size());
		draw.Flags = D::DRAW_FLAG_VERIFY_ALL;
		ctx->DrawIndexed(draw);

		batchVerts.clear();
		batchIndices.clear();
	}

	/**
	 * Bind the batch key for new geometry. Flushes first when a pending batch has a different
	 * GPU-visible state (texture, blend, effective clip, effective transform).
	 */
	void beginBatch(void* textureSRV, Render2DBlend blend, const ClipRect2D& clip, const Mat4& transform) {
		if (!batchVerts.empty()) {
			if (batchTexture != textureSRV || batchBlend != blend || !(batchClip == clip) || !matrixEqual(batchTransform, transform)) {
				flush();
			}
		}
		batchTexture = textureSRV;
		batchBlend = blend;
		batchClip = clip;
		batchTransform = transform;
	}

	// ------------------------------------------------------------------
	// Geometry
	// ------------------------------------------------------------------

	void drawGeometry(const Vertex2D* verts, UInt32 vertexCount, const UInt32* indices, UInt32 indexCount, void* textureSRV) {
		if (!inPass) {
			if (!warnedNoPass) {
				EWarn("Render2D: draw call ignored - no active pass (call beginPass() first)");
				warnedNoPass = true;
			}
			return;
		}
		if (!verts || vertexCount == 0) return;
		if (!indices) indexCount = vertexCount;
		if (indexCount == 0) return;

		// An empty clip means nothing can be visible: skip the geometry entirely.
		const ClipRect2D clip = clipStack.back();
		if (clip.empty()) return;

		const Render2DBlend blend = blendMode;
		const Mat4& transform = transformStack.back();
		const bool identity = isIdentityMatrix(transform);

		// Reject out-of-range indices before they can reach the GPU.
		if (indices) {
			for (UInt32 i = 0; i < indexCount; ++i) {
				if (indices[i] >= vertexCount) {
					if (!warnedBadIndices) {
						EWarn("Render2D: drawGeometry() ignored - index {} is out of range ({} vertices)", indices[i], vertexCount);
						warnedBadIndices = true;
					}
					return;
				}
			}
		}

		beginBatch(textureSRV, blend, clip, transform);

		// Fast path: the whole call fits into one empty batch, so its indices only need the
		// current batch vertex count added.
		if (vertexCount <= MaxVertices && indexCount <= MaxIndices) {
			if (batchVerts.size() + vertexCount > MaxVertices || batchIndices.size() + indexCount > MaxIndices) {
				flush();
				beginBatch(textureSRV, blend, clip, transform);
			}
			const UInt32 base = static_cast<UInt32>(batchVerts.size());
			batchVerts.reserve(batchVerts.size() + vertexCount);
			if (identity) {
				batchVerts.insert(batchVerts.end(), verts, verts + vertexCount);
			} else {
				for (UInt32 i = 0; i < vertexCount; ++i) batchVerts.push_back(transformVertex(verts[i], transform));
			}
			batchIndices.reserve(batchIndices.size() + indexCount);
			if (indices) {
				for (UInt32 i = 0; i < indexCount; ++i) batchIndices.push_back(base + indices[i]);
			} else {
				for (UInt32 i = 0; i < indexCount; ++i) batchIndices.push_back(base + i);
			}
			return;
		}

		// Oversized call: split it across flushes. Only the vertices referenced by the current
		// chunk are copied into the batch and remapped to local indices, so an arbitrary
		// vertex/index stream larger than one batch still renders correctly.
		flush();
		beginBatch(textureSRV, blend, clip, transform);
		Vector<Int32> remap(vertexCount, -1);
		Vector<UInt32> touched;
		touched.reserve(std::min<UInt32>(vertexCount, MaxVertices));
		UInt32 i = 0;
		while (i < indexCount) {
			// Keep at least one triangle's worth of index room, and never overflow the vertices.
			if (batchVerts.size() >= MaxVertices || batchIndices.size() + 3 > MaxIndices) {
				flush();
				for (UInt32 src : touched) remap[src] = -1;
				touched.clear();
				continue;
			}
			const UInt32 src = indices ? indices[i] : i;
			Int32 local = remap[src];
			if (local < 0) {
				local = static_cast<Int32>(batchVerts.size());
				remap[src] = local;
				touched.push_back(src);
				batchVerts.push_back(identity ? verts[src] : transformVertex(verts[src], transform));
			}
			batchIndices.push_back(static_cast<UInt32>(local));
			++i;
		}
	}

	void drawSprite(const SpriteDesc& desc) {
		// Rotation is around the quad centre, in target pixels; the transform stack is applied on
		// top of these positions by drawGeometry() (as it is for every other primitive).
		const F32 x0 = desc.position.x;
		const F32 y0 = desc.position.y;
		const F32 x1 = x0 + desc.size.x;
		const F32 y1 = y0 + desc.size.y;
		Vec2 corners[4] = { Vec2(x0, y0), Vec2(x1, y0), Vec2(x1, y1), Vec2(x0, y1) };
		if (desc.rotation != 0.0f) {
			const F32 hw = desc.size.x * 0.5f;
			const F32 hh = desc.size.y * 0.5f;
			const F32 cx = x0 + hw;
			const F32 cy = y0 + hh;
			const F32 c = std::cos(desc.rotation);
			const F32 s = std::sin(desc.rotation);
			for (Vec2& corner : corners) {
				const F32 rx = corner.x - cx;
				const F32 ry = corner.y - cy;
				corner = Vec2(cx + rx * c - ry * s, cy + rx * s + ry * c);
			}
		}
		const Vec2 uv0 = desc.uvMin;
		const Vec2 uv1 = desc.uvMax;
		const Vertex2D quad[4] = {
			{ corners[0], Vec2(uv0.x, uv0.y), desc.color },
			{ corners[1], Vec2(uv1.x, uv0.y), desc.color },
			{ corners[2], Vec2(uv1.x, uv1.y), desc.color },
			{ corners[3], Vec2(uv0.x, uv1.y), desc.color },
		};
		static const UInt32 quadIndices[6] = { 0, 1, 2, 0, 2, 3 };
		drawGeometry(quad, 4, quadIndices, 6, desc.texture);
	}

	void drawRect(Vec2 pos, Vec2 size, Vec4 color) {
		SpriteDesc desc;
		desc.position = pos;
		desc.size = size;
		desc.color = color;
		desc.texture = nullptr;
		drawSprite(desc);
	}

	void drawFilledCircle(Vec2 center, F32 radius, Vec4 color, UInt32 segments) {
		if (segments < 3 || !(radius > 0.0f)) return;
		Vector<Vertex2D> verts;
		Vector<UInt32> indices;
		verts.reserve(static_cast<Size>(segments) + 2);
		indices.reserve(static_cast<Size>(segments) * 3);
		verts.push_back({ center, Vec2(0.0f), color });
		for (UInt32 i = 0; i <= segments; ++i) {
			const F32 a = static_cast<F32>(i) / static_cast<F32>(segments) * glm::two_pi<F32>();
			verts.push_back({ Vec2(center.x + std::cos(a) * radius, center.y + std::sin(a) * radius), Vec2(0.0f), color });
		}
		for (UInt32 i = 1; i <= segments; ++i) {
			indices.push_back(0);
			indices.push_back(i + 1);
			indices.push_back(i);
		}
		drawGeometry(verts.data(), static_cast<UInt32>(verts.size()), indices.data(), static_cast<UInt32>(indices.size()), nullptr);
	}

	void drawOutlineCircle(Vec2 center, F32 radius, F32 thickness, Vec4 color, UInt32 segments) {
		if (segments < 3 || !(radius > 0.0f) || !(thickness > 0.0f)) return;
		const F32 innerRadius = radius - thickness > 0.0f ? radius - thickness : 0.0f;
		Vector<Vertex2D> verts;
		Vector<UInt32> indices;
		verts.reserve((static_cast<Size>(segments) + 1) * 2);
		indices.reserve(static_cast<Size>(segments) * 6);
		for (UInt32 i = 0; i <= segments; ++i) {
			const F32 a = static_cast<F32>(i) / static_cast<F32>(segments) * glm::two_pi<F32>();
			const F32 sa = std::sin(a);
			const F32 ca = std::cos(a);
			verts.push_back({ Vec2(center.x + ca * radius, center.y + sa * radius), Vec2(0.0f), color });
			verts.push_back({ Vec2(center.x + ca * innerRadius, center.y + sa * innerRadius), Vec2(0.0f), color });
		}
		for (UInt32 i = 0; i < segments; ++i) {
			const UInt32 a = i * 2;
			const UInt32 b = a + 1;
			const UInt32 c = a + 2;
			const UInt32 d = a + 3;
			indices.push_back(a);
			indices.push_back(b);
			indices.push_back(c);
			indices.push_back(b);
			indices.push_back(d);
			indices.push_back(c);
		}
		drawGeometry(verts.data(), static_cast<UInt32>(verts.size()), indices.data(), static_cast<UInt32>(indices.size()), nullptr);
	}
};

// ============================================================================
// Public facade
// ============================================================================

Render2DSubsystem::Render2DSubsystem() : Subsystem("Render2D"), m_impl(std::make_unique<Impl>()) {}
Render2DSubsystem::~Render2DSubsystem() = default;

void Render2DSubsystem::setDevice(void* device) { m_impl->device = static_cast<D::IRenderDevice*>(device); }
void Render2DSubsystem::setContext(void* context) { m_impl->ctx = static_cast<D::IDeviceContext*>(context); }
void* Render2DSubsystem::getDevice() const { return m_impl->device.RawPtr(); }
void* Render2DSubsystem::getContext() const { return m_impl->ctx.RawPtr(); }

void Render2DSubsystem::beginPass(const Render2DTargetDesc& target) { m_impl->beginPass(target); }
void Render2DSubsystem::endPass() { m_impl->endPass(); }
bool Render2DSubsystem::isInPass() const { return m_impl->inPass; }

void Render2DSubsystem::setBlendMode(Render2DBlend blend) { m_impl->setBlendMode(blend); }
Render2DBlend Render2DSubsystem::blendMode() const { return m_impl->blendMode; }

void Render2DSubsystem::pushClip(Vec2 pos, Vec2 size) { m_impl->pushClip(pos, size); }
void Render2DSubsystem::popClip() { m_impl->popClip(); }
void Render2DSubsystem::pushTransform(const Mat4& transform) { m_impl->pushTransform(transform); }
void Render2DSubsystem::popTransform() { m_impl->popTransform(); }

void Render2DSubsystem::drawGeometry(const Vertex2D* verts, UInt32 vertexCount, const UInt32* indices, UInt32 indexCount, void* textureSRV) {
	m_impl->drawGeometry(verts, vertexCount, indices, indexCount, textureSRV);
}
void Render2DSubsystem::drawSprite(const SpriteDesc& desc) { m_impl->drawSprite(desc); }
void Render2DSubsystem::drawSpriteUV(const SpriteDesc& desc) { m_impl->drawSprite(desc); }
void Render2DSubsystem::drawRect(Vec2 pos, Vec2 size, Vec4 color) { m_impl->drawRect(pos, size, color); }
void Render2DSubsystem::drawFilledCircle(Vec2 center, F32 radius, Vec4 color, UInt32 segments) {
	m_impl->drawFilledCircle(center, radius, color, segments);
}
void Render2DSubsystem::drawOutlineCircle(Vec2 center, F32 radius, F32 thickness, Vec4 color, UInt32 segments) {
	m_impl->drawOutlineCircle(center, radius, thickness, color, segments);
}

Result<void, CoreError> Render2DSubsystem::onInitialize() { return m_impl->initialize(); }
void Render2DSubsystem::onShutdown() { m_impl->shutdown(); }

EE_NAMESPACE_RENDERING_END
