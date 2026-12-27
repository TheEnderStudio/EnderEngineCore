#pragma once
/**
 * @file PostFXShared.hpp
 * @brief One DiligentFX PostFXContext shared by every screen-space effect.
 *
 * DiligentFX's temporal effects (TAA, SSAO, ...) each need a PostFXContext: it owns the blue
 * noise, the depth linearisation and the per-frame camera data they all reproject with. One
 * context per effect would duplicate all of that and let them disagree about the frame, so the
 * post-process module owns exactly one and hands it out.
 */
#include <Engine/Core/Types.hpp>

namespace EnderEngine { namespace Rendering { class RenderSubsystem; } }

EE_NAMESPACE_POSTPROCESS_BEGIN

class EE_API PostFXShared {
public:
	PostFXShared();
	~PostFXShared();

	EE_NO_COPY(PostFXShared)
	EE_NO_MOVE(PostFXShared)

	/// @brief Creates the context on the renderer's device.
	bool initialize(EnderEngine::Rendering::RenderSubsystem* renderer);
	void shutdown();

	/// @brief The Diligent::PostFXContext, or nullptr when not initialized.
	EE_NODISCARD void* raw() const;

	/// @brief Frame state the effects reproject from.
	struct FrameData {
		void*  depthSRV = nullptr;      ///< Single-sample depth of this frame.
		void*  motionSRV = nullptr;     ///< NDC-space velocity (curr - prev).
		Mat4   view = Mat4(1.0f);
		Mat4   proj = Mat4(1.0f);
		Mat4   prevView = Mat4(1.0f);
		Mat4   prevProj = Mat4(1.0f);
		Vec3   cameraPos = Vec3(0.0f);
		Vec2   jitterNDC = Vec2(0.0f);      ///< Jitter applied to this frame's projection.
		Vec2   prevJitterNDC = Vec2(0.0f);
		UInt32 width = 0;
		UInt32 height = 0;
		UInt32 frameIndex = 0;
		bool   hasHistory = false;          ///< false on the first frame after a reset.
		/// Lens parameters for the camera-dependent effects (depth of field): focal length in
		/// millimetres, f-number, and the focus distance in world units.
		F32    focalLengthMm = 50.0f;
		F32    fStop = 2.8f;
		F32    focusDistance = 8.0f;
	};

	/**
	 * @brief Feeds this frame's depth and cameras to the context.
	 *
	 * Must run once per frame before any effect's Execute(). The previous frame's depth is the
	 * current one: with camera-only motion vectors, sampling the current depth at the reprojected
	 * coordinate lands on the same static surface (moving objects have no velocity yet).
	 */
	void beginFrame(const FrameData& data);

	/// @brief The Diligent::PostFXContext as the concrete type (implementation detail for callers).
	void* contextPtr() const { return raw(); }

private:
	struct Impl;
	Uptr<Impl> m_impl;
};

EE_NAMESPACE_POSTPROCESS_END
