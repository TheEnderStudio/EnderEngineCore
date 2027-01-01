#pragma once
/**
 * @file PostEffect.hpp
 * @brief IPostEffect - one independent layer of the post-process stack.
 */
#include <Engine/Core/Types.hpp>

EE_NAMESPACE_POSTPROCESS_BEGIN

/// @brief Per-frame data every layer may read. It is the same for all layers and never
/// describes what runs before or after an effect: an effect only gets the colour it was handed
/// plus this frame data.
struct PostEffectFrame {
	UInt32 width = 0;
	UInt32 height = 0;
	UInt32 frameIndex = 0;
	F32    deltaTime = 0.0f;
	Mat4   view = Mat4(1.0f);
	Mat4   proj = Mat4(1.0f);
	Vec3   cameraPos = Vec3(0.0f);
	Vec2   jitterNDC = Vec2(0.0f);   ///< Projection jitter applied this frame (TAA).
	void*  depthSRV = nullptr;   ///< Single-sample scene depth (R32F view), may be null.
	void*  normalSRV = nullptr;  ///< World-space normals reconstructed from depth, may be null.
	void*  motionSRV = nullptr;  ///< Motion vectors (TAA), may be null.
};

/// @brief One layer of the post-process stack.
///
/// Contract (this is what makes the order free):
///  - a layer takes exactly one colour input: the SRV returned by the previous layer;
///  - it returns the SRV the next layer must read (returning @p inputSRV is a pass-through);
///  - it may use the frame data (PostEffectFrame) and resources it owns only - never another
///    effect's textures, parameters or results, and never assume what ran before or after it.
///
/// The stack hands the scene colour to the first enabled layer, passes every returned SRV on,
/// and skips disabled layers. Layers can therefore be inserted, removed or reordered at will.
class IPostEffect {
public:
	virtual ~IPostEffect() = default;
	/// Stable name: used by the stack API (find / move / remove) and by the debug UI.
	virtual const char* name() const = 0;
	/// Disabled layers are skipped by the stack and hand their input straight through.
	virtual bool enabled() const { return true; }
	/// Frame size changed: allocate or resize own targets here.
	virtual void onResize(UInt32 width, UInt32 height) { (void)width; (void)height; }
	/// @brief Run this layer. @p inputSRV is the colour produced by the previous layer (non-null).
	/// @return the SRV holding this layer's output (may equal @p inputSRV for a pass-through).
	virtual void* process(const PostEffectFrame& frame, void* inputSRV) = 0;
};

EE_NAMESPACE_POSTPROCESS_END
