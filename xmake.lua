set_project("EnderEngine")
set_xmakever("2.8.0")
add_rules("mode.debug", "mode.release")
add_rules("plugin.compile_commands.autoupdate")


-- ---------------------------------------------------------------------------
-- Language & Standard
-- ---------------------------------------------------------------------------
set_languages("c++20", "c17")

-- ---------------------------------------------------------------------------
-- Platform Defines
-- ---------------------------------------------------------------------------
if is_plat("windows") then
	add_defines("EE_WINDOWS", "NOMINMAX", "WIN32_LEAN_AND_MEAN", "_CRT_SECURE_NO_WARNINGS", "PLATFORM_WIN32")
elseif is_plat("linux") then
	add_defines("EE_LINUX", "PLATFORM_LINUX")
end

-- ---------------------------------------------------------------------------
-- Output Directories
-- ---------------------------------------------------------------------------
set_targetdir("Binary/$(plat)-$(arch)-$(mode)")
set_objectdir("Object")

-- ---------------------------------------------------------------------------
-- Include Directories
-- ---------------------------------------------------------------------------
add_includedirs("Include")
add_includedirs("ThirdParty/uuid_v4")
add_includedirs("ThirdParty/glm")
add_includedirs("ThirdParty/spdlog/include")
add_includedirs("ThirdParty/glfw/include")
add_includedirs("ThirdParty/fastgltf/include")
add_includedirs("ThirdParty/gtest/include")
add_includedirs("ThirdParty/miniaudio")
add_includedirs("ThirdParty/stb")
add_includedirs("ThirdParty/libspng/include")
add_includedirs("ThirdParty/FreeType/include/freetype2")
add_includedirs("ThirdParty/EnderVFiles/include")
add_includedirs("ThirdParty/oidn/include")
add_includedirs("ThirdParty/nrd/Include")
add_includedirs("ThirdParty/nrd/NRDShaders")
add_includedirs("ThirdParty/meshopt/include")
add_includedirs("ThirdParty/OpenSSL/include")
add_includedirs("ThirdParty/zlib/include")
add_includedirs("Backends/SteamAudio/include")
add_includedirs("Backends/DiligentEngine/include")
add_includedirs("Backends/DiligentEngine/include/DiligentTools/Imgui/interface")
add_includedirs("Backends/DiligentEngine/include/DiligentTools/ThirdParty/imgui")
add_includedirs("Backends/DiligentEngine")
add_includedirs("Backends/OIS/include")
add_includedirs("Backends/PhysX/include")
add_includedirs("Backends/RmlUi/include")

-- ---------------------------------------------------------------------------
-- Mode Configuration
-- ---------------------------------------------------------------------------
if is_mode("debug") then
	add_defines("EE_DEBUG")
	set_symbols("debug")
	set_optimize("none")
	if is_plat("windows") then
		add_cxflags("/MDd", {force = true})
	end
else
	set_optimize("fastest")
	if is_plat("windows") then
		-- Release: disable RTTI and exceptions
		add_cxflags("/GR-", "/EHs-c-", "/MD", "/arch:AVX2", {force = true})
	elseif is_plat("linux") then
		add_cxflags("-fno-rtti", "-fno-exceptions", {force = true})
	end
end

-- ---------------------------------------------------------------------------
-- Optional: engine pool allocator for the global heap
--
-- `xmake f --pool_allocator=y` routes every plain new/delete (all std:: containers,
-- make_unique/make_shared, ...) through the engine's pool allocator instead of the CRT.
-- Process-wide: it must be set for every target, which is why it is a project option and
-- not a per-target define.
-- ---------------------------------------------------------------------------
option("pool_allocator")
	set_default(true)
	set_showmenu(true)
	set_description("Route the global operator new/delete through Memorizer's pools")
option_end()

if has_config("pool_allocator") then
	add_defines("EE_POOL_GLOBAL_NEW")
end

-- ---------------------------------------------------------------------------
-- Platform System Links
-- ---------------------------------------------------------------------------
if is_plat("windows") then
	add_syslinks("user32", "dbghelp", "kernel32", "gdi32", "shell32", "comdlg32", "d3d11", "d3d12", "dxgi", "dxguid", "d3dcompiler", "onecore")
	add_cxflags("/W4", "/utf-8", "/permissive", {force = true})
