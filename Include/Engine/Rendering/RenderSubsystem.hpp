#pragma once

#include <Engine/Core/Subsystem.hpp>
#include <Engine/Jobs/JobTypes.hpp>
#include <Engine/Utilities/ImageLoader.hpp>
#include "Errors.hpp"
#include "RenderTypes.hpp"
#include "RenderEvents.hpp"

EE_NAMESPACE_JOBS_BEGIN
class JobSubsystem;
EE_NAMESPACE_JOBS_END

EE_NAMESPACE_RENDERING_BEGIN

/// @brief Core rendering subsystem managing GPU resources and scene rendering.
class EE_API RenderSubsystem : public Subsystem {
public:
	/// @brief Default constructor.
	RenderSubsystem();
	/// @brief Destructor.
	~RenderSubsystem() override;

	EE_NO_COPY(RenderSubsystem)
	EE_NO_MOVE(RenderSubsystem)

	// -------------------------------------------------------------------
	// Lifecycle & configuration
	// -------------------------------------------------------------------

	/// @brief Set the GLFW window handle for rendering.
	void setWindow(void* nativeWindow);
	/// @brief Check if the render backend has been initialized.
	bool isReady() const;

	/**
	 * @brief Select the rendering backend. Must be called before initialize().
	 * @param type The backend type (default: Auto).
	 */
	void setBackend(RenderBackendType type);

	/**
	 * @brief Get the currently selected backend type.
	 */
	RenderBackendType backend() const;

	/**
	 * @brief Enable or disable the ray tracing device feature.
	 *
	 * When enabled (default), D3D12 and Vulkan device creation requests the
	 * ray tracing feature. On GPUs/drivers without ray tracing support the
	 * device creation may fail and the engine falls back to the next backend
	 * (e.g. D3D11) as usual. Must be called before initialize().
	 * @param enable true to request ray tracing.
	 */
	void setRayTracingEnabled(bool enable);

	/// @brief Whether the ray tracing device feature was requested (not whether it is available).
	EE_NODISCARD bool isRayTracingEnabled() const;

	/**
	 * @brief Get the raw ray tracing capability flags reported by the device.
	 *
	 * Valid after initialize(). Zero means ray tracing is not available.
	 */
	EE_NODISCARD RayTracingCaps rayTracingCaps() const;

	/// @brief Whether the device supports inline ray tracing (RayQuery in compute shaders, DXR 1.1).
	EE_NODISCARD bool supportsInlineRayTracing() const;

	/// @brief Whether the device supports the full ray tracing pipeline (raygen / closest hit / miss shaders).
	EE_NODISCARD bool supportsStandaloneRayTracing() const;

	/// @brief Maximum supported ray recursion depth (0 if ray tracing is unavailable).
	EE_NODISCARD UInt32 maxRayRecursionDepth() const;

	/// @brief Maximum number of instances in a top-level acceleration structure (0 if ray tracing is unavailable).
	EE_NODISCARD UInt32 maxInstancesPerTLAS() const;

	/**
	 * @brief Enable or disable the mesh shader device feature.
	 *
	 * When enabled (default), D3D12 and Vulkan device creation requests the
	 * mesh shader feature (amplification + mesh stages). On GPUs/drivers
	 * without support the feature simply stays disabled and the engine keeps
	 * working with the regular vertex-shader path. Must be called before
	 * initialize().
	 * @param enable true to request mesh shaders.
	 */
	void setMeshShadersEnabled(bool enable);

	/// @brief Whether the mesh shader device feature was requested (not whether it is available).
	EE_NODISCARD bool isMeshShadersEnabled() const;

	/**
	 * @brief Whether the device actually enabled the mesh shader feature.
	 *
	 * Valid after initialize(). False means amplification/mesh stages cannot
	 * be used (e.g. on D3D11 or older GPUs).
	 */
	EE_NODISCARD bool supportsMeshShaders() const;

	/// @brief Set MSAA sample count (1=off, 2/4/8). Applied to all PSOs at creation.
	void setMSAASampleCount(UInt8 count);
	UInt8 msaaSamples() const;

	/// @brief Set the shadow map SRV for PBR rendering.
	void setShadowSRV(TextureSRV srv);
	/// @brief Set shadow map UV-depth matrices (one per cascade) and split distances.
	void setShadowData(const Mat4(&shadowMapUVDepth)[4], const Vec4& cascadeSplits);

	/// @brief Get active camera view and projection matrices.
	void getCameraMatrices(Mat4& view, Mat4& proj) const;

	// -------------------------------------------------------------------
	// Shadows
	// -------------------------------------------------------------------

	/// @brief Configure cascaded shadow maps. Call before initialize().
	void setShadowConfig(const ShadowConfig& cfg);

