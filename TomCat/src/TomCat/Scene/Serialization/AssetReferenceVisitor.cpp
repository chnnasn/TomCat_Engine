#include "tcpch.h"
#include "AssetReferenceVisitor.h"

#include "TomCat/Scripting/ScriptField.h"

#include <yaml-cpp/yaml.h>

#include <exception>

namespace TomCat {

	namespace {

		bool TryResolveScriptAssetType(const YAML::Node& field,
			AssetType& expectedType, std::string& unsupportedTypeName)
		{
			expectedType = AssetType::None;
			unsupportedTypeName.clear();
			const YAML::Node typeName = field["TypeName"];
			if (!typeName || typeName.IsNull())
				return true;
			if (!typeName.IsScalar())
			{
				unsupportedTypeName = "must be a scalar or null";
				return false;
			}
			const std::string value = typeName.as<std::string>();
			if (value.empty())
				return true;
			if (value == "TomCat.SceneAsset"
				|| value == "TomCat.AssetRef<TomCat.SceneAsset>")
			{
				expectedType = AssetType::Scene;
				return true;
			}
			if (value == "TomCat.PrefabAsset"
				|| value == "TomCat.AssetRef<TomCat.PrefabAsset>")
			{
				expectedType = AssetType::Prefab;
				return true;
			}
			if (value == "TomCat.AssetRef<TomCat.Texture2DAsset>")
			{
				expectedType = AssetType::Texture2D;
				return true;
			}
			if (value == "TomCat.AssetRef<TomCat.ShaderAsset>")
			{
				expectedType = AssetType::Shader;
				return true;
			}
			if (value == "TomCat.AssetRef<TomCat.AudioAsset>")
			{
				expectedType = AssetType::Audio;
				return true;
			}
			if (value == "TomCat.AssetRef<TomCat.FontAsset>")
			{
				expectedType = AssetType::Font;
				return true;
			}
			if (value == "TomCat.AssetRef<TomCat.AnimationMontageAsset>")
			{
				expectedType = AssetType::AnimationMontage;
				return true;
			}
			if (value == "TomCat.AssetRef<TomCat.MeshAsset>")
			{
				expectedType = AssetType::Mesh;
				return true;
			}
			if (value == "TomCat.AssetRef<TomCat.MaterialAsset>")
			{
				expectedType = AssetType::Material;
				return true;
			}
			unsupportedTypeName = "'" + value + "' is not a supported asset type";
			return false;
		}

		bool VisitHandle(const YAML::Node& owner, const char* key,
			const std::string& propertyPath, AssetType expectedType,
			SerializedAssetReferenceKind kind, bool required,
			const AssetReferenceVisitor::Visitor& visitor,
			std::string& errorMessage)
		{
			const YAML::Node value = owner[key];
			if (!value || !value.IsScalar())
			{
				errorMessage = propertyPath + "." + key
					+ " must be an AssetHandle scalar";
				return false;
			}

			SerializedAssetReference reference;
			reference.Handle = AssetHandle(value.as<uint64_t>());
			reference.ExpectedType = expectedType;
			reference.Kind = kind;
			reference.PropertyPath = propertyPath + "." + key;
			reference.Required = required;
			if (!visitor(reference))
			{
				if (errorMessage.empty())
					errorMessage = "Asset reference was rejected at "
						+ reference.PropertyPath;
				return false;
			}
			return true;
		}

