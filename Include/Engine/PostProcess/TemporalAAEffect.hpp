#pragma once
/**
 * @file TemporalAAEffect.hpp
 * @brief TAA on top of DiligentFX: jittered rendering, motion vectors, temporal resolve.
 */
#include <Engine/Core/Subsystem.hpp>
#include "PostEffect.hpp"
#include "Errors.hpp"

namespace EnderEngine { namespace Rendering { class RenderSubsystem; } }
namespace EnderEngine { namespace PostProcess { class PostFXShared; } }

EE_NAMESPACE_POSTPROCESS_BEGIN

/// @brief Per-frame data the TAA needs from the pipeline.
struct TemporalAAInput {
	void*  colorSRV = nullptr;    ///< HDR scene colour (rgb), read by the resolve.
	void*  depthSRV = nullptr;    ///< Single-sample scene depth of this frame.
	UInt32 width = 0;
	UInt32 height = 0;
	Mat4   view = Mat4(1.0f);              ///< Unjittered world -> view.
	Mat4   proj = Mat4(1.0f);              ///< Unjittered view -> clip.
	Mat4   prevView = Mat4(1.0f);          ///< Previous frame's, for the motion vectors.
	Mat4   prevProj = Mat4(1.0f);
	Mat4   jitteredViewProjInv = Mat4(1.0f); ///< Inverse of what the frame was rendered with.
	Vec2   jitterNDC = Vec2(0.0f);         ///< Jitter applied to the projection, in NDC.
	Vec3   cameraPos = Vec3(0.0f);
	UInt32 frameIndex = 0;
};

/// @brief Temporal anti-aliasing: DiligentFX's TemporalAntiAliasing + our jitter and motion vectors.
///
/// The resolve itself is DiligentFX's (variance clipping in YCoCg, motion-vector and depth
/// rejection), which ships prebuilt in DiligentFX.lib. This subsystem owns what it needs around
/// it: the jitter sequence, a camera-motion velocity buffer and the PostFX context that feeds
/// the depth/ camera data in.
///
/// Motion vectors are camera-only for now: geometry that moves within the world does not
/// produce its own velocity, so a fast-moving object can ghost. Per-object motion needs the
/// previous world matrix per draw, which is a separate step.
class EE_API TemporalAAEffect : public IPostEffect {
public:
	TemporalAAEffect();
	~TemporalAAEffect() override;

	EE_NO_COPY(TemporalAAEffect)
	EE_NO_MOVE(TemporalAAEffect)

	/// @brief Attach to the renderer (device/context access).
	void attachToRenderer(EnderEngine::Rendering::RenderSubsystem* renderer);
	/// @brief The shared DiligentFX context (owned by the post-process module, shared with SSAO).
	void setPostFX(PostFXShared* shared);
	EE_NODISCARD PostFXShared* postFX() const;
	/// @brief This frame's NDC motion vectors (the shared context's PostFXContext reads them).
	EE_NODISCARD void* motionVectorSRV() const;
	/// @brief Sizes the per-frame targets (the motion vector texture) before the frame uses them.
	/// Must run before the shared context's beginFrame, which requires the motion vectors.
	void prepare(UInt32 width, UInt32 height);

	void setEnabled(bool enable);
	bool enabled() const override;

	/// @brief Temporal blend factor, higher = more history (0.9 is a good default).
	void setStability(F32 stability);
	EE_NODISCARD F32 stability() const;

	/// @brief Next frame's jitter in pixels. Apply it to the projection before rendering.
	///
	/// The sequence comes from DiligentFX's TemporalAntiAliasing, so the resolve and the
	/// rendering always agree on the sample position.
	EE_NODISCARD Vec2 nextJitterPixels();

	/// @brief Resolves this frame and returns the SRV the post-process should read.
	///
	/// Returns the input colour unchanged when disabled or not ready, so the caller can bind the
	/// result unconditionally.
	void* render(const TemporalAAInput& input);

	/// @brief Drops the history (resize, enable toggle, teleport).
	void resetHistory();

	/// @brief GPU time of the resolve, in milliseconds (0 when unknown).
	EE_NODISCARD F32 lastResolveMs() const;

	// IPostEffect
	const char* name() const override { return "TAA"; }
	void* process(const PostEffectFrame& frame, void* inputSRV) override;

	Result<void, CoreError> initialize();
	void shutdown();

private:
	struct Impl;
	Uptr<Impl> m_impl;
};

EE_NAMESPACE_POSTPROCESS_END
