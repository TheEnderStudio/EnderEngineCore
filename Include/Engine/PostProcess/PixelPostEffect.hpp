#pragma once
/**
 * @file PixelPostEffect.hpp
 * @brief User-friendly IPostEffect: one full-screen HLSL pixel shader.
 *
 * Only the pixel shader is written by the user:
 *
 *   Texture2D<float4> g_Input : register(t0);          // colour from the previous layer
 *   SamplerState      g_Input_sampler : register(s0);
 *   cbuffer EffectParams : register(b0) { ... };       // optional (paramsSize > 0)
 *   struct PSIn { float4 Pos : SV_POSITION; float2 UV : TEXCOORD0; };
 *   float4 main(PSIn i) : SV_TARGET { ... }
 *
 * PixelPostEffect owns the vertex shader, the pipeline state, the HDR output target and the
 * parameter upload. The shader reads the previous layer's colour and returns the new colour
 * (RGBA16F, HDR); it knows nothing about the other layers.
 */
#include <Engine/Core/Types.hpp>
#include <Engine/Core/Subsystem.hpp>
#include "PostEffect.hpp"
#include "Errors.hpp"

namespace EnderEngine { namespace Rendering { class RenderSubsystem; } }

EE_NAMESPACE_POSTPROCESS_BEGIN

class EE_API PixelPostEffect : public IPostEffect {
public:
	/// @param name        stable name used by the stack API and the UI
	/// @param pixelSource HLSL pixel shader source (entry point: main)
	/// @param paramsSize  size of the optional EffectParams constant block in bytes (0 = none)
	PixelPostEffect(const char* name, const char* pixelSource, UInt32 paramsSize = 0);
	~PixelPostEffect() override;

	EE_NO_COPY(PixelPostEffect)
	EE_NO_MOVE(PixelPostEffect)

	const char* name() const override;
	bool enabled() const override;
	void setEnabled(bool enable);

	/// @brief Device access. Call before initialize().
	void attachToRenderer(EnderEngine::Rendering::RenderSubsystem* renderer);
	/// @brief Compile the shader and create the pipeline state.
	Result<void, CoreError> initialize();
	void shutdown();
	/// @brief Recompile (after the source was regenerated).
	Result<void, CoreError> rebuild();

	/// @brief Upload the user parameter block (copied; size must equal the paramsSize argument).
	void setParams(const void* data, UInt32 size);

	void onResize(UInt32 width, UInt32 height) override;
	void* process(const PostEffectFrame& frame, void* inputSRV) override;

private:
	struct Impl;
	Uptr<Impl> m_impl;
};

EE_NAMESPACE_POSTPROCESS_END
