#pragma once

#include <Core/Subsystem.hpp>
#include "Errors.hpp"
#include "PostProcessTypes.hpp"
#include "PostProcessStack.hpp"

EE_NAMESPACE_POSTPROCESS_BEGIN

/// @brief Post-process subsystem managing tone mapping, bloom, and custom HLSL effects.
class EE_API PostProcessSubsystem : public Subsystem {
public:
	/// @brief Construct the post-process subsystem.
	PostProcessSubsystem();
	/// @brief Destroy the post-process subsystem.
	~PostProcessSubsystem() override;

	EE_NO_COPY(PostProcessSubsystem)
	EE_NO_MOVE(PostProcessSubsystem)

	/// @brief Set the D3D11 device pointer.
	void setDevice(void* device);
	/// @brief Set the D3D11 swap chain pointer.
	void setSwapChain(void* swapChain);
	/// @brief Set the D3D11 device context pointer.
	void setContext(void* context);
	/// @brief Apply a full post-process configuration.
	void setConfig(const PostProcessConfig& config);
	/// @brief Get the current post-process configuration.
	const PostProcessConfig& config() const;

	/**
	 * @brief Set a custom HLSL shader source.
	 * @param source HLSL PS with entry point "customMain":
	 *   float4 customMain(float3 color, float2 uv, Texture2D inputTex, SamplerState smp) : SV_TARGET.
	 *   Empty string disables the custom effect.
	 */
	void setCustomShader(const String& source);

	/**
	 * @brief Trigger a full PSO rebuild (e.g., after changing custom shader).
	 */
	void rebuildPSO();

	/// @brief Resize internal render targets.
	void resize(UInt32 width, UInt32 height);
	/// @brief Get the HDR shader resource view.
	void* getHDRSRV() const;

	/**
	 * @brief The scene colour as a *single-sample* view.
	 *
	 * With MSAA on, the HDR target's own SRV is a multisampled view, which the post effects
	 * (and DiligentFX's temporal anti-aliasing) reject. This returns the resolved view instead,
	 * or the HDR view itself when MSAA is off - i.e. exactly the texture the tone map samples.
	 */
	void* getSceneSRV() const;
	/// @brief Get the HDR render target view.
	void* getHDRRTV() const;
	/**
	 * @brief Volumetric scattering to composite before tone mapping.
	 *
	 * @param scatteringSRV rgb = in-scattering, a = transmittance (see
	 *                      Rendering::VolumetricSubsystem::getScatteringSRV).
	 * @param enabled       False removes the composite (the flag is uploaded per frame).
	 */
	/**
	 * @brief Overrides the texture the tone map reads as the scene.
	 *
	 * TAA resolves into its own buffer, so the post-process has to read that instead of the
	 * HDR target the scene was rendered into. Passing nullptr restores the HDR target.
	 */
	void setSceneSourceSRV(void* srv);

	/// @brief Ambients occlusion from the SSAO pass; strength 0 (or a null SRV) disables it.
	void setSsaoInput(void* aoSRV, F32 strength);

	/// @brief SSR radiance (rgb) + confidence (a) from the SSR pass; strength 0 disables it.
	void setSsrInput(void* ssrSRV, F32 strength);
	/// @brief SSGI indirect radiance (rgb) from the SSGI pass; strength 0 disables it.
	void setSsgiInput(void* ssgiSRV, F32 strength);
	/// @brief The reconstructed normals, only consumed by the SSAO debug view.
	void setSsaoNormalSRV(void* srv);
	/// @brief Which debug view replaces the lit image (PostDebugView).
	void setDebugView(PostDebugView view);

	/// @param debugMode 0 composites the fog normally; 1..3 replace the image with the
	///                  medium's own terms (in-scattering / transmittance / both).
	/// @brief Frame time used by the exposure adaptation.
	void setDeltaTime(F32 dt);
	/// @brief Drops the adaptation history (a cut, a teleport, a mode change).
	void resetAutoExposure();

	void setFogInput(void* scatteringSRV, bool enabled, UInt32 debugMode = 0);

	/// @brief The ordered layer stack (IPostEffect) that runs on the HDR colour before tone mapping.
	PostProcessStack& stack();
	/// @brief Depth SRV handed to the layer stack as PostEffectFrame::depthSRV (call per frame).
	void setEffectSceneDepth(void* depthSRV);

	/// @brief Execute the post-process pipeline.
	void execute();
	/// @brief Present the final result to the swap chain.
	void present();

protected:
	Result<void, CoreError> onInitialize() override;
	void onShutdown() override;
	void onUpdate(F64 deltaTime) override;
	bool onRecover() override;

private:
	struct Impl;
	Uptr<Impl> m_impl;
};

EE_NAMESPACE_POSTPROCESS_END
