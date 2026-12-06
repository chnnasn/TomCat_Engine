include "./../vendor/premake/premake_customization/solution_items.lua"
include "../Dependencies.lua"

workspace "Player"
	architecture "x64"
	startproject "TomCatPlayer"

	configurations { "Debug", "Release", "Dist" }
	flags { "MultiProcessorCompile" }
	outputdir = "%{cfg.buildcfg}-%{cfg.system}-%{cfg.architecture}"

group "Dependencies"
	include "../vendor/premake"
	include "../TomCat/vendor/Box2D"
	include "../TomCat/vendor/JoltPhysics"
	include "../TomCat/vendor/GLFW"
	include "../TomCat/vendor/Glad"
	include "../TomCat/vendor/ImGui"
	include "../TomCat/vendor/yaml-cpp"
group ""

include "../TomCat"
include "TomCatPlayer"
if os.target() == "windows" then
    include "TomCatLauncher"
end
