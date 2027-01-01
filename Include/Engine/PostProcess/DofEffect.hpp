#pragma once
/**
 * @file DofEffect.hpp
 * @brief Depth of field (DiligentFX) on the resolved HDR colour and scene depth.
 */
#include <Engine/Core/Subsystem.hpp>
#include "PostEffect.hpp"
#include "Errors.hpp"

namespace EnderEngine { namespace Rendering { class RenderSubsystem; } }

EE_NAMESPACE_POSTPROCESS_BEGIN

class PostFXShared;

/// @brief Per-frame input of the depth of field pass.
struct DofInput {
	void*  colorSRV = nullptr;   ///< Resolved HDR scene colour (after TAA when it is on).
	void*  depthSRV = nullptr;   ///< Single-sample depth, R32_FLOAT view.
	UInt32 width = 0;
	UInt32 height = 0;
};

/// @brief Depth of field: Circle-of-confusion from the lens parameters, bokeh and composite.
///
/// The lens (focal length, f-stop, focus distance) rides in the shared DiligentFX camera, so the
/// values set here reach the CoC shader through PostFXShared.
class EE_API DofEffect : public IPostEffect {
public:
	DofEffect();
	~DofEffect() override;

	EE_NO_COPY(DofEffect)
	EE_NO_MOVE(DofEffect)

	void attachToRenderer(EnderEngine::Rendering::RenderSubsystem* renderer);
	void setPostFX(PostFXShared* shared);

	void setEnabled(bool enable);
	bool enabled() const override;

	/// Focus distance in world units.
	void setFocusDistance(F32 distance);
	EE_NODISCARD F32 focusDistance() const;
	/// Lens f-number (lower = shallower depth of field).
	void setFStop(F32 fstop);
	EE_NODISCARD F32 fStop() const;
	/// Focal length in millimetres.
	void setFocalLength(F32 mm);
	EE_NODISCARD F32 focalLength() const;
	/// Maximum circle of confusion, in texture coordinates (the blur's strength cap).
	void setMaxCircleOfConfusion(F32 coc);
	EE_NODISCARD F32 maxCircleOfConfusion() const;

	/// @brief DiligentFX's DOF has no reset flag; kept for the chain lifecycle API.
	/// @brief Centre-screen autofocus: eases the focus distance toward the depth under the centre.
	void setAutoFocus(bool enable);
	EE_NODISCARD bool autoFocus() const;
	/// @brief The focus distance actually used (the autofocus result when autofocus is on).
	EE_NODISCARD F32 effectiveFocusDistance() const;
	/// @brief Consumes the previous frame's centre depth (call before the camera data is built).
	void pollAutoFocus(const Mat4& proj);

	/// @brief DiligentFX's DOF has no reset flag; kept for the chain lifecycle API.
	void resetHistory();

	/// @brief Runs DOF and returns the combined texture SRV (or nullptr when disabled).
	void* render(const DofInput& in);

	EE_NODISCARD F32 lastRenderMs() const;

	// IPostEffect
	const char* name() const override { return "DOF"; }
	void* process(const PostEffectFrame& frame, void* inputSRV) override;

	Result<void, CoreError> initialize();
	void shutdown();

private:
	struct Impl;
	Uptr<Impl> m_impl;
};

EE_NAMESPACE_POSTPROCESS_END