	/// @brief Get the shadow SRV (for PBR material setup).
	TextureSRV getShadowSRV() const;

	/// @brief Render shadow depth pass for all meshes using the given shadow subsystem.
	void renderShadowPass(class ShadowSubsystem& shadow, MeshHandle mesh, const Mat4& worldMatrix);
	/// @brief Render shadow pass with GPU-culled instances via indirect draw.
	void renderShadowPassIndirect(class ShadowSubsystem& shadow, MeshHandle mesh, ComputeSRV worldMatSRV, ComputeSRV indicesSRV, ComputeBuf argsBuf, UInt32 argsByteOffset);
	void clearShadowCascades(class ShadowSubsystem& shadow);

	// ---- local (spot) light shadows ------------------------------------------------
	/// @brief Clears every local light shadow slice to far depth.
	void clearLocalShadows(class ShadowSubsystem& shadow);

	/**
	 * @brief Assigns shadow slices to the scene's spot lights and returns how many.
	 *
	 * Writes each chosen light's slice index into the light data the shaders read, so the
	 * shading and the volumetric pass agree on which map belongs to which light. Called once
	 * per frame before the shadow draws.
	 */
	UInt32 assignLocalShadowSlices(UInt32 maxSlices);

	/// @brief View-projection assigned to a slice, for the caller's shadow draws.
	EE_NODISCARD Mat4 localShadowViewProj(UInt32 slice) const;
	/// @brief The world -> shadow UV/depth matrix the shaders sample with (NDC remap folded in).
	void setLocalShadowViewProj(UInt32 slice, const Mat4& worldToUV);
	/// @brief The spot light shadow array the material shaders sample (nullptr when none).
	void setLocalShadowSRV(void* srv);
	/**
	 * @brief Renders one mesh into a local light's shadow slice.
	 *
	 * Reuses the cascaded shadow map's depth-only pipeline, but with the light's own
	 * view-projection and depth target - the pass is the same work, only the matrices differ.
	 * @param shadow  Owns the array (its resolution and DSVs).
	 * @param slice   Which light's slice.
	 * @param viewProj  World -> light clip, the inverse of what the sampling shader applies.
	 */
	void renderLocalShadowPass(class ShadowSubsystem& shadow, UInt32 slice, const Mat4& viewProj,
		MeshHandle mesh, const Mat4& world);

	// -------------------------------------------------------------------
	// Accessors for ray tracing integration
	// -------------------------------------------------------------------

	/**
	 * @brief Get the GPU geometry buffers of a mesh (for acceleration structure building).
	 * @param mesh Mesh handle.
	 * @param vertexBuffer Out: Diligent IBuffer* as void* (nullptr if the mesh is invalid).
	 * @param indexBuffer  Out: Diligent IBuffer* as void*.
	 * @param vertexCount  Out: number of vertices.
	 * @param indexCount   Out: number of indices.
	 */
	void getMeshGeometry(MeshHandle mesh, void*& vertexBuffer, void*& indexBuffer, UInt32& vertexCount, UInt32& indexCount) const;

	/**
	 * @brief Get the material descriptor (for bindless ray tracing data).
	 * @param material Material handle.
	 * @return The material descriptor, or NullOpt if the handle is invalid.
	 */
	EE_NODISCARD Optional<MaterialDesc> getMaterial(MaterialHandle material) const;

	/**
	 * @brief Replace a material's descriptor (live material editing).
	 *
	 * The raster paths pack their per-object constants from the descriptor on every
	 * draw and the ray tracing path re-reads it when it updates its scene, so a change
	 * to the *factors* (base colour, metallic, roughness, emissive) shows up on the
	 * next frame without any further call. The mesh shader path is the exception: it
	 * snapshots the factors into a GPU table when the meshes are registered, so it
	 * additionally needs MeshShaderSubsystem::refreshMaterials().
	 *
	 * Texture handles are stored but not re-bound: every path resolves its texture
	 * bindings when the material is created (the raster paths' bindings live in the
	 * material's shader resource binding, the mesh shader path's in its palettes), so
	 * swapping a map needs those to be rebuilt. Editing factors is the supported use.
	 *
	 * @param material Material handle.
	 * @param desc     New descriptor.
	 * @return false if the handle is invalid.
	 */
	bool setMaterial(MaterialHandle material, const MaterialDesc& desc);

	/**
	 * @brief Get the shader resource view of a texture (Diligent ITextureView* as void*).
	 * @param texture Texture handle.
	 * @return The texture SRV, or nullptr if the handle is invalid.
	 */
	TextureSRV getTextureSRV(TextureHandle texture) const;

	/// @brief Destroy a texture created with createTexture() (its handle becomes invalid).
	void destroyTexture(TextureHandle texture);

