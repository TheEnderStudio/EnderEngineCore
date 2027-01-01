#pragma once

#include <Engine/Core/Types.hpp>
#include <Engine/Rendering/Render2DTypes.hpp>

#include <RmlUi/Core/RenderInterface.h>

EE_NAMESPACE_RENDERING_BEGIN
class Render2DSubsystem;
EE_NAMESPACE_RENDERING_END

EE_NAMESPACE_UI_BEGIN

class RmlUiFileInterface;

/**
 * @brief Private RmlUi RenderInterface over Rendering::Render2DSubsystem.
 *
 * RmlUi-facing header: must only be included from Source/Engine/UI/*.cpp.
 *
 * Colour pipeline
 * ---------------
 * UISubsystem renders RmlUi in a premultiplied-alpha, linear-light pipeline so
 * that it composites correctly both into the linear HDR target (before
 * post-process) and into the sRGB swap chain (after post-process):
 *  - RmlUi vertex colours are premultiplied sRGB bytes. They are converted to
 *    premultiplied linear floats (un-premultiply in sRGB space, linearize,
 *    re-premultiply with linear alpha) at CompileGeometry time.
 *  - Image textures (LoadTexture) are decoded to RGBA8, premultiplied in linear
 *    light and re-encoded to sRGB, then uploaded as RGBA8_UNORM_SRGB. Sampling
 *    yields premultiplied linear colour with linear alpha.
 *  - Generated textures (GenerateTexture: font atlases, premultiplied coverage)
 *    are uploaded as RGBA8_UNORM so their RGB/alpha coverage stays linear.
 *  - UISubsystem switches Render2D to Render2DBlend::Premultiplied before
 *    letting a context render.
 *
 * Geometry
 * --------
 * CompileGeometry converts RmlUi's 20-byte vertices into Render2D Vertex2D and
 * caches them; RenderGeometry adds RmlUi's per-call translation to the vertex
 * positions on the CPU and submits via drawGeometry(), so batches are not
 * broken per draw. RmlUi UVs are used unchanged (D3D11 / top-left origin, same
 * as RmlUi's own DX11 backend); images are uploaded top-down.
 *
 * Scissor
 * -------
 * Render2D clips are target-pixel rectangles independent of the transform
 * stack. RmlUi scissor regions are context pixels relative to the context
 * origin, so SetScissorRegion() maps them to target pixels with the current
 * surface transform (origin + region * scale). RmlUi exposes one active region
 * (not a stack): SetScissorRegion() pops the previous pushed clip and pushes the
 * new one; EnableScissorRegion(false) pops it. Render2D intersects this region
 * with the surface clip pushed by UISubsystem.
 *
 * Transforms
 * ----------
 * SetTransform() maps RmlUi's optional CSS transform onto Render2D's transform
 * stack (pushed after the surface transform). Identity/nullptr pops it.
 *
 * Unsupported optional features: clip masks, layers, filters, custom shaders
 * (RmlUi's default no-op implementations are kept). Avoid those RCSS
 * properties in documents.
 */
class RmlUiRenderInterface final : public Rml::RenderInterface {
public:
	/// @brief Current surface placement in target pixels (set by UISubsystem around Context::Render()).
	struct SurfaceState {
		Vec2 origin = Vec2(0.0f); ///< Top-left of the surface in target pixels.
		Vec2 size = Vec2(0.0f);   ///< Surface size in target pixels.
		F32 scale = 1.0f;         ///< DIP -> pixel scale.
	};

	RmlUiRenderInterface(Rendering::Render2DSubsystem* r2d, void* device, RmlUiFileInterface* files);
	~RmlUiRenderInterface() override;

	RmlUiRenderInterface(const RmlUiRenderInterface&) = delete;
	RmlUiRenderInterface& operator=(const RmlUiRenderInterface&) = delete;

	/// @brief Update the stored Diligent device (raised from Render2DSubsystem::getDevice()).
	void setDevice(void* device);

	/// @brief Bracket one surface's Context::Render() call.
	void beginSurface(const SurfaceState& state);
	void endSurface();

	/// @brief Release any geometry/textures RmlUi did not release before Shutdown() (logs leftovers).
	void releaseAll();

	// Rml::RenderInterface (required)
	Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices, Rml::Span<const int> indices) override;
	void RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation, Rml::TextureHandle texture) override;
	void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override;
	Rml::TextureHandle LoadTexture(Rml::Vector2i& texture_dimensions, const Rml::String& source) override;
	Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i source_dimensions) override;
	void ReleaseTexture(Rml::TextureHandle texture) override;
	void EnableScissorRegion(bool enable) override;
	void SetScissorRegion(Rml::Rectanglei region) override;

	// Rml::RenderInterface (optional: CSS transforms)
	void SetTransform(const Rml::Matrix4f* transform) override;

private:
	struct Impl;
	Uptr<Impl> m_impl;
};

EE_NAMESPACE_UI_END
