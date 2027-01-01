#pragma once
/**
 * @file ToneMapEffect.hpp
 * @brief Terminal IPostEffect: runs the tone-map pass (with auto exposure) on the colour
 * produced by the previous layer and writes the final image to the swap chain.
 */
#include <Engine/Core/Types.hpp>
#include "PostEffect.hpp"
#include "PostProcessSubsystem.hpp"

EE_NAMESPACE_POSTPROCESS_BEGIN

class ToneMapEffect : public IPostEffect {
public:
	explicit ToneMapEffect(PostProcessSubsystem* pp) : m_pp(pp) {}
	~ToneMapEffect() override = default;

	const char* name() const override { return "ToneMap"; }
	void* process(const PostEffectFrame& frame, void* inputSRV) override {
		if (m_pp) m_pp->toneMapPass(frame, inputSRV);
		return inputSRV;
	}

private:
	PostProcessSubsystem* m_pp = nullptr;
};

EE_NAMESPACE_POSTPROCESS_END