	/// @brief Get the render target view of a texture (nullptr if not created as a render target).
	TextureRTV getTextureRTV(TextureHandle texture) const;

	/// @brief Get the unordered access view of a texture (nullptr if not created as a UAV).
	TextureUAV getTextureUAV(TextureHandle texture) const;

	/// @brief Get the depth-stencil view of a texture (nullptr if not created as a depth target).
	TextureDSV getTextureDSV(TextureHandle texture) const;

	/**
	 * @brief Resolve an MSAA G-buffer into single-sample targets with a compute pass.
	 *
	 * Color/normal/emissive are averaged over all samples, depth takes the nearest
	 * (min) sample. Runs only when the renderer MSAA sample count is > 1.
	 * @param colorSRV,normalSRV,emissiveSRV,depthSRV  SRVs of the MSAA G-buffer targets.
	 * @param colorUAV,normalUAV,emissiveUAV,depthUAV  UAVs of the 1x resolve targets.
	 * @param width,height G-buffer dimensions (dispatch size).
	 */
	Result<void, RenderError> resolveGBufferMSAA(void* colorSRV, void* normalSRV, void* emissiveSRV, void* depthSRV,
		void* colorUAV, void* normalUAV, void* emissiveUAV, void* depthUAV, UInt32 width, UInt32 height);

	/// @brief Get the renderer's internal (MSAA) depth-stencil view.
	TextureDSV getDepthStencil() const;
	/// @brief Shader-resource view of the same depth texture (multisampled when MSAA is on).
	/// Null when the depth texture cannot provide one.
	TextureSRV getDepthSRV() const;
	/**
	 * @brief The same depth as an R32_FLOAT shader-resource view.
	 *
	 * A D32 depth texture's default SRV has the depth format, which a compute shader's
	 * `Texture2D<float>.Load` cannot read (it returns 0 for every pixel). The typed R32 view is
	 * what the temporal effects (TAA motion vectors, SSAO) reconstruct positions from.
	 */
	TextureSRV getDepthFloatSRV() const;

	// -------------------------------------------------------------------
	// G-buffer pass (for hybrid ray tracing)
	// -------------------------------------------------------------------

	/**
	 * @brief Begin a G-buffer pass.
	 *
	 * Subsequent drawMesh()/drawMeshInstanced() calls write albedo (color), world
	 * normal and emissive into the given render targets instead of the final
	 * shaded color, and the depth is written to depthDSV. Call endGBuffer() to
	 * restore normal shading.
	 * @param colorRT    Render target view for albedo (RGBA8_UNORM/SRGB).
	 * @param normalRT   Render target view for world normal (RGBA16_FLOAT).
	 * @param emissiveRT Render target view for emissive (RGBA16_FLOAT).
	 * @param depthDSV   Depth-stencil view (D32_FLOAT, non-MSAA recommended).
	 */
	void beginGBuffer(TextureRTV colorRT, TextureRTV normalRT, TextureRTV emissiveRT, TextureDSV depthDSV);

	/// @brief End the G-buffer pass and restore the default shading mode.
	void endGBuffer();

	/// @brief Whether a G-buffer pass is currently active.
	EE_NODISCARD bool isGBufferActive() const;

	// -------------------------------------------------------------------
	// Shader management
	// -------------------------------------------------------------------

	/// @brief Create a shader from a descriptor.
	Result<ShaderHandle, RenderError> createShader(const ShaderDesc& desc);
	/// @brief Create a shader by loading source from a file.
	Result<ShaderHandle, RenderError> createShaderFromFile(
		ShaderStage stage, const String& filePath, const String& entryPoint = "main");

	// -------------------------------------------------------------------
	// Pipeline state
	// -------------------------------------------------------------------

	/// @brief Create a pipeline state object from a descriptor.
	Result<PSOHandle, RenderError> createPipelineState(const PipelineStateDesc& desc);

	// -------------------------------------------------------------------
	// Buffer management
	// -------------------------------------------------------------------

	/// @brief Create a mesh from a descriptor (vertices, indices, submeshes).
	Result<MeshHandle, RenderError> createMesh(const MeshDesc& desc);

	/**
	 * @brief Orient vertex normals so they agree with the triangle winding.
	 *
	 * Assets exported with flipped normals look almost fine in a rasterizer that
	 * shades with a wrapped Lambert term (the surface is still lit, just from the
	 * wrong side), but everything that uses the normal *direction* breaks:
	 *   * the ray traced reflection lobe collapses - dot(N, V) <= 0 zeroes NdotV,
	 *     and with it G2 and every VNDF sample weight, so the reflection comes out
	 *     exactly black while the diffuse term still looks normal;
	 *   * ambient occlusion samples the hemisphere behind the surface;
	 *   * the G-buffer stores the opposite of the visible side.
	 *
	 * Each vertex is compared against the area-weighted winding normal of its
	 * incident triangles - the orientation the rasterizer culls and draws with -
	 * and flipped when the two disagree. createMesh() runs this automatically, so
	 * every consumer (resident buffers, mesh shader pools, ray tracing scene
	 * buffers) sees corrected data; it is public because tools that want to report
	 * or repair an asset use the exact same rule.
	 *
	 * @param vertices Vertex array, corrected in place.
	 * @param indices  Triangle indices.
	 * @return Number of vertices that were flipped.
	 */
	static UInt32 orientNormalsToWinding(Vector<Vertex>& vertices, const Vector<UInt32>& indices);