elseif is_plat("linux") then
	add_syslinks("pthread", "dl")
	add_cxflags("-Wall", "-Wextra", {force = true})
end

-- ---------------------------------------------------------------------------
-- Third-party Library Paths (mode-dependent)
-- ---------------------------------------------------------------------------
if is_mode("debug") then
	add_linkdirs("ThirdParty/spdlog/lib")
	add_linkdirs("ThirdParty/glfw/lib-vc2022")
	add_linkdirs("ThirdParty/fastgltf/lib")
	add_linkdirs("Backends/DiligentEngine/lib/DiligentCore/Debug")
	add_linkdirs("Backends/DiligentEngine/lib/DiligentTools/Debug")
	add_linkdirs("Backends/DiligentEngine/lib/DiligentFX/Debug")
	add_linkdirs("Backends/DiligentEngine/lib/NvApi/amd64")
	add_linkdirs("Backends/OIS/lib")
	add_linkdirs("Backends/PhysX/bin/win.x86_64.vc143.md/debug")
	add_linkdirs("Backends/SteamAudio/lib/windows-x64")
	add_linkdirs("Backends/RmlUi/Bin/Debug")
	add_linkdirs("ThirdParty/libspng/lib/Debug")
	add_linkdirs("ThirdParty/FreeType/lib")
	add_linkdirs("ThirdParty/EnderVFiles/bin")
	add_linkdirs("ThirdParty/oidn/lib")
	add_linkdirs("ThirdParty/nrd/Lib/Debug")
	add_linkdirs("ThirdParty/meshopt/lib/Debug")
	add_linkdirs("ThirdParty/OpenSSL/lib")
	add_linkdirs("ThirdParty/zlib/lib")
else
	add_linkdirs("ThirdParty/spdlog/lib")
	add_linkdirs("ThirdParty/glfw/lib-vc2022")
	add_linkdirs("ThirdParty/fastgltf/lib")
	add_linkdirs("Backends/DiligentEngine/lib/DiligentCore/RELEASE")
	add_linkdirs("Backends/DiligentEngine/lib/DiligentTools/RELEASE")
	add_linkdirs("Backends/DiligentEngine/lib/DiligentFX/RELEASE")
	add_linkdirs("Backends/DiligentEngine/lib/NvApi/amd64")
	add_linkdirs("Backends/OIS/lib")
	add_linkdirs("Backends/PhysX/bin/win.x86_64.vc143.md/release")
	add_linkdirs("Backends/SteamAudio/lib/windows-x64")
	add_linkdirs("Backends/RmlUi/Bin/Release")
	add_linkdirs("ThirdParty/libspng/lib/Release")
	add_linkdirs("ThirdParty/FreeType/lib")
	add_linkdirs("ThirdParty/EnderVFiles/bin")
	add_linkdirs("ThirdParty/oidn/lib")
	add_linkdirs("ThirdParty/nrd/Lib/Release")
	add_linkdirs("ThirdParty/meshopt/lib/Release")
	add_linkdirs("ThirdParty/OpenSSL/lib")
	add_linkdirs("ThirdParty/zlib/lib")
end

