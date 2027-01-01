#pragma once
/**
 * @file SsaoEffect.hpp
 * @brief Screen-space ambient occlusion as an IPostEffect layer.
 *
 * Runs DiligentFX's ScreenSpaceAmbientOcclusion on the shared PostFXContext (fed by TAA this
 * frame), then multiplies the colour it was handed by lerp(1, ao, strength) in its own
 * composite pass. Owns the composite targets; only needs the input colour + the frame data
 * (depth + world normals).
 */
#include <Engine/Core/Types.hpp>
#include <Engine/Core/Subsystem.hpp>
#include "PostEffect.hpp"
#include "Errors.hpp"

namespace EnderEngine { namespace Rendering { class RenderSubsystem; } }

EE_NAMESPACE_POSTPROCESS_BEGIN

class PostFXShared;

class EE_API SsaoEffect : public IPostEffect {
public:
	SsaoEffect();
	~SsaoEffect() override;

	EE_NO_COPY(SsaoEffect)
	EE_NO_MOVE(SsaoEffect)

	const char* name() const override { return "SSAO"; }
	bool enabled() const override;
	void setEnabled(bool enable);

	void attachToRenderer(EnderEngine::Rendering::RenderSubsystem* renderer);
	void setPostFX(PostFXShared* shared);
	Result<void, CoreError> initialize();
	void shutdown();

	/// AO strength in the composite (0 = off, 1 = full occlusion).
	void setStrength(F32 strength);
	EE_NODISCARD F32 strength() const;
	/// World-space effect radius.
	void setRadius(F32 radius);
	EE_NODISCARD F32 radius() const;
	/// Temporal accumulation weight (0 = no history: no ghosting, noisier AO).
	void setTemporalStability(F32 stability);
	EE_NODISCARD F32 temporalStability() const;

	/// @brief Drops the temporal history (resize, toggle, teleport).
	void resetHistory();

	void onResize(UInt32 width, UInt32 height) override;
	/// @brief Runs SSAO and returns the colour with AO applied (own output texture).
	void* process(const PostEffectFrame& frame, void* inputSRV) override;

private:
	struct Impl;
	Uptr<Impl> m_impl;
};

EE_NAMESPACE_POSTPROCESS_END
