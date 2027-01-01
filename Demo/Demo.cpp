#include <Engine/Core/Core.hpp>
#include <Engine/Core/Log.hpp>
#include <Engine/Core/Extension.hpp>
#include <Engine/Core/Crash.h>
#include <Engine/Platform/Window.hpp>
#include <Engine/Rendering/RenderSubsystem.hpp>
#include <Engine/Rendering/DebugUISubsystem.hpp>
#include <Engine/Rendering/Render2DSubsystem.hpp>
#include <Engine/Input/InputSubsystem.hpp>
#include <Engine/Input/InputState.hpp>
#include <Engine/Jobs/JobSubsystem.hpp>
#include <Engine/Jobs/JobEvents.hpp>
#include <Engine/PostProcess/PostProcessSubsystem.hpp>
#include <Engine/PostProcess/PixelPostEffect.hpp>
#include <Engine/PostProcess/BloomEffect.hpp>
#include <Engine/UI/UISubsystem.hpp>
#include <Engine/Utilities/FontLoader.hpp>
#include <Engine/Utilities/ImageLoader.hpp>
#include <Engine/Utilities/StringPool.hpp>
#include <Engine/Physics/PhysicsBodySubsystem.hpp>
#include <Engine/Physics/PhysicsWorldSubsystem.hpp>
#include <Engine/Audio/AudioSubsystem.hpp>
#include <Engine/Resource/ResourcesManager.hpp>
#include <Engine/Rendering/ShadowSubsystem.hpp>
#include <Engine/Rendering/ComputeSubsystem.hpp>
#include <Engine/Rendering/RayTracingSubsystem.hpp>
#include <Engine/Rendering/DenoisingSubsystem.hpp>
#include <Engine/Rendering/MeshShaderSubsystem.hpp>
#include <Engine/Rendering/RenderPipeline.hpp>
#include <Engine/Rendering/VolumetricSubsystem.hpp>
#include <Engine/PostProcess/TemporalAAEffect.hpp>
#include <Engine/PostProcess/ToneMapEffect.hpp>
#include <Engine/PostProcess/PostFXShared.hpp>
#include <Engine/PostProcess/SsaoEffect.hpp>
#include <Engine/PostProcess/SsrEffect.hpp>
#include <Engine/PostProcess/SsgiEffect.hpp>
#include <Engine/PostProcess/DofEffect.hpp>

#include <HelloWorld/HelloWorldExt.hpp>
#include <EngineExt/AdaptiveMusic.hpp>

#include <GLFW/glfw3.h>
#include <fstream>
#include <cmath>
#include <cstdlib>
#include <chrono>
#include <thread>
#include <atomic>
#include <filesystem>
#include <random>
#include <ranges>

#include "LocalizationGenerated.hpp"

using namespace EnderEngine;
using namespace EnderEngine::Platform;
using namespace EnderEngine::Rendering;
using namespace EnderEngine::Input;
using namespace EnderEngine::Jobs;
using namespace EnderEngine::PostProcess;
using namespace EnderEngine::UI;
using namespace EnderEngine::Utilities;
using namespace EnderEngine::Physics;
using namespace EnderEngine::Audio;
using namespace EnderEngine::Extensions;
using namespace EnderEngine::Extensions::AdaptiveMusic;

static Vector<UInt8> readBinaryFile(const String& path) {
	namespace fs = std::filesystem;
	auto size = fs::file_size(path);
	std::ifstream file(path, std::ios::binary);
	if (!file) throw std::runtime_error("Cannot open file");
	Vector<UInt8> data(size);
	file.read(reinterpret_cast<char*>(data.data()), size);
	if (!file) throw std::runtime_error("Read failed");
	return data;
}

// ===================================================================
// FlyCamera
// ===================================================================

struct FlyCamera {
	Vec3 pos = Vec3(0, 3, 4);
	F32 yaw = -90.0f, pitch = -15.0f;
	F32 moveSpeed = 4.0f, lookSpeed = 0.15f;
	bool boundToBody = true;   // F5 toggles between bound / free-fly
	Vec3 freePos = Vec3(0, 2, 4);

	void update(const InputSubsystem& input, F32 dt, PhysicsBodySubsystem* physics = nullptr) {
		F32 dx = 0.0f, dy = 0.0f;
		if (!input.isCursorVisible()) {
			dx = (F32)input.inputState().mouseDeltaX() + input.inputState().gamepadAxis(0, GamepadAxis::RightX);
			dy = (F32)input.inputState().mouseDeltaY() + input.inputState().gamepadAxis(0, GamepadAxis::RightY);
		}
		yaw += dx * lookSpeed;
		pitch -= dy * lookSpeed;
		pitch = Clamp(pitch, -89.0f, 89.0f);
		F32 yr = glm::radians(yaw), pr = glm::radians(pitch);
		Vec3 front(cos(pr) * cos(yr), 0, cos(pr) * sin(yr)); // horizontal only for movement
		Vec3 right = glm::normalize(glm::cross(front, Vec3(0, 1, 0)));

		Vec3 move(0);
		move += front * (input.actionMap().axisValue("MoveX") + input.inputState().gamepadAxis(0, GamepadAxis::LeftX));
		move += right * (input.actionMap().axisValue("MoveY") + input.inputState().gamepadAxis(0, GamepadAxis::LeftY));
		if (glm::dot(move, move) > 0.0001f) move = glm::normalize(move);

		if (physics && boundToBody) {
			F32 curVelY = physics->getLinearVelocity(cameraBody).y;
			Vec3 targetVel(move.x * moveSpeed, curVelY, move.z * moveSpeed);
			static bool jumpPressed = false;
			bool jumpNow = input.actionMap().isButtonDown("MoveUp") || input.inputState().isGamepadButtonDown(0, GamepadButton::A);
			F32 curY = physics->getPosition(cameraBody).y;
			if (jumpNow && !jumpPressed) {
				targetVel.y = 4.0f;
			}
			jumpPressed = jumpNow;
			physics->setLinearVelocity(cameraBody, targetVel);
			pos = physics->getPosition(cameraBody) + Vec3(0, 0.8f, 0);
			pos = physics->getPosition(cameraBody) + Vec3(0, 1.7f, 0);
		}
		else {
			// Free fly: full 3D movement
			Vec3 flyFront(cos(pr) * cos(yr), sin(pr), cos(pr) * sin(yr));
			Vec3 flyRight = glm::normalize(glm::cross(flyFront, Vec3(0, 1, 0)));
			Vec3 flyMove(0);
			flyMove += flyFront * (input.actionMap().axisValue("MoveX") + input.inputState().gamepadAxis(0, GamepadAxis::LeftX));
			flyMove += flyRight * (input.actionMap().axisValue("MoveY") + input.inputState().gamepadAxis(0, GamepadAxis::LeftY));
			if (input.actionMap().isButtonDown("MoveUp") || input.inputState().isGamepadButtonDown(0, GamepadButton::A))     flyMove.y += 1;
			if (input.actionMap().isButtonDown("MoveDown") || input.inputState().isGamepadButtonDown(0, GamepadButton::B))     flyMove.y -= 1;
			if (glm::dot(flyMove, flyMove) > 0.0001f) flyMove = glm::normalize(flyMove);
			freePos += flyMove * moveSpeed * dt;
			pos = freePos;
		}
	}

	RigidBodyHandle cameraBody = InvalidRigidBody;
	void bindPhysics(PhysicsBodySubsystem& physics) {
		RigidBodyDesc rd;
		rd.type = RigidBodyType::Dynamic;
		rd.position = pos;
		rd.mass = 1.0f;
		rd.linearDamping = 0.2f;
		rd.enableGravity = true;
		rd.friction = 0.5f;
		rd.restitution = 0.0f;
		cameraBody = physics.createRigidBody(rd);
		ColliderDesc cd;
		cd.shape = ColliderShape::Box;
		cd.halfExtents = Vec3(0.4f, 0.8f, 0.4f);
		physics.createCollider(cameraBody, cd);
		physics.setAngularLock(cameraBody, AngularLockFlag::LockX | AngularLockFlag::LockZ);
	}

	void toggleBind(PhysicsBodySubsystem& physics) {
		boundToBody = !boundToBody;
		if (boundToBody) {
			// Teleport body to camera position
			physics.setPosition(cameraBody, freePos);
			physics.setLinearVelocity(cameraBody, Vec3(0));
			physics.setAngularLock(cameraBody, AngularLockFlag::LockX | AngularLockFlag::LockZ);
			pos = freePos;
		}
		else {
			freePos = pos;
			physics.setLinearVelocity(cameraBody, Vec3(0));
			physics.setAngularLock(cameraBody, AngularLockFlag::None);
		}
	}

	CameraDesc toDesc(UInt32 w, UInt32 h) const {
		CameraDesc d; d.pos = pos; d.w = (F32)w; d.h = (F32)h;
		F32 yr = glm::radians(yaw), pr = glm::radians(pitch);
		d.target = pos + Vec3(cos(pr) * cos(yr), sin(pr), cos(pr) * sin(yr));
		d.up = Vec3(0, 1, 0);
		return d;
	}
};

// ===================================================================
// Main
// ===================================================================

