project "TomCat"
	kind"StaticLib"
	language "C++"
	cppdialect"C++20"
	staticruntime "off"

targetdir ("../TomCat/bin/" .. outputdir .."/%{prj.name}")
objdir ("../TomCat/bin-int/" .. outputdir .."/%{prj.name}")

	pchheader "tcpch.h"
	pchsource "src/tcpch.cpp"

	files
	{
		"src/**.h",
		"src/**.cpp",
		"vendor/glm/glm/**.hpp",
		"vendor/glm/glm/**.inl",
		"vendor/stb_image/**.h",
		"vendor/stb_image/**.cpp",
        "vendor/meshoptimizer/simplifier.cpp",
        "vendor/harfbuzz/src/harfbuzz.cc",
        "vendor/astcenc/Source/astcenc_*.cpp",
        "vendor/etc2comp/EtcLib/**.cpp",

		"vendor/ImGuizmo/ImGuizmo.h",
		"vendor/ImGuizmo/ImGuizmo.cpp"
	}

	defines
	{
		"_CRT_SECURE_NO_WARNINGS",
		"GLFW_INCLUDE_NONE",
		"YAML_CPP_STATIC_DEFINE"
	}


	includedirs
	{
		"src",
		"vendor/spdlog/include",
        "vendor/etc2comp/EtcLib/Etc",
        "vendor/etc2comp/EtcLib/EtcCodec",
		"%{IncludeDir.Box2D}",
		"%{IncludeDir.Jolt}",
		"%{IncludeDir.GLFW}",
		"%{IncludeDir.ImGui}",
		"%{IncludeDir.Glad}",
		"%{IncludeDir.glm}",
		"%{IncludeDir.stb_image}",
        "vendor/meshoptimizer",
		"%{IncludeDir.entt}",
		"%{IncludeDir.yaml_cpp}",


		"%{IncludeDir.ImGuizmo}",
		"%{IncludeDir.VulkanSDK}",
		"%{IncludeDir.Assimp}",
		"%{IncludeDir.AssimpBuild}"
	}

	dependson
	{
		"Box2D",
		"Jolt",
		"GLFW",
		"Glad",
		"ImGui",
		"yaml-cpp"
	}
	buildoptions { "/utf-8", "/bigobj" }

filter "system:windows"
    prebuildcommands {
        'powershell -NoProfile -ExecutionPolicy Bypass -File "../Scripts/Build-Assimp.ps1"'
    }

filter "files:vendor/meshoptimizer/**"
    flags { "NoPCH" }
filter "files:vendor/harfbuzz/**"
    flags { "NoPCH" }
filter "files:vendor/astcenc/**"
    flags { "NoPCH" }
    defines { "ASTCENC_NEON=0", "ASTCENC_SVE=0", "ASTCENC_SSE=20", "ASTCENC_AVX=0", "ASTCENC_POPCNT=0", "ASTCENC_F16C=0" }
filter "files:vendor/etc2comp/**"
    flags { "NoPCH" }
filter "files:vendor/ImGuizmo/**.cpp"
    flags { "NoPCH" }


	filter "system:windows"
		systemversion "latest"

	defines
	{
		"TC_PLATFORM_WINDOWS",
	}

	filter "configurations:Release"
		defines "TC_RELEASE"
		runtime "Release"
		optimize "on"

	filter "configurations:Dist"
		defines "TC_DIST"
		runtime "Release"
		optimize "on"

	filter "configurations:Debug"
		defines "TC_DEBUG"
		runtime "Debug"
		symbols "on"

