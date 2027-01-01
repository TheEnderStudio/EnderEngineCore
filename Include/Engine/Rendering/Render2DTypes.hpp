#pragma once

#include <Core/Types.hpp>

EE_NAMESPACE_RENDERING_BEGIN

/**
 * @brief 2D vertex with position, UV, and color.
 *
 * This is the single vertex layout shared by every 2D draw path (immediate
 * helpers and generic geometry). Polygon winding is ignored: the 2D pipeline
 * never culls faces.
 */
struct Vertex2D {
	Vec2 pos;     ///< Position in target pixels (top-left origin, y down), before the active transform.
	Vec2 uv;      ///< Texture coordinates.
	Vec4 color;   ///< RGBA vertex color, passed through unchanged (straight or premultiplied, matching the blend mode).
};

/**
 * @brief 2D sprite draw descriptor.
 */
struct SpriteDesc {
	Vec2  position = Vec2(0);
	Vec2  size     = Vec2(100);
	Vec4  color    = Vec4(1);
	float rotation = 0;
	void* texture  = nullptr;  ///< Optional texture SRV (ITextureView*); nullptr draws a solid quad.
	Vec2  uvMin    = Vec2(0);  ///< Optional custom UV (top-left).
	Vec2  uvMax    = Vec2(1);  ///< Optional custom UV (bottom-right).
};

/**
 * @brief Blend state used when drawing 2D geometry.
 *
 * Both modes enable alpha blending and disable depth test and depth writes.
 * RGB is blended with the factors below; the alpha channel always uses the
 * "over" operator (SrcBlendAlpha = ONE, DestBlendAlpha = INV_SRC_ALPHA).
 */
enum class Render2DBlend : UInt8 {
	/// SrcBlend = SRC_ALPHA, DestBlend = INV_SRC_ALPHA. For straight-alpha colours and textures.
	Straight = 0,
	/// SrcBlend = ONE, DestBlend = INV_SRC_ALPHA. For premultiplied-alpha colours and textures (UI geometry).
	Premultiplied = 1,
};

/**
 * @brief Colour formats a 2D pass target may have (Render2DTargetDesc::colorFormat).
 *
 * The value selects the render target format of the cached pipeline states.
 */
enum class Render2DColorFormat : UInt32 {
	/// RGBA8_UNORM_SRGB: the swap chain back buffer.
	RGBA8_UNORM_SRGB = 0,
	/// RGBA16_FLOAT: the HDR scene target before post-processing.
	RGBA16_FLOAT = 1,
};

/**
 * @brief Explicit 2D render target description passed to Render2DSubsystem::beginPass().
 *
 * Every handle is an opaque pointer to a Diligent view; the public header never
 * exposes Diligent types. The target is not cleared and not owned by the 2D
 * renderer: the caller keeps the RTV alive for the duration of the pass.
 */
struct Render2DTargetDesc {
	void*  rtv = nullptr;          ///< Required: render target view (Diligent ITextureView*), colour only.
	UInt32 width = 0;              ///< Target width in pixels; the 2D coordinate space (0 = use the RTV's width).
	UInt32 height = 0;             ///< Target height in pixels; the 2D coordinate space (0 = use the RTV's height).
	UInt32 colorFormat = 0;        ///< Render2DColorFormat value: 0 = RGBA8_UNORM_SRGB (swap chain), 1 = RGBA16_FLOAT (HDR).
	UInt32 sampleCount = 1;        ///< Target sample count (1 for single-sampled targets). The PSO cache keys on it and prefers the RTV's actual count.
};

EE_NAMESPACE_RENDERING_END