	// -------------------------------------------------------------------
	// Texture management
	// -------------------------------------------------------------------

	/// @brief Create a texture from a descriptor.
	Result<TextureHandle, RenderError> createTexture(const TextureDesc& desc);
	/// @brief Create a sampler from a descriptor.
	Result<SamplerHandle, RenderError> createSampler(const SamplerDesc& desc);

	// -------------------------------------------------------------------
	// Material management
	// -------------------------------------------------------------------

	/// @brief Create a material from a descriptor and pipeline state.
	Result<MaterialHandle, RenderError> createMaterial(const MaterialDesc& desc, PSOHandle pso);

	/// @brief Get the default PBR pipeline state handle (used by model materials).
	///        Handy for creating Demo-side materials (e.g. emissive showcase objects).
	PSOHandle defaultPSO() const;

	// -------------------------------------------------------------------
	// Camera management
	// -------------------------------------------------------------------

	/// @brief Create a camera from a descriptor.
	Result<CameraHandle, RenderError> createCamera(const CameraDesc& desc);
	/// @brief Update an existing camera's properties.
	Result<void, RenderError> updateCamera(CameraHandle handle, const CameraDesc& desc);
	/// @brief Set the currently active camera for rendering.
	void setActiveCamera(CameraHandle handle);
	/// @brief Get the currently active camera handle.
	CameraHandle activeCamera() const;

	// -------------------------------------------------------------------
	// Light management
	// -------------------------------------------------------------------

	/// @brief Create a light from a descriptor.
	Result<LightHandle, RenderError> createLight(const LightDesc& desc);
	/// @brief Update an existing light's properties.
	Result<void, RenderError> updateLight(LightHandle handle, const LightDesc& desc);
	/// @brief Set the ambient light color and intensity.
	void setAmbientLight(const Vec3& color, F32 intensity = 0.1f);

	/**
	 * @brief Sub-pixel offset applied to the camera projection, in NDC.
	 *
	 * TAA renders every frame from a slightly different sample position and resolves the
	 * differences temporally. The offset has to be part of the projection the scene is drawn
	 * with, which is why it lives here and not in the TAA pass.
	 */
	void setProjectionJitter(const Vec2& ndc);
	EE_NODISCARD Vec2 projectionJitter() const;

	/// @brief Current ambient light (rgb = colour, a = intensity) as uploaded to the frame CB.
	EE_NODISCARD Vec4 getAmbientLight() const;

	/**
	 * @brief Copies the lights as the shading paths receive them.
	 *
	 * The volumetric pass scatters them too, and it has to use the same descriptors - the
	 * same falloff and cone, or a light's fog halo would not sit on top of its lit geometry.
	 * @param out   Receives the light data (see LightData for the packed layout).
	 * @param count Receives how many entries are valid.
	 */
	void getActiveLights(LightConstants& out, UInt32& count) const;

	/**
	 * @brief Direction and colour of the first directional light in the scene.
	 *
	 * Lets alternative geometry paths (the mesh shader pipeline) shade with the
	 * same sun as the forward renderer instead of a hard-coded direction.
	 * @param [out] dir   Normalised light direction (world space, pointing *from* the light).
	 * @param [out] color rgb = colour, a = intensity.
	 * @return false when the scene has no directional light.
	 */
	EE_NODISCARD bool getPrimaryDirectionalLight(Vec3& dir, Vec4& color) const;

	// -------------------------------------------------------------------
	// Model loading
	// -------------------------------------------------------------------

	/// @brief Load a model synchronously from a file path.
	Result<ModelLoadResult, RenderError> loadModel(const String& filePath);
	/// @brief Load a model synchronously with an explicit root directory.
	Result<ModelLoadResult, RenderError> loadModel(const String& filePath, const String& rootDirectory);

	/// @brief Load a model from a resource archive (via ResourcesManager).
	Result<ModelLoadResult, RenderError> loadModel(const ResPath& filePath);

	/// @brief Load a model asynchronously from a file path and root directory.
	Result<ModelHandle, RenderError> loadModelAsync(const String& filePath, const String& rootDir,
		const Object& owner, class Jobs::JobSubsystem& jobs,
		Jobs::JobPriority priority = Jobs::JobPriority::Normal);

