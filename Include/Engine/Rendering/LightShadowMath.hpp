#pragma once
/**
 * @file LightShadowMath.hpp
 * @brief View-projection for a spot light's shadow map.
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
 * @brief World -> light clip for a spot light, in the convention the shaders use.
 *
 * Column-vector form (`clip = proj * view * pos`), which is what both `glm::lookAtLH` produces
 * and what HLSL's `mul(matrix, float4)` expects. The row-vector form used by
 * Diligent's shadow manager needs a transpose, so mixing the two silently yields a matrix that
 * maps everything to (0, 0, 1) - which the shadow lookup then reads as "fully lit".
 *
 * @param position  Light position, world space.
 * @param axis      Direction the cone points along (world space, normalised by the caller).
 * @param farPlane  Distance to the far plane; the light's range.
 * @param fov       Full cone angle in radians (twice the outer half-angle).
 */
EE_NODISCARD inline Mat4 makeSpotShadowViewProj(const Vec3& position, const Vec3& axis,
	F32 farPlane, F32 fov) {
	const Vec3 up = std::abs(axis.y) > 0.99f ? Vec3(0.0f, 0.0f, 1.0f) : Vec3(0.0f, 1.0f, 0.0f);
	const Mat4 view = glm::lookAtLH(position, position + axis, up);

	// The near plane scales with the range: depth is hyperbolic, so a tiny near plane against a
	// 20-unit range would spend almost all of the 16-bit depth on the first half unit, which is
	// where shadow acne comes from. 2% of the range keeps most of the precision where the
	// geometry is.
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

EE_NAMESPACE_RENDERING_END
