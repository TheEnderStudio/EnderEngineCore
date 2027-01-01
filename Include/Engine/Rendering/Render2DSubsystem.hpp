#pragma once

#include <Core/Subsystem.hpp>
#include "Render2DTypes.hpp"

EE_NAMESPACE_RENDERING_BEGIN

/**
 * @brief General-purpose 2D renderer (sprites, UI, arbitrary indexed geometry).
 *
 * The renderer is an explicit-target, stateful batcher:
 *  - beginPass() binds one colour render target (RTV, no depth), sets the
 *    viewport and an orthographic projection covering [0, width] x [0, height]
 *    in pixels (top-left origin, y down), and resets the state stacks
 *    (clip = full target, transform = identity, blend = Straight).
 *  - Geometry is accumulated into a vertex/index stream and submitted in
 *    batches. A pending batch is flushed when its GPU-visible state changes
 *    (texture, blend mode, effective clip rectangle, effective transform), when
 *    a buffer would overflow, or in endPass(). Each batch is exactly one
 *    indexed draw call. Pipeline states and shader resource bindings are
 *    cached, so batches do not create PSOs/SRBs or remap buffers per draw: the
 *    vertex and index buffers are mapped once per flush and the projection
 *    constant buffer once per pass.
 *  - endPass() flushes whatever is left.
 *
 * Clip state is in target pixels (window coordinates) and is independent of
 * the transform stack, matching the UI clipping contract (a scissor region is
 * always in window coordinates, regardless of the active transform). Transforms
 * are applied to vertex positions on the CPU in pixel space before the
 * projection, so changing the transform does not change shader state; it still
 * flushes the pending batch so batches never mix two transforms.
 *
 * The public header is free of Diligent types: device, context, render target,
 * texture and sampler handles are opaque `void*` values.
 *
 * Supported targets: colour format RGBA8_UNORM_SRGB (colorFormat 0, swap
 * chain) and RGBA16_FLOAT (colorFormat 1, HDR target), colour only, no depth
 * buffer. Pipeline states are created on demand after initialize() and cached
 * by (colorFormat, blend, textured/solid, sampleCount). The blended result is
 * written into the bound target; the renderer never clears or presents it.
 *
 * Lifecycle: construct -> setDevice()/setContext() -> initialize() -> per
 * frame beginPass(target) ... endPass() -> shutdown() before the device is
 * torn down. All calls record commands on the immediate context and must run
 * on the render thread. Neither the pass target nor any geometry owner is
 * kept alive by the batcher beyond the pass: draw before endPass().
 *
 * Every pass target must be a colour-only view of an RGBA8_UNORM_SRGB or
 * RGBA16_FLOAT texture; the render target is bound with a resource transition,
 * so the caller does not have to transition its texture first.
 */
class EE_API Render2DSubsystem : public Subsystem {
public:
	Render2DSubsystem();
	~Render2DSubsystem() override;

	EE_NO_COPY(Render2DSubsystem)
	EE_NO_MOVE(Render2DSubsystem)

	/// @brief Set the Diligent device (IRenderDevice*) used to create 2D resources. Call before initialize().
	void setDevice(void* device);
	/// @brief Set the Diligent device context (IDeviceContext*) used to record 2D draws. Call before initialize().
	void setContext(void* context);

	/// @return The stored device pointer (IRenderDevice*), or nullptr. Does not add a reference.
	EE_NODISCARD void* getDevice() const;
	/// @return The stored device context pointer (IDeviceContext*), or nullptr. Does not add a reference.
	EE_NODISCARD void* getContext() const;

	// ------------------------------------------------------------------
	// Pass and state
	// ------------------------------------------------------------------

	/**
	 * @brief Begin a 2D pass on an explicit colour target.
	 *
	 * Flushes any pending geometry of a previous pass, binds @p target.rtv
	 * (no depth buffer) with a resource state transition, sets the viewport to
	 * the target size, switches the projection to ortho(0..width, 0..height)
	 * and resets the state: clip = full target, transform = identity,
	 * blend = Straight.
	 *
	 * A missing RTV or device/context, an unsupported colour format, or an RTV
	 * whose format/sample count does not fit the cache logs once and leaves the
	 * renderer out of pass; all drawing calls are ignored until a valid
	 * beginPass(). A zero width/height is taken from the RTV's texture.
	 *
	 * @param target Target description (RTV plus pixel size and format).
	 */
	void beginPass(const Render2DTargetDesc& target);

	/// @brief Flush the remaining geometry of the current pass and end it. No-op outside a pass.
	void endPass();

	/// @return true between a successful beginPass() and endPass().
	EE_NODISCARD bool isInPass() const;

	/**
	 * @brief Select the alpha blend mode used by subsequent draws.
	 *
	 * @c Premultiplied uses SrcBlend = ONE, DestBlend = INV_SRC_ALPHA (UI geometry);
	 * @c Straight uses SRC_ALPHA / INV_SRC_ALPHA (engine sprites). Changing the
	 * mode flushes the pending batch. beginPass() resets it to Straight.
	 */
	void setBlendMode(Render2DBlend blend);

