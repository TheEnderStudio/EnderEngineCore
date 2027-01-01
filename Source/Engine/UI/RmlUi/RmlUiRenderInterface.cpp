#include "RmlUiRenderInterface.hpp"
#include "RmlUiFileInterface.hpp"

#include <Rendering/Render2DSubsystem.hpp>
#include <Core/Log.hpp>
#include <Utilities/ImageLoader.hpp>

#include <RmlUi/Core/Log.h>

#include <DiligentCore/Graphics/GraphicsEngine/interface/RenderDevice.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/DeviceContext.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Texture.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/GraphicsTypes.h>
#include <DiligentCore/Common/interface/RefCntAutoPtr.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace D = Diligent;

EE_NAMESPACE_UI_BEGIN

namespace {

inline F32 srgbToLinear(F32 c) {
	return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline F32 linearToSrgb(F32 c) {
	c = std::clamp(c, 0.0f, 1.0f);
	return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

/**
 * @brief Convert one RmlUi premultiplied-sRGB vertex colour to premultiplied linear floats.
 *
 * RmlUi premultiplies in byte/sRGB space: byte = round(srgb * alpha). Un-premultiplying
 * in the same space recovers the authored sRGB colour, which is then linearized and
 * re-premultiplied with linear alpha. Textured draws multiply this colour with the
 * (premultiplied linear) sampled texel.
 */
inline Vec4 premulSrgbToLinear(const Rml::ColourbPremultiplied& c) {
	const F32 alpha = static_cast<F32>(c.alpha) / 255.0f;
	if (alpha <= 0.0f) return Vec4(0.0f, 0.0f, 0.0f, 0.0f);
	auto channel = [alpha](Rml::byte premultiplied) -> F32 {
		const F32 srgb = std::min(1.0f, (static_cast<F32>(premultiplied) / 255.0f) / alpha);
		return srgbToLinear(srgb) * alpha;
	};
	return Vec4(channel(c.red), channel(c.green), channel(c.blue), alpha);
}

/// @brief Convert a decoded, straight-alpha sRGB RGBA8 image into premultiplied linear light
///        re-encoded as sRGB bytes, ready for an RGBA8_UNORM_SRGB texture.
inline void premultiplyImageLinear(Vector<Byte>& pixels) {
	for (Size i = 0; i + 3 < pixels.size(); i += 4) {
		const F32 alpha = static_cast<F32>(pixels[i + 3]) / 255.0f;
		if (alpha >= 1.0f) continue; // opaque: sRGB -> linear -> sRGB is the identity
		for (Size ch = 0; ch < 3; ++ch) {
			const F32 linear = srgbToLinear(static_cast<F32>(pixels[i + ch]) / 255.0f) * alpha;
			pixels[i + ch] = static_cast<Byte>(linearToSrgb(linear) * 255.0f + 0.5f);
		}
	}
}

} // namespace

struct RmlUiRenderInterface::Impl {
	struct Geometry {
		Vector<Rendering::Vertex2D> vertices; ///< Positions in RmlUi context units (DIPs), colours premultiplied linear.
		Vector<UInt32> indices;
	};

	struct Texture {
		D::RefCntAutoPtr<D::ITexture> texture;
		D::RefCntAutoPtr<D::ITextureView> srv;
	};

	Rendering::Render2DSubsystem* r2d = nullptr;
	RmlUiFileInterface* files = nullptr;
	D::RefCntAutoPtr<D::IRenderDevice> device;

	Vector<Uptr<Geometry>> geometries; ///< Handle = index + 1.
	Vector<UInt32> freeGeometrySlots;
	Vector<Uptr<Texture>> textures; ///< Handle = index + 1.
	Vector<UInt32> freeTextureSlots;

	SurfaceState surface;
	bool scissorEnabled = false;
	bool scissorPushed = false;
	bool transformPushed = false;

	Vector<Rendering::Vertex2D> scratchVertices;

	bool warnedNoPass = false;
	bool warnedBadGeometry = false;
	bool warnedBadTexture = false;
	bool warnedNoDevice = false;

	bool createTexture(UInt32 width, UInt32 height, const void* rgba, bool srgb, Texture& out) {
		if (!device || !rgba || width == 0 || height == 0) return false;

		D::TextureDesc desc;
		desc.Name = "RmlUiTexture";
		desc.Type = D::RESOURCE_DIM_TEX_2D;
		desc.Width = width;
		desc.Height = height;
		desc.Format = srgb ? D::TEX_FORMAT_RGBA8_UNORM_SRGB : D::TEX_FORMAT_RGBA8_UNORM;
		desc.MipLevels = 1;
		desc.BindFlags = D::BIND_SHADER_RESOURCE;
		desc.Usage = D::USAGE_IMMUTABLE;

		D::TextureSubResData subresource;
		subresource.pData = rgba;
		subresource.Stride = width * 4u;

		D::TextureData initialData;
		initialData.pSubResources = &subresource;
		initialData.NumSubresources = 1;

		D::RefCntAutoPtr<D::ITexture> texture;
		device->CreateTexture(desc, &initialData, &texture);
		if (!texture) return false;

		D::ITextureView* view = texture->GetDefaultView(D::TEXTURE_VIEW_SHADER_RESOURCE);
		if (!view) return false;

		out.texture = texture;
		out.srv = view;
		return true;
	}

	Rml::TextureHandle storeTexture(Texture&& texture) {
		UInt32 slot = 0;
		if (!freeTextureSlots.empty()) {
			slot = freeTextureSlots.back();
			freeTextureSlots.pop_back();
			textures[slot] = std::make_unique<Texture>(std::move(texture));
		} else {
			slot = static_cast<UInt32>(textures.size());
			textures.push_back(std::make_unique<Texture>(std::move(texture)));
		}
		return static_cast<Rml::TextureHandle>(slot + 1);
	}

	Texture* findTexture(Rml::TextureHandle handle) {
		if (handle == 0) return nullptr;
		const Size slot = static_cast<Size>(handle - 1);
		if (slot >= textures.size() || !textures[slot]) return nullptr;
		return textures[slot].get();
	}

	Geometry* findGeometry(Rml::CompiledGeometryHandle handle) {
		if (handle == 0) return nullptr;
		const Size slot = static_cast<Size>(handle - 1);
		if (slot >= geometries.size() || !geometries[slot]) return nullptr;
		return geometries[slot].get();
	}

	/// @brief Count handles RmlUi has not released yet.
	///
	/// `geometries` and `textures` are slot pools whose freed entries are kept for
	/// reuse, so their size() is a high-water mark, not the number of live handles.
	void liveHandleCounts(Size& liveGeometry, Size& liveTextures) const {
		liveGeometry = 0;
		for (const auto& geometry : geometries) {
			if (geometry) ++liveGeometry;
		}
		liveTextures = 0;
		for (const auto& texture : textures) {
			if (texture) ++liveTextures;
		}
	}
};

RmlUiRenderInterface::RmlUiRenderInterface(Rendering::Render2DSubsystem* r2d, void* device, RmlUiFileInterface* files)
	: m_impl(std::make_unique<Impl>()) {
	m_impl->r2d = r2d;
	m_impl->files = files;
	setDevice(device);
}

RmlUiRenderInterface::~RmlUiRenderInterface() {
	if (m_impl) {
		Size liveGeometry = 0;
		Size liveTextures = 0;
		m_impl->liveHandleCounts(liveGeometry, liveTextures);
		if (liveGeometry != 0 || liveTextures != 0) {
			EWarn("RmlUi: render interface destroyed with {} geometry and {} texture handles still alive",
				liveGeometry, liveTextures);
		}
		m_impl->geometries.clear();
		m_impl->textures.clear();
	}
}

void RmlUiRenderInterface::setDevice(void* device) {
	m_impl->device = static_cast<D::IRenderDevice*>(device);
}

void RmlUiRenderInterface::beginSurface(const SurfaceState& state) {
	auto& p = *m_impl;
	p.surface = state;
	p.scissorEnabled = false;
	p.scissorPushed = false;
	p.transformPushed = false;
}

void RmlUiRenderInterface::endSurface() {
	auto& p = *m_impl;
	// Safety net: RmlUi's RenderManager::ResetState() closes the scissor and the
	// transform at the end of Context::Render(); pop anything left behind so the
	// facade's surface clip/transform stay balanced.
	if (p.scissorPushed) {
		if (p.r2d) p.r2d->popClip();
		p.scissorPushed = false;
	}
	if (p.transformPushed) {
		if (p.r2d) p.r2d->popTransform();
		p.transformPushed = false;
	}
	p.scissorEnabled = false;
}

void RmlUiRenderInterface::releaseAll() {
	auto& p = *m_impl;
	Size liveGeometry = 0;
	Size liveTextures = 0;
	p.liveHandleCounts(liveGeometry, liveTextures);
	if (liveGeometry != 0 || liveTextures != 0) {
		EWarn("RmlUi: releasing leftovers at shutdown ({} geometry, {} texture handles)", liveGeometry, liveTextures);
	}
	p.geometries.clear();
	p.freeGeometrySlots.clear();
	p.textures.clear();
	p.freeTextureSlots.clear();
	p.scratchVertices.clear();
	p.device = nullptr;
	p.r2d = nullptr;
	p.files = nullptr;
}

Rml::CompiledGeometryHandle RmlUiRenderInterface::CompileGeometry(Rml::Span<const Rml::Vertex> vertices, Rml::Span<const int> indices) {
	auto& p = *m_impl;
	if (vertices.empty() || indices.empty()) return 0;

	auto geometry = std::make_unique<Impl::Geometry>();
	geometry->vertices.resize(vertices.size());
	for (Size i = 0; i < vertices.size(); ++i) {
		const Rml::Vertex& src = vertices[i];
		Rendering::Vertex2D& dst = geometry->vertices[i];
		dst.pos = Vec2(src.position.x, src.position.y);
		dst.uv = Vec2(src.tex_coord.x, src.tex_coord.y);
		dst.color = premulSrgbToLinear(src.colour);
	}

	geometry->indices.resize(indices.size());
	const int vertexCount = static_cast<int>(vertices.size());
	for (Size i = 0; i < indices.size(); ++i) {
		const int index = indices[i];
		if (index < 0 || index >= vertexCount) {
			if (!p.warnedBadGeometry) {
				p.warnedBadGeometry = true;
				EWarn("RmlUi: CompileGeometry received an out-of-range index ({} of {})", index, vertexCount);
			}
			return 0;
		}
		geometry->indices[i] = static_cast<UInt32>(index);
	}

	UInt32 slot = 0;
	if (!p.freeGeometrySlots.empty()) {
		slot = p.freeGeometrySlots.back();
		p.freeGeometrySlots.pop_back();
		p.geometries[slot] = std::move(geometry);
	} else {
		slot = static_cast<UInt32>(p.geometries.size());
		p.geometries.push_back(std::move(geometry));
	}
	return static_cast<Rml::CompiledGeometryHandle>(slot + 1);
}

void RmlUiRenderInterface::RenderGeometry(Rml::CompiledGeometryHandle geometryHandle, Rml::Vector2f translation, Rml::TextureHandle textureHandle) {
	auto& p = *m_impl;
	if (!p.r2d || !p.r2d->isInPass()) {
		if (!p.warnedNoPass) {
			p.warnedNoPass = true;
			EWarn("RmlUi: RenderGeometry called outside a Render2D pass; drawing skipped");
		}
		return;
	}

	Impl::Geometry* geometry = p.findGeometry(geometryHandle);
	if (!geometry) {
		if (!p.warnedBadGeometry) {
			p.warnedBadGeometry = true;
			EWarn("RmlUi: RenderGeometry with an unknown geometry handle");
		}
		return;
	}

	void* srv = nullptr;
	if (textureHandle != 0) {
		Impl::Texture* texture = p.findTexture(textureHandle);
		if (!texture) {
			if (!p.warnedBadTexture) {
				p.warnedBadTexture = true;
				EWarn("RmlUi: RenderGeometry with an unknown texture handle");
			}
			return;
		}
		srv = texture->srv.RawPtr();
	}

	const Size vertexCount = geometry->vertices.size();
	p.scratchVertices.resize(vertexCount);
	const Vec2 offset(translation.x, translation.y);
	for (Size i = 0; i < vertexCount; ++i) {
		const Rendering::Vertex2D& src = geometry->vertices[i];
		Rendering::Vertex2D& dst = p.scratchVertices[i];
		dst.pos = src.pos + offset;
		dst.uv = src.uv;
		dst.color = src.color;
	}

	p.r2d->drawGeometry(
		p.scratchVertices.data(), static_cast<UInt32>(vertexCount),
		geometry->indices.data(), static_cast<UInt32>(geometry->indices.size()),
		srv);
}

void RmlUiRenderInterface::ReleaseGeometry(Rml::CompiledGeometryHandle geometryHandle) {
	auto& p = *m_impl;
	if (geometryHandle == 0) return;
	const Size slot = static_cast<Size>(geometryHandle - 1);
	if (slot >= p.geometries.size() || !p.geometries[slot]) {
		EWarn("RmlUi: ReleaseGeometry with an unknown/already released handle");
		return;
	}
	p.geometries[slot].reset();
	p.freeGeometrySlots.push_back(static_cast<UInt32>(slot));
}

Rml::TextureHandle RmlUiRenderInterface::LoadTexture(Rml::Vector2i& texture_dimensions, const Rml::String& source) {
	auto& p = *m_impl;
	texture_dimensions = Rml::Vector2i(0, 0);
	if (!p.files) {
		EError("RmlUi: LoadTexture('{}') without a file interface", source);
		return 0;
	}

	Vector<Byte> bytes;
	if (!p.files->readFile(source, bytes)) {
		EError("RmlUi: LoadTexture: cannot read '{}' (disk and resource archive)", source);
		return 0;
	}

	Utilities::DecodedImage image = Utilities::decodeImage(bytes.data(), bytes.size());
	if (!image.isValid() || image.width == 0 || image.height == 0) {
		EError("RmlUi: LoadTexture: cannot decode image '{}'", source);
		return 0;
	}

	// The RmlUi reference renderers premultiply image alpha in byte space for a
	// UNORM target. We render in linear light (and into an sRGB target), so
	// premultiply in linear light and store back as sRGB bytes for an
	// RGBA8_UNORM_SRGB texture. Sampling then yields premultiplied linear RGB
	// with linear alpha, matching the premultiplied blend mode.
	premultiplyImageLinear(image.pixels);

	if (!p.device) {
		if (!p.warnedNoDevice) {
			p.warnedNoDevice = true;
			EError("RmlUi: LoadTexture('{}') skipped: UI has no Diligent device", source);
		}
		return 0;
	}

	Impl::Texture texture;
	if (!p.createTexture(image.width, image.height, image.pixels.data(), /*srgb=*/true, texture)) {
		EError("RmlUi: LoadTexture: failed to create GPU texture for '{}' ({}x{})", source, image.width, image.height);
		return 0;
	}

	texture_dimensions = Rml::Vector2i(static_cast<int>(image.width), static_cast<int>(image.height));
	return p.storeTexture(std::move(texture));
}

Rml::TextureHandle RmlUiRenderInterface::GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i source_dimensions) {
	auto& p = *m_impl;
	const int width = source_dimensions.x;
	const int height = source_dimensions.y;
	if (width <= 0 || height <= 0) {
		EError("RmlUi: GenerateTexture with invalid dimensions {}x{}", width, height);
		return 0;
	}
	const Size required = static_cast<Size>(width) * static_cast<Size>(height) * 4u;
	if (source.size() < required) {
		EError("RmlUi: GenerateTexture data too small ({} < {} bytes for {}x{})", source.size(), required, width, height);
		return 0;
	}

	if (!p.device) {
		if (!p.warnedNoDevice) {
			p.warnedNoDevice = true;
			EError("RmlUi: GenerateTexture skipped: UI has no Diligent device");
		}
		return 0;
	}

	// RmlUi generated textures (font atlases) contain premultiplied coverage in
	// sRGB byte space. Uploaded as linear UNORM, RGB and alpha both read as
	// linear coverage, which is what premultiplied blending in linear light
	// expects (e.g. white text: RGB == A == coverage).
	Impl::Texture texture;
	if (!p.createTexture(static_cast<UInt32>(width), static_cast<UInt32>(height), source.data(), /*srgb=*/false, texture)) {
		EError("RmlUi: GenerateTexture failed to create a {}x{} GPU texture", width, height);
		return 0;
	}
	return p.storeTexture(std::move(texture));
}

void RmlUiRenderInterface::ReleaseTexture(Rml::TextureHandle textureHandle) {
	auto& p = *m_impl;
	if (textureHandle == 0) return;
	const Size slot = static_cast<Size>(textureHandle - 1);
	if (slot >= p.textures.size() || !p.textures[slot]) {
		EWarn("RmlUi: ReleaseTexture with an unknown/already released handle");
		return;
	}
	p.textures[slot].reset();
	p.freeTextureSlots.push_back(static_cast<UInt32>(slot));
}

void RmlUiRenderInterface::EnableScissorRegion(bool enable) {
	auto& p = *m_impl;
	p.scissorEnabled = enable;
	if (!enable && p.scissorPushed) {
		if (p.r2d) p.r2d->popClip();
		p.scissorPushed = false;
	}
}

void RmlUiRenderInterface::SetScissorRegion(Rml::Rectanglei region) {
	auto& p = *m_impl;
	if (!p.r2d) return;

	// RmlUi exposes a single active scissor region (RenderManager tracks it and
	// calls EnableScissorRegion when it becomes valid/invalid). Replace our
	// pushed clip rather than stacking, so the surface clip pushed by
	// UISubsystem remains the outer, intersecting region.
	if (p.scissorPushed) {
		p.r2d->popClip();
		p.scissorPushed = false;
	}
	if (!p.scissorEnabled) return;

	const F32 scale = p.surface.scale > 0.0f ? p.surface.scale : 1.0f;
	const Vec2 pos = p.surface.origin + Vec2(static_cast<F32>(region.Left()), static_cast<F32>(region.Top())) * scale;
	const Vec2 size(static_cast<F32>(region.Width()) * scale, static_cast<F32>(region.Height()) * scale);
	p.r2d->pushClip(pos, size);
	p.scissorPushed = true;
}

void RmlUiRenderInterface::SetTransform(const Rml::Matrix4f* transform) {
	auto& p = *m_impl;
	if (!p.r2d) return;

	static const Rml::Matrix4f identity = Rml::Matrix4f::Identity();
	const bool isIdentity = (transform == nullptr) || (*transform == identity);

	if (isIdentity) {
		if (p.transformPushed) {
			p.r2d->popTransform();
			p.transformPushed = false;
		}
		return;
	}

	if (p.transformPushed) {
		p.r2d->popTransform();
		p.transformPushed = false;
	}

	// RmlUi's default Matrix4f type is column-major, matching glm::mat4; the raw
	// component block can be copied directly. The matrix is expressed in context
	// (DIP) coordinates and is pushed on top of the surface transform, so
	// Render2D evaluates surface * element (context -> target pixels).
	Mat4 matrix{};
	static_assert(sizeof(Mat4) == 16 * sizeof(F32), "Unexpected glm::mat4 size");
	std::memcpy(&matrix, transform->data(), sizeof(Mat4));
	p.r2d->pushTransform(matrix);
	p.transformPushed = true;
}

EE_NAMESPACE_UI_END
