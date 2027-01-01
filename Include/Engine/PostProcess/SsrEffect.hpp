#pragma once
/**
 * @file SsrEffect.hpp
 * @brief Screen-space reflections as an IPostEffect layer.
 *
 * Same DiligentFX ScreenSpaceReflection as the old SsrSubsystem, plus its own additive
 * composite pass (input + reflected radiance * confidence * strength). It still owns the
 * screen-space roughness target the raster forward pass writes through
 * RenderSubsystem::setMaterialRenderTarget() - the pipeline calls prepare() in the Scene pass.
 */
#include <Engine/Core/Types.hpp>
#include <Engine/Core/Subsystem.hpp>
#include "PostEffect.hpp"
#include "Errors.hpp"

namespace EnderEngine { namespace Rendering { class RenderSubsystem; } }

EE_NAMESPACE_POSTPROCESS_BEGIN

class PostFXShared;

class EE_API SsrEffect : public IPostEffect {
public:
	SsrEffect();
	~SsrEffect() override;

	EE_NO_COPY(SsrEffect)
	EE_NO_MOVE(SsrEffect)

	const char* name() const override { return "SSR"; }
	bool enabled() const override;
	void setEnabled(bool enable);

	void attachToRenderer(EnderEngine::Rendering::RenderSubsystem* renderer);
	void setPostFX(PostFXShared* shared);
	Result<void, CoreError> initialize();
	void shutdown();

	/// Composite strength of the reflected radiance (0 = off).
	void setStrength(F32 strength);
	EE_NODISCARD F32 strength() const;
	/// Surfaces rougher than this do not spawn rays.
	void setRoughnessThreshold(F32 threshold);
	EE_NODISCARD F32 roughnessThreshold() const;
	/// Temporal radiance accumulation weight.
	void setTemporalStability(F32 stability);
	EE_NODISCARD F32 temporalStability() const;

	void resetHistory();

	/// @brief Sizes the roughness target the forward pass writes (call before the scene pass).
	void prepare(UInt32 width, UInt32 height);
	EE_NODISCARD void* materialRTV() const;
	EE_NODISCARD void* materialSRV() const;

	void onResize(UInt32 width, UInt32 height) override;
	/// @brief Runs SSR and returns the colour with the reflection added (own output texture).
	void* process(const PostEffectFrame& frame, void* inputSRV) override;

private:
	struct Impl;
	Uptr<Impl> m_impl;
};

EE_NAMESPACE_POSTPROCESS_END