	/// @brief Load a model asynchronously from a file path.
	Result<ModelHandle, RenderError> loadModelAsync(const String& filePath,
		const Object& owner, class Jobs::JobSubsystem& jobs,
		Jobs::JobPriority priority = Jobs::JobPriority::Normal);

	/// @brief Load a model asynchronously from a resource archive.
	Result<ModelHandle, RenderError> loadModelAsync(const ResPath& filePath, const ResPath& rootDir,
		const Object& owner, class Jobs::JobSubsystem& jobs,
		Jobs::JobPriority priority = Jobs::JobPriority::Normal);

	/// @brief Load a model asynchronously from a resource archive (auto root dir).
	Result<ModelHandle, RenderError> loadModelAsync(const ResPath& filePath,
		const Object& owner, class Jobs::JobSubsystem& jobs,
		Jobs::JobPriority priority = Jobs::JobPriority::Normal);

	/**
	 * @brief Get loaded meshes from a model (sync or async).
	 * @param handle ModelHandle returned by loadModel/loadModelAsync.
	 * @return The mesh/material list, or empty vector if not yet loaded/invalid handle.
	 */
	Vector<MeshHandle> getModelMeshes(ModelHandle handle) const;

	// -------------------------------------------------------------------
	// Rendering
	// -------------------------------------------------------------------

	/**
	 * @brief Override the render target for scene rendering (e.g., HDR off-screen target).
	 *
	 * When set, beginFrame() renders to this RTV instead of the swap chain back buffer,
	 * and endFrame() skips Present(). Call reset after post-processing to resume normal flow.
	 * @param rtv Render target view (ITextureView*), or nullptr to use swap chain.
	 * @param dsv Depth-stencil view (ITextureView*), or nullptr to use internal DSV.
	 */
	void setRenderTarget(TextureRTV rtv, TextureDSV dsv = nullptr);
	/// @brief Optional second scene colour target for the raster material pass (the SSR roughness, R16_FLOAT in R).
	/// Cleared by setRenderTarget(); must be set after it each frame.
	void setMaterialRenderTarget(TextureRTV rtv);
	/// @brief Unbinds the optional material target again (call after the material draws, before billboards/2D).
	void endMaterialTarget();

	/// @brief Begin a new frame (clear targets, set viewport).
	void beginFrame();
	/// @brief Draw a mesh at the given transform.
	void drawMesh(MeshHandle mesh, const Transform& transform);

	/**
	 * @brief Draw a mesh with instanced rendering (one draw call for all instances).
	 * @param mesh Mesh handle.
	 * @param worldMatrices Per-instance world transforms (max 1024).
	 */
	void drawMeshInstanced(MeshHandle mesh, const Vector<Mat4>& worldMatrices);
	/// @brief Draw instanced mesh with GPU-compacted data via indirect draw.
	void drawMeshInstancedIndirect(MeshHandle mesh, ComputeSRV worldMatricesSRV, ComputeSRV indicesSRV, ComputeBuf argsBuf, UInt32 argsByteOffset);
	/// @brief Get mesh sub-mesh info for indirect draw args.
	SubMesh getSubMesh(MeshHandle mesh, UInt32 subIdx) const;

	/// @brief Get CPU-side vertex data from a mesh (for physics cooking).
	const Vector<Vertex>* getMeshVertices(MeshHandle mesh) const;
	const Vector<UInt32>* getMeshIndices(MeshHandle mesh) const;

	/// @brief End the current frame and present to the swap chain.
	void endFrame();

	/// @brief Resize the viewport / swap chain backing buffers.
	void resize(UInt32 width, UInt32 height);
	/// @brief Get the current viewport dimensions.
	void getViewportSize(UInt32& width, UInt32& height) const;

	/**
	 * @brief Toggle wireframe rendering mode.
	 * @param enable true for wireframe, false for solid.
	 */
	void setWireframe(bool enable);

	/**
	 * @brief Check if wireframe mode is active.
	 */
	bool isWireframe() const;

	// -------------------------------------------------------------------
	// Statistics
	// -------------------------------------------------------------------

	/// @brief Get the number of draw calls in the last frame.
	UInt32 lastFrameDrawCalls() const;
	/// @brief Get the current frame number.
	UInt64 frameNumber() const;

	/// @brief Get Diligent device pointer (for PostProcess integration).
	DevicePtr getDevice() const;
	/// @brief Get Diligent immediate context pointer.
	ContextPtr getContext() const;
	/// @brief Get Diligent swap chain pointer.
	SwapChainPtr getSwapChain() const;

	// -------------------------------------------------------------------
	// Billboard / particle rendering (deprecated legacy path)
	// -------------------------------------------------------------------

