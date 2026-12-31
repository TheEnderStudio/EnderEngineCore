#pragma once
/**
 * @file PostFXChain.hpp
 * @brief The ordered screen-space pass list: shared context -> TAA -> SSAO -> tone map inputs.
 *
 * The chain owns the *order* and the per-frame wiring, not the effects themselves: it hands
 * each effect the frame's data and feeds the results into the tone map. Effects never call
 * each other, and the render pipeline only builds a PostFXFrame and calls render().
 */
#include <Engine/Core/Types.hpp>

namespace EnderEngine { namespace Rendering { class RenderSubsystem; } }

EE_NAMESPACE_POSTPROCESS_BEGIN

class PostFXShared;
class TemporalAASubsystem;
class SsaoSubsystem;
class SsrSubsystem;
class SsgiSubsystem;
class DofSubsystem;
class PostProcessSubsystem;
class DepthNormalPass;

/// @brief Everything the screen-space chain needs from the frame.
struct PostFXFrame {
	void*  sceneSRV = nullptr;   ///< Single-sample HDR scene colour (before TAA).
	void*  depthSRV = nullptr;   ///< Single-sample depth, as an R32_FLOAT view.
	UInt32 width = 0;
	UInt32 height = 0;
	Mat4   view = Mat4(1.0f);
	Mat4   proj = Mat4(1.0f);    ///< Includes the TAA jitter, like the rendered projection.
	Vec3   cameraPos = Vec3(0.0f);
	Vec2   jitterNDC = Vec2(0.0f);
};

class EE_API PostFXChain {
public:
	PostFXChain();
	~PostFXChain();

	/// @brief The renderer that owns the device the shared passes run on.
	void setRenderer(EnderEngine::Rendering::RenderSubsystem* renderer) { m_renderer = renderer; }
	void setTAA(TemporalAASubsystem* taa) { m_taa = taa; }
	void setSsao(SsaoSubsystem* ssao) { m_ssao = ssao; }
	void setSsr(SsrSubsystem* ssr) { m_ssr = ssr; }
	void setSsgi(SsgiSubsystem* ssgi) { m_ssgi = ssgi; }
	void setDof(DofSubsystem* dof) { m_dof = dof; }
	void setPostProcess(PostProcessSubsystem* post) { m_post = post; }

	/**
	 * @brief Runs the chain for one frame and wires the results into the post-process.
	 *
	 * Order: the shared DiligentFX context is fed once (depth + cameras + motion vectors), then
	 * TAA resolves the HDR scene, then SSAO runs on the same depth. Every effect is optional:
	 * a disabled effect is skipped without affecting the next one.
	 */
	void render(const PostFXFrame& frame);

	/// @brief Drops every effect's temporal history (teleport, mode switch, manual reset).
	void resetHistory();

	/// @brief The frame size the chain last ran at (resizes reset the histories automatically).
	EE_NODISCARD UInt32 lastWidth() const { return m_lastWidth; }
	EE_NODISCARD UInt32 lastHeight() const { return m_lastHeight; }

private:
	EnderEngine::Rendering::RenderSubsystem* m_renderer = nullptr;
	TemporalAASubsystem* m_taa = nullptr;
	SsaoSubsystem* m_ssao = nullptr;
	SsrSubsystem* m_ssr = nullptr;
	SsgiSubsystem* m_ssgi = nullptr;
	DofSubsystem* m_dof = nullptr;
	PostProcessSubsystem* m_post = nullptr;
	UInt32 m_frameIndex = 0;
	UInt32 m_lastWidth = 0, m_lastHeight = 0;
	/// Shared world normals from depth (SSAO and, next, SSR read the same texture).
	Uptr<DepthNormalPass> m_normals;
};

EE_NAMESPACE_POSTPROCESS_END
