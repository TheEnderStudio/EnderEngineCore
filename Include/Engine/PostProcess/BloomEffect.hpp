#pragma once
/**
 * @file BloomEffect.hpp
 * @brief Bloom as an IPostEffect layer: bright pass -> separable Gaussian blur -> additive composite.
 */
#include <Engine/Core/Types.hpp>
#include <Engine/Core/Subsystem.hpp>
#include "PostEffect.hpp"
#include "Errors.hpp"

namespace EnderEngine { namespace Rendering { class RenderSubsystem; } }

EE_NAMESPACE_POSTPROCESS_BEGIN

/// @brief Bloom layer: bright-pass, separable Gaussian blur, additive composite back onto the
/// colour it was handed. Owns all its targets; only needs the input SRV.
class EE_API BloomEffect : public IPostEffect {
public:
	BloomEffect();
	~BloomEffect() override;

	EE_NO_COPY(BloomEffect)
	EE_NO_MOVE(BloomEffect)

	const char* name() const override { return "Bloom"; }
	bool enabled() const override;
	void setEnabled(bool enable);

	void attachToRenderer(EnderEngine::Rendering::RenderSubsystem* renderer);
	Result<void, CoreError> initialize();
	void shutdown();

	void setThreshold(F32 v);
	EE_NODISCARD F32 threshold() const;
	/// Additive strength of the blurred bright pass.
	void setIntensity(F32 v);
	EE_NODISCARD F32 intensity() const;
	/// Gaussian tap spacing in screen pixels (0 = no blur).
	void setRadius(F32 v);
	EE_NODISCARD F32 radius() const;

	void onResize(UInt32 width, UInt32 height) override;
	/// @return the HDR colour with the bloom added (own output texture), or inputSRV on failure.
	void* process(const PostEffectFrame& frame, void* inputSRV) override;

private:
	struct Impl;
	Uptr<Impl> m_impl;
};

EE_NAMESPACE_POSTPROCESS_END