-- ---------------------------------------------------------------------------
-- EnderEngineCore (Shared DLL)
-- ---------------------------------------------------------------------------
target("EnderEngineCore")
	set_kind("shared")
	add_defines("EE_EXPORTS", { private = true })

	add_includedirs("Include/Engine", { private = true })

	-- Headers
	add_headerfiles("Include/Engine/**/*.hpp")
	add_headerfiles("Include/Engine/**/*.h")

	-- Sources
	add_files("Source/Engine/**/*.cpp")
	add_files("Source/Engine/**/*.c")
	add_headerfiles("Source/Engine/**/*.hpp")

	-- DLL properties (.rc, Windows only)
	if is_plat("windows") then
		add_files("Source/Engine/Core/Version.rc")
	end

	-- Macros
	add_defines("EE_PHYSICS_BACKEND_PHYSX5")

	-- Libraries: Memorizer, EnderVFiles2
	add_deps("Memorizer", "EnderVFiles2")

	-- Third-party libraries
	if is_mode("debug") then
		add_links("spdlogd")
		add_links("glfw3dll")
		add_links("fastgltfd")
		add_links("OIS_d")
		add_links("spng")
		add_links("freetyped")
		add_links("DiligentCore")
		add_links("Diligent-Imgui")
		add_links("GraphicsEngineD3D11_64d")
		add_links("GraphicsEngineD3D12_64d")
		add_links("GraphicsEngineVk_64d")
		add_links("DiligentTools")
		add_links("DiligentFX")
		add_links("Archiver_64d")
		add_links("GenericCodeGend")
		add_links("glslangd")
		add_links("MachineIndependentd")
		add_links("OSDependentd")
		add_links("spirv-cross-cored")
		add_links("spirv-cross-glsld")
		add_links("SPIRV-Tools-opt")
		add_links("SPIRV-Tools")
		add_links("SPIRVd")
		add_links("LibJpeg")
		add_links("libpng16_staticd")
		add_links("LibTiff")
		add_links("ZLib")
		add_links("PhysX_64")
		add_links("PhysXCharacterKinematic_static_64")
		add_links("PhysXCommon_64")
		add_links("PhysXCooking_64")
		add_links("PhysXExtensions_static_64")
		add_links("PhysXFoundation_64")
		add_links("PhysXPvdSDK_static_64")
		add_links("PhysXTask_static_64")
		add_links("PhysXVehicle2_static_64")
		add_links("PVDRuntime_64")
		add_links("phonon")
		add_links("EnderVFiles")
		add_links("OpenImageDenoise")
		add_links("OpenImageDenoise_core")
		add_links("NRD")
		add_links("meshoptimizer")
		add_links("libcrypto")
		add_links("rmlui")
		add_links("rmlui_debugger")
		add_links("zd")
	else
		add_links("spdlog")
		add_links("glfw3dll")
		add_links("fastgltf")
		add_links("OIS")
		add_links("spng")
		add_links("freetype")
		add_links("DiligentCore")
		add_links("Diligent-Imgui")
		add_links("GraphicsEngineD3D11_64r")
		add_links("GraphicsEngineD3D12_64r")
		add_links("GraphicsEngineVk_64r")
		add_links("DiligentTools")
		add_links("DiligentFX")
		add_links("Archiver_64r")
		add_links("GenericCodeGen")
		add_links("glslang")
		add_links("MachineIndependent")
		add_links("OSDependent")
		add_links("spirv-cross-core")
		add_links("spirv-cross-glsl")
		add_links("SPIRV-Tools-opt")
		add_links("SPIRV-Tools")
		add_links("SPIRV")
		add_links("LibJpeg")
		add_links("libpng16_static")
		add_links("LibTiff")
		add_links("ZLib")
		add_links("PhysX_64")
		add_links("PhysXCharacterKinematic_static_64")
		add_links("PhysXCommon_64")
		add_links("PhysXCooking_64")
		add_links("PhysXExtensions_static_64")
		add_links("PhysXFoundation_64")
		add_links("PhysXTask_static_64")
		add_links("PhysXVehicle2_static_64")
		add_links("phonon")
		add_links("EnderVFiles")
		add_links("OpenImageDenoise")
		add_links("OpenImageDenoise_core")
		add_links("NRD")
		add_links("meshoptimizer")
		add_links("libcrypto")
		add_links("rmlui")
		add_links("z")
	end
	add_includedirs("Backends/DiligentEngine/include/DiligentFX", { private = true })
	add_includedirs("Backends/DiligentEngine/include/DiligentFX/PostProcess", { private = true })

	-- UI backend runtime deps: EnderEngineCore links rmlui (and FreeType underneath it), so
	-- every executable that loads the engine DLL needs these next to it. They live in the
	-- same target directory as all executables, so copying once here covers Demo, TestCore
	-- and the tools. Vendored binaries are in Backends/RmlUi/Bin and ThirdParty/FreeType.
	after_build(function(target)
		if is_plat("windows") then
			-- A running test/demo keeps the DLLs mapped, so only deploy them when the output
			-- directory does not have them yet (fresh checkout / clean build dir). This never
			-- fails the build because of a mapped file and leaves existing copies untouched.
			local function deploy(src, dst)
				if os.isfile(src) and not os.isfile(dst) then
					os.cp(src, dst)
				end
			end
			local rmlUiBin = is_mode("debug") and "Backends/RmlUi/Bin/Debug" or "Backends/RmlUi/Bin/Release"
			if os.isdir(rmlUiBin) then
				deploy(rmlUiBin .. "/rmlui.dll", path.join(target:targetdir(), "rmlui.dll"))
				if os.isfile(rmlUiBin .. "/rmlui_debugger.dll") then
					deploy(rmlUiBin .. "/rmlui_debugger.dll", path.join(target:targetdir(), "rmlui_debugger.dll"))
				end
			end
			local ftBin = "ThirdParty/FreeType/bin"
			if os.isdir(ftBin) then
				local ftName = is_mode("debug") and "freetyped.dll" or "freetype.dll"
				deploy(ftBin .. "/" .. ftName, path.join(target:targetdir(), ftName))
			end
		end
	end)