		bool VisitRegisteredAssetProperty(const YAML::Node& components,
			const char* componentName, const char* propertyName,
			const std::string& entityPath, AssetType expectedType,
			SerializedAssetReferenceKind kind,
			const AssetReferenceVisitor::Visitor& visitor,
			std::string& errorMessage, bool optional = false)
		{
			if (!components)
				return true;
			if (!components.IsSequence())
			{
				errorMessage = entityPath + ".Components must be an array";
				return false;
			}
			for (size_t componentIndex = 0; componentIndex < components.size();
				++componentIndex)
			{
				const YAML::Node component = components[componentIndex];
				if (!component.IsMap() || !component["StableName"]
					|| !component["StableName"].IsScalar())
					continue;
				if (component["StableName"].as<std::string>() != componentName)
					continue;
				const std::string componentPath = entityPath + ".Components["
					+ std::to_string(componentIndex) + "]";
				const YAML::Node properties = component["Properties"];
				if (!properties || !properties.IsSequence())
				{
					errorMessage = componentPath + ".Properties must be an array";
					return false;
				}
				for (size_t propertyIndex = 0; propertyIndex < properties.size();
					++propertyIndex)
				{
					const YAML::Node property = properties[propertyIndex];
					if (!property.IsMap() || !property["StableName"]
						|| !property["StableName"].IsScalar())
						continue;
					if (property["StableName"].as<std::string>() != propertyName)
						continue;
					return VisitHandle(property, "Value", componentPath
						+ ".Properties[" + std::to_string(propertyIndex) + "]",
						expectedType, kind, false, visitor, errorMessage);
				}
				if (optional) return true;
				errorMessage = componentPath + " is missing registered asset property '"
					+ propertyName + "'";
				return false;
			}
			return true;
		}

		bool VisitTilemapCells(const YAML::Node& components,
			const std::string& entityPath,
			const AssetReferenceVisitor::Visitor& visitor,
			std::string& errorMessage)
		{
			if (!components)
				return true;
			if (!components.IsSequence())
			{
				errorMessage = entityPath + ".Components must be an array";
				return false;
			}
			for (size_t componentIndex = 0; componentIndex < components.size();
				++componentIndex)
			{
				const YAML::Node component = components[componentIndex];
				if (!component.IsMap() || !component["StableName"]
					|| component["StableName"].as<std::string>() != "TomCat.Tilemap2D")
					continue;
				const std::string componentPath = entityPath + ".Components["
					+ std::to_string(componentIndex) + "].Properties";
				const YAML::Node properties = component["Properties"];
				const YAML::Node cells = properties && properties.IsMap()
					? properties["Cells"] : YAML::Node{};
				if (!cells || !cells.IsSequence())
				{
					errorMessage = componentPath + ".Cells must be an array";
					return false;
				}
				for (size_t cellIndex = 0; cellIndex < cells.size(); ++cellIndex)
				{
					const YAML::Node cell = cells[cellIndex];
					const std::string cellPath = componentPath + ".Cells["
						+ std::to_string(cellIndex) + "]";
					if (!cell.IsMap() || !VisitHandle(cell, "SpriteHandle", cellPath,
						AssetType::Texture2D, SerializedAssetReferenceKind::TilemapCell,
						false, visitor, errorMessage))
						return false;
				}
				return true;
			}
			return true;
		}

	}

	bool AssetReferenceVisitor::VisitScene(const YAML::Node& sceneDocument,
		const Visitor& visitor, std::string& errorMessage)
	{
		errorMessage.clear();
		if (!visitor)
		{
			errorMessage = "Asset reference visitor callback is empty";
			return false;
		}
		try
		{
			if (!sceneDocument || !sceneDocument.IsMap())
			{
				errorMessage = "Scene document must be a map";
				return false;
			}
			const YAML::Node entities = sceneDocument["Entities"];
			if (!entities)
			{
				errorMessage = "Scene document is missing Entities";
				return false;
			}
			return VisitEntities(entities, "$.Entities", visitor, errorMessage);
		}
		catch (const std::exception& error)
		{
			errorMessage = std::string("Could not inspect scene asset references: ")
				+ error.what();
			return false;
		}
	}

	bool AssetReferenceVisitor::VisitPrefab(const YAML::Node& prefabDocument,
		const Visitor& visitor, std::string& errorMessage)
	{
		errorMessage.clear();
		if (!visitor)
		{
			errorMessage = "Asset reference visitor callback is empty";
			return false;
		}
		try
		{
			if (!prefabDocument || !prefabDocument.IsMap())
			{
				errorMessage = "Prefab document must be a map";
				return false;
			}
			const YAML::Node entities = prefabDocument["Entities"];
			if (!entities)
			{
				errorMessage = "Prefab document is missing Entities";
				return false;
			}
			return VisitEntities(entities, "$.Entities", visitor, errorMessage);
		}
		catch (const std::exception& error)
		{
			errorMessage = std::string("Could not inspect Prefab asset references: ")
				+ error.what();
			return false;
		}
	}