	/// @return The blend mode used by subsequent draws.
	EE_NODISCARD Render2DBlend blendMode() const;

	/**
	 * @brief Push a clip rectangle, intersected with the current clip.
	 *
	 * Coordinates are target pixels (window coordinates), independent of the
	 * transform stack. The scissor is the integer pixel rectangle
	 * [floor(pos), ceil(pos + size)] clamped to the target, so a rectangle that
	 * lies entirely outside the target (or has non-positive size) produces an
	 * empty clip: drawing is skipped until it is popped. Changing the effective
	 * clip flushes the pending batch. Every push must be balanced by a popClip().
	 */
	void pushClip(Vec2 pos, Vec2 size);

	/// @brief Pop the most recent clip rectangle. Ignored (logged once) at the base clip.
	void popClip();

	/**
	 * @brief Push a transform, composed as current * transform.
	 *
	 * The matrix is applied to vertex positions in pixel space before the
	 * projection: later pushes are applied to vertices first, so a child
	 * transform is expressed relative to its parent. A translation matrix moves
	 * the content right/down; rotation and scale act around the origin unless
	 * composed with your own translation. Changing the effective transform
	 * flushes the pending batch. Every push must be balanced by a popTransform().
	 */
	void pushTransform(const Mat4& transform);

	/// @brief Pop the most recent transform. Ignored (logged once) at the base transform.
	void popTransform();

	// ------------------------------------------------------------------
	// Geometry
	// ------------------------------------------------------------------

	/**
	 * @brief Submit indexed triangle-list geometry.
	 *
	 * Vertices are copied into the current batch; their positions are
	 * transformed by the active transform and then projected by the pass
	 * projection. Indices are local to this call (0..vertexCount-1); the
	 * batcher rebases them onto the batch vertex stream. If @p indices is
	 * nullptr, sequential indices 0..vertexCount-1 are used. A call that does
	 * not fit the batch buffers is split across several flushes.
	 *
	 * The batch is flushed automatically before a state change (texture,
	 * blend, clip, transform) or when a buffer fills up, and once more in
	 * endPass(). Calls outside a pass, with an empty clip, or with invalid
	 * indices are ignored (the invalid-index case is logged once).
	 *
	 * @param verts       Vertex array (position in pixels, UV, RGBA colour).
	 * @param vertexCount Number of vertices.
	 * @param indices     Index array, or nullptr for sequential indices.
	 * @param indexCount  Number of indices (ignored when @p indices is nullptr).
	 * @param textureSRV  Texture SRV (ITextureView*) sampled and multiplied by
	 *                    the vertex colour, or nullptr for a solid-colour draw
	 *                    (the vertex colour is output unchanged). The texture
	 *                    must outlive the pass; it is sampled with linear
	 *                    filtering and clamp-to-edge addressing.
	 */
	void drawGeometry(const Vertex2D* verts, UInt32 vertexCount, const UInt32* indices, UInt32 indexCount, void* textureSRV);

	// ------------------------------------------------------------------
	// Immediate helpers (same batcher, transform/clip aware)
	// ------------------------------------------------------------------

	/**
	 * @brief Submit a sprite (textured quad, or a solid quad when texture == nullptr).
	 * @param desc Position (top-left), size, colour, rotation (radians around the quad centre), texture and UVs.
	 */
	void drawSprite(const SpriteDesc& desc);

	/// @brief Submit a sprite with custom UV coordinates. Same as drawSprite().
	void drawSpriteUV(const SpriteDesc& desc);

	/**
	 * @brief Submit a colored rectangle.
	 * @param pos   Top-left position (pixels, before the active transform).
	 * @param size  Width and height.
	 * @param color RGBA fill color (straight alpha; use the Straight blend mode, the default).
	 */
	void drawRect(Vec2 pos, Vec2 size, Vec4 color);

	/**
	 * @brief Draw a filled circle approximated by triangles.
	 * @param center Center position.
	 * @param radius Radius in pixels.
	 * @param color  Fill color.
	 * @param segments Number of segments (clamped to at least 3, default 32).
	 */
	void drawFilledCircle(Vec2 center, F32 radius, Vec4 color, UInt32 segments = 32);

	/**
	 * @brief Draw an outlined circle (ring).
	 * @param center Center position.
	 * @param radius Outer radius in pixels.
	 * @param thickness Line thickness in pixels.
	 * @param color  Color.
	 * @param segments Number of segments (clamped to at least 3, default 32).
	 */
	void drawOutlineCircle(Vec2 center, F32 radius, F32 thickness, Vec4 color, UInt32 segments = 32);

protected:
	Result<void, CoreError> onInitialize() override;
	void onShutdown() override;

private:
	struct Impl;
	Uptr<Impl> m_impl;
};

EE_NAMESPACE_RENDERING_END