target_end()

-- ---------------------------------------------------------------------------
-- TestCore (Test Executable)
-- ---------------------------------------------------------------------------
target("TestCore")
	set_kind("binary")
	add_deps("EnderEngineCore")
	add_files("Tests/*.cpp")
	-- The global operator new replacement has to exist in every module that allocates
	-- (see Source/Engine/Core/PoolNew.cpp); it forwards to the engine's pools.
	if has_config("pool_allocator") then
		add_files("Source/Engine/Core/PoolNew.cpp")
	end
	-- Mirrors EnderEngineCore/Demo: some engine headers include each other as
	-- <Core/...>, which resolves relative to Include/Engine.
	add_includedirs("Include/Engine", { private = true })

	if is_mode("debug") then
		add_linkdirs("ThirdParty/gtest/lib")
		add_links("gtestd", "gtest_maind")
	else
		add_linkdirs("ThirdParty/gtest/lib")
		add_links("gtest", "gtest_main")
	end
	-- TestRmlUi exercises RmlUi directly (headless, mock interfaces) without the engine UI
	-- module, so the test executable links the UI backend library itself. Link directories
	-- are added globally above for the active mode.
	add_links("rmlui")

target_end()

-- ---------------------------------------------------------------------------
-- Demo (Optional Application)
-- ---------------------------------------------------------------------------
target("Demo")
	set_kind("binary")
	add_deps("EnderEngineCore", "EnderEngine.Extension.HelloWorld", "EnderEngine.Extension.AdaptiveMusic")
	add_files("Demo/*.cpp")
	-- The global operator new replacement has to exist in every module that allocates
	-- (see Source/Engine/Core/PoolNew.cpp); it forwards to the engine's pools.
	if has_config("pool_allocator") then
		add_files("Source/Engine/Core/PoolNew.cpp")
	end

	-- Inherit include paths from EnderEngineCore
	add_includedirs("Include/Engine")
	add_includedirs("Include")
	add_includedirs("ThirdParty/glfw/include")
	add_includedirs("ThirdParty/glm")
	add_includedirs("Extensions")
	add_includedirs("Extensions/AdaptiveMusic/include")

	add_defines("EE_PHYSICS_BACKEND_PHYSX5")

	-- GLFW is already globally included and linked via EnderEngineCore,
	-- but the Demo needs to link against glfw3 directly for its own main().
	if is_mode("debug") then
		add_links("glfw3dll")
	else
		add_links("glfw3dll")
	end

	-- Windows system libs needed for GLFW and window creation
	add_syslinks("gdi32", "user32", "shell32", "d3d12", "dxgi", "d3dcompiler")

	-- Copy the DirectX Shader Compiler (dxcompiler.dll + dxil.dll) next to the
	-- executable so that Diligent can compile Shader Model 6.0+ (ray tracing).
	-- Required for the RayTracingSubsystem's inline ray tracing (SM 6.5).
	-- Also copy the Open Image Denoise runtime DLLs (all-GPU denoiser).
	after_build(function(target)
		if is_plat("windows") then
			local kits = "C:/Program Files (x86)/Windows Kits/10/bin"
			local best = nil
			for _, dir in ipairs(os.dirs(kits .. "/*")) do
				if os.isfile(dir .. "/x64/dxcompiler.dll") then
					if best == nil or dir > best then
						best = dir
					end
				end
			end
			if best then
				local x64 = best .. "/x64"
				os.cp(x64 .. "/dxcompiler.dll", path.join(target:targetdir(), "dxcompiler.dll"))
				if os.isfile(x64 .. "/dxil.dll") then
					os.cp(x64 .. "/dxil.dll", path.join(target:targetdir(), "dxil.dll"))
				end
			end
			local oidnBin = "ThirdParty/oidn/bin"
			if os.isdir(oidnBin) then
				os.cp(oidnBin .. "/*.dll", target:targetdir())
			end
			-- Demo RmlUi documents/stylesheets copied from Demo/ui -> <out>/ui.
			-- (RmlUi/FreeType runtime DLLs are copied by the EnderEngineCore target.)
			if os.isdir("Demo/ui") then
				-- The destination directory must exist first: os.cp with a non-existent
				-- directory target would treat it as a file and collapse every source into it.
				local uiDir = path.join(target:targetdir(), "ui")
				os.mkdir(uiDir)
				os.cp("Demo/ui/*", uiDir)
			end
			if is_mode("debug") then
				local nrdBin = "ThirdParty/nrd/Lib/Debug"
				if os.isdir(nrdBin) then
					os.cp(nrdBin .. "/NRD.dll", target:targetdir())
				end
			else
				local nrdBin = "ThirdParty/nrd/Lib/Release"
				if os.isdir(nrdBin) then
					os.cp(nrdBin .. "/NRD.dll", target:targetdir())
				end
			end
			if is_mode("debug") then
				local meshoptBin = "ThirdParty/meshopt/bin/Debug"
				if os.isdir(meshoptBin) then
					os.cp(meshoptBin .. "/meshoptimizer.dll", target:targetdir())
					os.cp(meshoptBin .. "/meshoptimizer.pdb", target:targetdir())
				end
			else
				local meshoptBin = "ThirdParty/meshopt/bin/Release"
				if os.isdir(meshoptBin) then
					os.cp(meshoptBin .. "/meshoptimizer.dll", target:targetdir())
				end
			end
		end
	end)