	bool AssetReferenceVisitor::VisitEntities(const YAML::Node& entities,
		const std::string& propertyPath, const Visitor& visitor,
		std::string& errorMessage)
	{
		errorMessage.clear();
		if (!visitor)
		{
			errorMessage = "Asset reference visitor callback is empty";
			return false;
		}
		try
		{
			if (!entities || !entities.IsSequence())
			{
				errorMessage = propertyPath + " must be an entity array";
				return false;
			}

			for (size_t entityIndex = 0; entityIndex < entities.size(); ++entityIndex)
			{
				const YAML::Node entity = entities[entityIndex];
				const std::string entityPath = propertyPath + "["
					+ std::to_string(entityIndex) + "]";
				if (!entity.IsMap())
				{
					errorMessage = entityPath + " must be a map";
					return false;
				}

				const YAML::Node sprite = entity["SpriteRenderer"];
				if (sprite && (!sprite.IsMap() || !VisitHandle(sprite,
					"SpriteHandle", entityPath + ".SpriteRenderer",
					AssetType::Texture2D, SerializedAssetReferenceKind::Sprite,
					false, visitor, errorMessage)))
					return false;
				// NormalMap and Material were added to the SpriteRenderer archive
				// later; their absence stays valid, but a present handle must reach
				// the cook closure or packaged sprites silently lose it.
				if (sprite && sprite["NormalMap"] && !VisitHandle(sprite, "NormalMap",
					entityPath + ".SpriteRenderer", AssetType::Texture2D,
					SerializedAssetReferenceKind::Sprite, false, visitor, errorMessage))
					return false;
				if (sprite && sprite["Material"] && !VisitHandle(sprite, "Material",
					entityPath + ".SpriteRenderer", AssetType::Material,
					SerializedAssetReferenceKind::Material, false, visitor, errorMessage))
					return false;

				const YAML::Node animator = entity["SpriteAnimator"];
				if (animator)
				{
					if (!animator.IsMap())
					{
						errorMessage = entityPath + ".SpriteAnimator must be a map";
						return false;
					}
					// ControllerHandle was added after the original SpriteAnimator
					// archive shape. Its absence must remain valid for old scenes and
					// prefabs, while a present value still receives strict validation.
					if (animator["ControllerHandle"]
						&& !VisitHandle(animator, "ControllerHandle",
							entityPath + ".SpriteAnimator", AssetType::AnimatorController,
							SerializedAssetReferenceKind::AnimatorController, false,
							visitor, errorMessage))
						return false;
					const YAML::Node clips = animator["Clips"];
					if (!clips || !clips.IsSequence())
					{
						errorMessage = entityPath
							+ ".SpriteAnimator.Clips must be an array";
						return false;
					}
					for (size_t clipIndex = 0; clipIndex < clips.size(); ++clipIndex)
					{
						const YAML::Node clip = clips[clipIndex];
						const std::string clipPath = entityPath
							+ ".SpriteAnimator.Clips[" + std::to_string(clipIndex) + "]";
						if (!clip.IsMap())
						{
							errorMessage = clipPath + " must be a map";
							return false;
						}
						const YAML::Node frames = clip["Frames"];
						if (!frames || !frames.IsSequence())
						{
							errorMessage = clipPath + ".Frames must be an array";
							return false;
						}
						for (size_t frameIndex = 0; frameIndex < frames.size(); ++frameIndex)
						{
							const YAML::Node frame = frames[frameIndex];
							const std::string framePath = clipPath + ".Frames["
								+ std::to_string(frameIndex) + "]";
							if (!frame.IsMap() || !VisitHandle(frame, "SpriteHandle",
								framePath, AssetType::Texture2D,
								SerializedAssetReferenceKind::SpriteAnimationFrame,
								false, visitor, errorMessage))
								return false;
						}
					}
				}

				const YAML::Node audio = entity["AudioSource"];
				if (audio && (!audio.IsMap() || !VisitHandle(audio,
					"Clip", entityPath + ".AudioSource", AssetType::Audio,
					SerializedAssetReferenceKind::AudioSource, false, visitor,
					errorMessage)))
					return false;

				const YAML::Node registeredComponents = entity["Components"];
                if (registeredComponents.IsSequence()) for(const auto& component:registeredComponents) {
                    const auto name=component["StableName"].as<std::string>("");
                    if(name!="TomCat.MeshRenderer" && name!="TomCat.SkinnedMesh") continue;
                    for(const auto& property:component["Properties"]) {
                        if(property["StableName"].as<std::string>("")!="MaterialSlots") continue;
                        const auto slots=property["Value"];
                        if(!slots.IsSequence()){errorMessage="MaterialSlots must be a sequence";return false;}
                        for(size_t i=0;i<slots.size();++i) {
                            SerializedAssetReference ref;
                            ref.Handle=AssetHandle(slots[i].as<uint64_t>()); if(!uint64_t(ref.Handle)) continue;
                            ref.ExpectedType=AssetType::Material;ref.Kind=SerializedAssetReferenceKind::Material;
                            ref.PropertyPath=entityPath+"."+name.substr(7)+".MaterialSlots["+std::to_string(i)+"]";
                            if(!visitor(ref)) {errorMessage="Material dependency rejected: "+ref.PropertyPath;return false;}
                        }
                    }
                }
                if (!VisitRegisteredAssetProperty(registeredComponents,
                    "TomCat.Environment3D", "Panorama", entityPath, AssetType::Texture2D,
                    SerializedAssetReferenceKind::Material, visitor, errorMessage)) return false;

				if (!VisitRegisteredAssetProperty(registeredComponents,
					"TomCat.MeshRenderer", "Mesh", entityPath, AssetType::Mesh,
					SerializedAssetReferenceKind::Material, visitor, errorMessage)
					|| !VisitRegisteredAssetProperty(registeredComponents,
						"TomCat.MeshRenderer", "Albedo", entityPath, AssetType::Texture2D,
						SerializedAssetReferenceKind::Material, visitor, errorMessage))
					return false;

				if (!VisitRegisteredAssetProperty(registeredComponents,
					"TomCat.TextRenderer", "Font", entityPath, AssetType::Font,
					SerializedAssetReferenceKind::Font, visitor, errorMessage)
					|| !VisitRegisteredAssetProperty(registeredComponents,
						"TomCat.TextRenderer", "FallbackFont", entityPath, AssetType::Font,
						SerializedAssetReferenceKind::Font, visitor, errorMessage)
					|| !VisitRegisteredAssetProperty(registeredComponents,
						"TomCat.TextRenderer", "EmojiFont", entityPath, AssetType::Font,
						SerializedAssetReferenceKind::Font, visitor, errorMessage)
					|| !VisitRegisteredAssetProperty(registeredComponents,
						"TomCat.UIText", "Font", entityPath, AssetType::Font,
						SerializedAssetReferenceKind::Font, visitor, errorMessage)
					|| !VisitRegisteredAssetProperty(registeredComponents,
						"TomCat.UIText", "FallbackFont", entityPath, AssetType::Font,
						SerializedAssetReferenceKind::Font, visitor, errorMessage)
					|| !VisitRegisteredAssetProperty(registeredComponents,
						"TomCat.UIText", "EmojiFont", entityPath, AssetType::Font,
						SerializedAssetReferenceKind::Font, visitor, errorMessage)
					|| !VisitRegisteredAssetProperty(registeredComponents,
						"TomCat.UIImage", "Image", entityPath, AssetType::Texture2D,
						SerializedAssetReferenceKind::UIImage, visitor, errorMessage)
					|| !VisitRegisteredAssetProperty(registeredComponents,"TomCat.SkinnedMesh","Mesh",entityPath,AssetType::Mesh,SerializedAssetReferenceKind::ScriptField,visitor,errorMessage)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.SkinnedMesh","Skeleton",entityPath,AssetType::Skeleton,SerializedAssetReferenceKind::ScriptField,visitor,errorMessage)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.TimelineDirector","Timeline",entityPath,AssetType::Timeline,SerializedAssetReferenceKind::ScriptField,visitor,errorMessage)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.Animator3D","Clip",entityPath,AssetType::SkeletalClip,SerializedAssetReferenceKind::ScriptField,visitor,errorMessage)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.ParticleSystem3D","MeshAsset",entityPath,AssetType::Mesh,
                        SerializedAssetReferenceKind::Particle,visitor,errorMessage)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.ParticleSystem3D","Texture",entityPath,AssetType::Texture2D,
                        SerializedAssetReferenceKind::Particle,visitor,errorMessage)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.Terrain","Data",entityPath,AssetType::Mesh,
                        SerializedAssetReferenceKind::ScriptField,visitor,errorMessage)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.Terrain","Albedo",entityPath,AssetType::Texture2D,
                        SerializedAssetReferenceKind::ScriptField,visitor,errorMessage)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.Terrain","Weights0",entityPath,AssetType::Texture2D,
                        SerializedAssetReferenceKind::ScriptField,visitor,errorMessage,true)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.Terrain","Weights1",entityPath,AssetType::Texture2D,
                        SerializedAssetReferenceKind::ScriptField,visitor,errorMessage,true)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.Terrain","LayerColors",entityPath,AssetType::Texture2D,
                        SerializedAssetReferenceKind::ScriptField,visitor,errorMessage,true)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.Terrain","LayerNormalsRoughness",entityPath,AssetType::Texture2D,
                        SerializedAssetReferenceKind::ScriptField,visitor,errorMessage,true)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.DistantProxy","ProxyMesh",entityPath,AssetType::Mesh,
                        SerializedAssetReferenceKind::ScriptField,visitor,errorMessage)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.DistantProxy","ProxyMaterial",entityPath,AssetType::Material,
                        SerializedAssetReferenceKind::ScriptField,visitor,errorMessage)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.DistantProxy","SourceScene",entityPath,AssetType::Scene,
                        SerializedAssetReferenceKind::ScriptField,visitor,errorMessage,true)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.MeshCollider3D","MeshHandle",entityPath,AssetType::Mesh,
                        SerializedAssetReferenceKind::ScriptField,visitor,errorMessage)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.MeshCollider3D","CollisionAsset",entityPath,AssetType::MeshCollider,
                        SerializedAssetReferenceKind::ScriptField,visitor,errorMessage)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.Ragdoll","PhysicsAsset",entityPath,AssetType::PhysicsAsset,
                        SerializedAssetReferenceKind::ScriptField,visitor,errorMessage)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.SceneInstanceAnchor","TemplateScene",entityPath,AssetType::Scene,
                        SerializedAssetReferenceKind::ScriptField,visitor,errorMessage,true)
                    || !VisitRegisteredAssetProperty(registeredComponents,"TomCat.UIMapView","MapTexture",entityPath,AssetType::Texture2D,
                        SerializedAssetReferenceKind::UIImage,visitor,errorMessage,true)
                    || !VisitRegisteredAssetProperty(registeredComponents,
						"TomCat.ParticleSystem2D", "Sprite", entityPath,
						AssetType::Texture2D, SerializedAssetReferenceKind::Particle,
						visitor, errorMessage)
					|| !VisitRegisteredAssetProperty(registeredComponents,
						"TomCat.TilemapRenderer2D", "Material", entityPath,
						AssetType::Material, SerializedAssetReferenceKind::Material,
						visitor, errorMessage)
					|| !VisitRegisteredAssetProperty(registeredComponents,
						"TomCat.PostProcess2D", "MaskSprite", entityPath,
						AssetType::Texture2D,
						SerializedAssetReferenceKind::PostProcessMask,
						visitor, errorMessage)
					|| !VisitTilemapCells(registeredComponents, entityPath, visitor,
						errorMessage))
					return false;

				// Unified TomCat.Animator and TomCat.ParticleSystem references.
				// For ParticleSystem, only collect active-mode assets so inactive authoring
				// leftovers never bloat cooked packages (Plan Section 6).
				if (registeredComponents && registeredComponents.IsSequence())
				{
					for (size_t cIdx = 0; cIdx < registeredComponents.size(); ++cIdx)
					{
						const YAML::Node comp = registeredComponents[cIdx];
						if (!comp.IsMap() || !comp["StableName"] || !comp["StableName"].IsScalar())
							continue;
						const std::string cName = comp["StableName"].as<std::string>();
						const std::string compPath = entityPath + ".Components[" + std::to_string(cIdx) + "]";

						if (cName == "TomCat.Animator")
						{
							const YAML::Node props = comp["Properties"];
							if (!props || !props.IsMap()) continue;
							const int32_t bindingKind = props["BindingKind"] ? props["BindingKind"].as<int32_t>(0) : 0;
							if (props["ControllerHandle"] && !VisitHandle(props, "ControllerHandle",
								compPath + ".Properties", AssetType::AnimatorController,
								SerializedAssetReferenceKind::AnimatorController, false, visitor, errorMessage))
								return false;
							if (const YAML::Node dm = props["DefaultMotion"]; dm && dm.IsMap() && dm["Asset"])
							{
								const uint64_t rawAsset = dm["Asset"].as<uint64_t>(0);
								if (rawAsset != 0)
								{
									const int32_t dmKind = dm["Kind"] ? dm["Kind"].as<int32_t>(0) : 0;
									const AssetType expected = (dmKind == 2 || (dmKind == 0 && bindingKind == 1))
										? AssetType::SkeletalClip : AssetType::AnimationClip;
									if (!VisitHandle(dm, "Asset", compPath + ".Properties.DefaultMotion",
										expected, SerializedAssetReferenceKind::AnimatorController, false, visitor, errorMessage))
										return false;
								}
							}
							if (const YAML::Node ovs = props["ClipOverrides"]; ovs && ovs.IsSequence())
							{
								for (size_t ovIdx = 0; ovIdx < ovs.size(); ++ovIdx)
								{
									const YAML::Node ov = ovs[ovIdx];
									if (!ov.IsMap() || !ov["Asset"]) continue;
									if (ov["Asset"].as<uint64_t>(0) == 0) continue;
									const int32_t ovKind = ov["Kind"] ? ov["Kind"].as<int32_t>(0) : 0;
									const AssetType expected = (ovKind == 2 || bindingKind == 1)
										? AssetType::SkeletalClip : AssetType::AnimationClip;
									if (!VisitHandle(ov, "Asset", compPath + ".Properties.ClipOverrides[" + std::to_string(ovIdx) + "]",
										expected, SerializedAssetReferenceKind::AnimatorController, false, visitor, errorMessage))
										return false;
								}
							}
							if (const YAML::Node clips = props["EmbeddedClips"]; clips && clips.IsSequence())
							{
								for (size_t clipIdx = 0; clipIdx < clips.size(); ++clipIdx)
								{
									const YAML::Node frames = clips[clipIdx]["Frames"];
									if (!frames || !frames.IsSequence()) continue;
									for (size_t fIdx = 0; fIdx < frames.size(); ++fIdx)
									{
										if (!VisitHandle(frames[fIdx], "SpriteHandle",
											compPath + ".Properties.EmbeddedClips[" + std::to_string(clipIdx)
												+ "].Frames[" + std::to_string(fIdx) + "]",
											AssetType::Texture2D, SerializedAssetReferenceKind::SpriteAnimationFrame,
											false, visitor, errorMessage))
											return false;
									}
								}
							}
						}
						else if (cName == "TomCat.SplinePath")
						{
							const YAML::Node props = comp["Properties"];
							if (props && props.IsMap() && props["InstancerPrefab"])
							{
								if (!VisitHandle(props, "InstancerPrefab", compPath + ".Properties",
									AssetType::Prefab, SerializedAssetReferenceKind::ScriptField,
									false, visitor, errorMessage))
									return false;
							}
						}
						else if (cName == "TomCat.ParticleSystem")
						{
							const YAML::Node props = comp["Properties"];
							if (!props || !props.IsSequence()) continue;
							int32_t dimension = 1;
							int32_t renderMode = 1;
							size_t spriteIdx = ~size_t(0), texIdx = ~size_t(0), meshIdx = ~size_t(0);
							for (size_t pIdx = 0; pIdx < props.size(); ++pIdx)
							{
								const YAML::Node prop = props[pIdx];
								if (!prop.IsMap() || !prop["StableName"] || !prop["StableName"].IsScalar()) continue;
								const std::string pName = prop["StableName"].as<std::string>();
								if (pName == "Dimension" && prop["Value"]) dimension = prop["Value"].as<int32_t>(1);
								else if (pName == "RenderMode" && prop["Value"]) renderMode = prop["Value"].as<int32_t>(1);
								else if (pName == "SpriteAsset") spriteIdx = pIdx;
								else if (pName == "TextureAsset") texIdx = pIdx;
								else if (pName == "MeshAsset") meshIdx = pIdx;
							}
							if (dimension == 0 && renderMode == 0) // XY + Sprite
							{
								if (spriteIdx != ~size_t(0)
									&& !VisitHandle(props[spriteIdx], "Value",
										compPath + ".Properties[" + std::to_string(spriteIdx) + "]",
										AssetType::Texture2D, SerializedAssetReferenceKind::Particle,
										false, visitor, errorMessage))
									return false;
							}
							else if (dimension == 1) // XYZ
							{
								if (texIdx != ~size_t(0)
									&& !VisitHandle(props[texIdx], "Value",
										compPath + ".Properties[" + std::to_string(texIdx) + "]",
										AssetType::Texture2D, SerializedAssetReferenceKind::Particle,
										false, visitor, errorMessage))
									return false;
								if (renderMode == 3 && meshIdx != ~size_t(0) // Mesh mode only!
									&& !VisitHandle(props[meshIdx], "Value",
										compPath + ".Properties[" + std::to_string(meshIdx) + "]",
										AssetType::Mesh, SerializedAssetReferenceKind::Particle,
										false, visitor, errorMessage))
									return false;
							}
						}
					}
				}

				const YAML::Node csharpScripts = entity["CSharpScripts"];
				if (!csharpScripts)
					continue;
				if (!csharpScripts.IsMap())
				{
					errorMessage = entityPath + ".CSharpScripts must be a map";
					return false;
				}
				const YAML::Node scripts = csharpScripts["Scripts"];
				if (!scripts || !scripts.IsSequence())
				{
					errorMessage = entityPath
						+ ".CSharpScripts.Scripts must be an array";
					return false;
				}

				for (size_t scriptIndex = 0; scriptIndex < scripts.size(); ++scriptIndex)
				{
					const YAML::Node script = scripts[scriptIndex];
					const std::string scriptPath = entityPath
						+ ".CSharpScripts.Scripts[" + std::to_string(scriptIndex)
						+ "]";
					if (!script.IsMap() || !VisitHandle(script, "ScriptHandle",
						scriptPath, AssetType::CSharpScript,
						SerializedAssetReferenceKind::CSharpScript, true, visitor,
						errorMessage))
						return false;

					const YAML::Node fields = script["Fields"];
					if (!fields || !fields.IsSequence())
					{
						errorMessage = scriptPath + ".Fields must be an array";
						return false;
					}
					for (size_t fieldIndex = 0; fieldIndex < fields.size(); ++fieldIndex)
					{
						const YAML::Node field = fields[fieldIndex];
						const std::string fieldPath = scriptPath + ".Fields["
							+ std::to_string(fieldIndex) + "]";
						if (!field.IsMap() || !field["Type"] ||
							!field["Type"].IsScalar())
						{
							errorMessage = fieldPath + ".Type must be a scalar";
							return false;
						}
						ScriptFieldType fieldType;
						if (!TryParseScriptFieldType(
							field["Type"].as<std::string>(), fieldType))
						{
							errorMessage = fieldPath
								+ ".Type is not a supported script field type";
							return false;
						}
						if (fieldType == ScriptFieldType::AssetRef)
						{
							AssetType expectedType = AssetType::None;
							std::string typeNameError;
							if (!TryResolveScriptAssetType(field, expectedType, typeNameError))
							{
								errorMessage = fieldPath + ".TypeName " + typeNameError;
								return false;
							}
							if (!VisitHandle(field, "Value", fieldPath, expectedType,
								SerializedAssetReferenceKind::ScriptField, false,
								visitor, errorMessage))
								return false;
						}
					}
				}
			}
			return true;
		}
		catch (const std::exception& error)
		{
			errorMessage = std::string("Could not inspect serialized entity asset references: ")
				+ error.what();
			return false;
		}
	}

}