	/// @brief Descriptor for a billboard (camera-facing quad).
	/// @deprecated Legacy billboard path, originally the fog-quad stand-in. Fog is now the
	///             volumetric medium (Rendering::VolumetricSubsystem); this path is scheduled
	///             for removal and must not be used by new code.
	struct EE_DEPRECATED("Legacy billboard path (old fog-quad stand-in); use VolumetricSubsystem instead. Scheduled for removal.")
	BillboardDesc {
		Vec3 position;
		Vec2 size;
		Vec4 color;
	};

	/// @brief Draw camera-facing billboard quads with alpha blending.
	/// @deprecated Legacy billboard path, originally the fog-quad stand-in; scheduled for removal.
	EE_DEPRECATED("Legacy billboard path (old fog-quad stand-in); use VolumetricSubsystem instead. Scheduled for removal.")
	void drawBillboards(const Vector<BillboardDesc>& billboards);

	// -------------------------------------------------------------------
	// Skybox
	// -------------------------------------------------------------------

	struct SkyboxDesc {
		Vec4  solidColor = Vec4(0.4f, 0.6f, 0.9f, 1.0f);
		TextureHandle cubemap;
		TextureHandle skyCubeTex; ///< Cubemap texture from createCubemapTexture.
	/// @brief Physical sky (analytic Rayleigh + Mie single scattering) instead of the corner gradient.
	///
	/// The skybox pixel shader integrates the atmosphere along the view direction from the sun
	/// direction below; the environment cube (IBL) and the ambient corner colours are derived
	/// from the same model.
	bool  physicalSky = false;
	Vec3  sunDir = Vec3(0.0f, 1.0f, 0.0f);   ///< Unit direction TO the sun.
	F32   skyIntensity = 100.0f;             ///< Overall radiance scale.
	F32   turbidity = 2.0f;                  ///< Aerosol (Mie) density multiplier.
	F32   rayleighScale = 1.0f;              ///< Molecular (Rayleigh) density multiplier.
	F32   mieAnisotropy = 0.76f;             ///< Mie phase g.
	F32   sunDiskRadius = 0.008f;            ///< Angular radius of the visible sun (radians).
	F32   sunDiskBoost = 40.0f;              ///< Sun disc brightness relative to skyIntensity.
		Vec4  corners[8] = {
			Vec4(0.3f,0.5f,0.9f,1), Vec4(0.4f,0.6f,0.95f,1), Vec4(0.4f,0.6f,0.95f,1), Vec4(0.3f,0.5f,0.9f,1),
			Vec4(0.5f,0.55f,0.6f,1), Vec4(0.5f,0.55f,0.6f,1), Vec4(0.5f,0.55f,0.6f,1), Vec4(0.5f,0.55f,0.6f,1),
		};
	};

	/// @brief Set skybox parameters (call before beginFrame).
	void setSkybox(const SkyboxDesc& desc);

	/**
	 * @brief Read the skybox corner colours that are currently set.
	 *
	 * The ambient light is derived from them (see the mesh shader path's
	 * SkyIrradiance), so anything that shades without going through the skybox
	 * draw needs them too.
	 * @param outCorners Filled with the 8 corner colours (bit0=x+, bit1=y+, bit2=z+).
	 * @return false when no skybox is set, in which case the array is untouched.
	 */
	EE_NODISCARD bool getSkyboxCorners(Vec4 outCorners[8]) const;

	/**
	 * @brief Debug: shade with the raw normal-map sample of the classic path.
	 *
	 * With this on, the classic forward / G-buffer pixel shaders output the texel
	 * they sampled from the material's normal map directly - no tangent frame, no
	 * lighting - so it shows whether that path resolves and binds the right texture
	 * at all. A flat (128,128,255) blue is the neutral fallback, a recognisable
	 * normal map means the binding is correct, noise means it is not.
	 */
	void setNormalMapDebug(bool enable);
	EE_NODISCARD bool normalMapDebug() const;

	/// @brief Raster-only diagnostic of the cascaded shadow path.
	/// 0 = off, 1 = shadow term (white lit / black shadowed), 2 = selected cascade
	/// (red/green/blue/yellow), 3 = shadow map UV and depth of the selected cascade.
	void setShadowDebug(int mode);
	EE_NODISCARD int shadowDebug() const;

	/**
	 * @brief Read material occlusion from the metallic-roughness texture's R channel.
	 *
	 * glTF references occlusion separately (occlusionTexture), but many exporters pack it
	 * into the metallic-roughness texture as R = occlusion, G = roughness, B = metallic.
	 * A material that does have an occlusion texture always uses it; this only decides the
	 * fallback for materials that do not. Off by default, because the R channel is
	 * meaningless on assets exported without occlusion and would then darken the ambient.
	 */
	void setUseOrmAsAo(bool enable);
	EE_NODISCARD bool useOrmAsAo() const;

