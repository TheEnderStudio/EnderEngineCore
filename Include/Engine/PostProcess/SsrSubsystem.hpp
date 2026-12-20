#pragma once
/**
 * @file SsrSubsystem.hpp
 * @brief Screen-space reflections (DiligentFX) for the raster path.
 *
 * SSR needs the same inputs the other screen-space effects use (colour, depth, world normals,
 * motion vectors) plus one more: the surface roughness. The raster forward pass has no material
 * target, so this subsystem owns a small screen-space roughness target (R16_FLOAT, roughness in
 * R) which the scene pass writes through RenderSubsystem::setMaterialRenderTarget().
 */
#include <Engine/Core/Subsystem.hpp>

namespace EnderEngine { namespace Rendering { class RenderSubsystem; } }

EE_NAMESPACE_POSTPROCESS_BEGIN

class PostFXShared;

/// @brief Per-frame input of the SSR pass.
struct SsrInput {
	void*  colorSRV = nullptr;   ///< HDR scene colour (after TAA when it is on).
	void*  depthSRV = nullptr;   ///< Single-sample depth, R32_FLOAT view.
	void*  normalSRV = nullptr;  ///< Depth-reconstructed world normals (DepthNormalPass).
	void*  motionSRV = nullptr;  ///< NDC motion vectors (TAA's velocity buffer).
	UInt32 width = 0;
	UInt32 height = 0;
};

class EE_API SsrSubsystem : public Subsystem {
public:
	SsrSubsystem();
	~SsrSubsystem() override;

	EE_NO_COPY(SsrSubsystem)
	EE_NO_MOVE(SsrSubsystem)

	void attachToRenderer(EnderEngine::Rendering::RenderSubsystem* renderer);
	void setPostFX(PostFXShared* shared);

	void setEnabled(bool enable);
	EE_NODISCARD bool enabled() const;
	/// Composite strength of the reflected radiance (0 = off).
	void setStrength(F32 strength);
	EE_NODISCARD F32 strength() const;
	/// Surfaces rougher than this do not spawn rays.
	void setRoughnessThreshold(F32 threshold);
	EE_NODISCARD F32 roughnessThreshold() const;
	/// @brief Temporal radiance accumulation weight (1 = DiligentFX default, 0 = no history).
	void setTemporalStability(F32 stability);
	EE_NODISCARD F32 temporalStability() const;

	/// @brief DiligentFX SSR has no reset flag; this is kept for the chain's lifecycle API.
	void resetHistory();

	/**
	 * @brief Sizes the roughness target the forward pass writes.
	 *
	 * Call once per frame before the scene pass; the material RTV then stays valid until the
	 * next prepare(). MSAA counts above 1 are not supported (the target is single-sample).
	 */
	void prepare(UInt32 width, UInt32 height);

	/// @brief The roughness target's RTV (for the scene pass) / SRV (for SSR's material input).
	EE_NODISCARD void* materialRTV() const;
	EE_NODISCARD void* materialSRV() const;

	/// @brief Runs SSR and returns the radiance SRV (rgb = radiance, a = confidence), or nullptr.
	void* render(const SsrInput& in);

	EE_NODISCARD F32 lastRenderMs() const;

protected:
	Result<void, CoreError> onInitialize() override;
	void onShutdown() override;

private:
	struct Impl;
	Uptr<Impl> m_impl;
};

EE_NAMESPACE_POSTPROCESS_END
