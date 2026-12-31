#pragma once

#include <Core/Types.hpp>

EE_NAMESPACE_POSTPROCESS_BEGIN

/// @brief Tone mapping operator selection.
enum class ToneMapMode : UInt8 { None, Reinhard, Uncharted2, ACES };

/**
 * @brief Describes a single post-processing effect in the stack.
 */
enum class EffectType : UInt8 {
	ToneMap,   ///< Tone mapping + vignette + saturation + gamma.
	Bloom,     ///< Bloom / glow effect (bright pass + blur + composite).
	Custom,    ///< User-provided HLSL pixel shader.
};

/// @brief Configuration for the bloom post-process effect.
struct BloomConfig {
	bool  enabled    = true;
	F32   threshold  = 0.8f;    ///< Minimum brightness to bloom.
	F32   intensity  = 0.5f;    ///< Bloom blend strength.
	F32   radius     = 2.0f;    ///< Bloom Gaussian tap spacing in screen pixels (0 = no blur).
};

/// @brief Configuration for tone mapping, exposure, gamma, vignette, and saturation.
struct ToneMapConfig {
	ToneMapMode mode       = ToneMapMode::ACES;
	F32         exposure   = 1.0f;
	F32         gamma      = 2.2f;
	F32         vignette   = 0.0f;
	F32         saturation = 1.0f;
	F32         contrast   = 1.0f; ///< Contrast multiplier (1.0 = neutral).
};

/// @brief Top-level post-process configuration combining tone mapping, bloom, custom shaders, and MSAA.
/// @brief Automatic exposure (eye adaptation).
struct AutoExposureConfig {
	bool enabled = false;
	/// Middle-grey the average luminance is mapped onto.
	F32  key = 0.18f;
	/// Exposure limits in target-exposure units, so a pitch-black frame cannot blow up.
	F32  minExposure = 0.05f;
	F32  maxExposure = 40.0f;
	/// Adaptation rates in 1/seconds. Separate ones for getting brighter and darker: that
	/// asymmetry is what makes walking into a dark room feel gradual instead of instant.
	F32  speedUp = 5.0f;
	F32  speedDown = 3.0f;
	/// User compensation in stops, applied on top of the automatic exposure.
	F32  bias = 0.0f;
	/// Frame time used by the adaptation; the caller updates it through setDeltaTime().
	F32  deltaTime = 1.0f / 60.0f;
};
/// @brief Debug view the post-process composites instead of the lit scene.
///
/// Owned by the post-process module: the fog's own debug modes (in-scattering, transmittance,
/// spot shadow) are entries here too, so everything that replaces the final image has one
/// vocabulary rather than sharing bits of a fog constant.
enum class PostDebugView : UInt32 {
	Off = 0,
	FogInScattering = 1, ///< Volumetric in-scattering only.
	FogTransmittance = 2,
	FogBoth = 3,
	SpotShadow = 4,
	Ssao = 5,            ///< Raw ambient occlusion (1 = unoccluded).
	Normals = 6,         ///< Depth-reconstructed world normals.
	Ssr = 7,             ///< Raw SSR reflected radiance.
	Ssgi = 8,            ///< Raw SSGI indirect radiance.
};

struct PostProcessConfig {
	ToneMapConfig toneMap;
	/// Automatic exposure. Off by default: the manual exposure stays authoritative until it is
	/// switched on, and even then it acts as a bias on top of the adapted value.
	AutoExposureConfig autoExposure;
	BloomConfig   bloom;
	bool          enabled     = true;   ///< Skip entire post-process when false.
	String        customShader;         ///< HLSL source for Custom effect (entry: "customMain").
	UInt8         sampleCount = 4;      ///< MSAA sample count for the HDR render target (1=off, 2/4/8).
};

EE_NAMESPACE_POSTPROCESS_END
