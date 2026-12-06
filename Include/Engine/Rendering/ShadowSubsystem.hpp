#pragma once

#include <Core/Subsystem.hpp>
#include "RenderTypes.hpp"

EE_NAMESPACE_RENDERING_BEGIN

/// @brief Cascaded shadow map subsystem wrapping Diligent's ShadowMapManager.
class EE_API ShadowSubsystem : public Subsystem {
public:
	ShadowSubsystem();
	~ShadowSubsystem() override;

	EE_NO_COPY(ShadowSubsystem)
	EE_NO_MOVE(ShadowSubsystem)

	/// @brief Attach to the main RenderSubsystem for device/context access.
	void attachToRenderer(class RenderSubsystem* renderer);

	/// @brief Configure shadows. Call before initialize().
	void setConfig(const ShadowConfig& cfg);

	/// @brief How far each cascade's light-space range is extended so casters stay in it.
	void setCasterExtension(F32 worldUnits);
	EE_NODISCARD F32 casterExtension() const;

	/// @brief Distribute cascades each frame. Use D3D left-handed camera parameters.
	void distribute(const Vec3& lightDir, const Vec3& eye, const Vec3& center, const Vec3& up, F32 fov, F32 aspect, F32 nearP, F32 farP);

	/// @brief Get the shadow map SRV for binding in PBR shader.
	TextureSRV getSRV() const;
	TextureDSV getCascadeDSV(UInt32 cascade) const;

	/// @brief Get cascade transform (WorldToLightProjSpace matrix).
	Mat4 getCascadeTransform(UInt32 cascade) const;

	/// @brief Get pre-computed world-to-shadow-map-UV-depth matrix for a cascade.
	Mat4 getWorldToShadowMapUVDepth(UInt32 c) const;

	// ---- local (spot) light shadows ------------------------------------------------
	// One depth slice per spot light, in a single 2D-array texture: the volumetric pass reads
	// the whole array at once and the material shader picks its light's slice. A point light
	// needs six of these and is not covered yet.
	/// @brief How many local light slices the array has (0 when the pass is unavailable).
	EE_NODISCARD UInt32 localShadowSlices() const;
	/// @brief Resolution of one slice (square).
	EE_NODISCARD UInt32 localShadowResolution() const;
	/// @brief Depth-stencil view of one slice, for clearing and rendering.
	EE_NODISCARD TextureDSV getLocalDSV(UInt32 slice) const;
	/// @brief The whole array as a shader resource view (compare-sampled).
	EE_NODISCARD void* getLocalSRV() const;
	/// @brief The comparison sampler the array is bound with.
	EE_NODISCARD void* getLocalSampler() const;
	/// @brief View-projection a light's slice was rendered with (world -> light clip).
	void setLocalViewProj(UInt32 slice, const Mat4& vp);
	EE_NODISCARD Mat4 getLocalViewProj(UInt32 slice) const;

	/// @brief Get cascade split distances in camera space (Z end for each cascade).
	Vec4 getCascadeSplitDistances() const;

	/// @brief Get shadow configuration.
	const ShadowConfig& config() const;

protected:
	Result<void, CoreError> onInitialize() override;
	void onShutdown() override;

private:
	struct Impl;
	Uptr<Impl> m_impl;
};

EE_NAMESPACE_RENDERING_END