	/**
	 * @brief Replace the sampled material occlusion with a constant (1 = use the sample).
	 *
	 * Exists so the ambient occlusion path can be exercised on assets that carry no AO
	 * data: set it below 1 and the environment terms darken uniformly.
	 */
	void setAoOverride(F32 value);
	EE_NODISCARD F32 aoOverride() const;

	/**
	 * @brief Sign applied to the classic path's decoded tangent-space normal map.
	 *
	 * The classic (raster) path builds its tangent frame from screen-space
	 * derivatives instead of the mesh's TANGENT attribute, so which sign turns an
	 * asset's tangent-space normal into that frame is a convention rather than
	 * something the asset can tell us. Exposed at run time so the DebugUI can flip
	 * the two axes live while looking at a directional normal map, instead of
	 * requiring a rebuild per guess. Defaults to (1,-1), the glTF (+Y up / +V down)
	 * convention.
	 *

	/**
	 * @brief Specular image-based lighting from the sky (prefiltered environment).
	 *
	 * The sky is rendered once into a cubemap and filtered per roughness level into
	 * a mip chain (RenderSubsystem::prepareEnvironment), so a surface can look up the
	 * radiance its GGX lobe gathers along the reflection vector and combine it with
	 * the analytic split-sum BRDF (EnvBRDFApprox). Without it a metal or a polished
	 * dielectric has no ambient specular at all and reads as flat and dark, because
	 * the flat `ambient * albedo` term only ever fed the diffuse lobe.
	 *
	 * @param enable   false falls back to the diffuse-only ambient of before.
	 */
	void setSkyIBLEnabled(bool enable);
	EE_NODISCARD bool skyIBLEnabled() const;
	/**
	 * @brief Scales the roughness -> mip level used when sampling the environment.
	 *
	 * The level is picked by matching the GGX lobe's solid angle (half-angle about
	 * roughness^2) against a texel's, so 1 is the physically-motivated mapping; lower
	 * values keep reflections sharper, higher ones blur them. It is a look knob that
	 * compensates for the mip chain being a plain box blur rather than a true GGX
	 * prefilter.
	 */
	void setSkyIBLMipScale(F32 scale);
	EE_NODISCARD F32 skyIBLMipScale() const;
	/**
	 * @brief Debug: shade every surface with the raw environment sample.
	 *
	 * Shows the environment cube itself (a mirror ball), which is how the face
	 * orientation and the sky's up direction can be checked against the visible
	 * skybox without any lighting in the way.
	 */
	void setSkyIBLDebug(bool enable);
	EE_NODISCARD bool skyIBLDebug() const;
	/**
	 * @brief Mirrors applied while building the environment cube.
	 *
	 * The cube faces are filled by projecting the skybox geometry with a hand-written
	 * face matrix, because the cube addressing convention fixes the sign of the two
	 * screen axes per face. If a sign is wrong there, the environment comes out
	 * mirrored - which is visible as a sky reflected upside down or back to front and
	 * cannot be corrected anywhere downstream - so the three plausible mirrors are
	 * exposed rather than guessed at:
	 *
	 * - @p flipU   mirrors every face horizontally,
	 * - @p flipV   mirrors every face vertically,
	 * - @p mirrorY mirrors the whole sky about the world's up axis (swaps sky and
	 *              ground for the four side faces).
	 *
	 * Changing any of them rebuilds the cube (a few milliseconds), so they can be
	 * toggled live while looking at the "Sky IBL Debug" mirror ball. The defaults are
	 * "U off, V on, world mirror off" - the combination that matched the visible sky
	 * on screen - and the controls are kept so the convention can be re-checked rather
	 * than re-derived.
	 */
	void setSkyEnvFlip(bool flipU, bool flipV, bool mirrorY);
	EE_NODISCARD bool skyEnvFlipU() const;
	EE_NODISCARD bool skyEnvFlipV() const;
	EE_NODISCARD bool skyEnvMirrorY() const;
	/**
	 * @brief Cascaded shadow quality and bias.
	 *
	 * @param pcfRadiusTexels Width of the shadow PCF kernel in shadow map texels. The
	 *        comparison sampler already averages a 2x2 footprint (hardware PCF); this
	 *        spreads four more taps over the given radius, so 0 means "hardware only"
	 *        and 1..4 gives progressively softer penumbrae.
	 * @param cascadeBlend   Fraction of a cascade's far end that fades into the next
	 *        cascade, 0 = the hard switch this used to be. The boundary is where
	 *        resolution, bias and PCF footprint all change at once, which shows as a
	 *        line across the ground when it is not blended.
	 * @param biasBase       Depth bias in shadow map depth units at normal incidence.
	 * @param biasSlope      How much the bias grows with tan(angle between the normal
	 *        and the light) - the angle where the depth error grows. A single constant
	 *        bias large enough for grazing light is what detaches shadows from their
	 *        casters, so this trades that against acne on slopes.
	 */
	void setShadowParams(F32 pcfRadiusTexels, F32 cascadeBlend, F32 biasBase, F32 biasSlope);
	EE_NODISCARD Vec4 shadowParams() const;
	/**
	 * @brief PCSS soft shadows for the raster cascaded sun (FrameConstants::pcssParams).
	 * @param enable             Turn PCSS on; off restores the fixed-radius PCF.
	 * @param lightAngleDeg      Angular diameter of the light in degrees; wider = softer penumbra.
	 * @param searchRadiusTexels Blocker search radius in shadow map texels.
	 * @param minPenumbraTexels  Minimum PCF radius in texels (keeps contact shadows filtered).
	 */
	void setPcssParams(bool enable, F32 lightAngleDeg, F32 searchRadiusTexels, F32 minPenumbraTexels);
	EE_NODISCARD Vec4 pcssParams() const;
	/**
	 * @brief Contact shadows and the normal offset for the cascaded shadow lookup.
	 *
	 * The single biased shadow lookup answers "is there an occluder along the light
	 * direction"; anything nearer to the surface than the bias is invisible, which is
	 * what leaves the thin bright gap where two objects touch. The contact term walks
	 * a short ray in shadow map space towards the light with an epsilon that starts at
	 * (nearly) zero, so exactly that missing occlusion comes back. Its length is given
	 * in shadow map texels, so it scales with the cascade instead of the world.
	 *
	 * @param normalOffsetTexels How far off the surface, along the normal, the whole
	 *        shadow lookup is moved. This is the scale-correct way to avoid
	 *        self-shadowing and to reduce shadows floating away from their casters.
	 * @param lengthTexels  Contact ray length in texels (this is what makes it a
	 *        *contact* effect rather than a second shadow map).
	 * @param strength      How dark a fully occluded contact ray gets (0..1).
	 * @param fadeDistance  Camera distance at which the contact term has faded to
	 *        nothing (0 disables contact shadows entirely).
	 */
	void setContactShadows(F32 normalOffsetTexels, F32 lengthTexels, F32 strength, F32 fadeDistance);
	EE_NODISCARD Vec4 contactShadowParams() const;
	/**
	 * @brief Diffuse wrap of the direct lights (0 = Lambert, 1 = half-Lambert).
	 *
	 * The direct diffuse term used to be the half-Lambert `NdotL * 0.5 + 0.5`, which
	 * never goes below half brightness: it lifts the terminator, but it also means a
	 * surface turned away from the sun is lit exactly as much as one at grazing
	 * incidence, and every shadow lands on the same value. 0 is the real NdotL, which
	 * the sun's falloff and the shadow term then actually shape; the intermediate
	 * values are the standard wrapped form `saturate((NdotL + w) / (1 + w))`, which at
	 * w = 1 reproduces the old behaviour exactly, so the two can be compared live.
	 */
	void setDiffuseWrap(F32 wrap);
	EE_NODISCARD F32 diffuseWrap() const;
	/// @brief Shader parameters of the specular IBL (mirrors FrameConstants::envParams).
	EE_NODISCARD Vec4 skyEnvParams() const;
	/// @brief Cubemap SRV of the prefiltered environment (never null after initialize).
	EE_NODISCARD TextureSRV getSkyEnvSRV() const;
	/**
	 * @brief Rebuilds the prefiltered environment cube when the sky changed.
	 *
	 * Recording-side work (6 sky draws + one prefilter dispatch per roughness level),
	 * so it has to be called from inside a frame, before anything samples the cube.
	 * Cheap and idempotent otherwise: it only does anything after setSkybox().
	 */
	void prepareEnvironment();

	/// @brief Remove skybox.
	void clearSkybox();

	/// @brief A single cubemap face descriptor with optional flipping.
	struct CubemapFace {
		::EnderEngine::Utilities::DecodedImage image;
		bool   flipVertical   = false;
		bool   flipHorizontal = false;
	};

	/// @brief Create cubemap from 6 faces with per-face flip control. Order: right/left/top/bottom/front/back.
	Result<TextureHandle, RenderError> createCubemapTexture(const CubemapFace faces[6]);

protected:
	Result<void, CoreError> onInitialize() override;
	void onShutdown() override;
	void onUpdate(F64 deltaTime) override;
	bool onRecover() override;

private:
	struct RenderBackend;
	Uptr<RenderBackend> m_backend;
};

EE_NAMESPACE_RENDERING_END