target_end()

-- ---------------------------------------------------------------------------
-- HelloWorld Extension (To show extension functions)
-- ---------------------------------------------------------------------------
target("EnderEngine.Extension.HelloWorld")
	set_kind("shared")
	add_defines("EEEXT_H0_EXPORTS", { private = true })
	add_deps("EnderEngineCore")
	add_headerfiles("Extensions/HelloWorld/HelloWorldExt.hpp")
	add_files("Extensions/HelloWorld/HelloWorldExt.cpp")
	if has_config("pool_allocator") then
		add_files("Source/Engine/Core/PoolNew.cpp")
	end
target_end()

target("EnderEngine.Extension.AdaptiveMusic")
	set_kind("shared")
	add_defines("EEEXT_A0_EXPORTS", { private = true })
	add_deps("EnderEngineCore")
	add_includedirs("Extensions/AdaptiveMusic/include")
	add_headerfiles("Extensions/AdaptiveMusic/include/EngineExt/AdaptiveMusic.hpp")
	add_files("Extensions/AdaptiveMusic/src/*.cpp")
	if has_config("pool_allocator") then
		add_files("Source/Engine/Core/PoolNew.cpp")
	end
target_end()

-- ---------------------------------------------------------------------------
-- MeshCooking (Offline tool for cooking collision meshes)
-- ---------------------------------------------------------------------------
target("MeshCooking")
	set_kind("binary")
	add_files("Tools/MeshCooking/*.cpp")
	add_includedirs("ThirdParty/fastgltf/include")
	add_includedirs("ThirdParty/cxxopts/include")
	add_includedirs("Backends/PhysX/include")
	if is_mode("debug") then
		add_linkdirs("ThirdParty/fastgltf/lib")
		add_linkdirs("Backends/PhysX/bin/win.x86_64.vc143.md/debug")
	else
		add_linkdirs("ThirdParty/fastgltf/lib")
		add_linkdirs("Backends/PhysX/bin/win.x86_64.vc143.md/release")
	end
	add_links("PhysX_64", "PhysXCommon_64", "PhysXFoundation_64", "PhysXCooking_64", "PhysXExtensions_static_64")
	if is_mode("debug") then
		add_links("fastgltfd")
	else
		add_links("fastgltf")
	end
