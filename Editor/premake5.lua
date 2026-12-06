include "./../vendor/premake/premake_customization/solution_items.lua"
include "../Dependencies.lua"

workspace "Editor"
	architecture "x64"
	startproject "TomCatInut"

	configurations 
	{
		"Debug",
		"Release",
		"Dist"
	}

	solution_items
	{
		".editorconfig"
	}

	flags
	{
		"MultiProcessorCompile"
	}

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
include "../TomCatBuild"
include "../TomCatEditor"
include "TomCatInut"