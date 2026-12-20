#pragma once
/**
 * @file DepthNormalPass.hpp
 * @brief World-space normals reconstructed from the depth buffer.
 *
 * The forward raster path writes no normal target. This pass derives a normal per pixel from
 * the depth buffer's neighbours once per frame, so every screen-space effect that needs
 * normals (SSAO now, SSR next) reads the same texture instead of each reconstructing its own.
 */
#include <Engine/Core/Types.hpp>
#include <DiligentCore/Common/interface/RefCntAutoPtr.hpp>
#include <DiligentCore/Graphics/GraphicsEngine/interface/RenderDevice.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/DeviceContext.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Texture.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/PipelineState.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Buffer.h>
#include <DiligentCore/Graphics/GraphicsEngine/interface/Shader.h>

EE_NAMESPACE_POSTPROCESS_BEGIN

/// @brief Screen-resolution world normals from the single-sample depth buffer.
class EE_API DepthNormalPass {
public:
	DepthNormalPass() = default;
	~DepthNormalPass() = default;

	EE_NO_COPY(DepthNormalPass)

	/// @brief Creates the shaders and the normal target for the given size (no-op when sized).
	bool ensure(Diligent::IRenderDevice* device, UInt32 width, UInt32 height);

	/// @brief Reconstructs this frame's normals into the shared target.
	/// @param viewProjInv  Inverse of the projection the depth was rendered with (jittered).
	void render(Diligent::IDeviceContext* ctx, void* depthSRV, const Mat4& viewProjInv,
		const Vec3& cameraPos, UInt32 width, UInt32 height);

	/// @brief The normal texture (rgb = world normal, a = 1). Valid after render().
	EE_NODISCARD void* srv() const { return m_srv.RawPtr(); }
	EE_NODISCARD UInt32 width() const { return m_width; }
	EE_NODISCARD UInt32 height() const { return m_height; }

	void shutdown();

private:
	Diligent::RefCntAutoPtr<Diligent::ITexture> m_tex;
	Diligent::RefCntAutoPtr<Diligent::ITextureView> m_srv, m_uav;
	Diligent::RefCntAutoPtr<Diligent::IPipelineState> m_pso;
	Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> m_srb;
	Diligent::RefCntAutoPtr<Diligent::IShader> m_shader;
	Diligent::RefCntAutoPtr<Diligent::IBuffer> m_cb;
	UInt32 m_width = 0, m_height = 0;
};

EE_NAMESPACE_POSTPROCESS_END
