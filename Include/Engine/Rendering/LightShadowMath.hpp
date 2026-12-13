#pragma once
/**
 * @file LightShadowMath.hpp
 * @brief View-projections for local light shadow maps (spots, and the six faces of a point).
 */
#include <Engine/Core/Types.hpp>

EE_NAMESPACE_RENDERING_BEGIN

/**
 * @brief NDC -> shadow texture coordinates.
 *
 * x and y map to [0,1] with y flipped (the texture's V grows downwards); z is left in [0,1]
 * because that is what D3D's depth buffer stores.
 */
EE_NODISCARD inline Mat4 makeShadowBiasMatrix() {
	Mat4 bias(1.0f);
	bias[0][0] = 0.5f;
	bias[3][0] = 0.5f;
	bias[1][1] = -0.5f;
	bias[3][1] = 0.5f;
	return bias;
}

/**
 * @brief World -> light clip, in the convention the shaders use.
 *
 * Column-vector form (`clip = proj * view * pos`), which is what both `glm::lookAtLH` produces
 * and what HLSL's `mul(matrix, float4)` expects. The row-vector form used by Diligent's shadow
 * manager needs a transpose, so mixing the two silently yields a matrix that maps everything
 * to (0, 0, 1) - which the shadow lookup then reads as "fully lit".
 *
 * @param up        Must not be parallel to @p axis.
 * @param farPlane  Distance to the far plane; the light's range.
 * @param fov       Full cone angle in radians.
 */
EE_NODISCARD inline Mat4 makeShadowViewProj(const Vec3& position, const Vec3& axis, const Vec3& up,
	F32 farPlane, F32 fov) {
	const Mat4 view = glm::lookAtLH(position, position + axis, up);

	// The near plane scales with the range: depth is hyperbolic, so a tiny near plane against a
	// 20-unit range would spend almost all of the 16-bit depth on the first half unit, which is
	// where shadow acne comes from.
	const F32 nearPlane = std::max(0.05f, farPlane * 0.02f);
	const F32 f = 1.0f / std::tan(fov * 0.5f);
	Mat4 proj(0.0f);
	proj[0][0] = f;
	proj[1][1] = f;
	proj[2][2] = farPlane / (farPlane - nearPlane);
	proj[3][2] = -(farPlane * nearPlane) / (farPlane - nearPlane);
	proj[2][3] = 1.0f;
	return proj * view;
}

/**
 * @brief World -> light clip for a spot light.
 *
 * @param axis  Direction the cone points along (world space, normalised by the caller).
 * @param fov   Full cone angle in radians (twice the outer half-angle).
 */
EE_NODISCARD inline Mat4 makeSpotShadowViewProj(const Vec3& position, const Vec3& axis,
	F32 farPlane, F32 fov) {
	const Vec3 up = std::abs(axis.y) > 0.99f ? Vec3(0.0f, 0.0f, 1.0f) : Vec3(0.0f, 1.0f, 0.0f);
	return makeShadowViewProj(position, axis, up, farPlane, fov);
}

/// @brief Index of the cube face a direction points into: +X, -X, +Y, -Y, +Z, -Z.
///
/// The shader picks the face the same way, from the dominant axis of (sample - light), so the
/// two orders must stay identical.
EE_NODISCARD inline UInt32 pointShadowFace(const Vec3& toSample) {
	const Vec3 a = glm::abs(toSample);
	if (a.x >= a.y && a.x >= a.z) return toSample.x > 0.0f ? 0u : 1u;
	if (a.y >= a.z) return toSample.y > 0.0f ? 2u : 3u;
	return toSample.z > 0.0f ? 4u : 5u;
}

/// @brief World -> light clip for one face of a point light's cube (90 degrees per face).
EE_NODISCARD inline Mat4 makePointShadowViewProj(const Vec3& position, UInt32 face, F32 farPlane) {
	static const Vec3 axes[6] = {
		Vec3(1.0f, 0.0f, 0.0f), Vec3(-1.0f, 0.0f, 0.0f),
		Vec3(0.0f, 1.0f, 0.0f), Vec3(0.0f, -1.0f, 0.0f),
		Vec3(0.0f, 0.0f, 1.0f), Vec3(0.0f, 0.0f, -1.0f),
	};
	// Each up vector is perpendicular to its axis; the +-Y faces use Z so that Y stays valid.
	static const Vec3 ups[6] = {
		Vec3(0.0f, 1.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f),
		Vec3(0.0f, 0.0f, 1.0f), Vec3(0.0f, 0.0f, 1.0f),
		Vec3(0.0f, 1.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f),
	};
	const UInt32 f = face < 6u ? face : 0u;
	return makeShadowViewProj(position, axes[f], ups[f], farPlane, glm::radians(90.0f));
}

EE_NAMESPACE_RENDERING_END