target_end()

-- ---------------------------------------------------------------------------
-- AOBaker (Offline ambient occlusion baker for glTF/GLB models)
-- ---------------------------------------------------------------------------
target("AOBaker")
	set_kind("binary")
	add_files("Tools/AOBaker/*.cpp")
	add_includedirs("ThirdParty/fastgltf/include")
	add_includedirs("ThirdParty/cxxopts/include")
	add_includedirs("ThirdParty/glm")
	add_includedirs("ThirdParty/stb")
	add_linkdirs("ThirdParty/fastgltf/lib")
	if is_mode("debug") then
		add_links("fastgltfd")
	else
		add_links("fastgltf")
	end
target_end()
-- ---------------------------------------------------------------------------
-- ResourcePacker (Pack all resources to publish)
-- ---------------------------------------------------------------------------
target("ResourcePacker")
	set_kind("binary")
	add_files("Tools/ResourcePacker/*.cpp")
	add_includedirs("ThirdParty/EnderVFiles/include")
	add_linkdirs("ThirdParty/EnderVFiles/bin")
	add_links("EnderVFiles")

target_end()

-- ---------------------------------------------------------------------------
-- LocalizationGenerator (Convert all localization jsons to .hpp headers)
-- ---------------------------------------------------------------------------
target("L10nGenerator")
	set_kind("binary")
	add_files("Tools/LocalizationGenerator/*.cpp")
	add_includedirs("Tools/LocalizationGenerator")
	add_headerfiles("Tools/LocalizationGenerator/*.hpp")
	add_includedirs("ThirdParty/cxxopts/include")
	add_deps("EnderEngineCore")
	
	-- Dependency: simdjson
	add_files("ThirdParty/simdjson/simdjson.cpp")
	add_headerfiles("ThirdParty/simdjson/simdjson.h")
	add_includedirs("ThirdParty/simdjson")

target_end()

-- ---------------------------------------------------------------------------
-- dxcreflect (Offline tool: reflect DXBC/DXIL shader containers via DXC's
-- IDxcContainerReflection - used by Tools/nrd/nrd_compile_shaders.ps1 to
-- generate the per-shader resource name tables for the NRD subsystem)
-- ---------------------------------------------------------------------------
target("dxcreflect")
	set_kind("binary")
	add_files("Tools/nrd/dxcreflect/*.cpp")
	if is_plat("windows") then
		add_syslinks("kernel32", "dxguid")
	end

target_end()

-- ---------------------------------------------------------------------------
-- Libraries
-- ---------------------------------------------------------------------------
includes("Libraries/EnderVFiles2") -- EnderVFiles2
includes("Libraries/Memorizer") -- Memorizer and Benchmark
includes("Libraries/EnderGameFramework") -- EGF

-- ---------------------------------------------------------------------------
-- Packer2 (Offline EnderVFiles2 package builder)
-- ---------------------------------------------------------------------------
target("Packer2")
	set_kind("binary")
	add_files("Tools/Packer2/*.cpp")
	add_includedirs("ThirdParty/cxxopts/include")
	add_includedirs("Libraries/EnderVFiles2/include")
	add_defines("CXXOPTS_NO_EXCEPTIONS", "CXXOPTS_NO_RTTI")
	add_deps("EnderVFiles2")
	add_linkdirs("ThirdParty/OpenSSL/lib")
	add_linkdirs("ThirdParty/zlib/lib")
	add_links("libcrypto")
	if is_mode("debug") then
		add_links("zd")
	else
		add_links("z")
	end

target_end()
