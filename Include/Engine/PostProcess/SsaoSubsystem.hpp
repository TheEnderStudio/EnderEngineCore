#pragma once
/**
 * @file SsaoSubsystem.hpp
 * @brief Screen-space ambient occlusion (DiligentFX) for the forward raster path.
 */
#include <Engine/Core/Subsystem.hpp>

namespace EnderEngine { namespace Rendering { class RenderSubsystem; } }

EE_NAMESPACE_POSTPROCESS_BEGIN

class PostFXShared;

/// @brief Per-frame input of the SSAO pass.
struct SsaoInput {
	void*  depthSRV = nullptr;   ///< Single-sample scene depth (this frame).
	Mat4   viewProjInv = Mat4(1.0f); ///< Inverse of the (jittered) projection the depth came from.
	Vec3   cameraPos = Vec3(0.0f);
	UInt32 width = 0;
	UInt32 height = 0;
	UInt32 frameIndex = 0;
};

/// @brief Ambient occlusion from depth + depth-reconstructed normals.
///
/// The forward raster path writes no normal buffer, so the normals are reconstructed from the
/// depth buffer in a small compute pass (one-sided differences, kept off silhouettes). The AO
/// itself is DiligentFX's ScreenSpaceAmbientOcclusion (temporal accumulation + spatial
/// reconstruction) and needs the shared PostFX context that TAA also uses.
///
/// Output is a single-channel AO value (1 = unoccluded) that the tone map multiplies into the
/// scene: in a single forward pass the ambient term is already mixed into the shaded colour, so
/// the AO is applied as a post multiply rather than only to ambient.
class EE_API SsaoSubsystem : public Subsystem {
public:
	SsaoSubsystem();
	~SsaoSubsystem() override;

	EE_NO_COPY(SsaoSubsystem)
	EE_NO_MOVE(SsaoSubsystem)

	void attachToRenderer(EnderEngine::Rendering::RenderSubsystem* renderer);
	void setPostFX(PostFXShared* shared);

	void setEnabled(bool enable);
	EE_NODISCARD bool enabled() const;
	/// AO strength in the composite (0 = off, 1 = full occlusion).
	void setStrength(F32 strength);
	EE_NODISCARD F32 strength() const;
	/// World-space effect radius.
	void setRadius(F32 radius);
	/// Temporal accumulation weight (0 = no history: no ghosting, noisier AO).
	void setTemporalStability(F32 stability);
	EE_NODISCARD F32 temporalStability() const;
	EE_NODISCARD F32 radius() const;

	/// @brief Drops the temporal history (resize, toggle, teleport).
	void resetHistory();

	/// @brief Runs the pass and returns the AO SRV (or nullptr when disabled / not ready).
	void* render(const SsaoInput& in);

	EE_NODISCARD F32 lastRenderMs() const;
	/// @brief The reconstructed world normals (for the debug view). Null until the first frame.
	EE_NODISCARD void* debugNormalsSRV() const;

protected:
	Result<void, CoreError> onInitialize() override;
	void onShutdown() override;

private:
	struct Impl;
	Uptr<Impl> m_impl;
};

EE_NAMESPACE_POSTPROCESS_END
