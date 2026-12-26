#include "tcpch.h"
#include "Asset.h"

#include "TomCat/Utils/PathUtils.h"

#include <algorithm>
#include <cctype>
#include <unordered_map>

namespace TomCat {

	const char* AssetTypeToString(AssetType type)
	{
		switch (type)
		{
			case AssetType::None: return "None";
			case AssetType::Scene: return "Scene";
			case AssetType::Texture2D: return "Texture2D";
			case AssetType::Shader: return "Shader";
			case AssetType::Audio: return "Audio";
			case AssetType::Font: return "Font";
			case AssetType::Mesh: return "Mesh";
			case AssetType::Material: return "Material";
			case AssetType::CSharpScript: return "CSharpScript";
			case AssetType::Other: return "Other";
			case AssetType::Prefab: return "Prefab";
			case AssetType::AnimationClip: return "AnimationClip";
			case AssetType::AnimationMontage: return "AnimationMontage";
			case AssetType::Timeline: return "Timeline";
			case AssetType::AnimatorController: return "AnimatorController";
			case AssetType::Skeleton:return "Skeleton";
            case AssetType::SkeletalClip:return "SkeletalClip";
			case AssetType::TilePalette: return "TilePalette";
			case AssetType::MeshCollider: return "MeshCollider";
			case AssetType::PhysicsAsset: return "PhysicsAsset";
			case AssetType::SoundGraph: return "SoundGraph";
			case AssetType::DataAsset: return "DataAsset";
			case AssetType::InputActions: return "InputActions";
			case AssetType::Navigation: return "Navigation";
			case AssetType::BehaviorTree: return "BehaviorTree";
			case AssetType::AudioBank: return "AudioBank";
			case AssetType::VisualEffect: return "VisualEffect";
			case AssetType::ProceduralGraph: return "ProceduralGraph";
			case AssetType::MotionDatabase: return "MotionDatabase";
		}
		return "None";
	}

	AssetType AssetTypeFromString(const std::string& value)
	{
		if (value == "Scene") return AssetType::Scene;
		if (value == "Texture2D") return AssetType::Texture2D;
		if (value == "Shader") return AssetType::Shader;
		if (value == "Audio") return AssetType::Audio;
		if (value == "Font") return AssetType::Font;
		if (value == "Mesh") return AssetType::Mesh;
		if (value == "Material") return AssetType::Material;
		if (value == "CSharpScript") return AssetType::CSharpScript;
		// Read old sidecars once; Refresh rewrites them according to the source
		// extension, so .cs becomes CSharpScript and native/Lua source becomes Other.
		if (value == "Script") return AssetType::CSharpScript;
		if (value == "Other") return AssetType::Other;
		if (value == "Prefab") return AssetType::Prefab;
		if (value == "AnimationClip") return AssetType::AnimationClip;
		if (value == "AnimationMontage") return AssetType::AnimationMontage;
		if (value == "Timeline") return AssetType::Timeline;
		if (value == "AnimatorController") return AssetType::AnimatorController;
		if(value=="Skeleton")return AssetType::Skeleton;
        if(value=="SkeletalClip")return AssetType::SkeletalClip;
        if (value == "TilePalette") return AssetType::TilePalette;
		if (value == "MeshCollider") return AssetType::MeshCollider;
		if (value == "PhysicsAsset") return AssetType::PhysicsAsset;
		if (value == "SoundGraph") return AssetType::SoundGraph;
		if (value == "DataAsset") return AssetType::DataAsset;
		if (value == "InputActions") return AssetType::InputActions;
		if (value == "Navigation") return AssetType::Navigation;
		if (value == "BehaviorTree") return AssetType::BehaviorTree;
		if (value == "AudioBank") return AssetType::AudioBank;
		if (value == "VisualEffect") return AssetType::VisualEffect;
		if (value == "ProceduralGraph") return AssetType::ProceduralGraph;
		if (value == "MotionDatabase") return AssetType::MotionDatabase;
		return AssetType::None;
	}

	AssetType AssetTypeFromPath(const std::filesystem::path& path)
	{
		std::string extension = PathToUTF8(path.extension());
		std::transform(extension.begin(), extension.end(), extension.begin(),
			[](unsigned char value) { return static_cast<char>(std::tolower(value)); });

		if (extension == ".tomcat") return AssetType::Scene;
		if (extension == ".pnm" || extension == ".ppm" || extension == ".pgm" || extension == ".png" || extension == ".jpg" || extension == ".jpeg" ||
			extension == ".bmp" || extension == ".tga" || extension == ".gif" ||
			extension == ".psd" || extension == ".hdr" || extension == ".pic")
			return AssetType::Texture2D;
		if (extension == ".glsl" || extension == ".vert" || extension == ".frag")
			return AssetType::Shader;
		// Keep type discovery aligned with formats that the P0 importer, cooker and
		// Player can actually consume end to end. Unsupported containers remain
		// ordinary files until a decoder/importer is registered for them.
		if (extension == ".wav" || extension == ".ogg" || extension == ".oga"
			|| extension == ".mp3")
			return AssetType::Audio;
		if (extension == ".ttf" || extension == ".otf" || extension == ".ttc")
			return AssetType::Font;
		if (extension == ".obj" || extension == ".fbx" || extension == ".gltf" || extension == ".glb")
			return AssetType::Mesh;
		if (extension == ".tcmat") return AssetType::Material;
		if (extension == ".cs") return AssetType::CSharpScript;
		if (extension == ".tcprefab") return AssetType::Prefab;
		if (extension == ".tcanim") return AssetType::AnimationClip;
		if (extension == ".tcmontage") return AssetType::AnimationMontage;
		if (extension == ".tctimeline") return AssetType::Timeline;
		if (extension == ".tccontroller") return AssetType::AnimatorController;
		if (extension == ".tctilepalette") return AssetType::TilePalette;
		if (extension == ".tccollider") return AssetType::MeshCollider;
		if (extension == ".tcphysics") return AssetType::PhysicsAsset;
		if (extension == ".tcsound") return AssetType::SoundGraph;
		if (extension == ".tcdata") return AssetType::DataAsset;
		if (extension == ".tcinput") return AssetType::InputActions;
		if (extension == ".tcnav") return AssetType::Navigation;
		if (extension == ".tcbt") return AssetType::BehaviorTree;
		if (extension == ".tcaudiobank") return AssetType::AudioBank;
		if (extension == ".tcvfx") return AssetType::VisualEffect;
		if (extension == ".tcpcg") return AssetType::ProceduralGraph;
		if (extension == ".tcmotiondb") return AssetType::MotionDatabase;
		return AssetType::Other;
	}

}
