#pragma once
/**
 * @file SsgiEffect.hpp
 * @brief Screen-space diffuse global illumination for the forward raster path.
 *
 * A hand-written compute pass: from the depth buffer every (half-res) pixel casts a few
 * cosine-weighted rays through screen space, finds where they hit already-shaded geometry and
 * accumulates that radiance as indirect diffuse light. The result is depth-aware blurred and
 * added to the scene in the tone map (g_Ssgi), like SSAO/SSR are.
 */
#include <Engine/Core/Subsystem.hpp>
#include "PostEffect.hpp"
#include "Errors.hpp"

namespace EnderEngine { namespace Rendering { class RenderSubsystem; } }

EE_NAMESPACE_POSTPROCESS_BEGIN

class PostFXShared;

/// @brief Per-frame input of the SSGI pass.
struct SsgiInput {
	void*  colorSRV = nullptr;    ///< Scene colour, HDR (after TAA / DOF).
	void*  depthSRV = nullptr;    ///< Single-sample scene depth.
	void*  normalSRV = nullptr;   ///< World normals (the chain's shared DepthNormalPass).
	Mat4   viewProj = Mat4(1.0f); ///< Includes the projection jitter, like the depth.
	Mat4   viewProjInv = Mat4(1.0f);
	Vec3   cameraPos = Vec3(0.0f);
	UInt32 width = 0;
	UInt32 height = 0;
	UInt32 frameIndex = 0;
};

/// @brief Screen-space diffuse GI: ray-marched bounce light added in the tone map.
class EE_API SsgiEffect : public IPostEffect {
public:
	SsgiEffect();
	~SsgiEffect() override;

	EE_NO_COPY(SsgiEffect)
	EE_NO_MOVE(SsgiEffect)

	void attachToRenderer(EnderEngine::Rendering::RenderSubsystem* renderer);
	void setPostFX(PostFXShared* shared);

	void setEnabled(bool enable);
	bool enabled() const override;
	/// Additive weight of the indirect light in the tone map (0 = off).
	void setStrength(F32 strength);
	EE_NODISCARD F32 strength() const;
	/// Maximum ray length in world units.
	void setRadius(F32 radius);
	EE_NODISCARD F32 radius() const;
	/// Temporal history weight (0 = no accumulation, 0.9 = smooth); validated by depth + reprojection.
	void setTemporalStability(F32 stability);
	EE_NODISCARD F32 temporalStability() const;

	/// @brief Drops the temporal history (resize, toggle, teleport).
	void resetHistory();

	/// @brief Runs the pass and returns the GI radiance SRV (or nullptr when disabled / not ready).
	void* render(const SsgiInput& in);

	EE_NODISCARD F32 lastRenderMs() const;

	// IPostEffect
	const char* name() const override { return "SSGI"; }
	void onResize(UInt32 width, UInt32 height) override;
	void* process(const PostEffectFrame& frame, void* inputSRV) override;

	Result<void, CoreError> initialize();
	void shutdown();

private:
	struct Impl;
	Uptr<Impl> m_impl;
};

EE_NAMESPACE_POSTPROCESS_END