#ifdef EE_DEBUG
int main(int argc, char** argv)
#else
//int main(int argc, char** argv)
int WinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ LPSTR, _In_ int)
#endif
{
	// --- Engine ---
	EE_CHECK_VERSION();
	Engine::initialize();

	// --- Resources Manager ---
	auto& resManager = ResourcesManager::getInstance();
	resManager.mount("GameRes.evfidx", "1234abcd5678");

	// --- Load Extension ---
	auto* extension = ExtensionLoader::load("HelloWorldExt");

	// --- Localizations ---
	::Localization::Generated::setup();

	// --- Jobs ---
	JobSubsystem jobs;
	jobs.initialize();

	// --- Platform window ---
	Window window;
	WindowDesc wd; wd.title = "EnderEngine Demo"; wd.width = 1280; wd.height = 720;
	window.open(wd);
	window.setCursorVisible(false);

	// --- Input ---
	InputDesc inDesc;
	inDesc.windowHandle.handle = window.nativeHandle();
	InputSubsystem input(inDesc);
	input.initialize();

	input.actionMap().bindAxis("MoveX", KeyCode::W, KeyCode::S);
	input.actionMap().bindAxis("MoveY", KeyCode::D, KeyCode::A);
	input.actionMap().bindButton("MoveUp", KeyCode::Space);
	input.actionMap().bindButton("MoveDown", KeyCode::LeftShift);

	// Antialiasing strategy: TAA supersedes MSAA. Both antialias the same edges, and running them
	// together pays the MSAA colour/depth bandwidth plus the resolve for a result TAA produces
	// anyway. The sample count is fixed here because MSAA formats are baked into every PSO at
	// creation - toggling TAA at runtime therefore does not bring MSAA back.
	constexpr bool  kEnableTAA = true;
	constexpr UInt8 kMsaaSamples = kEnableTAA ? 1 : 16;

	// --- Renderer ---
	RenderSubsystem renderer;
	renderer.setWindow(window.glfwWindow());
	renderer.setBackend(RenderBackendType::D3D12);
	renderer.setMSAASampleCount(kMsaaSamples);
	{
		auto rerr = renderer.initialize();
		if (rerr.isErr()) {
			EError("Renderer initialization failed: {} - aborting.", ToString(rerr.error()));
			input.shutdown();
			jobs.shutdown();
			window.close();
			Engine::shutdown();
			return 1;
		}
	}
	renderer.setSkyEnvFlip(false, true, false); // Flip V is correct

	// --- Ray tracing capability report ---
	{
		const auto rtCaps = renderer.rayTracingCaps();
		if (rtCaps != RayTracingCaps::None) {
			EInfo("Ray tracing supported: inline={} standalone={} | maxRecursion={} maxInstancesPerTLAS={}",
				renderer.supportsInlineRayTracing(), renderer.supportsStandaloneRayTracing(),
				renderer.maxRayRecursionDepth(), renderer.maxInstancesPerTLAS());
		}
		else {
			EInfo("Ray tracing NOT supported on this GPU/driver - running rasterization only.");
		}
	}

	// --- Debug UI ---
	DebugUISubsystem debugUI;
	debugUI.setDevice(renderer.getDevice());
	debugUI.setContext(renderer.getContext());
	debugUI.setWindowHandle(window.nativeHandle());
	auto error = debugUI.initialize();
	if (error.isErr()) { EError("DebugUI init failed: {}", ToString(error.error())); }

	// --- PostProcess ---
	PostProcessSubsystem postProcess;
	postProcess.setDevice(renderer.getDevice());
	postProcess.setContext(renderer.getContext());
	postProcess.setSwapChain(renderer.getSwapChain());
	postProcess.initialize();
	PostProcessConfig ppCfg; ppCfg.toneMap.mode = ToneMapMode::ACES; ppCfg.bloom.intensity = 0.3f;
	ppCfg.sampleCount = renderer.msaaSamples();
	postProcess.setConfig(ppCfg);

	// --- Render 2D ---
	Render2DSubsystem render2d;
	render2d.setDevice(renderer.getDevice());
	render2d.setContext(renderer.getContext());
	render2d.initialize();
	UInt32 fw, fh;
	window.getFramebufferSize(fw, fh);
	render2d.setScreenSize(fw, fh);
	render2d.setAfterPostProcess(false);

	// --- UI ---
	UISubsystem ui;
	{
		UInt32 ww, wh;
		window.getWindowSize(ww, wh);
		ui.initialize(&render2d, ww, wh);
	}
	// GLFW character input routing
	glfwSetWindowUserPointer(static_cast<GLFWwindow*>(window.glfwWindow()), &ui);
	glfwSetCharCallback(static_cast<GLFWwindow*>(window.glfwWindow()),
		[](GLFWwindow* win, unsigned int cp) {
			auto* u = static_cast<UISubsystem*>(glfwGetWindowUserPointer(win));
			u->inputChar(static_cast<char>(cp));
		});

	// CRT layer: chromatic aberration + scanlines, implemented as an IPostEffect (PixelPostEffect).
	// Pre-tone-map: reads the HDR colour from the previous layer and returns the filtered colour.
	static const char* g_CrtPS = R"(
Texture2D<float4> g_Input : register(t0);
SamplerState      g_Input_sampler : register(s0);
struct PSIn { float4 Pos : SV_POSITION; float2 UV : TEXCOORD0; };
float4 main(PSIn i) : SV_TARGET {
	// Chromatic aberration: sample R/G/B at slightly different UV offsets.
	float2 d = (i.UV - 0.5) * 0.015;
	float r = g_Input.Sample(g_Input_sampler, i.UV + d).r;
	float g = g_Input.Sample(g_Input_sampler, i.UV).g;
	float b = g_Input.Sample(g_Input_sampler, i.UV - d).b;
	float3 c = float3(r, g, b);
	// Scanlines.
	c *= sin(i.UV.y * 800.0) * 0.03 + 0.97;
	return float4(c, 1.0);
}
)";

	// CRT as a post-process layer (IPostEffect): the shader only sees the colour it is handed.
	auto crtEffect = std::make_unique<PostProcess::PixelPostEffect>("CRT", g_CrtPS);
	crtEffect->attachToRenderer(&renderer);
	if (auto cr = crtEffect->initialize(); cr.isErr()) EError("CRT effect: initialisation failed");
	PostProcess::PixelPostEffect* crt = crtEffect.get();
	postProcess.stack().add(std::move(crtEffect));
	bool crtEnabled = true;
	// Bloom as a post-process layer: bright pass + separable Gaussian blur + additive composite.
	// Inserted before the CRT layer: layers only see the colour they are handed.
	auto bloomEffect = std::make_unique<PostProcess::BloomEffect>();
	bloomEffect->attachToRenderer(&renderer);
	bloomEffect->setThreshold(ppCfg.bloom.threshold);
	bloomEffect->setIntensity(ppCfg.bloom.intensity);
	bloomEffect->setRadius(ppCfg.bloom.radius);
	bloomEffect->setEnabled(ppCfg.bloom.enabled);
	if (auto br = bloomEffect->initialize(); br.isErr()) EError("Bloom effect: initialisation failed");
	PostProcess::BloomEffect* bloom = bloomEffect.get();
	postProcess.stack().insert(0, std::move(bloomEffect));

	// --- Camera ---
	FlyCamera fly;
	UInt32 ww = 1280, wh = 720;
	window.getFramebufferSize(ww, wh);
	postProcess.resize(ww, wh);
	auto camHandle = renderer.createCamera(fly.toDesc(ww, wh));
	if (camHandle.isOk()) renderer.setActiveCamera(camHandle.value());

	// --- Lighting ---
	LightHandle sunHandle;
	F32 sunYaw = -30.0f, sunPitch = 45.0f;
	{
		Vec3 sunDir = Vec3(cos(glm::radians(sunYaw)) * cos(glm::radians(sunPitch)),
			-sin(glm::radians(sunPitch)),
			sin(glm::radians(sunYaw)) * cos(glm::radians(sunPitch)));
		LightDesc sun; sun.type = LightType::Directional; sun.color = Vec3(1.0f, 0.98f, 0.9f); sun.intensity = 1.0f;
		sun.dir = glm::normalize(sunDir);
		auto r = renderer.createLight(sun); if (r.isOk()) sunHandle = r.value();
	}

	// A local light for testing the volumetric scattering: a point light by default, switchable
	// to a spot, placed next to the wall and movable from the DebugUI. Without one there is
	// nothing for a point/spot light's fog halo to come from.
	LightHandle testLightHandle;
	LightDesc  testLight;
	{
		testLight.type = LightType::Point;
		testLight.color = Vec3(1.0f, 0.55f, 0.18f);
		testLight.intensity = 12.0f;
		testLight.pos = Vec3(20.0f, -16.0f, 24.0f);
		testLight.range = 20.0f;
		testLight.dir = Vec3(0.0f, -1.0f, 0.0f);
		// Cone angles as cosines: innerCone must stay *above* outerCone, or the shader's
		// (ca - outer) / (inner - outer) term inverts the falloff.
		testLight.innerCone = cosf(glm::radians(16.0f));
		testLight.outerCone = cosf(glm::radians(25.0f));
		if (auto lr = renderer.createLight(testLight); lr.isOk()) testLightHandle = lr.value();
	}
	// ---- tiled lighting test: 20 point lights on a grid (the old cap was 8) ------------
	// Created on first enable only: while off they cost nothing (no extra per-tile or per-froxel
	// light work); the default is off so the baseline scene stays as it was.
	const int kExtraCols = 5;
	const int kExtraRows = 4;
	Vector<LightHandle> extraLightHandles;
	Vector<LightDesc> extraLightDescs;
	bool extraLightsEnabled = false;
	// ---- rectangular area light demo (representative-point shading) ----
	LightHandle areaLightHandle;
	LightDesc areaLight;
	{
		areaLight.type = LightType::Rect;
		areaLight.color = Vec3(0.65f, 0.8f, 1.0f);
		areaLight.intensity = 5.0f;
		areaLight.pos = Vec3(12.0f, -11.0f, 16.0f);
		areaLight.dir = Vec3(0.0f, 1.0f, 0.0f);   // emits along -dir = straight down
		areaLight.range = 18.0f;
		areaLight.areaWidth = 4.0f;
		areaLight.areaHeight = 2.5f;
		if (auto ar = renderer.createLight(areaLight); ar.isOk()) areaLightHandle = ar.value();
	}
	bool areaLightEnabled = true;
	float areaLightIntensity = 5.0f;
	// State the DebugUI edits; applied to the light and its marker every frame.
	bool testLightEnabled = true;
	bool testLightSpot = true; // a spot by default: its cone has a shadow map
	bool testLightOrbit = true;
	Vec3 testLightPos = Vec3(20.0f, -16.0f, 24.0f);
	F32  testLightIntensity = 12.0f;
	F32  testLightRange = 20.0f;
	F32  testLightCone = 25.0f; // outer half-angle of the spot, in degrees
	Vec3 testLightColor = Vec3(1.0f, 0.55f, 0.18f);

	// --- Shadows ---
	ShadowSubsystem shadow;
	VolumetricSubsystem volumetric;
	PostProcess::TemporalAAEffect* taaEffect = nullptr;
	PostProcess::PostFXShared postFX; // shared by TAA and SSAO
	shadow.attachToRenderer(&renderer);
	shadow.setConfig(ShadowConfig{ .enabled = true, .resolution = 8192, .numCascades = 4, .partitioning = 0.95f });
	shadow.initialize();
	// V1 of the volumetric plan: single-scattering height fog with shadowed sun shafts.
	// Starts disabled; the DebugUI section below owns the parameters.
	volumetric.attachToRenderer(&renderer);
	volumetric.setConfig(VolumetricConfig{ .enabled = false });
	volumetric.initialize();
	// Temporal anti-aliasing on top of DiligentFX: on by default so the resolve can be judged
	// directly; the DebugUI toggle turns it back off (which also zeroes the jitter).
	postFX.initialize(&renderer);
	// SSAO as a post-process layer: DiligentFX SSAO + own multiply composite (stack: SSAO -> Bloom -> CRT).
	auto ssaoFx = std::make_unique<PostProcess::SsaoEffect>();
	ssaoFx->attachToRenderer(&renderer);
	ssaoFx->setPostFX(&postFX);
	ssaoFx->setEnabled(true);
	ssaoFx->setStrength(1.0f);
	ssaoFx->setRadius(1.0f);
	if (auto sr = ssaoFx->initialize(); sr.isErr()) EError("SSAO effect: initialisation failed");
	PostProcess::SsaoEffect* ssaoEffect = ssaoFx.get();
	postProcess.stack().insert(0, std::move(ssaoFx));
	// SSR as a post-process layer (stack: SSAO -> SSR -> Bloom -> CRT).
	auto ssrFx = std::make_unique<PostProcess::SsrEffect>();
	ssrFx->attachToRenderer(&renderer);
	ssrFx->setPostFX(&postFX);
	ssrFx->setEnabled(true);
	ssrFx->setStrength(0.75f);
	ssrFx->setRoughnessThreshold(0.2f);
	ssrFx->initialize();
	PostProcess::SsrEffect* ssrEffect = ssrFx.get();
	postProcess.stack().insert(1, std::move(ssrFx));
	// SSGI as a post-process layer (stack: SSAO -> SSR -> SSGI -> Bloom -> CRT).
	auto ssgiFx = std::make_unique<PostProcess::SsgiEffect>();
	ssgiFx->attachToRenderer(&renderer);
	ssgiFx->setPostFX(&postFX);
	ssgiFx->setEnabled(true);
	ssgiFx->setStrength(0.35f);
	ssgiFx->setRadius(4.0f);
	ssgiFx->initialize();
	PostProcess::SsgiEffect* ssgiEffect = ssgiFx.get();
	postProcess.stack().insert(2, std::move(ssgiFx));
	// DOF as a post-process layer (stack: SSAO -> SSR -> SSGI -> DOF -> Bloom -> CRT).
	auto dofFx = std::make_unique<PostProcess::DofEffect>();
	dofFx->attachToRenderer(&renderer);
	dofFx->setPostFX(&postFX);
	dofFx->setEnabled(false);
	dofFx->setFocusDistance(8.0f);
	dofFx->setFStop(2.8f);
	dofFx->setFocalLength(50.0f);
	dofFx->setMaxCircleOfConfusion(0.01f);
	dofFx->initialize();
	PostProcess::DofEffect* dofEffect = dofFx.get();
	postProcess.stack().insert(3, std::move(dofFx));
	// TAA as a post-process layer, inserted FIRST: it resolves the HDR scene before everything else
	// (stack: TAA -> SSAO -> SSR -> SSGI -> DOF -> Bloom -> CRT). The chain still calls its
	// prepare()/postFX()/motionVectorSRV() (shared context + motion vectors for SSAO/SSR/SSGI).
	auto taaFx = std::make_unique<PostProcess::TemporalAAEffect>();
	taaFx->attachToRenderer(&renderer);
	taaFx->setStability(0.9f);
	taaFx->setEnabled(kEnableTAA);
	taaFx->initialize();
	taaFx->setPostFX(&postFX);
	taaEffect = taaFx.get();
	postProcess.stack().insert(0, std::move(taaFx));

	// Terminal layer: tone map (+ auto exposure) reads the colour produced by the layer before it.
	postProcess.stack().add(std::make_unique<PostProcess::ToneMapEffect>(&postProcess));
	// Frame context for the shared DiligentFX context + world normals (was PostFXChain).
	postProcess.setFrameContext(&renderer, taaEffect, dofEffect);

	// --- Compute ---
	ComputeSubsystem compute;
	compute.attachToRenderer(&renderer);
	compute.initialize();

	// --- Ray tracing (hybrid, M3) ---
	RayTracingSubsystem rayTracing;
	rayTracing.attachToRenderer(&renderer);
	// --- NRD denoiser (REBLUR, GPU compute) ---
	DenoisingSubsystem denoising;
	denoising.attachToRenderer(&renderer);
	// --- Mesh shader (GPU-driven amplification + mesh pipeline, LOD) ---
	MeshShaderSubsystem meshShader;
	meshShader.attachToRenderer(&renderer);
	bool hybridRT = false; // F9 toggles between rasterization and hybrid ray tracing
	UInt32 rtDrawMode = 0; // compose debug mode (0=shaded ... 8=metallic)
	UInt32 rtShadowPCF = 4; // PCF shadow samples (1..16)
	F32 rtAoRadius = 1.5f;   // AO ray length
	UInt32 rtAoSamples = 4;  // AO rays per pixel (0 = off)
	F32 rtLightSize = 0.05f; // PCSS light size (0 = fixed-cone PCF)
	F32 rtReflectionBlur = 0.7f; // GGX reflection spread scale (0 = mirror, 1 = full roughness)
	UInt32 rtMaxBounces = 1;     // max reflection bounces (0 = single, 1 = two-bounce)
	F32 rtBounceRoughness = 1.0f; // second-bounce roughness threshold (1.0 = force all surfaces)
	bool rtDenoise = true;       // temporal + spatial denoiser (SVGF-lite) / OIDN GPU path
	F32 rtDenoiseStrength = 0.9f; // temporal history weight (0 = off, 1 = full history)
	bool rtOIDNAsync = true;     // OIDN async pipeline (1-frame latency) vs sync (0 latency)
	int  rtDenoiserSel = 0;      // 0 = Auto, 1 = NRD, 2 = OIDN, 3 = Temporal
	bool msTestGrid = false;     // M1 mesh shader test grid (GPU-driven AS/MS pipeline)
	bool msFrustumCull = true;   // toggle frustum culling in the test amplification shader
	bool msFurinaScene = true;  // M2: draw the 1000 Furina bodies through the mesh shader path
	bool msMeshesRegistered = false;
	// Index ranges into the registered mesh list, one per scene object type.
	UInt32 msTerrIdx = 0, msTerrCount = 0, msWallIdx = 0, msWallCount = 0;
	UInt32 msCubeIdx = 0, msCubeCount = 0, msFurinaIdx = 0, msFurinaCount = 0;
	UInt32 msMeshCount = 0, msGroupCount = 0;
	Vector<MeshHandle> msRegisteredMeshes;
	// Appends one instanced draw group for a mesh range (no-op when empty).
	auto msAddGroup = [&](Vector<MeshShaderSubsystem::MeshDrawGroup>& groups, UInt32 idx, UInt32 count, Vector<Mat4> instances) {
		if (count == 0 || instances.empty()) return;
		MeshShaderSubsystem::MeshDrawGroup g;
		g.meshIds.resize(count);
		for (UInt32 i = 0; i < count; ++i) g.meshIds[i] = idx + i;
		g.instanceMatrices = std::move(instances);
		groups.push_back(std::move(g));
		};
	F32  msLodScale = 0.25f;      // M3: LOD selection threshold, in pixels of projected error
	F32  msInstBudget = 1000.0f;   // debug: instance cap for the mesh shader scene (start small - opening at 1000 TDRs the GPU)
	F32  msClusterBudget = 262144.0f; // hard cap on cluster mesh groups dispatched per frame
	int  msDebugTri = 0;         // MS diagnostic: 0 = off, 1 = fixed triangle, 2 = albedo only
	int  msMeshFilter = 5;       // MS diagnostic: 0..4 = only that mesh, >4 = all
	UInt32 rtReflectionSamples = 8;
	// Floor of the reflection ray budget once a pixel's temporal history has converged
	// (1.0 = no temporal budgeting, i.e. every pixel pays the full lobe-width budget).
	F32  rtMinRaysFraction = 0.35f;
	F32 rtReflectionCone = 1.0f;    // ray-cone prefilter strength (0 = offset-free LOD0 sampling, 1 = lobe-matched mip)
	UInt32 rtReflectionShadowPCF = 1; // shadow rays per reflection hit (1 = single ray; >1 = PCSS+PCF)
	float rtResScale = 0.5f; // RT resolution scale (0.5 / 1.0)
	bool rtResAuto = true;   // auto-pick the scale from the distance to the nearest object
	TextureHandle gbufColor, gbufNormal, gbufEmissive, gbufDepth, rtTex;
	// RT-resolution albedo/normal written by the RT shader for the denoiser.
	TextureHandle rtAlbedo, rtNormal;
	// Single-sample resolve targets for the MSAA G-buffer (read by RT/compose).
	TextureHandle resColor, resNormal, resEmissive, resDepth;
	// (Re)create the ray traced output texture at the current rtResScale.
	// RGBA32F: the Open Image Denoise GPU path consumes 32-bit float images
	// (OIDN has no 16-bit format), so the shared buffers and the output match.
	// rtAlbedo/rtNormal are the RT-resolution albedo/normal the RT shader writes
	// for the denoiser (same size as rtTex).
	auto createRTTex = [&](UInt32 w, UInt32 h) {
		renderer.destroyTexture(rtTex);
		renderer.destroyTexture(rtAlbedo);
		renderer.destroyTexture(rtNormal);
		rtTex = rtAlbedo = rtNormal = TextureHandle{};
		TextureDesc td;
		td.fmt = TextureFormat::RGBA32_Float; td.asDepthStencil = false; td.asUAV = true;
		td.w = std::max<UInt32>(1, (UInt32)(w * rtResScale));
		td.h = std::max<UInt32>(1, (UInt32)(h * rtResScale));
		if (auto r = renderer.createTexture(td); r.isOk()) rtTex = r.value();
		if (auto r = renderer.createTexture(td); r.isOk()) rtAlbedo = r.value();
		if (auto r = renderer.createTexture(td); r.isOk()) rtNormal = r.value();
		};
	// (Re)create the window-sized G-buffer (always full resolution) + RT output.
	// The G-buffer targets are MSAA (same sample count as the renderer, so the
	// hybrid path gets real antialiasing at geometry edges); the RT trace and
	// compose passes read their single-sample resolves.
	auto createGBufferTextures = [&](UInt32 w, UInt32 h) {
		renderer.destroyTexture(gbufColor);
		renderer.destroyTexture(gbufNormal);
		renderer.destroyTexture(gbufEmissive);
		renderer.destroyTexture(gbufDepth);
		renderer.destroyTexture(resColor);
		renderer.destroyTexture(resNormal);
		renderer.destroyTexture(resEmissive);
		renderer.destroyTexture(resDepth);
		gbufColor = gbufNormal = gbufEmissive = gbufDepth = TextureHandle{};
		resColor = resNormal = resEmissive = resDepth = TextureHandle{};
		const UInt8 ms = renderer.msaaSamples();
		TextureDesc td;
		td.w = w; td.h = h; td.fmt = TextureFormat::RGBA8_UNorm_SRGB; td.asRenderTarget = true;
		td.sampleCount = ms;
		if (auto r = renderer.createTexture(td); r.isOk()) gbufColor = r.value();
		td.fmt = TextureFormat::RGBA16_Float;
		if (auto r = renderer.createTexture(td); r.isOk()) gbufNormal = r.value();
		if (auto r = renderer.createTexture(td); r.isOk()) gbufEmissive = r.value();
		td.fmt = TextureFormat::D32_Float; td.asRenderTarget = false; td.asDepthStencil = true;
		if (auto r = renderer.createTexture(td); r.isOk()) gbufDepth = r.value();
		// Single-sample resolve targets. Color/normal are RGBA32F (OIDN consumes
		// 32-bit float images; the resolve decodes the sRGB MSAA color to linear);
		// emissive stays RGBA16F; depth is R32F because a depth format cannot be
		// a UAV (the resolve writes the min depth).
		td.asDepthStencil = false; td.asRenderTarget = false; td.asUAV = true; td.sampleCount = 1;
		td.fmt = TextureFormat::RGBA32_Float;
		if (auto r = renderer.createTexture(td); r.isOk()) resColor = r.value();
		if (auto r = renderer.createTexture(td); r.isOk()) resNormal = r.value();
		td.fmt = TextureFormat::RGBA16_Float;
		if (auto r = renderer.createTexture(td); r.isOk()) resEmissive = r.value();
		td.fmt = TextureFormat::R32_Float;
		if (auto r = renderer.createTexture(td); r.isOk()) resDepth = r.value();
		createRTTex(w, h);
		};
	{
		if (renderer.supportsInlineRayTracing()) {
			auto r = rayTracing.initialize();
			if (r.isErr()) { EError("RayTracing init failed: {}", ToString(r.error())); }
			auto dr = denoising.initialize();
			if (dr.isErr()) { EError("Denoising init failed: {}", ToString(dr.error())); }
		}
		else {
			EInfo("Hybrid ray tracing disabled: device does not support inline ray tracing.");
		}
		createGBufferTextures(fw, fh);
	}
	{
		auto msr = meshShader.initialize();
		if (msr.isErr()) {
			// Expected when the device lacks mesh shader support; the DebugUI
			// shows the actual state (supported / disabled).
			if (!renderer.supportsMeshShaders()) EInfo("Mesh shaders: device does not support them - path disabled.");
			else EError("MeshShader init failed: {}", ToString(msr.error()));
		}
	}

	// ---- Render pipeline ----
	// Owns the entire frame as an explicit pass graph: shadows, geometry
	// submission and the frame tail. There is no inline fallback path any more,
	// so a build failure means nothing gets drawn and is reported loudly.
	RenderPipelineContext rpContext;
	JobExecutor rpExecutor{ jobs };
	Uptr<RenderPipeline> renderPipeline;
	{
		rpContext.renderer = &renderer;
		rpContext.shadow = &shadow;
		rpContext.meshShader = &meshShader;
		rpContext.rayTracing = &rayTracing;
		rpContext.denoising = &denoising;
		rpContext.volumetric = &volumetric;
		rpContext.taa = taaEffect;
		rpContext.ssr = ssrEffect;
		rpContext.postProcess = &postProcess;
		rpContext.ui = &ui;
		rpContext.debugUI = &debugUI;
		renderPipeline = std::make_unique<RenderPipeline>(rpExecutor, rpContext, "DemoFrame");
		if (!renderPipeline->isBuilt()) {
			EError("RenderPipeline: the pass graph failed to build; the pipeline path is unavailable.");
			renderPipeline.reset();
		}
		else {
			EInfo("RenderPipeline ready:\n{}", renderPipeline->describe());
		}
	}

	// ---- Emissive showcase: a self-illuminated cube that glows in the direct
	// view and appears lit inside ray traced reflections. ----
	MeshHandle emissiveCubeMesh;
	MaterialHandle emissiveCubeMat;
	static const Transform emissiveCubeTf{ .position = Vec3(0.0f, 2.5f, 4.0f) };
	{
		MaterialDesc mat;
		mat.name = "EmissiveLamp";
		mat.baseColorFactor = Vec4(0.92f, 0.92f, 0.86f, 1.0f);
		mat.metallicFactor = 0.0f;
		mat.roughnessFactor = 0.35f;
		mat.emissiveFactor = Vec3(2.6f, 1.0f, 0.2f); // warm lamp glow (HDR > 1)
		auto cr = renderer.createMaterial(mat, renderer.defaultPSO());
		if (cr.isOk()) emissiveCubeMat = cr.value();

		auto makeCube = [&](F32 s) -> MeshDesc {
			MeshDesc md;
			auto pushFace = [&](Vec3 n, Vec3 u, Vec3 v) {
				UInt32 base = (UInt32)md.vertices.size();
				for (int i = 0; i < 4; ++i) {
					F32 uu = (i == 1 || i == 2) ? 1.0f : 0.0f;
					F32 vv = (i == 2 || i == 3) ? 1.0f : 0.0f;
					Vertex vert;
					vert.position = (n * 0.5f + u * (uu - 0.5f) + v * (vv - 0.5f)) * s;
					vert.normal = n;
					vert.texCoord = Vec2(uu, vv);
					vert.tangent = Vec4(u, 1.0f);
					md.vertices.push_back(vert);
				}
				UInt32 idx[6] = { base, base + 1, base + 2, base, base + 2, base + 3 };
				for (UInt32 k = 0; k < 6; ++k) md.indices.push_back(idx[k]);
				};
			// u x v == n keeps the CCW (front-facing) winding used by the renderer
			// and by the RT ray queries (back-face culling).
			pushFace(Vec3(1, 0, 0), Vec3(0, 0, -1), Vec3(0, 1, 0));
			pushFace(Vec3(-1, 0, 0), Vec3(0, 0, 1), Vec3(0, 1, 0));
			pushFace(Vec3(0, 1, 0), Vec3(1, 0, 0), Vec3(0, 0, -1));
			pushFace(Vec3(0, -1, 0), Vec3(1, 0, 0), Vec3(0, 0, 1));
			pushFace(Vec3(0, 0, 1), Vec3(1, 0, 0), Vec3(0, 1, 0));
			pushFace(Vec3(0, 0, -1), Vec3(-1, 0, 0), Vec3(0, 1, 0));
			SubMesh sub; sub.indexOffset = 0; sub.indexCount = (UInt32)md.indices.size(); sub.vertexOffset = 0;
			sub.material = emissiveCubeMat;
			md.subMeshes.push_back(sub);
			return md;
			};
		MeshDesc md = makeCube(1.2f);
		auto mr = renderer.createMesh(md);
		if (mr.isOk()) emissiveCubeMesh = mr.value();
	}

	// GPU culling buffers
	ComputeBuf cullInstBuf = compute.createStructuredBuffer(1000, sizeof(CullingInstance), true);
	ComputeBuf cullVisBuf = compute.createStructuredBuffer(1000, sizeof(UInt32), true);
	ComputeBuf cullCBBuf = compute.createConstantBuffer(sizeof(FrustumPlanes) + sizeof(UInt32) * 8, true);
	ComputeBuf cullStgBuf = compute.createStagingBuffer(1000 * sizeof(UInt32));
	Vector<UInt32> visibleFlags(1000, 1);

	// Indirect draw buffers (kept for future use)
	ComputeBuf worldMatBuf = compute.createStructuredBuffer(1000, sizeof(Mat4), false);
	ComputeBuf indicesBuf = compute.createStructuredBuffer(1000, sizeof(UInt32), true);
	ComputeBuf argsBuf = compute.createIndirectArgsBuffer(8);
	ComputeBuf counterBuf = compute.createStructuredBuffer(1, sizeof(UInt32), true);
	ComputeSRV wmSRV = compute.getBufferSRV(worldMatBuf);
	ComputeSRV idxSRV = compute.getBufferSRV(indicesBuf);
	// Shadow pass: the compacted list above is culled against the *camera*, so reusing it
	// for shadow casting drops every caster that left the view and its shadow vanishes as
	// the camera approaches. These give the shadow pass every instance instead: an identity
	// index list plus arguments whose instanceCount covers all of them.
	ComputeBuf identityIdxBuf = compute.createStructuredBuffer(1000, sizeof(UInt32), true);
	ComputeBuf shadowArgsBuf = compute.createIndirectArgsBuffer(8);
	ComputeSRV identityIdxSRV = compute.getBufferSRV(identityIdxBuf);
	{
		Vector<UInt32> identity(1000);
		for (UInt32 i = 0; i < 1000; ++i) identity[i] = i;
		compute.updateBuffer(identityIdxBuf, identity.data(), static_cast<UInt32>(identity.size() * sizeof(UInt32)));
	}

	// Skybox with cubemap from 6 face images
	TextureHandle skyCubeTexHandle;
	// Skybox state shared between the renderer and the ray tracer (reflections).
	static int s_skyMode = 0;
	bool hiZEnabled = true;
	float cullSphereRadius = 0.8f;   // bounding-sphere radius used by both the frustum and Hi-Z tests
	float hiZMarginPx = 1.0f;        // Hi-Z test margin in screen pixels
	static Vec4 s_skyCorners[8] = {
		Vec4(0.3f, 0.5f, 0.9f, 1), Vec4(0.4f, 0.55f, 0.95f, 1),
		Vec4(0.4f, 0.55f, 0.95f, 1), Vec4(0.3f, 0.5f, 0.9f, 1),
		Vec4(0.5f, 0.55f, 0.6f, 1), Vec4(0.5f, 0.55f, 0.6f, 1),
		Vec4(0.5f, 0.55f, 0.6f, 1), Vec4(0.5f, 0.55f, 0.6f, 1),
	};
	{
		RenderSubsystem::CubemapFace skyFaces[6] = {
			{ loadImage(ERes("skybox/right.png")), false, true },
			{ loadImage(ERes("skybox/back.png")), false, true },
			{ loadImage(ERes("skybox/top.png")), false, true },
			{ loadImage(ERes("skybox/bottom.png")), false, true },
			{ loadImage(ERes("skybox/front.png")), false, true },
			{ loadImage(ERes("skybox/left.png")), false, true },
		};
		auto cr = renderer.createCubemapTexture(skyFaces);
		if (cr.isOk()) {
			skyCubeTexHandle = cr.value();
			RenderSubsystem::SkyboxDesc sd; sd.skyCubeTex = skyCubeTexHandle;
			renderer.setSkybox(sd);
			EInfo("Skybox: cubemap loaded from skybox/");
		}
	}

	PSOHandle pso;
	{ PipelineStateDesc pd; pd.name = "DemoPSO"; auto r = renderer.createPipelineState(pd); if (r.isOk()) pso = r.value(); }

	std::atomic<bool> modelLoadCompleted{ false };
	Object modelObj;
	jobs.registerObject(modelObj);
	jobs.subscribe<JobCompletedEvent>(modelObj, [&](const JobCompletedEvent& e) {
		if (e.owner != modelObj.guid()) {
			return;
		}
		EInfo("Model loaded and took {} ms!", (F32)e.durationNs / 1000000.0f);
		modelLoadCompleted.store(true, std::memory_order_release);
		});
	jobs.subscribe<JobFailedEvent>(modelObj, [&](const JobFailedEvent& e) {
		if (e.owner != modelObj.guid()) {
			return;
		}
		EError("Model loaded failed!");
		});
	auto mh = renderer.loadModelAsync(ERes("Furina.glb"), modelObj, jobs);
	if (mh.isErr()) {
		EError("Model load failed.");
	}
	Vector<MeshHandle> model{};

	// --- Physics ---
	PhysicsWorldSubsystem physicsWorld;
	physicsWorld.initialize(PhysicsWorldDesc{});

	PhysicsBodySubsystem physicsBodies;
	physicsBodies.initialize();
	physicsBodies.attachToWorld(&physicsWorld);

	// --- Audio ---
	AudioSubsystem audio;
	audio.initialize();

	// Collision audio: any dynamic<->tatic contact plays Collision.wav at contact point
	Object physicsObj;
	physicsWorld.registerObject(physicsObj);
	auto subId = physicsWorld.subscribe<PhysicsContactEvent>(physicsObj, [&](const PhysicsContactEvent& e) {
		if (!e.pair.aIsStatic && !e.pair.bIsStatic) return;
		if (e.pair.aIsStatic && e.pair.bIsStatic) return;
		audio.playFile(ERes("Collision.wav"), e.pair.position, 1.0f);
		});

	audio.bindScene(physicsWorld.scene());

	// --- AdaptiveMusic (extension) ---
	static const char* g_AdaptiveScript = R"(
; EnderEngine AdaptiveMusic demo script
PLAY TRACK intro VOL 0.8 FADEIN SEC 2
WAIT TRACK intro
;PLAY TRACK mid VOL 0.7 FADEIN SEC 3
;WAIT TRACK mid FADE
RANDOM climax1 climax2 climax3
climax1:
FADE OUT TRACK mid SEC 3
PLAY TRACK climax1 VOL 0.9 FADEIN SEC 2
WAIT TRACK climax1 FADE
WAIT TRACK climax1
PLAY TRACK end VOL 0.8 FADEIN SEC 2
WAIT TRACK end
HALT
climax2:
FADE OUT TRACK mid SEC 3
PLAY TRACK climax2 VOL 0.9 FADEIN SEC 2
WAIT TRACK climax2 FADE
WAIT TRACK climax2
PLAY TRACK end VOL 0.8 FADEIN SEC 2
WAIT TRACK end
HALT
climax3:
FADE OUT TRACK mid SEC 3
PLAY TRACK climax3 VOL 0.9 FADEIN SEC 2
WAIT TRACK climax3 FADE
WAIT TRACK climax3
PLAY TRACK end VOL 0.8 FADEIN SEC 2
WAIT TRACK end
HALT
)";

	Player musicPlayer;
	HighLevelController musicCtl;
	musicCtl.attachPlayer(&musicPlayer);
	if (!musicPlayer.initialize()) {
		EError("Player initialization failed");
	}

	TrackHandle introH = InvalidTrackHandle, midH = InvalidTrackHandle,
		c1H = InvalidTrackHandle, c2H = InvalidTrackHandle, c3H = InvalidTrackHandle, endH = InvalidTrackHandle;
	auto bindClip = [&](const char* name, const ResPath& path, TrackHandle& out) {
		auto clip = audio.decode(path);
		if (clip.isErr()) { EError("Failed to decode {}: {}", path.string(), ToString(clip.error())); return; }
		out = musicPlayer.addTrack(clip.value());
		musicCtl.bindTrack(name, out);
		const auto& ac = clip.value();
		F32 dur = (ac.channels > 0 && ac.sampleRate > 0)
			? (F32)ac.samples.size() / (F32)(ac.channels * ac.sampleRate) : 0.0f;
		EInfo("Track '{}' bound as {} ({}s)", name, out, dur);
		};
	bindClip("intro", ERes("bgm/Intro.wav"), introH);
	bindClip("mid", ERes("bgm/Mid.wav"), midH);
	bindClip("climax1", ERes("bgm/Climax1.wav"), c1H);
	bindClip("climax2", ERes("bgm/Climax2.wav"), c2H);
	bindClip("climax3", ERes("bgm/Climax3.wav"), c3H);
	bindClip("end", ERes("bgm/End.wav"), endH);

	HighLevelController::CompileError amErr;
	if (!musicCtl.compile(g_AdaptiveScript, &amErr)) {
		EError("Script compile failed at line {}: {}", amErr.lineNum, amErr.message);
	}
	else {
		musicCtl.start();
		EInfo("Script started");
	}

	// Bind camera to physics (collider capsule, no gravity)
	fly.bindPhysics(physicsBodies);

	// 1000 physics bodies at 10x10x10 grid with random rotations
	auto transv = Vector<Transform>(1000, Transform{});
	Vector<RigidBodyHandle> physHandles;
	physHandles.reserve(1000);
	{
		std::random_device rd;
		std::mt19937 gen(rd());
		std::uniform_real_distribution<F32> angleDist(0.0f, glm::two_pi<F32>());
		std::uniform_real_distribution<F32> axisDist(-1.0f, 1.0f);

		for (UInt16 x = 0; x < 10; x++) {
			for (UInt16 y = 0; y < 10; y++) {
				for (UInt16 z = 0; z < 10; z++) {
					RigidBodyDesc rd;
					rd.type = RigidBodyType::Dynamic;
					rd.position = Vec3(x * 2, y * 2 + 2, z * 2);
					rd.mass = 1.0f;
					rd.linearDamping = 0.1f;
					// Random rotation
					Vec3 axis = glm::normalize(Vec3(axisDist(gen), axisDist(gen), axisDist(gen)));
					rd.rotation = glm::angleAxis(angleDist(gen), axis);

					Transform trans;
					trans.position = rd.position;
					trans.rotation = rd.rotation;

					auto h = physicsBodies.createRigidBody(rd);
					ColliderDesc cd;
					cd.shape = ColliderShape::Capsule;
					cd.radius = 0.3f;
					cd.height = 1.7f;
					cd.localRot = glm::angleAxis(glm::radians(90.0f), Vec3(0, 0, 1));
					physicsBodies.createCollider(h, cd);
					physHandles.push_back(h);
					transv[z + y * 10 + x * 100] = trans;
				}
			}
		}
	}

	// --- Ground ---
	std::atomic<bool> terrianLoadCompleted{ false };
	Object terrianObj;
	jobs.registerObject(terrianObj);
	jobs.subscribe<JobCompletedEvent>(terrianObj, [&](const JobCompletedEvent& e) {
		if (terrianObj.guid() != e.owner) { return; }
		terrianLoadCompleted.store(true, std::memory_order_release);
		});
	jobs.subscribe<JobFailedEvent>(terrianObj, [&](const JobFailedEvent& e) {
		EError("Terrian loaded failed!");
		});
	auto terrianmh = renderer.loadModelAsync(ERes("Terrian.glb"), terrianObj, jobs);
	if (terrianmh.isErr()) {
		EError("Terrian loaded failed!");
	}
	Vector<MeshHandle> terrian;

	// --- Wall ---
	std::atomic<bool> wallLoadCompleted{ false };
	Object wallObj;
	jobs.registerObject(wallObj);
	jobs.subscribe<JobCompletedEvent>(wallObj, [&](const JobCompletedEvent& e) {
		if (wallObj.guid() != e.owner) { return; }
		wallLoadCompleted.store(true, std::memory_order_release);
		});
	jobs.subscribe<JobFailedEvent>(wallObj, [&](const JobFailedEvent& e) {
		if (wallObj.guid() != e.owner) { return; }
		EError("Model wall loaded failed: {}", ToString(e.error));
		});
	auto wallmh = renderer.loadModelAsync(ERes("Wall.glb"), wallObj, jobs);
	if (wallmh.isErr()) {
		EError("Model wall loaded failed: {}", ToString(wallmh.error()));
	}
	Vector<MeshHandle> wall;

	// --- Font ---
	FontData font = loadFont(ERes("msyh.ttc"), 24.0f, renderer.getDevice(), CharSet::ASCII | CharSet::CJK);

	// --- Layers ---
	UILayer hud;
	hud.name = "HUD";
	hud.bgColor = Vec4(0, 0, 0, 0);

	UILayer menu;
	menu.name = "Menu";
	menu.bgColor = Vec4(0.1f, 0.1f, 0.2f, 0.3f);
	menu.afterPostProcess = true;

	// --- UI ---
	using namespace ::Localization::Generated;
	UIButton button;
	UIButton button2;
	UIPicture picture;
	UICrosshair crosshair;
	crosshair.style = CrosshairStyle::Outline;
	crosshair.radius = 4.0f;
	crosshair.thickness = 1.0f;
	ui.setCrosshair(&crosshair);
	jobs.registerObject(button2);
	hud.addControl(&button);
	ui.pushLayer(hud);
	UIElementDesc btndesc;
	btndesc.anchor = UIAnchor::TopRight;
	btndesc.color = Vec4(0.8f, 0.3f, 0.3f, 0.7f);
	btndesc.position = Vec2(-10.0f, 10.0f);
	btndesc.size = Vec2(150.0f, 100.0f);
	button.desc = btndesc;
	button.label = Ui::Hud::ExitButton;
	button.fontSRV = font.atlasSRV;
	button.fontData = &font;
	ui.subscribe<UIClickEvent>(button, [&](const UIClickEvent& e) {
		if (!e.pressed) {
			if (e.control->guid() == button2.guid()) {
				button.label = Ui::Hud::ChangedExitButton;
				ui.popLayer();
			}
			else if (e.control->guid() == button.guid()) {
				ui.pushLayer(menu);
			}
		}
		});
	menu.addControl(&button2);
	UIElementDesc btn2desc;
	btn2desc.anchor = UIAnchor::Center;
	btn2desc.color = Vec4(0.8f, 0.3f, 0.3f, 0.7f);
	btn2desc.position = Vec2(-10.0f, -10.0f);
	btn2desc.size = Vec2(150.0f, 100.0f);
	btn2desc.afterPostProcess = true;
	button2.desc = btn2desc;
	button2.label = Ui::Menu::ConfirmButton;
	button2.fontSRV = font.atlasSRV;
	button2.fontData = &font;
	menu.addControl(&picture);
	UIElementDesc picdesc;
	picdesc.anchor = UIAnchor::BotLeft;
	picdesc.size = Vec2(192.0f, 108.0f);
	picdesc.position = Vec2(10.0f, -10.0f);
	picdesc.afterPostProcess = true;
	picture.desc = picdesc;
	picture.textureSRV = loadTexture(ERes("14.jpg"), renderer.getDevice());

	UITextInput textInput;
	textInput.fontSRV = font.atlasSRV;
	textInput.fontData = &font;
	textInput.fontSize = 20.0f;
	textInput.textColor = Vec4(1, 1, 1, 1);
	UIElementDesc tidesc;
	tidesc.anchor = UIAnchor::Center;
	tidesc.size = Vec2(250.0f, 36.0f);
	tidesc.position = Vec2(0, 40.0f);
	tidesc.afterPostProcess = true;
	textInput.desc = tidesc;
	menu.addControl(&textInput);
	ui.subscribe<UITextSubmitEvent>(textInput, [&](const UITextSubmitEvent& e) {
		EInfo("Text submitted: {}", e.text);
		});

	// --- Debug UI ---
	Object debugUIObj;
	debugUI.registerObject(debugUIObj);
	static UInt32 gpuVisCount = 0;
	static float sunIntensity = 1.0;
	static float sunColorR = 1.0f;
	static float sunColorG = 0.98f;
	static float sunColorB = 0.9f;
	debugUI.subscribe<DebugUIRenderEvent>(debugUIObj, [&](const DebugUIRenderEvent&) {
		{
			debugUI.beginWindow("Environment");
			debugUI.sliderFloat("Sun Intensity", &sunIntensity, 0.1f, 20.0f);
			debugUI.sliderFloat("Sun Color R", &sunColorR, 0, 1.0f);
			debugUI.sliderFloat("Sun Color G", &sunColorG, 0, 1.0f);
			debugUI.sliderFloat("Sun Color B", &sunColorB, 0, 1.0f);
			debugUI.endWindow();
		}
		{
			debugUI.beginWindow("Sky");
			static const char* skyNames[] = { "Day", "Sunset", "Night", "Texture", "Physical" };
			const int kPhysicalMode = skyCubeTexHandle.isValid() ? 4 : 3;
			const int totalModes = kPhysicalMode + 1;
			static float skyPhysTurbidity = 2.0f, skyPhysIntensity = 100.0f, skyPhysRayleigh = 1.0f, skyPhysMieG = 0.76f;
			auto skySunDir = [&]() {
				// sunDir (LightDesc::dir) points TOWARDS the light; the physical sky wants the direction
				// TO the sun, i.e. the negated vector.
				return glm::normalize(Vec3(-cos(glm::radians(sunYaw)) * cos(glm::radians(sunPitch)),
					sin(glm::radians(sunPitch)), -sin(glm::radians(sunYaw)) * cos(glm::radians(sunPitch))));
				};
			auto applyPhysicalSky = [&]() {
				RenderSubsystem::SkyboxDesc psd;
				psd.physicalSky = true;
				psd.sunDir = skySunDir();
				psd.skyIntensity = skyPhysIntensity;
				psd.turbidity = skyPhysTurbidity;
				psd.rayleighScale = skyPhysRayleigh;
				psd.mieAnisotropy = skyPhysMieG;
				renderer.setSkybox(psd);
				};
			if (debugUI.button(fmt::format("Sky: {}", skyNames[s_skyMode]).c_str())) {
				s_skyMode = (s_skyMode + 1) % totalModes;
				if (s_skyMode == kPhysicalMode) {
					applyPhysicalSky();
				}
				else {
					RenderSubsystem::SkyboxDesc sd;
					if (s_skyMode == 3) {
						sd.skyCubeTex = skyCubeTexHandle;
					}
					else if (s_skyMode == 0) {
						// Day: blue top, gray horizon
						for (int i = 0; i < 4; i++) s_skyCorners[i] = Vec4(0.3f + (i & 1) * 0.1f, 0.5f + (i & 2) * 0.05f, 0.9f + ((i >> 1) & 1) * 0.05f, 1);
						for (int i = 4; i < 8; i++) s_skyCorners[i] = Vec4(0.5f, 0.55f, 0.6f, 1);
						memcpy(sd.corners, s_skyCorners, sizeof(s_skyCorners));
					}
					else if (s_skyMode == 1) {
						// Sunset: orange top, dark purple horizon
						for (int i = 0; i < 4; i++) s_skyCorners[i] = Vec4(0.9f, 0.4f + ((i & 2) >> 1) * 0.15f, 0.15f + ((i >> 1) & 1) * 0.1f, 1);
						for (int i = 4; i < 8; i++) s_skyCorners[i] = Vec4(0.3f, 0.15f, 0.25f, 1);
						memcpy(sd.corners, s_skyCorners, sizeof(s_skyCorners));
					}
					else {
						// Night: dark blue top, black bottom
						for (int i = 0; i < 4; i++) s_skyCorners[i] = Vec4(0.05f, 0.05f, 0.2f + (i & 1) * 0.05f, 1);
						for (int i = 4; i < 8; i++) s_skyCorners[i] = Vec4(0.02f, 0.02f, 0.05f, 1);
						memcpy(sd.corners, s_skyCorners, sizeof(s_skyCorners));
					}
					renderer.setSkybox(sd);
				}
			}
			if (s_skyMode == kPhysicalMode) {
				bool ch = false;
				ch |= debugUI.sliderFloat("Sky Turbidity", &skyPhysTurbidity, 0.0f, 12.0f);
				ch |= debugUI.sliderFloat("Sky Intensity", &skyPhysIntensity, 5.0f, 400.0f);
				ch |= debugUI.sliderFloat("Sky Rayleigh", &skyPhysRayleigh, 0.2f, 3.0f);
				ch |= debugUI.sliderFloat("Sky Mie g", &skyPhysMieG, 0.0f, 0.95f);
				if (ch) applyPhysicalSky();
			}
			{
				bool env = renderer.skyIBLEnabled();
				if (debugUI.checkbox("Sky IBL", &env)) renderer.setSkyIBLEnabled(env);
				F32 mipScale = renderer.skyIBLMipScale();
				if (debugUI.sliderFloat("Sky IBL Mips", &mipScale, 0.0f, 3.0f)) renderer.setSkyIBLMipScale(mipScale);
				bool envDebug = renderer.skyIBLDebug();
				if (debugUI.checkbox("Sky IBL Debug", &envDebug)) renderer.setSkyIBLDebug(envDebug);
				// Cube orientation. The reflection direction itself is standard, so a
				// mirrored sky can only come from the face convention: try these three
				// (the Debug mirror ball shows the result immediately) and keep the
				// combination that matches the skybox above the horizon.
				{
					bool flipU = renderer.skyEnvFlipU(), flipV = renderer.skyEnvFlipV(), mirrorY = renderer.skyEnvMirrorY();
					bool changed = false;
					changed |= debugUI.checkbox("Sky Env Flip U", &flipU);
					changed |= debugUI.checkbox("Sky Env Flip V", &flipV);
					changed |= debugUI.checkbox("Sky Env Mirror Y", &mirrorY);
					if (changed) renderer.setSkyEnvFlip(flipU, flipV, mirrorY);
				}
			}
			debugUI.endWindow();
		}
		{
			debugUI.beginWindow("Post-Process");
			bool changed = false;
			checkIfChanged<F32>(ppCfg.toneMap.exposure, changed, [&](F32& v) { debugUI.sliderFloat("Exposure", &v, 0.1f, 5.0f); });
			{
				static const char* kToneMapNames[] = { "None", "Reinhard", "Uncharted2", "ACES" };
				if (debugUI.button(fmt::format("Tone Mapping: {}", kToneMapNames[(UInt32)ppCfg.toneMap.mode & 3u]).c_str())) {
					ppCfg.toneMap.mode = (ToneMapMode)(((UInt8)ppCfg.toneMap.mode + 1) % 4);
					changed = true;
				}
			}
			checkIfChanged<F32>(ppCfg.toneMap.vignette, changed, [&](F32& v) { debugUI.sliderFloat("Vignette", &v, 0, 1.0f); });
			checkIfChanged<F32>(ppCfg.toneMap.saturation, changed, [&](F32& v) { debugUI.sliderFloat("Saturation", &v, 0, 2.0f); });
			checkIfChanged<F32>(ppCfg.toneMap.contrast, changed, [&](F32& v) { debugUI.sliderFloat("Contrast", &v, 0.5f, 2.0f); });
			checkIfChanged<bool>(ppCfg.bloom.enabled, changed, [&](bool& v) { String str = fmt::format("Bloom: {}", v ? "ON" : "OFF"); if (debugUI.button(str.c_str())) { v = !v; } });
			checkIfChanged<F32>(ppCfg.bloom.intensity, changed, [&](F32& v) { debugUI.sliderFloat("Bloom Intensity", &v, 0, 2.0f); });
			checkIfChanged<F32>(ppCfg.bloom.radius, changed, [&](F32& v) { debugUI.sliderFloat("Bloom Radius", &v, 0, 8.0f); });
			debugUI.text("MSAA: {}x", (int)ppCfg.sampleCount);
			if (debugUI.checkbox("CRT (IPostEffect)", &crtEnabled)) crt->setEnabled(crtEnabled);
			if (debugUI.button("Reset")) {
				ppCfg.toneMap.exposure = 1.0f; ppCfg.toneMap.gamma = 2.2f;
				ppCfg.toneMap.vignette = 0; ppCfg.toneMap.saturation = 1.0f;
				ppCfg.bloom.enabled = true; ppCfg.bloom.intensity = 0.5f;
				ppCfg.bloom.radius = 2.0f;
				crtEnabled = true; crt->setEnabled(true);
				changed = true;
			}
			if (changed) {
				postProcess.setConfig(ppCfg);
				bloom->setThreshold(ppCfg.bloom.threshold);
				bloom->setIntensity(ppCfg.bloom.intensity);
				bloom->setRadius(ppCfg.bloom.radius);
				bloom->setEnabled(ppCfg.bloom.enabled);
			}
			// ---- Temporal anti-aliasing -------------------------------------------
			{
				bool taaEnabled = taaEffect->enabled();
				if (debugUI.checkbox("Temporal AA (TAA)", &taaEnabled)) taaEffect->setEnabled(taaEnabled);
				float stability = taaEffect->stability();
				if (debugUI.sliderFloat("TAA Stability", &stability, 0.0f, 0.98f)) taaEffect->setStability(stability);
				if (debugUI.button("Reset TAA history")) taaEffect->resetHistory();
				// ---- SSAO ----
				{
					bool sOn = ssaoEffect->enabled();
					if (debugUI.checkbox("SSAO", &sOn)) ssaoEffect->setEnabled(sOn);
					float sStr = ssaoEffect->strength();
					if (debugUI.sliderFloat("SSAO Strength", &sStr, 0.0f, 1.0f)) ssaoEffect->setStrength(sStr);
					float sStab = ssaoEffect->temporalStability();
					if (debugUI.sliderFloat("SSAO Temporal Stability", &sStab, 0.0f, 0.95f)) ssaoEffect->setTemporalStability(sStab);
					float sRad = ssaoEffect->radius();
					if (debugUI.sliderFloat("SSAO Radius", &sRad, 0.1f, 5.0f)) ssaoEffect->setRadius(sRad);
					if (debugUI.button("Reset SSAO history")) ssaoEffect->resetHistory();
				}
				// ---- SSR ----
				{
					bool rOn = ssrEffect->enabled();
					if (debugUI.checkbox("SSR", &rOn)) ssrEffect->setEnabled(rOn);
					float rStr = ssrEffect->strength();
					if (debugUI.sliderFloat("SSR Strength", &rStr, 0.0f, 1.0f)) ssrEffect->setStrength(rStr);
					float rTh = ssrEffect->roughnessThreshold();
					if (debugUI.sliderFloat("SSR Roughness Threshold", &rTh, 0.0f, 1.0f)) ssrEffect->setRoughnessThreshold(rTh);
					float rStab = ssrEffect->temporalStability();
					if (debugUI.sliderFloat("SSR Temporal Stability", &rStab, 0.0f, 1.0f)) ssrEffect->setTemporalStability(rStab);
					// ---- SSGI ----
					{
						bool gOn = ssgiEffect->enabled();
						if (debugUI.checkbox("SSGI", &gOn)) ssgiEffect->setEnabled(gOn);
						float gStr = ssgiEffect->strength();
						if (debugUI.sliderFloat("SSGI Strength", &gStr, 0.0f, 2.0f)) ssgiEffect->setStrength(gStr);
						float gRad = ssgiEffect->radius();
						if (debugUI.sliderFloat("SSGI Radius (world)", &gRad, 0.5f, 20.0f)) ssgiEffect->setRadius(gRad);
						float gStab = ssgiEffect->temporalStability();
						if (debugUI.sliderFloat("SSGI Temporal Stability", &gStab, 0.0f, 0.98f)) ssgiEffect->setTemporalStability(gStab);
						if (debugUI.button("Reset SSGI history")) ssgiEffect->resetHistory();
					}
					// ---- depth of field ----
					{
						bool dOn = dofEffect->enabled();
						if (debugUI.checkbox("Depth of Field", &dOn)) dofEffect->setEnabled(dOn);
						float dFocus = dofEffect->focusDistance();
						if (debugUI.sliderFloat("DOF Focus Distance", &dFocus, 0.5f, 60.0f)) dofEffect->setFocusDistance(dFocus);
						float dFstop = dofEffect->fStop();
						if (debugUI.sliderFloat("DOF F-Stop", &dFstop, 0.7f, 16.0f)) dofEffect->setFStop(dFstop);
						float dFocal = dofEffect->focalLength();
						if (debugUI.sliderFloat("DOF Focal Length (mm)", &dFocal, 10.0f, 200.0f)) dofEffect->setFocalLength(dFocal);
						float dCoc = dofEffect->maxCircleOfConfusion();
						if (debugUI.sliderFloat("DOF Max CoC", &dCoc, 0.0f, 0.05f)) dofEffect->setMaxCircleOfConfusion(dCoc);
						bool dAuto = dofEffect->autoFocus();
						if (debugUI.checkbox("DOF Auto Focus (screen centre)", &dAuto)) dofEffect->setAutoFocus(dAuto);
					}
				}
				// ---- auto exposure ----
				{
					bool aeOn = ppCfg.autoExposure.enabled;
					if (debugUI.checkbox("Auto Exposure", &aeOn)) {
						ppCfg.autoExposure.enabled = aeOn;
						if (aeOn) postProcess.resetAutoExposure(); // start from the current estimate
						postProcess.setConfig(ppCfg);
					}
					bool aeChanged = false;
					aeChanged |= debugUI.sliderFloat("AE Key", &ppCfg.autoExposure.key, 0.02f, 0.6f);
					aeChanged |= debugUI.sliderFloat("AE Bias (stops)", &ppCfg.autoExposure.bias, -3.0f, 3.0f);
					aeChanged |= debugUI.sliderFloat("AE Speed Up", &ppCfg.autoExposure.speedUp, 0.1f, 8.0f);
					aeChanged |= debugUI.sliderFloat("AE Speed Down", &ppCfg.autoExposure.speedDown, 0.1f, 8.0f);
					aeChanged |= debugUI.sliderFloat("AE Min", &ppCfg.autoExposure.minExposure, 0.01f, 2.0f);
					aeChanged |= debugUI.sliderFloat("AE Max", &ppCfg.autoExposure.maxExposure, 1.0f, 100.0f);
					if (aeChanged) postProcess.setConfig(ppCfg);
					if (debugUI.button("Reset adaptation")) postProcess.resetAutoExposure();
				}
				debugUI.text("TAA: {} | {:.2f} ms | MSAA {}", taaEffect->enabled() ? "on" : "off", taaEffect->lastResolveMs(),
					(int)ppCfg.sampleCount);
				debugUI.text("TAA and MSAA are exclusive at startup (PSO formats are baked).");
			}
			debugUI.endWindow();
		}
		{
			debugUI.beginWindow("Volumetric Fog");
			{
				VolumetricConfig vc = volumetric.config();
				bool changed = false;
				if (debugUI.checkbox("Volumetric Fog", &vc.enabled)) changed = true;
				// Algorithm switch: the two backends trade cost for quality (the froxel quantises
				// the fog to its grid, the march spends a shadow fetch per step).
				{
					bool froxel = vc.mode == VolumetricConfig::Mode::Froxel;
					if (debugUI.checkbox("Fog: froxel (off = screen space)", &froxel)) {
						vc.mode = froxel ? VolumetricConfig::Mode::Froxel : VolumetricConfig::Mode::ScreenSpace;
						changed = true;
					}
				}
				changed |= debugUI.sliderFloat("Fog Render Scale (screen space)", &vc.renderScale, 0.25f, 1.0f);
				{
					int slices = (int)vc.froxelSlices;
					if (debugUI.sliderInt("Fog Froxel Slices", &slices, 16, 512)) {
						vc.froxelSlices = (UInt32)slices;
						changed = true;
					}
					int blurRadius = (int)vc.froxelBlurRadius;
					if (debugUI.sliderInt("Fog Froxel Blur", &blurRadius, 0, 4)) {
						vc.froxelBlurRadius = (UInt32)blurRadius;
						changed = true;
					}
				}
				changed |= debugUI.sliderFloat("Fog Density", &vc.density, 0.0f, 0.2f);
				changed |= debugUI.sliderFloat("Fog Height Scale", &vc.heightScale, 1.0f, 60.0f);
				changed |= debugUI.sliderFloat("Fog Base Height", &vc.baseHeight, -40.0f, 40.0f);
				changed |= debugUI.sliderFloat("Fog Anisotropy", &vc.anisotropy, -0.9f, 0.9f);
				changed |= debugUI.sliderFloat("Fog Distance", &vc.maxDistance, 10.0f, 400.0f);
				changed |= debugUI.sliderFloat("Fog Sun", &vc.sunScattering, 0.0f, 4.0f);
				changed |= debugUI.sliderFloat("Fog Ambient", &vc.ambientScattering, 0.0f, 2.0f);
				// Local light shadows: screen-space occlusion along the ray towards the light, so a
				// wall between the light and the fog cuts the halo.
				if (debugUI.checkbox("Fog Light Shadows", &vc.localLightShadows)) changed = true;
				{
					int ls = (int)vc.localShadowSteps;
					if (debugUI.sliderInt("Fog Light Shadow Steps", &ls, 1, 8)) {
						vc.localShadowSteps = (UInt32)ls;
						changed = true;
					}
				}
				int stepsI = (int)vc.steps;
				if (debugUI.sliderInt("Fog Steps", &stepsI, 4, 96)) { vc.steps = (UInt32)stepsI; changed = true; }
				if (debugUI.checkbox("Fog Sun Shafts", &vc.sunShafts)) changed = true;
				// Temporal accumulation (shared by both backends) and the adaptive-quality governor.
				if (debugUI.checkbox("Fog Temporal Accum", &vc.temporal)) changed = true;
				changed |= debugUI.sliderFloat("Fog History Weight", &vc.temporalWeight, 0.0f, 0.98f);
				if (debugUI.checkbox("Fog Adaptive Quality", &vc.adaptiveQuality)) changed = true;
				changed |= debugUI.sliderFloat("Fog Target ms", &vc.targetMs, 0.2f, 4.0f);
				// Medium detail: a scrolling 3D noise field breaking up the shafts.
				changed |= debugUI.sliderFloat("Fog Noise", &vc.noiseStrength, 0.0f, 1.0f);
				changed |= debugUI.sliderFloat("Fog Noise Scale", &vc.noiseScale, 0.01f, 0.4f);
				changed |= debugUI.sliderFloat("Fog Noise Speed", &vc.noiseSpeed, 0.0f, 2.0f);
				// Debug views: 0 = lit scene, 1 = in-scattering, 2 = transmittance, 3 = both.
				{
					static const char* kFogDebugNames[] = { "Off", "In-Scattering", "Transmittance", "Both", "Spot Shadow" };
					if (debugUI.button(fmt::format("Fog Debug View: {}", kFogDebugNames[vc.debugMode % 5]).c_str())) {
						vc.debugMode = (vc.debugMode + 1) % 5;
						changed = true;
					}
				}
				if (debugUI.button("Reset fog")) {
					vc = VolumetricConfig{}; vc.enabled = true;
					changed = true;
				}
				if (changed) volumetric.setConfig(vc);
				if (vc.enabled) {
					debugUI.text("Fog backend: {}", volumetric.backendName());
					// The state that decides whether the pass can run at all: a missing depth SRV
					// or shadow map is the common cause of "nothing happens", and both are silent.
					debugUI.text("Fog: {:.2f} ms (mean {:.2f}, quality {:.2f}) | depth {} | shadow {} | target {} | msaa {}",
						volumetric.lastRenderMs(), volumetric.averageRenderMs(), volumetric.qualityScale(),
						renderer.getDepthSRV() ? "ok" : "MISSING",
						renderer.getShadowSRV() ? "ok" : "MISSING",
						volumetric.getScatteringSRV() ? "ok" : "MISSING",
						(int)renderer.msaaSamples());
				}
			}
			debugUI.endWindow();
		}
		{
			debugUI.beginWindow("Lights");
			{
				bool changed = false;
				if (debugUI.checkbox("Test Light Enabled", &testLightEnabled)) changed = true;
				changed |= debugUI.checkbox("Extra Tiled Lights (20)", &extraLightsEnabled);
				changed |= debugUI.checkbox("Area Light", &areaLightEnabled);
				changed |= debugUI.sliderFloat("Area Light Intensity", &areaLightIntensity, 0.0f, 30.0f);
				changed |= debugUI.sliderFloat("Area Light Width", &areaLight.areaWidth, 0.5f, 16.0f);
				changed |= debugUI.sliderFloat("Area Light Height", &areaLight.areaHeight, 0.5f, 16.0f);
				if (debugUI.checkbox("Test Light Spot", &testLightSpot)) changed = true;
				if (debugUI.checkbox("Test Light Orbit", &testLightOrbit)) changed = true;
				changed |= debugUI.sliderFloat("Light Intensity", &testLightIntensity, 0.0f, 60.0f);
				changed |= debugUI.sliderFloat("Light Range", &testLightRange, 1.0f, 60.0f);
				changed |= debugUI.sliderFloat("Spot Outer Angle (deg)", &testLightCone, 5.0f, 80.0f);
				if (!testLightOrbit) {
					changed |= debugUI.sliderFloat("Light X", &testLightPos.x, -40.0f, 60.0f);
					changed |= debugUI.sliderFloat("Light Y", &testLightPos.y, -30.0f, 30.0f);
					changed |= debugUI.sliderFloat("Light Z", &testLightPos.z, -40.0f, 60.0f);
				}
				changed |= debugUI.sliderFloat("Light Color R", &testLightColor.x, 0.0f, 1.0f);
				changed |= debugUI.sliderFloat("Light Color G", &testLightColor.y, 0.0f, 1.0f);
				changed |= debugUI.sliderFloat("Light Color B", &testLightColor.z, 0.0f, 1.0f);
				if (debugUI.button("Reset test light")) {
					testLightEnabled = true; testLightSpot = false; testLightOrbit = true;
					testLightIntensity = 12.0f; testLightRange = 20.0f; testLightCone = 25.0f;
					testLightColor = Vec3(1.0f, 0.55f, 0.18f);
					changed = true;
				}
				(void)changed; // applied every frame from the state below
			}
			{
				F32 wrap = renderer.diffuseWrap();
				if (debugUI.sliderFloat("Diffuse Wrap (0=Lambert)", &wrap, 0.0f, 1.0f)) {
					renderer.setDiffuseWrap(wrap);
				}
			}
			{
				bool useOrm = renderer.useOrmAsAo();
				if (debugUI.checkbox("AO from ORM R", &useOrm)) renderer.setUseOrmAsAo(useOrm);
				F32 aoOverride = renderer.aoOverride();
				if (debugUI.sliderFloat("AO Override (1 = sampled)", &aoOverride, 0.0f, 1.0f)) {
					renderer.setAoOverride(aoOverride);
					// The mesh shader path keeps its own material palette, so the override has
					// to be pushed into it as well (the raster path reads it per draw).
					meshShader.refreshMaterials();
				}
			}
			if (emissiveCubeMat.isValid()) {
				if (auto lamp = renderer.getMaterial(emissiveCubeMat)) {
					MaterialDesc md = lamp.value();
					debugUI.text("Lamp material (EmissiveLamp)");
					float base[3] = { md.baseColorFactor.r, md.baseColorFactor.g, md.baseColorFactor.b };
					bool changed = debugUI.colorEdit3("Base color", base);
					float metallic = md.metallicFactor, roughness = md.roughnessFactor;
					changed |= debugUI.sliderFloat("Metallic", &metallic, 0.0f, 1.0f);
					changed |= debugUI.sliderFloat("Roughness", &roughness, 0.0f, 1.0f);
					float emis[3] = { md.emissiveFactor.r, md.emissiveFactor.g, md.emissiveFactor.b };
					// HDR: the emissive factor is an emission value, not a colour in [0,1].
					changed |= debugUI.colorEdit3("Emissive", emis, true);
					if (debugUI.button("Reset lamp material")) {
						base[0] = 0.92f; base[1] = 0.92f; base[2] = 0.86f;
						metallic = 0.0f; roughness = 0.35f;
						emis[0] = 2.6f; emis[1] = 1.0f; emis[2] = 0.2f;
						changed = true;
					}
					if (changed) {
						md.baseColorFactor = Vec4(base[0], base[1], base[2], md.baseColorFactor.a);
						md.metallicFactor = metallic;
						md.roughnessFactor = roughness;
						md.emissiveFactor = Vec3(emis[0], emis[1], emis[2]);
						if (renderer.setMaterial(emissiveCubeMat, md)) meshShader.refreshMaterials();
					}
				}
			}
			debugUI.endWindow();
		}
		{
			debugUI.beginWindow("Shadows");
			// ---- Cascaded shadows: quality and bias -------------------------------
			// Four knobs, because the right values depend on the scene's scale and on how
			// much the shadow map is stretched over the cascades: the PCF radius sets the
			// penumbra width, the blend removes the visible line at a cascade boundary,
			// and the two bias terms trade shadow acne (too little) against shadows
			// detaching from their casters (too much).
			{
				const Vec4 sp = renderer.shadowParams();
				F32 pcfRadius = sp.x, cascadeBlend = sp.y, biasBase = sp.z, biasSlope = sp.w;
				bool changed = false;
				changed |= debugUI.sliderFloat("Shadow PCF Radius", &pcfRadius, 0.0f, 4.0f);
				changed |= debugUI.sliderFloat("Shadow Cascade Blend", &cascadeBlend, 0.0f, 0.5f);
				changed |= debugUI.sliderFloat("Shadow Bias", &biasBase, 0.0f, 0.02f);
				changed |= debugUI.sliderFloat("Shadow Bias Slope", &biasSlope, 0.0f, 8.0f);
				if (debugUI.button("Reset shadow params")) {
					pcfRadius = 1.0f; cascadeBlend = 0.15f; biasBase = 0.002f; biasSlope = 2.0f;
					changed = true;
				}
				if (changed) renderer.setShadowParams(pcfRadius, cascadeBlend, biasBase, biasSlope);
			}
			// ---- PCSS: percentage-closer soft shadows for the sun (raster cascades) ----
			{
				const Vec4 pcss = renderer.pcssParams();
				bool pcssOn = pcss.x > 0.5f;
				float pcssAngle = pcss.y, pcssSearch = pcss.z, pcssMinPen = pcss.w;
				bool pcssChanged = debugUI.checkbox("PCSS Soft Shadows (sun)", &pcssOn);
				pcssChanged |= debugUI.sliderFloat("PCSS Light Angle (deg)", &pcssAngle, 0.1f, 10.0f);
				pcssChanged |= debugUI.sliderFloat("PCSS Search Radius (texels)", &pcssSearch, 2.0f, 64.0f);
				pcssChanged |= debugUI.sliderFloat("PCSS Min Penumbra (texels)", &pcssMinPen, 0.0f, 8.0f);
				if (pcssChanged) renderer.setPcssParams(pcssOn, pcssAngle, pcssSearch, pcssMinPen);
			}
			// Caster reach: how much world distance is added to each cascade's light-space depth
			// range. At 0 the box is fitted to the camera slice alone, so a caster just above a
			// receiver is clipped out of the near cascades and its shadow fades away as the
			// camera approaches; drag this while looking at a shadow close up.
			{
				F32 extension = shadow.casterExtension();
				if (debugUI.sliderFloat("Shadow Casters Reach (units)", &extension, 0.0f, 100.0f)) {
					shadow.setCasterExtension(extension);
				}
			}
			{
				const Vec4 cp = renderer.contactShadowParams();
				F32 normalOffset = cp.x, contactLen = cp.y, contactStrength = cp.z, contactFade = cp.w;
				bool changed = false;
				changed |= debugUI.sliderFloat("Contact Normal Offset", &normalOffset, 0.0f, 6.0f);
				changed |= debugUI.sliderFloat("Contact Length (texels)", &contactLen, 0.0f, 128.0f);
				changed |= debugUI.sliderFloat("Contact Strength", &contactStrength, 0.0f, 1.0f);
				changed |= debugUI.sliderFloat("Contact Fade (units)", &contactFade, 0.0f, 300.0f);
				if (debugUI.button("Reset contact shadows")) {
					normalOffset = 1.5f; contactLen = 24.0f; contactStrength = 0.5f; contactFade = 50.0f;
					changed = true;
				}
				if (changed) renderer.setContactShadows(normalOffset, contactLen, contactStrength, contactFade);
			}
			{
				static int shadowDebugMode = 0;
				static const char* kShadowDebugNames[] = { "Off", "Shadow Term", "Cascade", "Map UV", "Tile Lights" };
				if (debugUI.button(fmt::format("Shadow Debug: {}", kShadowDebugNames[shadowDebugMode]).c_str())) {
					shadowDebugMode = (shadowDebugMode + 1) % 5;
					renderer.setShadowDebug(shadowDebugMode);
				}
			}
			debugUI.endWindow();
		}
		{
			debugUI.beginWindow("Culling");
			debugUI.checkbox("Hi-Z Occlusion", &hiZEnabled);
			debugUI.sliderFloat("Cull Sphere Radius", &cullSphereRadius, 0.3f, 3.0f);
			debugUI.sliderFloat("Hi-Z Margin (px)", &hiZMarginPx, 0.0f, 32.0f);
			{
				static size_t visibleCount = 0;
				// Use the GPU-computed count from args buffer readback (logged above)
				debugUI.text("GPU cull: {} / 1000 visible", gpuVisCount);
			}
			debugUI.endWindow();
		}
		{
			debugUI.beginWindow("Mesh Shader");
			if (meshShader.isReady()) {
				if (msMeshesRegistered) {
					if (debugUI.button(fmt::format("MS Scene (all objects): {}", msFurinaScene ? "On" : "Off").c_str())) {
						msFurinaScene = !msFurinaScene;
					}
					{
						int clusterBudget = (int)msClusterBudget;
						if (debugUI.sliderInt("MS Cluster Budget", &clusterBudget, 256, 262144)) {
							msClusterBudget = (F32)clusterBudget;
							meshShader.setClusterBudget((UInt32)clusterBudget);
						}
						int instBudget = (int)msInstBudget;
						if (debugUI.sliderInt("MS Inst Budget", &instBudget, 1, 1000)) msInstBudget = (F32)instBudget;
					}
					if (debugUI.button(fmt::format("MS Debug: {}", msDebugTri == 0 ? "Off" : (msDebugTri == 1 ? "Triangle" : "Albedo")).c_str())) {
						msDebugTri = (msDebugTri + 1) % 3;
						meshShader.setDebugMode((UInt32)msDebugTri);
					}
					if (debugUI.button(fmt::format("MS Mesh Filter: {}", (msMeshFilter > (int)msMeshCount - 1) ? "All" : std::to_string(msMeshFilter)).c_str())) {
						msMeshFilter = (msMeshFilter > (int)msMeshCount - 1) ? 0 : (msMeshFilter + 1);
						meshShader.setMeshFilter((msMeshFilter > (int)msMeshCount - 1) ? 0xFFFFFFFFu : (UInt32)msMeshFilter);
					}
					if (msFurinaScene) {
						debugUI.text("MS visible tasks: {} (of {} groups x {} meshes)", meshShader.lastSceneVisibleTasks(), msGroupCount, msMeshCount);
						debugUI.text("MS visible clusters: {} / {} (demand {})", meshShader.lastSceneVisibleClusters(), (UInt32)msClusterBudget, meshShader.lastSceneClusterDemand());
						if (debugUI.sliderFloat("MS LOD Error (px)", &msLodScale, 0.25f, 64.0f)) {
							meshShader.setLodScale(msLodScale);
						}
					}
				}
				if (debugUI.button(fmt::format("MS Test Grid: {}", msTestGrid ? "On" : "Off").c_str())) {
					msTestGrid = !msTestGrid;
				}
				// Diagnostic for the classic path's normal map: shades with the raw sampled
				// texel (no tangent frame, no lighting). Flat blue = neutral fallback,
				// a recognisable normal map = the binding is right, noise = it is not.
				if (debugUI.button(fmt::format("Classic NM Debug: {}", renderer.normalMapDebug() ? "On" : "Off").c_str())) {
					renderer.setNormalMapDebug(!renderer.normalMapDebug());
				}
				if (msTestGrid) {
					if (debugUI.button(fmt::format("MS Frustum Cull: {}", msFrustumCull ? "On" : "Off").c_str())) {
						msFrustumCull = !msFrustumCull;
						meshShader.setFrustumCulling(msFrustumCull);
					}
					debugUI.text("MS visible: {} / {}", meshShader.lastVisibleCount(), 32u * 32u);
				}
			}
			debugUI.endWindow();
		}
		{
			debugUI.beginWindow("Ray Tracing");
			if (hybridRT) {
				debugUI.text("RT trace: {:.2f} ms", rayTracing.lastTraceMs());
			}
			// Reflection quality/performance: the temporal accumulation in front of the denoiser is
			// what lets a low ray budget stay clean, so it is worth an A/B switch plus the mean
			// trace time it was bought with. Turn accumulation off and the same ray count is
			// visibly noisier; keep it on and the ray count can drop for the same noise.
			{
				bool accum = rayTracing.temporalAccum();
				if (debugUI.checkbox("Reflection Temporal Accum", &accum)) rayTracing.setTemporalAccum(accum);
				// Floor of the ray budget once the pixel's history has converged; 1.0 turns the
				// temporal budgeting off (every pixel pays the full lobe-width budget).
				static F32 minRaysFraction = 0.35f;
				if (debugUI.sliderFloat("Reflection Min Rays (converged)", &minRaysFraction, 0.1f, 1.0f)) {
					rtMinRaysFraction = minRaysFraction;
				}
				debugUI.text("RT trace: {:.2f} ms (mean)", rayTracing.averageTraceMs());
			}
			if (hybridRT) {
				static const char* rtModeNames[] = { "Shaded", "GBufferColor", "GBufferNormal", "Diffuse", "Reflections", "Fresnel", "RTAlpha", "BackFacingNormals", "Metallic", "AmbientOcclusion", "MaterialAO" };
				if (debugUI.button(fmt::format("RT View: {}", rtModeNames[rtDrawMode]).c_str())) {
					rtDrawMode = (rtDrawMode + 1) % 11;
				}
				static const char* rtResNames[] = { "Auto", "Full", "Half" };
				// Auto(0) / Full(1) / Half(2) cycle.
				int resMode = rtResAuto ? 0 : (rtResScale > 0.9f ? 1 : 2);
				if (debugUI.button(fmt::format("RT Res: {}", rtResNames[resMode]).c_str())) {
					resMode = (resMode + 1) % 3;
					if (resMode == 0) { rtResAuto = true; }
					else {
						rtResAuto = false;
						rtResScale = (resMode == 1) ? 1.0f : 0.5f;
					}
					createRTTex(ww, wh); // recreate only the RT texture (G-buffer stays full-res)
				}
				{
					int pcfI = (int)rtShadowPCF;
					if (debugUI.sliderInt("Shadow PCF", &pcfI, 1, 16)) rtShadowPCF = (UInt32)pcfI;
				}
				if (debugUI.sliderFloat("Light Size (PCSS)", &rtLightSize, 0.0f, 0.3f)) {}
				if (debugUI.sliderFloat("AO Radius", &rtAoRadius, 0.0f, 5.0f)) {}
				{
					int aoI = (int)rtAoSamples;
					if (debugUI.sliderInt("AO Samples", &aoI, 0, 8)) rtAoSamples = (UInt32)aoI;
				}
				if (debugUI.sliderFloat("Refl Blur", &rtReflectionBlur, 0.0f, 1.0f)) {}
				// Ray-cone prefiltering: 1 = every ray reads the mip that matches its
				// lobe (stable), 0 = raw level 0 (aliased, for comparison).
				if (debugUI.sliderFloat("Refl Cone", &rtReflectionCone, 0.0f, 1.0f)) {}
				// Shadow cost inside reflections: 1 = one ray per reflection hit, which
				// is what the lobe blur and the denoiser can actually use; higher values
				// restore the soft PCSS+PCF path (roughly doubles/triples trace()).
				{
					int rsfI = (int)rtReflectionShadowPCF;
					if (debugUI.sliderInt("Refl Shadow", &rsfI, 1, 8)) rtReflectionShadowPCF = (UInt32)rsfI;
				}
				{
					int rsI = (int)rtReflectionSamples;
					if (debugUI.sliderInt("Refl Max Rays", &rsI, 1, 16)) rtReflectionSamples = (UInt32)rsI;
				}
				if (debugUI.button(fmt::format("Refl Bounce: {}", rtMaxBounces ? "2" : "1").c_str())) {
					rtMaxBounces = rtMaxBounces ? 0 : 1;
				}
				if (debugUI.sliderFloat("Bounce Rough", &rtBounceRoughness, 0.0f, 1.0f)) {}
				if (debugUI.button(fmt::format("RT Denoise: {}", rtDenoise ? "On" : "Off").c_str())) {
					rtDenoise = !rtDenoise;
				}
				{
					static const char* denoiserNames[] = { "Auto", "NRD", "OIDN", "Temporal" };
					if (debugUI.button(fmt::format("Denoiser: {}", denoiserNames[rtDenoiserSel]).c_str())) {
						rtDenoiserSel = (rtDenoiserSel + 1) % 4;
					}
					const bool activeNRD = denoising.isReady() && (rtDenoiserSel == 0 || rtDenoiserSel == 1);
					const bool activeOIDN = !activeNRD && rayTracing.oidnActive() && rtDenoiserSel != 3;
					if (activeNRD) {
						debugUI.text("Active: NRD (REBLUR)");
					}
					else if (activeOIDN) {
						if (debugUI.button(fmt::format("OIDN Async: {}", rtOIDNAsync ? "On" : "Off").c_str())) {
							rtOIDNAsync = !rtOIDNAsync;
							rayTracing.setOIDNAsync(rtOIDNAsync);
						}
						debugUI.text("Active: OIDN (GPU, zero-copy)");
					}
					else {
						debugUI.text("Active: temporal + spatial");
					}
				}
				if (debugUI.sliderFloat("Denoise Strength", &rtDenoiseStrength, 0.0f, 1.0f)) {}
			}
			debugUI.endWindow();
		}
		{
			debugUI.beginWindow("Diagnostics");
			if (debugUI.button("Save Layout (DebugUIConfig.ini)")) debugUI.saveLayout();
			if (debugUI.button("Load Layout (DebugUIConfig.ini)")) debugUI.loadLayout();
			debugUI.text("Camera X: {}", fly.pos.x);
			debugUI.text("Camera Y: {}", fly.pos.y);
			debugUI.text("Camera Z: {}", fly.pos.z);
			debugUI.text("RayTracing: inline={} standalone={}", renderer.supportsInlineRayTracing(), renderer.supportsStandaloneRayTracing());
			debugUI.text("RT Subsystem: {}", rayTracing.isReady() ? "ready" : "disabled");
			debugUI.text("MeshShader: device={} subsystem={}", renderer.supportsMeshShaders() ? "supported" : "unsupported", meshShader.isReady() ? "ready" : "disabled");
			// ---- Render pipeline: pass graph, CPU and GPU time per pass ----
			if (renderPipeline) {
				const auto& run = renderPipeline->lastRunStats();
				debugUI.text("  frame {:.2f} ms | run {} skip {} fail {} | {} lv, widest {}",
					run.totalMs, run.tasksRun, run.tasksSkipped, run.tasksFailed,
					run.levelCount, run.maxLevelWidth);
				// cpu = time spent recording the pass (all GPU passes are cheap here);
				// gpu = the work the pass actually put on the GPU, read one frame late.
				// 'present' has no gpu value: the frame is submitted and waited on
				// there, so its cpu time is where the whole GPU frame shows up.
				const auto& gpu = renderPipeline->passGpuStats();
				const auto& stats = renderPipeline->passStats();
				for (size_t i = 0; i < stats.size(); i++) {
					const auto& pass = stats[i];
					// A skipped pass has no measurement of its own (the timers never
					// ran), so keep its GPU column at zero instead of showing the last
					// frame it did run.
					const bool ran = pass.status == PipelineTaskStatus::Succeeded || pass.status == PipelineTaskStatus::Failed;
					const F64 gpuMs = (ran && i < gpu.size()) ? gpu[i].lastMs : 0.0;
					const F64 gpuMax = (ran && i < gpu.size()) ? gpu[i].maxMs : 0.0;
					debugUI.text("  {:<11} cpu {:>6.2f} | gpu {:>6.2f} (max {:>6.2f}) | cpu avg {:>6.2f} max {:>6.2f} | {}",
						pass.name, pass.lastMs, gpuMs, gpuMax, pass.averageMs, pass.maxMs, ToString(pass.status));
				}
				if (debugUI.button(fmt::format("GPU pass timers: {}", renderPipeline->gpuTiming() ? "On" : "Off").c_str())) {
					renderPipeline->setGpuTiming(!renderPipeline->gpuTiming());
				}
			}
			else {
				debugUI.text("Render pipeline: UNAVAILABLE (no frame is being drawn)");
			}
			debugUI.text("Mode: {} (F9)", hybridRT ? "Hybrid RT" : "Raster");
			debugUI.endWindow();
		}
		{
			debugUI.beginWindow("Game");
			{
				static int langSelect = 0;
				static const char* langNames[] = { "System", "Chinese Simplified", "English US" };
				if (debugUI.button(fmt::format("Language: {}", langNames[langSelect]).c_str())) {
					langSelect = (langSelect + 1) % 3;
					if (langSelect == 0) {
						LanguageRegistry::getInstance().setLanguage((LanguageId)LanguageRegistry::getInstance().getSystemLanguage());
					}
					else if (langSelect == 1) {
						LanguageRegistry::getInstance().setLanguage((LanguageId)Language::ChineseSimplified);
					}
					else if (langSelect == 2) {
						LanguageRegistry::getInstance().setLanguage((LanguageId)Language::EnglishUS);
					}
				}
			}
			debugUI.text("Script: {}", musicCtl.isRunning() ? "RUNNING" : "STOPPED");
			debugUI.text("intro:   {} {}", musicPlayer.isTrackPlaying(introH) ? "playing" : "-", musicPlayer.isTrackFinished(introH) ? "finished" : "");
			debugUI.text("mid:     {} {}", musicPlayer.isTrackPlaying(midH) ? "playing" : "-", musicPlayer.isTrackFinished(midH) ? "finished" : "");
			debugUI.text("climax1: {} {}", musicPlayer.isTrackPlaying(c1H) ? "playing" : "-", musicPlayer.isTrackFinished(c1H) ? "finished" : "");
			debugUI.text("climax2: {} {}", musicPlayer.isTrackPlaying(c2H) ? "playing" : "-", musicPlayer.isTrackFinished(c2H) ? "finished" : "");
			debugUI.text("climax3: {} {}", musicPlayer.isTrackPlaying(c3H) ? "playing" : "-", musicPlayer.isTrackFinished(c3H) ? "finished" : "");
			debugUI.text("end:     {} {}", musicPlayer.isTrackPlaying(endH) ? "playing" : "-", musicPlayer.isTrackFinished(endH) ? "finished" : "");
			debugUI.text("F7=restart F8=stop script");
			debugUI.endWindow();
		}
		});

	window.setMode(WindowMode::ExclusiveFullscreen);
	UInt64 gameTick = 0;

	// --- Main loop ---
	while (!window.shouldClose()) {
		gameTick++;

		auto now = std::chrono::high_resolution_clock::now();
		static auto prev = now;
		F32 dt = (F32)std::chrono::duration<F64>(now - prev).count();
		prev = now;
		if (dt > 0.1f) dt = 0.1f;

		window.pollEvents();

		if (modelLoadCompleted.load(std::memory_order_acquire) && model.size() == 0) {
			model = renderer.getModelMeshes(mh.value());

			//ResData res = readBinaryFile("Assets/cooked/Furina.sdf");

			// Load pre-cooked SDF mesh for camera
			auto r = ResourcesManager::getInstance().readFile(ERes("cooked/Furina.sdf"));
			if (r.isOk()) {
				if (fly.cameraBody != InvalidRigidBody) physicsBodies.destroyRigidBody(fly.cameraBody);
				fly.cameraBody = physicsBodies.createDynamicMeshFromCooked(r->data(), r->size(),
					fly.pos, Quat(1, 0, 0, 0), 70.0f);
				physicsBodies.setAngularLock(fly.cameraBody, AngularLockFlag::LockX | AngularLockFlag::LockZ);
				EInfo("Loaded cooked SDF mesh for camera ({} bytes)", r->size());
			}
		}
		if (terrianLoadCompleted.load(std::memory_order_acquire) && terrian.size() == 0) {
			terrian = renderer.getModelMeshes(terrianmh.value());

			//ResData res = readBinaryFile("Assets/cooked/Terrian.tri");

			// Load pre-cooked triangle mesh for terrain
			auto r = ResourcesManager::getInstance().readFile(ERes("cooked/Terrian.tri"));
			if (r.isOk()) {
				physicsBodies.createStaticMeshFromCooked(r->data(), r->size(), Vec3(0), Quat(1, 0, 0, 0));
				EInfo("Loaded cooked terrain mesh ({} bytes)", r->size());
			}
		}
		if (wallLoadCompleted.load(std::memory_order_acquire) && wall.size() == 0) {
			wall = renderer.getModelMeshes(wallmh.value());

			//ResData res = readBinaryFile("Assets/cooked/Wall.tri");

			auto r = ResourcesManager::getInstance().readFile(ERes("cooked/Wall.tri"));
			if (r.isOk()) {
				physicsBodies.createStaticMeshFromCooked(r->data(), r->size(), Vec3(20.0f, -19.0f, 20.0f), Quat(1, 0, 0, 0));
				EInfo("Loaded cooked wall mesh ({} bytes)", r->size());
			}
		}

		// ---- Mesh shader scene registration -----------------------------
		// Every drawable object goes into one shared cluster pool; the index
		// ranges below let the draw build one instanced group per object type.
		// Re-registration happens whenever the set of loaded meshes changes
		// (the models arrive asynchronously), which also rebuilds the clusters.
		{
			Vector<MeshHandle> all;
			const UInt32 terrIdx = (UInt32)all.size();
			for (auto& m : terrian) all.push_back(m);
			const UInt32 wallIdx = (UInt32)all.size();
			for (auto& m : wall) all.push_back(m);
			const UInt32 cubeIdx = (UInt32)all.size();
			if (emissiveCubeMesh.isValid()) all.push_back(emissiveCubeMesh);
			const UInt32 furinaIdx = (UInt32)all.size();
			for (auto& m : model) all.push_back(m);

			if (meshShader.isReady() && !all.empty() && all != msRegisteredMeshes) {
				auto mr = meshShader.setMeshes(all);
				if (mr.isOk()) {
					msRegisteredMeshes = all;
					msTerrIdx = terrIdx;   msTerrCount = wallIdx - terrIdx;
					msWallIdx = wallIdx;   msWallCount = cubeIdx - wallIdx;
					msCubeIdx = cubeIdx;   msCubeCount = furinaIdx - cubeIdx;
					msFurinaIdx = furinaIdx; msFurinaCount = (UInt32)all.size() - furinaIdx;
					msMeshesRegistered = true;
					msMeshCount = (UInt32)all.size();
					msGroupCount = (msTerrCount ? 1u : 0u) + (msWallCount ? 1u : 0u) + (msCubeCount ? 1u : 0u) + (msFurinaCount ? 1u : 0u) + 1u; // +1 for the camera body
					EInfo("MS: registered {} meshes (terrain {}, wall {}, cube {}, furina {})",
						all.size(), msTerrCount, msWallCount, msCubeCount, msFurinaCount);
				}
				else {
					EError("MeshShader: setMeshes failed: {}", ToString(mr.error()));
				}
			}
		}

		UInt32 fbW, fbH;
		window.getFramebufferSize(fbW, fbH);
		// Minimized: the framebuffer is 0x0. Creating 0-sized render targets is invalid (Diligent rejects
		// the textures and a debug assertion fires in SetRenderTargets), so skip this frame and keep
		// the previous ww/wh; once restored the size differs again and the resize path below recreates all.
		if (fbW == 0 || fbH == 0) {
			std::this_thread::sleep_for(std::chrono::milliseconds(16));
			continue;
		}
		if (fbW != ww || fbH != wh) {
			ww = fbW; wh = fbH;
			renderer.resize(ww, wh);
			// Frame time for the exposure adaptation (the pass runs on the GPU, so it is data).
			postProcess.setDeltaTime(dt);
			postProcess.resize(ww, wh);
			debugUI.resize(ww, wh);
			render2d.setScreenSize(ww, wh);
			ui.setScreenSize(ww, wh);
			createGBufferTextures(ww, wh);
		}

		input.update(dt);
		const InputState& st = input.inputState();

		if (st.wasKeyPressedThisFrame(KeyCode::Escape)) break;
		if (st.wasKeyPressedThisFrame(KeyCode::F1)) {
			bool w = !renderer.isWireframe(); renderer.setWireframe(w);
			EInfo("Wireframe: {}", w ? "ON" : "OFF");
		}
		if (st.wasKeyPressedThisFrame(KeyCode::F10)) {
			WindowMode cur = window.mode();
			window.setMode(cur == WindowMode::BorderlessFullscreen ? WindowMode::Windowed : WindowMode::BorderlessFullscreen);
		}
		if (st.wasKeyPressedThisFrame(KeyCode::F11)) {
			WindowMode cur = window.mode();
			window.setMode(cur == WindowMode::ExclusiveFullscreen ? WindowMode::Windowed : WindowMode::ExclusiveFullscreen);
		}
		if (st.wasKeyPressedThisFrame(KeyCode::F2)) {
			bool v = !window.isCursorVisible();
			window.setCursorVisible(v);
			input.setCursorVisible(v);
			EInfo("Cursor: {}", v ? "visible" : "hidden");
		}
		if (st.wasKeyPressedThisFrame(KeyCode::F5)) {
			fly.toggleBind(physicsBodies);
			EInfo("Camera: {}", fly.boundToBody ? "bound to cube" : "free fly");
		}
		if (st.wasKeyPressedThisFrame(KeyCode::F7)) {
			musicPlayer.stop();
			musicCtl.stop();
			musicCtl.start();
			EInfo("Restarted adaptive music script");
		}
		if (st.wasKeyPressedThisFrame(KeyCode::F8)) {
			musicCtl.stop();
			EInfo("Stopped script, tracks keep playing");
		}
		if (st.wasKeyPressedThisFrame(KeyCode::F9)) {
			if (!rayTracing.isReady()) {
				EInfo("Hybrid ray tracing unavailable on this device - stay in rasterization mode.");
			}
			else {
				hybridRT = !hybridRT;
				EInfo("Hybrid ray tracing: {}", hybridRT ? "ON" : "OFF");
			}
		}
		if (st.wasKeyPressedThisFrame(KeyCode::Num2)) {
			static bool pushed = true;
			pushed = !pushed;
			if (pushed) {
				ui.popMask();
			}
			else {
				ui.pushMask(Vec2(0, 200), Vec2(1920, 800));
			}
		}
		if (input.isCursorVisible()) {
			Vec2 pos = window.getCursorPos();
			debugUI.setMousePos(pos.x, pos.y);
			debugUI.setMouseButton(0, window.isMouseButtonDown(0));
			debugUI.setMouseButton(1, window.isMouseButtonDown(2));
			debugUI.setMouseButton(2, window.isMouseButtonDown(1));

			ui.setMousePos(pos.x, pos.y);
			ui.setMouseDown(window.isMouseButtonDown(0));
		}

		// Crosshair logic (always visible, not dependent on cursor state)
		if (!fly.boundToBody) {
			ui.setCrosshairStyle(CrosshairStyle::None);
		}
		else {
			F32 yr = glm::radians(fly.yaw), pr = glm::radians(fly.pitch);
			Vec3 camDir(cos(pr) * cos(yr), sin(pr), cos(pr) * sin(yr));
			RaycastHit hit = physicsWorld.raycast(fly.pos, camDir, 10.0f);
			bool onFurina = false;
			if (hit.hit) {
				for (auto& h : physHandles) { if (h == hit.body) { onFurina = true; break; } }
			}
			ui.setCrosshairStyle(onFurina ? CrosshairStyle::Filled : CrosshairStyle::Outline);
		}

		ui.setDeltaTime(dt);

		// Text input key handling (Backspace / Enter / Delete / Arrows)
		{
			GLFWwindow* gw = static_cast<GLFWwindow*>(window.glfwWindow());
			static bool bsWas = false, enterWas = false, delWas = false, leftWas = false, rightWas = false;
			bool bs = glfwGetKey(gw, GLFW_KEY_BACKSPACE) == GLFW_PRESS;
			bool en = glfwGetKey(gw, GLFW_KEY_ENTER) == GLFW_PRESS;
			bool dl = glfwGetKey(gw, GLFW_KEY_DELETE) == GLFW_PRESS;
			bool lf = glfwGetKey(gw, GLFW_KEY_LEFT) == GLFW_PRESS;
			bool rg = glfwGetKey(gw, GLFW_KEY_RIGHT) == GLFW_PRESS;
			if (bs && !bsWas) ui.inputBackspace();
			if (en && !enterWas) ui.inputSubmit();
			if (dl && !delWas) ui.inputDelete();
			if (lf && !leftWas) ui.inputCursorLeft();
			if (rg && !rightWas) ui.inputCursorRight();
			bsWas = bs; enterWas = en; delWas = dl; leftWas = lf; rightWas = rg;
		}

		// Rotate sun light with arrow keys
		{
			F32 rotSpeed = 60.0f * dt;
			if (st.isKeyDown(KeyCode::Left))  sunYaw -= rotSpeed;
			if (st.isKeyDown(KeyCode::Right)) sunYaw += rotSpeed;
			if (st.isKeyDown(KeyCode::Up))    sunPitch += rotSpeed;
			if (st.isKeyDown(KeyCode::Down))  sunPitch -= rotSpeed;
			Vec3 sunDir = Vec3(cos(glm::radians(sunYaw)) * cos(glm::radians(sunPitch)),
				-sin(glm::radians(sunPitch)),
				sin(glm::radians(sunYaw)) * cos(glm::radians(sunPitch)));
			LightDesc ld; ld.dir = glm::normalize(sunDir); ld.color = Vec3(sunColorR, sunColorG, sunColorB); ld.intensity = sunIntensity;
			renderer.updateLight(sunHandle, ld);
		}

		// Test light: orbit it (default) or use the position the DebugUI set, then push the state
		// into the light the renderer scatters.
		{
			if (testLightOrbit) {
				const F32 t = (F32)gameTick * 0.6f;
				testLightPos = Vec3(20.0f + cosf(t) * 6.0f, -16.0f, 20.0f + sinf(t) * 6.0f);
			}
			LightDesc tl = testLight;
			tl.type = testLightSpot ? LightType::Spot : LightType::Point;
			tl.pos = testLightPos;
			tl.color = testLightColor;
			tl.intensity = testLightEnabled ? testLightIntensity : 0.0f;
			tl.range = testLightRange;
			// testLightCone is the outer half-angle in degrees; the inner one is 65% of it, so the
			// spotlight's soft edge keeps the ordering the shader expects (inner cos > outer cos).
			tl.outerCone = cosf(glm::radians(testLightCone));
			tl.innerCone = cosf(glm::radians(testLightCone * 0.65f));
			tl.dir = glm::normalize(Vec3(0.25f, -1.0f, -0.25f));
			if (testLightHandle.isValid()) renderer.updateLight(testLightHandle, tl);
			testLight = tl;
			// ---- tiled lighting test lights: created on first enable, intensity zeroed while off -----
			if (extraLightsEnabled && extraLightHandles.empty()) {
				static const Vec3 palette[5] = {
					Vec3(1.0f, 0.25f, 0.2f), Vec3(1.0f, 0.65f, 0.15f), Vec3(0.3f, 1.0f, 0.35f),
					Vec3(0.2f, 0.6f, 1.0f), Vec3(0.75f, 0.35f, 1.0f) };
				for (int row = 0; row < kExtraRows; ++row) {
					for (int col = 0; col < kExtraCols; ++col) {
						LightDesc l;
						l.type = LightType::Point;
						l.pos = Vec3(col * 5.0f, -13.0f, 10.0f + row * 5.0f);
						l.color = palette[col];
						l.intensity = 8.0f;
						l.range = 14.0f;
						if (auto lr = renderer.createLight(l); lr.isOk()) {
							extraLightHandles.push_back(lr.value());
							extraLightDescs.push_back(l);
						}
					}
				}
			}
			for (size_t i = 0; i < extraLightHandles.size(); ++i) {
				LightDesc el = extraLightDescs[i];
				el.intensity = extraLightsEnabled ? el.intensity : 0.0f;
				renderer.updateLight(extraLightHandles[i], el);
			}
			// ---- area light demo: push the DebugUI state into the light ----
			if (areaLightHandle.isValid()) {
				LightDesc al = areaLight;
				al.intensity = areaLightEnabled ? areaLightIntensity : 0.0f;
				renderer.updateLight(areaLightHandle, al);
			}
		}

		fly.update(input, dt, &physicsBodies);
		// The jitter has to be part of the projection the frame is drawn with, so it is set before
		// updateCamera() rebuilds it. Disabled TAA must render unjittered.
		if (taaEffect->enabled()) {
			const Vec2 jp = taaEffect->nextJitterPixels();
			renderer.setProjectionJitter(Vec2(2.0f * jp.x / (F32)std::max(ww, 1u), -2.0f * jp.y / (F32)std::max(wh, 1u)));
		}
		else {
			renderer.setProjectionJitter(Vec2(0.0f));
		}
		renderer.updateCamera(camHandle.value(), fly.toDesc(ww, wh));

		// The render pipeline owns every frame: shadow cascades, geometry
		// submission and the frame tail. There is no inline fallback, so report a
		// missing pipeline once instead of silently rendering nothing.
		if (renderPipeline == nullptr) {
			static bool rpMissingWarned = false;
			if (!rpMissingWarned) { EError("RenderPipeline is unavailable: nothing will be drawn"); rpMissingWarned = true; }
		}

		// Toggled with '1'.
		static bool fogEnabled = true;

		// Update audio listener
		{
			F32 yr = glm::radians(fly.yaw), pr = glm::radians(fly.pitch);
			Vec3 fwd(cos(pr) * cos(yr), sin(pr), cos(pr) * sin(yr));
			Vec3 up(0, 1, 0);
			audio.setListener(fly.pos, fwd, up);
		}
		audio.update(dt); // triggers occlusion raycasts on main thread
		musicCtl.update(dt); // AdaptiveMusic DSL 鎵ц鍣?

		// Physics: step simulation + build instance transforms
		if (modelLoadCompleted.load(std::memory_order_acquire)) {
			physicsWorld.step(dt);

			for (size_t i = 0; i < physHandles.size(); i++) {
				transv[i] = physicsBodies.getWorldTransform(physHandles[i]);
			}

			if (st.wasKeyPressedThisFrame(KeyCode::R)) {
				for (size_t i = 0; i < physHandles.size(); i++) {
					UInt16 x = (UInt16)(i / 100);
					UInt16 y = (UInt16)((i / 10) % 10);
					UInt16 z = (UInt16)(i % 10);
					physicsBodies.setPosition(physHandles[i], Vec3(x * 2, y * 2 + 2, z * 2));
					physicsBodies.setLinearVelocity(physHandles[i], Vec3(0));
				}
				EInfo("Physics: reset all bodies");
			}
		}

		debugUI.beginFrame(ww, wh);

		// Furina instance + GPU-cull data. It feeds the pipeline's indirect scene
		// draws (raster mode) and its indirect shadow pass, so it is refreshed
		// once per frame, before the geometry passes run.
		auto updateFurinaCull = [&](const Mat4& view, const Mat4& proj) {
			auto fp = compute.computeFrustumPlanes(proj * view);
			// Upload world matrices to GPU
			{
				Vector<Mat4> wm(1000);
				for (size_t i = 0; i < 1000; i++) wm[i] = transv[i].computeWorldMatrix();
				compute.updateBuffer(worldMatBuf, wm.data(), static_cast<UInt32>(1000 * sizeof(Mat4)));
			}
			// Upload culling instances
			{
				Vector<CullingInstance> insts(1000);
				for (size_t i = 0; i < 1000; i++) {
					insts[i].boundSphere = Vec4(transv[i].position, cullSphereRadius);
					insts[i].drawIndex = static_cast<UInt32>(i);
				}
				compute.updateBuffer(cullInstBuf, insts.data(), static_cast<UInt32>(insts.size() * sizeof(CullingInstance)));
			}
			// Indirect draw arguments per mesh. instanceCount stays 0 here: the
			// culling shader accumulates it as it finds visible instances, so the
			// arguments are complete when the dispatch returns and no GPU->CPU
			// readback is needed to submit the draw.
			IndirectDrawArgs argsTmpl[8] = {};
			if (!model.empty()) {
				const UInt32 meshCount = static_cast<UInt32>(std::min<size_t>(model.size(), 8));
				for (UInt32 mi = 0; mi < meshCount; mi++) {
					auto sub = renderer.getSubMesh(model[mi], 0);
					argsTmpl[mi].indexCount = static_cast<UInt32>(sub.indexCount);
					argsTmpl[mi].firstIndex = static_cast<UInt32>(sub.indexOffset);
					argsTmpl[mi].baseVertex = static_cast<UInt32>(sub.vertexOffset);
				}
				compute.updateBuffer(argsBuf, argsTmpl, sizeof(argsTmpl));
				// Same draws, but every instance: the shadow map must not inherit the camera cull.
				IndirectDrawArgs shadowTmpl[8] = {};
				for (UInt32 mi = 0; mi < meshCount; mi++) {
					shadowTmpl[mi].indexCount = argsTmpl[mi].indexCount;
					shadowTmpl[mi].firstIndex = argsTmpl[mi].firstIndex;
					shadowTmpl[mi].baseVertex = argsTmpl[mi].baseVertex;
					shadowTmpl[mi].instanceCount = 1000;
				}
				compute.updateBuffer(shadowArgsBuf, shadowTmpl, sizeof(shadowTmpl));
				compute.setCullingView(proj * view, Vec3(glm::inverse(view)[3]), (UInt32)ww, (UInt32)wh, fabsf(proj[1][1]));
				// Hi-Z occlusion: the HZB is built from the depth of the PREVIOUS frame (the depth
				// target still holds it here - the scene pass clears it later). Skip the very first
				// frame, where that texture has never been written.
				static int hiZWarm = 0;
				const bool hiZOn = hiZEnabled && hiZWarm > 0;
				if (hiZOn) compute.buildHiZ(renderer.getDepthFloatSRV(), (UInt32)ww, (UInt32)wh);
				compute.setHiZMargin(1.1f, hiZMarginPx);
				compute.setHiZEnabled(hiZOn);
				++hiZWarm;
				compute.updateCullingCB(cullCBBuf, fp, 1000,
					argsTmpl[0].indexCount, argsTmpl[0].firstIndex, argsTmpl[0].baseVertex, meshCount);
				// Clear the compaction counter before dispatch
				{ UInt32 zero = 0; compute.updateBuffer(counterBuf, &zero, sizeof(zero)); }
				compute.dispatchCullingCompact(cullInstBuf, cullCBBuf, cullVisBuf, indicesBuf, counterBuf, argsBuf, 1000);
				// The on-screen "GPU cull" counter still needs the value on the CPU.
				// Reading it is a device synchronisation, so refresh it every so
				// often instead of every frame; the draw itself does not wait.
				static UInt32 cullStatFrame = 0;
				if ((cullStatFrame++ % 30) == 0) {
					UInt32 visCount = 0;
					compute.readback(cullStgBuf, counterBuf, sizeof(UInt32), &visCount);
					gpuVisCount = visCount;
				}
			}
			};

		// ---- Render pipeline path ----
		if (renderPipeline) {
			RenderFrame frame;
			frame.deltaTime = dt;
			frame.timeSec = (F32)gameTick * 0.02f;
			frame.width = ww;
			frame.height = wh;
			renderer.getCameraMatrices(frame.view, frame.proj);
			frame.cameraPos = fly.pos;
			frame.hybrid = hybridRT;
			frame.denoise = rtDenoise;
			frame.denoiserSelection = rtDenoiserSel;
			frame.denoiseStrength = rtDenoiseStrength;

			// Shadow cascade fitting inputs (the pipeline runs the pass itself).
			{
				auto camDesc = fly.toDesc(ww, wh);
				frame.shadowLightDir = glm::normalize(Vec3(cos(glm::radians(sunYaw)) * cos(glm::radians(sunPitch)),
					-sin(glm::radians(sunPitch)), sin(glm::radians(sunYaw)) * cos(glm::radians(sunPitch))));
				F32 yr = glm::radians(fly.yaw), pr = glm::radians(fly.pitch);
				frame.shadowEye = fly.pos;
				frame.shadowCenter = fly.pos + Vec3(cos(pr) * cos(yr), sin(pr), cos(pr) * sin(yr));
				frame.shadowFov = glm::radians(camDesc.fov);
				frame.shadowAspect = (F32)ww / (F32)wh;
				frame.shadowNear = camDesc.nearP;
				frame.shadowFar = camDesc.farP;
			}

			// Scene geometry. One description feeds the colour pass and the shadow
			// pass, so a mesh can never be visible but unshadowed. The mesh shader
			// path submits it as draw groups (one DrawMesh for the whole scene);
			// everything else goes through the explicit list.
			frame.useMeshShaderScene = msFurinaScene && msMeshesRegistered && meshShader.isReady();
			if (frame.useMeshShaderScene) {
				msAddGroup(frame.meshGroups, msTerrIdx, msTerrCount, { Transform{}.computeWorldMatrix() });
				msAddGroup(frame.meshGroups, msWallIdx, msWallCount, { Transform{ .position = Vec3(20, -19, 20) }.computeWorldMatrix() });
				if (emissiveCubeMesh.isValid()) msAddGroup(frame.meshGroups, msCubeIdx, msCubeCount, { emissiveCubeTf.computeWorldMatrix() });
				{
					Vector<Mat4> wm(std::min<size_t>(1000, (size_t)msInstBudget));
					for (size_t i = 0; i < wm.size(); i++) wm[i] = transv[i].computeWorldMatrix();
					msAddGroup(frame.meshGroups, msFurinaIdx, msFurinaCount, wm);
				}
				if (!fly.boundToBody && fly.cameraBody != InvalidRigidBody && msFurinaCount > 0)
					msAddGroup(frame.meshGroups, msFurinaIdx, msFurinaCount, { physicsBodies.getWorldTransform(fly.cameraBody).computeWorldMatrix() });
			}

			// Explicit geometry: static meshes first, then the bodies.
			for (auto& terrMesh : terrian) {
				SceneDraw d; d.kind = SceneDraw::Kind::Single; d.mesh = terrMesh; frame.sceneDraws.push_back(std::move(d));
			}
			for (auto& wallMesh : wall) {
				SceneDraw d; d.kind = SceneDraw::Kind::Single; d.mesh = wallMesh;
				d.transform.position = Vec3(20, -19, 20);
				frame.sceneDraws.push_back(std::move(d));
			}
			if (emissiveCubeMesh.isValid()) {
				SceneDraw d; d.kind = SceneDraw::Kind::Single; d.mesh = emissiveCubeMesh;
				d.transform = emissiveCubeTf;
				if (emissiveCubeMesh.isValid() && testLightEnabled) {
					// Marker so the light has a visible position: a shrunken emissive cube, drawn with the
					// same mesh (and therefore the same emissive material) as the scene's lamp.
					SceneDraw d; d.kind = SceneDraw::Kind::Single; d.mesh = emissiveCubeMesh;
					d.transform.position = testLightPos;
					d.transform.scale = Vec3(0.25f);
					frame.sceneDraws.push_back(std::move(d));
				}
				frame.sceneDraws.push_back(std::move(d));
			}
			if (!model.empty() && modelLoadCompleted.load(std::memory_order_acquire)) {
				// The explicit submission path needs an entry per mesh. The raster
				// pass draws through the GPU-cull buffers, the hybrid pass draws
				// every body directly (its G-buffer pass does no culling of its
				// own). The mesh shader path already covers this geometry above,
				// but the shadow pass still walks this list.
				if (!hybridRT) {
					updateFurinaCull(frame.view, frame.proj);
					for (size_t mi = 0; mi < model.size(); mi++) {
						SceneDraw d; d.kind = SceneDraw::Kind::Indirect; d.mesh = model[mi];
						d.worldMatricesSRV = wmSRV;
						d.indicesSRV = idxSRV;
						d.indirectArgs = argsBuf;
						d.argsByteOffset = static_cast<UInt32>(mi * sizeof(IndirectDrawArgs));
						// Uncompacted pair for the shadow pass (see the buffer comment above).
						d.shadowIndirectArgs = shadowArgsBuf;
						d.shadowArgsByteOffset = static_cast<UInt32>(mi * sizeof(IndirectDrawArgs));
						d.shadowInstanceIndicesSRV = identityIdxSRV;
						frame.sceneDraws.push_back(std::move(d));
					}
				}
				else if (!frame.useMeshShaderScene) {
					Vector<Mat4> wmats(std::min<size_t>(1000, (size_t)msInstBudget));
					for (size_t i = 0; i < wmats.size(); i++) wmats[i] = transv[i].computeWorldMatrix();
					for (size_t mi = 0; mi < model.size(); mi++) {
						SceneDraw d; d.kind = SceneDraw::Kind::Instanced; d.mesh = model[mi];
						d.matrices = wmats;
						frame.sceneDraws.push_back(std::move(d));
					}
				}
				// Free-fly camera body, when the explicit path is drawing the model.
				if (!frame.useMeshShaderScene && !fly.boundToBody && fly.cameraBody != InvalidRigidBody) {
					Vector<Mat4> camMat = { physicsBodies.getWorldTransform(fly.cameraBody).computeWorldMatrix() };
					for (size_t mi = 0; mi < model.size(); mi++) {
						SceneDraw d; d.kind = SceneDraw::Kind::Instanced; d.mesh = model[mi];
						d.matrices = camMat;
						frame.sceneDraws.push_back(std::move(d));
					}
				}
			}

			// Fog cloud around the camera.
			{
				if (st.wasKeyPressedThisFrame(KeyCode::Num1)) { fogEnabled = !fogEnabled; EInfo("Fog: {}", fogEnabled ? "ON" : "OFF"); }
				// The 240 billboard quads were the old stand-in for fog; the volumetric medium replaces
				// them when it is on, so the two never stack up.
				if (fogEnabled && !hybridRT && !volumetric.config().enabled) {
					static constexpr int N = 240;
					static Vector<RenderSubsystem::BillboardDesc> fogs(N);
					F32 t = (F32)(gameTick * 0.015);
					for (int i = 0; i < N; i++) {
						F32 phi = acosf(1.0f - 2.0f * ((F32)i + 0.5f) / N);
						F32 theta = glm::two_pi<F32>() * (F32)i * 1.61803398875f;
						F32 r = 3.0f + sinf(t * 0.7f + i * 0.5f) * 0.4f + sinf(i * 2.3f) * 0.6f;
						fogs[i].position = fly.pos + Vec3(sinf(phi) * cosf(theta) * r,
							cosf(phi) * r + sinf(t + i * 0.3f) * 0.2f, sinf(phi) * sinf(theta) * r);
						fogs[i].size = Vec2(2.5f + sinf(i * 1.7f + t) * 0.5f);
						fogs[i].color = Vec4(1, 1, 1, 0.3f + sinf(i * 2.6f + t) * 0.4f);
					}
					frame.billboards = fogs;
				}
			}

			// The M1 diagnostic grid lives inside the scene pass.
			if (msTestGrid && meshShader.isReady()) {
				frame.sceneExtras = [&](RenderSubsystem&) -> Result<void, CoreError> {
					Mat4 msView, msProj; renderer.getCameraMatrices(msView, msProj);
					const auto mg = meshShader.drawGrid(msView, msProj, (F32)gameTick * 0.02f);
					return mg.isErr() ? Result<void, CoreError>(CoreError::OperationFailed) : Result<void, CoreError>{};
					};
			}

			// Hybrid: G-buffer targets, RT scene and trace constants.
			frame.gBufferColor = gbufColor;
			frame.gBufferNormal = gbufNormal;
			frame.gBufferEmissive = gbufEmissive;
			frame.gBufferDepth = gbufDepth;
			frame.resolveColor = resColor;
			frame.resolveNormal = resNormal;
			frame.resolveEmissive = resEmissive;
			frame.resolveDepth = resDepth;
			frame.rtTex = rtTex;
			frame.rtAlbedo = rtAlbedo;
			frame.rtNormal = rtNormal;
			frame.rtDrawMode = (UInt32)rtDrawMode;
			frame.lightColor = Vec3(sunColorR, sunColorG, sunColorB);
			if (hybridRT) {
				rayTracing.setSkybox(s_skyMode == 3, skyCubeTexHandle, s_skyCorners);
				frame.rtConstants.lightDir = Vec4(glm::normalize(-frame.shadowLightDir), 0.0f);
				frame.rtConstants.maxRayLength = 100.0f;
				// rtConstants.ambientLight is filled by the pipeline from the renderer's ambient
				// strength: the reflection hit point scales the sky irradiance by it, exactly like the
				// raster path's indirect diffuse. A constant here would only darken reflections.
				frame.rtConstants.ambientLight = 1.0f; // overwritten by RenderPipeline::render()
				frame.rtConstants.lightIntensity = sunIntensity;
				frame.rtConstants.lightColor = Vec4(sunColorR, sunColorG, sunColorB, 0.0f);
				frame.rtConstants.shadowPCF = rtShadowPCF;
				frame.rtConstants.aoRadius = rtAoRadius;
				frame.rtConstants.aoSamples = rtAoSamples;
				frame.rtConstants.lightSize = rtLightSize;
				frame.rtConstants.reflectionBlur = rtReflectionBlur;
				frame.rtConstants.maxBounces = rtMaxBounces;
				frame.rtConstants.bounceRoughness = rtBounceRoughness;
				frame.rtConstants.reflectionSamples = rtReflectionSamples;
				frame.rtConstants.reflectionMinRays = rtMinRaysFraction;
				frame.rtConstants.reflectionCone = rtReflectionCone;
				frame.rtConstants.reflectionShadowPCF = rtReflectionShadowPCF;
				// One pixel's angular size: seeds the reflection ray cone whose
				// width at the hit picks the prefiltered texture / sky level.
				{
					auto camDesc = fly.toDesc(ww, wh);
					frame.rtConstants.rayConePixelAngle = 2.0f * std::tan(glm::radians(camDesc.fov) * 0.5f) / (F32)std::max(wh, 1u);
				}
				{
					static Vec4 s_disc[8];
					static bool s_discInit = false;
					if (!s_discInit) {
						memset(s_disc, 0, sizeof(s_disc));
						for (int i = 1; i < 16; ++i) {
							float r = std::sqrt((i + 0.5f) / 16.0f) * 0.8f;
							float a = i * 2.399963f;
							Vec2 p(cosf(a) * r, sinf(a) * r);
							s_disc[i / 2][(i % 2) * 2] = p.x;
							s_disc[i / 2][(i % 2) * 2 + 1] = p.y;
						}
						s_discInit = true;
					}
					memcpy(frame.rtConstants.discPoints, s_disc, sizeof(s_disc));
				}
				if (rtResAuto) {
					float minDist = 1e9f;
					for (const auto& t : transv) minDist = std::min(minDist, glm::length(t.position - fly.pos));
					float targetScale = rtResScale;
					if (rtResScale >= 1.0f && minDist > 28.0f) targetScale = 0.5f;
					else if (rtResScale <= 0.5f && minDist < 22.0f) targetScale = 1.0f;
					if (targetScale != rtResScale) { rtResScale = targetScale; createRTTex(ww, wh); }
				}
				frame.rtTex = rtTex;
				frame.rtAlbedo = rtAlbedo;
				frame.rtNormal = rtNormal;
				frame.rtWidth = std::max<UInt32>(1, (UInt32)(ww * rtResScale));
				frame.rtHeight = std::max<UInt32>(1, (UInt32)(wh * rtResScale));

				if (!terrian.empty()) {
					RayTracedObjectGroup g;
					for (auto& terrMesh : terrian) {
						RayTracedObject o; o.mesh = terrMesh;
						o.material = renderer.getSubMesh(terrMesh, 0).material;
						g.objects.push_back(o);
					}
					frame.rtGroups.push_back(std::move(g));
				}
				if (!wall.empty()) {
					RayTracedObjectGroup g;
					g.transform.position = Vec3(20, -19, 20);
					for (auto& wallMesh : wall) {
						RayTracedObject o; o.mesh = wallMesh;
						o.material = renderer.getSubMesh(wallMesh, 0).material;
						g.objects.push_back(o);
					}
					frame.rtGroups.push_back(std::move(g));
				}
				if (emissiveCubeMesh.isValid() && emissiveCubeMat.isValid()) {
					RayTracedObjectGroup g;
					g.transform = emissiveCubeTf;
					RayTracedObject o; o.mesh = emissiveCubeMesh; o.material = emissiveCubeMat;
					g.objects.push_back(o);
					frame.rtGroups.push_back(std::move(g));
				}
				if (!model.empty() && modelLoadCompleted.load(std::memory_order_acquire)) {
					for (size_t i = 0; i < physHandles.size(); ++i) {
						RayTracedObjectGroup g;
						g.transform = physicsBodies.getWorldTransform(physHandles[i]);
						for (size_t mi = 0; mi < model.size(); ++mi) {
							RayTracedObject o; o.mesh = model[mi];
							o.material = renderer.getSubMesh(model[mi], 0).material;
							g.objects.push_back(o);
						}
						frame.rtGroups.push_back(std::move(g));
					}
				}
			}

			const auto pr = renderPipeline->render(frame);
			if (pr.isErr()) {
				static bool rpWarned = false;
				if (!rpWarned) { EError("RenderPipeline frame failed: {}", ToString(pr.error())); rpWarned = true; }
			}
		}
		// The frame tail (UI layers, post-process execute, debug UI, present) is
		// owned by the render pipeline's uiPost / postExecute / uiLate / debugUi /
		// present passes.

		static F64 fpsTimer = 0; static UInt32 fpsCount = 0, lastFps = 0;
		fpsTimer += dt; fpsCount++;
		if (fpsTimer >= 2.0) { lastFps = (UInt32)(fpsCount / fpsTimer); fpsTimer = 0; fpsCount = 0; }
		static F64 titleTimer = 0; titleTimer += dt;
		if (titleTimer >= 0.5) {
			char buf[128]; snprintf(buf, sizeof(buf), "EnderEngine Demo | %u FPS | %u draw calls | sun yaw=%.0f pitch=%.0f | %s | %u frames",
				lastFps, renderer.lastFrameDrawCalls(), sunYaw, sunPitch, renderer.isWireframe() ? "WIRE" : "solid", gameTick);
			window.setTitle(buf); titleTimer = 0;
		}
	}

	audio.shutdown();
	rayTracing.shutdown();
	denoising.shutdown();
	meshShader.shutdown();
	renderer.shutdown();
	dofEffect->shutdown();
	ssrEffect->shutdown();
	ssgiEffect->shutdown();
	ssaoEffect->shutdown();
	taaEffect->shutdown();
	postFX.shutdown();
	postProcess.shutdown();
	debugUI.shutdown();
	input.shutdown();
	jobs.shutdown();
	window.close();
	Engine::shutdown();
	return 0;
}
