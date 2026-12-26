#include "tcpch.h"
#include "BuiltInComponentDescriptors.h"

#include "TomCat/Audio/AudioSceneRuntime.h"
#include "TomCat/Scene/Advanced2D.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/SpriteAnimation.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <yaml-cpp/yaml.h>

namespace TomCat {

	namespace {

		bool IsFinite(float value) { return std::isfinite(value); }
		bool IsFinite(const glm::vec2& value)
		{
			return IsFinite(value.x) && IsFinite(value.y);
		}
		bool IsFinite(const glm::vec3& value)
		{
			return IsFinite(value.x) && IsFinite(value.y) && IsFinite(value.z);
		}
		bool IsFinite(const glm::vec4& value)
		{
			return IsFinite(value.x) && IsFinite(value.y)
				&& IsFinite(value.z) && IsFinite(value.w);
		}
		bool IsUnitColor(const glm::vec4& value)
		{
			return IsFinite(value) && value.x >= 0.0f && value.x <= 1.0f
				&& value.y >= 0.0f && value.y <= 1.0f
				&& value.z >= 0.0f && value.z <= 1.0f
				&& value.w >= 0.0f && value.w <= 1.0f;
		}

		PropertyDescriptor Property(uint64_t id, std::string stableName,
			PropertyKind kind, std::function<PropertyValue(Entity)> get,
			std::function<bool(Entity, const PropertyValue&, std::string&)> set,
			bool entityReference = false,
			std::optional<PropertyValue> defaultValue = std::nullopt)
		{
			PropertyDescriptor result;
			result.PropertyId = UUID(id);
			result.DisplayName = stableName;
			result.StableName = std::move(stableName);
			result.Kind = kind;
			result.Get = std::move(get);
			result.Set = std::move(set);
			result.DefaultValue = std::move(defaultValue);
			result.EntityReference = entityReference;
			return result;
		}

		void SetPropertyDefault(ComponentDescriptor& descriptor, uint64_t propertyId,
			PropertyValue value)
		{
			const auto property = std::find_if(descriptor.Properties.begin(),
				descriptor.Properties.end(), [propertyId](const PropertyDescriptor& item)
				{
					return static_cast<uint64_t>(item.PropertyId) == propertyId;
				});
			if (property != descriptor.Properties.end())
				property->DefaultValue = std::move(value);
		}

		template<typename Component>
		void ResetRuntime(Component&) {}
		void ResetRuntime(CameraBrain& c) { c.Runtime = {}; }
		void ResetRuntime(VirtualCamera& c) { c.ResetDamping = false; c.RuntimeTime=0; }
		void ResetRuntime(TimelineDirector& c) { c.Runtime = {}; }
        void ResetRuntime(ParticleSystem3D& p) {p.Runtime={};}
        void ResetRuntime(TrailRenderer3D& t) {t.Runtime={};}
        void ResetRuntime(Animator3DComponent& component) {component.Runtime={};component.AvatarCache.reset();}
        void ResetRuntime(Terrain& component) {component.RenderState.reset();}
        void ResetRuntime(DistantProxy& p) {
            p.RuntimeSources.clear();
            p.RuntimeProxyMesh.reset();
            p.RuntimeProxyModel.reset();
            p.RuntimeProxyMaterial.reset();
            p.ProxyLease.reset();
            p.ActiveInLastFrame=p.Observed=false;
            p.ResolvedProxyMesh=AssetHandle(0);
            p.ProxyImportRevision=~uint64_t(0);
        }
        void ResetRuntime(LineRenderer& component) {component.Points.clear();}
		void ResetRuntime(SpriteRenderer& component)
		{
			component.Sprite.reset();
			component.RuntimeSpriteOverrideActive = false;
			component.RuntimeSpriteOverrideHandle = AssetHandle(0);
		}
		void ResetRuntime(MeshComponent& component)
		{
			component.MeshAsset.reset();
			component.Model.reset();
			component.AlbedoTexture.reset();
			component.ResolvedHandle = AssetHandle(0);
			component.ResolvedPrimitive = -1;
            component.InstanceMaterials.clear(); component.ResolvedMaterials.clear(); component.ResolvedMaterialSlots.clear();
            component.MaterialRevision=component.MaterialTextureRevision=~uint64_t(0);
			component.ResolvedAlbedoHandle = AssetHandle(0);
			component.AlbedoImportRevision = ~uint64_t(0);
			component.ImportRevision = ~uint64_t(0);
		}
		void ResetRuntime(SpriteAnimator& component) { SpriteAnimatorRuntime::Reset(component); }
		void ResetRuntime(AudioSource& component)
		{
			component.RuntimeVoice = 0;
			component.RuntimeClipHandle = AssetHandle(0);
			component.RuntimeAutoPlayEvaluated = false;
			component.RuntimeStreaming = false;
			component.RuntimeRequestedStreaming = false;
		}
		void ResetRuntime(Rigidbody2D& component) { component.RuntimeBody = nullptr; }
		void ResetRuntime(BoxCollider2D& component) { component.RuntimeFixture = nullptr; }
		void ResetRuntime(CircleCollider2D& component) { component.RuntimeFixture = nullptr; }
		void ResetRuntime(DistanceJoint2D& component) { component.RuntimeJoint = nullptr; }
		void ResetRuntime(RevoluteJoint2D& component) { component.RuntimeJoint = nullptr; }
		void ResetRuntime(WeldJoint2D& component) { component.RuntimeJoint = nullptr; }
		void ResetRuntime(Rigidbody3D& component) { component.RuntimeBodyID = 0xFFFFFFFFu; }
		void ResetRuntime(CharacterController3D& component)
		{
			component.IsGrounded = false;
			component.GroundNormal = { 0.0f, 1.0f, 0.0f };
			component.GroundEntity = UUID(0);
			component.Velocity = { 0.0f, 0.0f, 0.0f };
			component.CollisionFlags = 0;
		}
		void ResetRuntime(FixedJoint3D& component) { component.RuntimeJoint = 0; }
		void ResetRuntime(HingeJoint3D& component) { component.RuntimeJoint = 0; }
		void ResetRuntime(DistanceJoint3D& component) { component.RuntimeJoint = 0; }
		void ResetRuntime(BallSocketJoint3D& component) { component.RuntimeJoint = 0; }
		void ResetRuntime(ParticleSystem2D& component)
		{
			ParticleSystem2DRuntime::Reset(component);
		}
		void ResetRuntime(AnimatorComponent& component)
		{
			component.Runtime = {};
		}
		void ResetRuntime(ParticleSystemComponent& component)
		{
			component.Runtime = {};
			ParticleCore::Reset(component.Runtime.Simulation, component.Config);
		}

        void ResetRuntime(SkinnedMeshComponent& component) {
            ResetRuntime(static_cast<MeshComponent&>(component));
            component.Palette.reset();component.Bones.clear();component.SkeletonRevision=~uint64_t(0);
        }
		void ResetRuntime(SceneInstanceAnchor& component)
		{
			component.RuntimeInstanceHandle = 0;
		}
		void ResetRuntime(SplineFollowerComponent& component)
		{
			component.LastTriggeredEvent.clear();
			component.TriggeredEventCount = 0;
			component.TriggeredKeys.clear();
		}
		void ResetRuntime(UIMapViewComponent& component)
		{
			component.LastClickedWorldPos = glm::vec2(0.0f);
			component.LastClickedTargetId = 0;
			component.ClickSerial = 0;
			component.LastRenderedMarkerCount = 0;
			component.LastRenderedRouteSegments = 0;
		}

		template<typename Component>
		ComponentDescriptor BaseDescriptor(uint64_t typeId, const char* stableName,
			const char* displayName, bool removable = true)
		{
			ComponentDescriptor descriptor;
			descriptor.TypeId = UUID(typeId);
			descriptor.StableName = stableName;
			descriptor.DisplayName = displayName;
			descriptor.SchemaVersion = 1;
			descriptor.Removable = removable;
			descriptor.AddableInInspector = removable;
			descriptor.DecodeIntoExisting = true;
			descriptor.UseGenericInspector = false;
			descriptor.Has = [](Entity entity)
			{
				return entity && entity.HasComponent<Component>();
			};
			descriptor.Add = [display = std::string(displayName)](Entity entity,
				std::string& error)
			{
				if (!entity)
				{
					error = "Cannot add " + display + " to an invalid entity";
					return false;
				}
				if (!entity.HasComponent<Component>())
					entity.AddComponent<Component>();
				return true;
			};
			descriptor.Remove = [removable, display = std::string(displayName)](
				Entity entity, std::string& error)
			{
				if (!entity || !entity.HasComponent<Component>())
				{
					error = display + " is not present on the entity";
					return false;
				}
				if (!removable)
				{
					error = display + " is an intrinsic entity component";
					return false;
				}
				entity.RemoveComponent<Component>();
				return true;
			};
			descriptor.Copy = [display = std::string(displayName)](Entity source,
				Entity destination, std::string& error)
			{
				if (!source || !destination || !source.HasComponent<Component>())
				{
					error = "Cannot copy " + display + " from invalid entities";
					return false;
				}
				Component copy = source.GetComponent<Component>();
				ResetRuntime(copy);
				destination.AddOrReplaceComponent<Component>(std::move(copy));
				return true;
			};
		return descriptor;
		}

		template<typename Component>
		PropertyDescriptor BoolProperty(uint64_t id, const char* name,
			bool Component::* member)
		{
			PropertyDescriptor result = Property(id, name, PropertyKind::Bool,
				[member](Entity entity) -> PropertyValue
				{ return entity.ReadComponent<Component>().*member; },
				[member](Entity entity, const PropertyValue& value, std::string&)
				{
					entity.GetComponent<Component>().*member = std::get<bool>(value);
					return true;
				});
			result.DefaultValue = Component{}.*member;
			return result;
		}

		template<typename Component>
		PropertyDescriptor IntProperty(uint64_t id, const char* name,
			int32_t Component::* member)
		{
			PropertyDescriptor result = Property(id, name, PropertyKind::Int32,
				[member](Entity entity) -> PropertyValue
				{ return entity.ReadComponent<Component>().*member; },
				[member](Entity entity, const PropertyValue& value, std::string&)
				{
					entity.GetComponent<Component>().*member = std::get<int32_t>(value);
					return true;
				});
			result.DefaultValue = Component{}.*member;
			return result;
		}

        template<typename Component>
        PropertyDescriptor UIntProperty(uint64_t id,const char* name,uint32_t Component::* member) {
            auto result=Property(id,name,PropertyKind::UInt32,[member](Entity e)->PropertyValue{return e.ReadComponent<Component>().*member;},
                [member](Entity e,const PropertyValue& value,std::string&){e.GetComponent<Component>().*member=std::get<uint32_t>(value);return true;});
            result.DefaultValue=Component{}.*member;return result;
        }

		template<typename Component>
		PropertyDescriptor FloatProperty(uint64_t id, const char* name,
			float Component::* member, float minimum = -std::numeric_limits<float>::max(),
			float maximum = std::numeric_limits<float>::max(), bool minimumInclusive = true)
		{
			PropertyDescriptor result = Property(id, name, PropertyKind::Float,
				[member](Entity entity) -> PropertyValue
				{ return entity.ReadComponent<Component>().*member; },
				[member, minimum, maximum, minimumInclusive, name](Entity entity,
					const PropertyValue& value, std::string& error)
				{
					const float decoded = std::get<float>(value);
					if (!IsFinite(decoded) || (minimumInclusive ? decoded < minimum
						: decoded <= minimum) || decoded > maximum)
					{
						error = std::string(name) + " is outside its valid range";
						return false;
					}
					entity.GetComponent<Component>().*member = decoded;
					return true;
				});
			result.DefaultValue = Component{}.*member;
			return result;
		}

		template<typename Component>
		PropertyDescriptor Vector2Property(uint64_t id, const char* name,
			glm::vec2 Component::* member, bool positive = false)
		{
			PropertyDescriptor result = Property(id, name, PropertyKind::Vector2,
				[member](Entity entity) -> PropertyValue
				{ return entity.ReadComponent<Component>().*member; },
				[member, positive, name](Entity entity, const PropertyValue& value,
					std::string& error)
				{
					const glm::vec2 decoded = std::get<glm::vec2>(value);
					if (!IsFinite(decoded) || (positive
						&& (decoded.x <= 0.0f || decoded.y <= 0.0f)))
					{
						error = std::string(name) + " must contain valid finite values";
						return false;
					}
					entity.GetComponent<Component>().*member = decoded;
					return true;
				});
			result.DefaultValue = Component{}.*member;
			return result;
		}

		template<typename Component>
		PropertyDescriptor Vector3Property(uint64_t id, const char* name,
			glm::vec3 Component::* member)
		{
			PropertyDescriptor result = Property(id, name, PropertyKind::Vector3,
				[member](Entity entity) -> PropertyValue
				{ return entity.ReadComponent<Component>().*member; },
				[member, name](Entity entity, const PropertyValue& value,
					std::string& error)
				{
					const glm::vec3 decoded = std::get<glm::vec3>(value);
					if (!IsFinite(decoded))
					{
						error = std::string(name) + " must contain finite values";
						return false;
					}
					entity.GetComponent<Component>().*member = decoded;
					return true;
				});
			result.DefaultValue = Component{}.*member;
			return result;
		}

		template<typename Component>
		PropertyDescriptor ColorProperty(uint64_t id, const char* name,
			glm::vec4 Component::* member)
		{
			PropertyDescriptor result = Property(id, name, PropertyKind::Vector4,
				[member](Entity entity) -> PropertyValue
				{ return entity.ReadComponent<Component>().*member; },
				[member, name](Entity entity, const PropertyValue& value,
					std::string& error)
				{
					const glm::vec4 decoded = std::get<glm::vec4>(value);
					if (!IsUnitColor(decoded))
					{
						error = std::string(name) + " must contain RGBA values in [0, 1]";
						return false;
					}
					entity.GetComponent<Component>().*member = decoded;
					return true;
				});
			result.DefaultValue = Component{}.*member;
			return result;
		}

		PropertyDescriptor AssetProperty(uint64_t id, const char* name,
			AssetType type, std::function<AssetHandle&(Entity)> access)
		{
			PropertyDescriptor result = Property(id, name, PropertyKind::UInt64,
				[access](Entity entity) -> PropertyValue
				{ return static_cast<uint64_t>(access(entity)); },
				[access](Entity entity, const PropertyValue& value, std::string&)
				{
					access(entity) = AssetHandle(std::get<uint64_t>(value));
					return true;
				});
			result.DefaultValue = uint64_t(0);
		result.AssetReference = AssetPropertyMetadata{ { type }, true };
			return result;
		}

		// Member form: reads go through ReadComponent so a property read never
		// marks the entity dirty for 3D render/physics; writes keep GetComponent.
		template<typename Component>
		PropertyDescriptor AssetProperty(uint64_t id, const char* name,
			AssetType type, AssetHandle Component::* member)
		{
			PropertyDescriptor result = AssetProperty(id, name, type,
				[member](Entity entity) -> AssetHandle&
				{ return entity.GetComponent<Component>().*member; });
			result.Get = [member](Entity entity) -> PropertyValue
			{ return static_cast<uint64_t>(entity.ReadComponent<Component>().*member); };
			return result;
		}

		template<typename Component>
		PropertyDescriptor StringProperty(uint64_t id, const char* name,
			std::string Component::* member)
		{
			PropertyDescriptor result = Property(id, name, PropertyKind::String,
				[member](Entity entity) -> PropertyValue
				{ return entity.ReadComponent<Component>().*member; },
				[member](Entity entity, const PropertyValue& value, std::string&)
				{
					entity.GetComponent<Component>().*member = std::get<std::string>(value);
					return true;
				});
			result.DefaultValue = Component{}.*member;
			return result;
		}

		template<typename Component>
		PropertyDescriptor EntityRefProperty(uint64_t id, const char* name,
			UUID Component::* member)
		{
			PropertyDescriptor result = Property(id, name, PropertyKind::UInt64,
				[member](Entity entity) -> PropertyValue
				{ return static_cast<uint64_t>(entity.ReadComponent<Component>().*member); },
				[member](Entity entity, const PropertyValue& value, std::string&)
				{
					entity.GetComponent<Component>().*member = UUID(std::get<uint64_t>(value));
					return true;
				});
			result.DefaultValue = uint64_t(0);
			result.EntityReference = true;
			return result;
		}

		void EmitVector(YAML::Emitter& output, const glm::vec2& value)
		{
			output << YAML::Flow << YAML::BeginSeq << value.x << value.y << YAML::EndSeq;
		}
		void EmitVector(YAML::Emitter& output, const glm::vec3& value)
		{
			output << YAML::Flow << YAML::BeginSeq << value.x << value.y << value.z
				<< YAML::EndSeq;
		}
		void EmitVector(YAML::Emitter& output, const glm::vec4& value)
		{
			output << YAML::Flow << YAML::BeginSeq << value.x << value.y << value.z
				<< value.w << YAML::EndSeq;
		}

		glm::vec2 ReadVector2(const YAML::Node& node)
		{
			if (!node.IsSequence() || node.size() != 2)
				throw std::runtime_error("expected Vector2");
			return { node[0].as<float>(), node[1].as<float>() };
		}
		glm::vec3 ReadVector3(const YAML::Node& node)
		{
			if (!node.IsSequence() || node.size() != 3)
				throw std::runtime_error("expected Vector3");
			return { node[0].as<float>(), node[1].as<float>(), node[2].as<float>() };
		}
		glm::vec4 ReadVector4(const YAML::Node& node)
		{
			if (!node.IsSequence() || node.size() != 4)
				throw std::runtime_error("expected Vector4");
			return { node[0].as<float>(), node[1].as<float>(),
				node[2].as<float>(), node[3].as<float>() };
		}

		void EmitScriptFieldValue(YAML::Emitter& output, const ScriptField& field)
		{
			if (!IsScriptFieldValueCompatible(field.Type, field.Value))
				throw std::runtime_error("script field value does not match its type");
			switch (field.Type)
			{
				case ScriptFieldType::Bool: output << std::get<bool>(field.Value); break;
				case ScriptFieldType::Int32: output << std::get<int32_t>(field.Value); break;
				case ScriptFieldType::Int64:
				case ScriptFieldType::Enum: output << std::get<int64_t>(field.Value); break;
				case ScriptFieldType::Float: output << std::get<float>(field.Value); break;
				case ScriptFieldType::Double: output << std::get<double>(field.Value); break;
				case ScriptFieldType::String: output << std::get<std::string>(field.Value); break;
				case ScriptFieldType::Vector2: EmitVector(output, std::get<glm::vec2>(field.Value)); break;
				case ScriptFieldType::Vector3: EmitVector(output, std::get<glm::vec3>(field.Value)); break;
				case ScriptFieldType::Vector4:
				case ScriptFieldType::Color: EmitVector(output, std::get<glm::vec4>(field.Value)); break;
				case ScriptFieldType::Entity:
				case ScriptFieldType::AssetRef: output << std::get<uint64_t>(field.Value); break;
				// Event listeners live in CSharpScriptEntry.Events; the scalar
				// slot is an unused bool placeholder for mirror compatibility.
				case ScriptFieldType::Event: output << std::get<bool>(field.Value); break;
			}
		}

		ScriptFieldValue ReadScriptFieldValue(const YAML::Node& node,
			ScriptFieldType type)
		{
			switch (type)
			{
				case ScriptFieldType::Bool: return node.as<bool>();
				case ScriptFieldType::Int32: return node.as<int32_t>();
				case ScriptFieldType::Int64:
				case ScriptFieldType::Enum: return node.as<int64_t>();
				case ScriptFieldType::Float: return node.as<float>();
				case ScriptFieldType::Double: return node.as<double>();
				case ScriptFieldType::String: return node.as<std::string>();
				case ScriptFieldType::Vector2: return ReadVector2(node);
				case ScriptFieldType::Vector3: return ReadVector3(node);
				case ScriptFieldType::Vector4:
				case ScriptFieldType::Color: return ReadVector4(node);
				case ScriptFieldType::Entity:
				case ScriptFieldType::AssetRef: return node.as<uint64_t>();
				case ScriptFieldType::Event: return node.as<bool>();
			}
			throw std::runtime_error("unknown script field type");
		}

		bool ReadEncodedPropertyMap(const ComponentDescriptor& descriptor,
			Entity entity, YAML::Node& propertyMap, std::string& error)
		{
			YAML::Emitter encoded;
			if (!descriptor.Encode(descriptor, entity, encoded, error))
				return false;
			if (!encoded.good())
			{
				error = descriptor.StableName + " property encoding failed";
				return false;
			}

			const YAML::Node payload = YAML::Load(encoded.c_str());
			if (payload.IsMap())
			{
				propertyMap = payload;
				return true;
			}
			if (!payload.IsSequence())
			{
				error = descriptor.StableName
					+ " encoded properties must be a map or sequence";
				return false;
			}

			propertyMap = YAML::Node(YAML::NodeType::Map);
			for (const YAML::Node& record : payload)
			{
				if (!record.IsMap() || !record["StableName"] || !record["Value"])
				{
					error = descriptor.StableName
						+ " encoded an invalid property record";
					return false;
				}
				const std::string stableName = record["StableName"].as<std::string>();
				if (stableName.empty() || propertyMap[stableName])
				{
					error = descriptor.StableName
						+ " encoded duplicate or empty property names";
					return false;
				}
				propertyMap[stableName] = record["Value"];
			}
			return true;
		}

		YAML::Node RequireEncodedProperty(const ComponentDescriptor& descriptor,
			const YAML::Node& propertyMap, const char* stableName)
		{
			const YAML::Node value = propertyMap[stableName];
			if (!value)
				throw std::runtime_error(descriptor.StableName
					+ " is missing encoded property '" + stableName + "'");
			return value;
		}

		ComponentDescriptor::LegacyEncodeFn LegacyFlatMap(std::string legacyKey,
			std::initializer_list<std::pair<std::string, std::string>> renames = {})
		{
			std::vector<std::pair<std::string, std::string>> ownedRenames(renames);
			return [legacyKey = std::move(legacyKey),
				ownedRenames = std::move(ownedRenames)](
					const ComponentDescriptor& descriptor, Entity entity,
					YAML::Emitter& output, std::string& error)
			{
				YAML::Node encodedProperties;
				if (!ReadEncodedPropertyMap(descriptor, entity, encodedProperties, error))
					return false;
				YAML::Node legacyProperties(YAML::NodeType::Map);
				for (const auto& property : encodedProperties)
				{
					const std::string stableName = property.first.as<std::string>();
					std::string legacyName = stableName;
					for (const auto& [source, destination] : ownedRenames)
					{
						if (stableName == source)
						{
							legacyName = destination;
							break;
						}
					}
					legacyProperties[legacyName] = property.second;
				}
				output << YAML::Key << legacyKey << YAML::Value << legacyProperties;
				return output.good();
			};
		}

		ComponentDescriptor::LegacyEncodeFn LegacyEntityMetadata()
		{
			return [](const ComponentDescriptor& descriptor, Entity entity,
				YAML::Emitter& output, std::string& error)
			{
				YAML::Node properties;
				if (!ReadEncodedPropertyMap(descriptor, entity, properties, error))
					return false;
				const int32_t icon = RequireEncodedProperty(descriptor, properties,
					"HierarchyIcon").as<int32_t>();
				const char* iconName = nullptr;
				switch (static_cast<EntityIconMode>(icon))
				{
					case EntityIconMode::Automatic: iconName = "Automatic"; break;
					case EntityIconMode::Entity: iconName = "Entity"; break;
					case EntityIconMode::Camera: iconName = "Camera"; break;
					case EntityIconMode::Sprite: iconName = "Sprite"; break;
					case EntityIconMode::Rigidbody2D: iconName = "Rigidbody2D"; break;
					case EntityIconMode::Collider2D: iconName = "Collider2D"; break;
					default: throw std::runtime_error("EntityMetadata.HierarchyIcon is invalid");
				}
				properties["HierarchyIcon"] = iconName;
				output << YAML::Key << "EntityMetadata" << YAML::Value << properties;
				return output.good();
			};
		}

		ComponentDescriptor::LegacyEncodeFn LegacyTransform()
		{
			return [](const ComponentDescriptor& descriptor, Entity entity,
				YAML::Emitter& output, std::string& error)
			{
				YAML::Node properties;
				if (!ReadEncodedPropertyMap(descriptor, entity, properties, error))
					return false;
				YAML::Node world(YAML::NodeType::Map);
				world["Translation"] = RequireEncodedProperty(descriptor, properties,
					"Translation");
				world["Rotation"] = RequireEncodedProperty(descriptor, properties,
					"Rotation");
				world["Scale"] = RequireEncodedProperty(descriptor, properties, "Scale");
				YAML::Node local(YAML::NodeType::Map);
				local["Translation"] = RequireEncodedProperty(descriptor, properties,
					"LocalTranslation");
				local["Rotation"] = RequireEncodedProperty(descriptor, properties,
					"LocalRotation");
				local["Scale"] = RequireEncodedProperty(descriptor, properties,
					"LocalScale");
				output << YAML::Key << "Transform" << YAML::Value << world;
				output << YAML::Key << "LocalTransform" << YAML::Value << local;
				return output.good();
			};
		}

		ComponentDescriptor::LegacyEncodeFn LegacyCamera()
		{
			return [](const ComponentDescriptor& descriptor, Entity entity,
				YAML::Emitter& output, std::string& error)
			{
				YAML::Node properties;
				if (!ReadEncodedPropertyMap(descriptor, entity, properties, error))
					return false;
				YAML::Node projection(YAML::NodeType::Map);
				projection["ProjectionType"] = RequireEncodedProperty(descriptor,
					properties, "ProjectionType");
				projection["PerspectiveFOV"] = RequireEncodedProperty(descriptor,
					properties, "PerspectiveVerticalFov");
				projection["PerspectiveNear"] = RequireEncodedProperty(descriptor,
					properties, "PerspectiveNearClip");
				projection["PerspectiveFar"] = RequireEncodedProperty(descriptor,
					properties, "PerspectiveFarClip");
				// The legacy half keeps the historical full visible height;
				// the canonical property is Unity-style half height.
				projection["OrthographicSize"] =
					RequireEncodedProperty(descriptor, properties,
						"OrthographicSize").as<float>() * 2.0f;
				projection["OrthographicNear"] = RequireEncodedProperty(descriptor,
					properties, "OrthographicNearClip");
				projection["OrthographicFar"] = RequireEncodedProperty(descriptor,
					properties, "OrthographicFarClip");
				YAML::Node legacy(YAML::NodeType::Map);
				legacy["Camera"] = projection;
				legacy["Primary"] = RequireEncodedProperty(descriptor, properties,
					"Primary");
				legacy["FixedAspectRatio"] = RequireEncodedProperty(descriptor,
					properties, "FixedAspectRatio");
				legacy["BackgroundColor"] = RequireEncodedProperty(descriptor,
					properties, "BackgroundColor");
				// Scene 9-11 Camera data had no independent Enabled field. Keep
				// ordinary enabled cameras readable by older readers, while retaining
				// a disabled value when this new state must be represented.
				if (!RequireEncodedProperty(descriptor, properties, "Enabled").as<bool>())
					legacy["Enabled"] = false;
                for (const char* name : {"Exposure","Saturation","Vignette"}) legacy[name] = RequireEncodedProperty(descriptor,properties,name);
				output << YAML::Key << "Camera" << YAML::Value << legacy;
				return output.good();
			};
		}

		ComponentDescriptor::LegacyEncodeFn LegacyRigidbody2D()
		{
			return [](const ComponentDescriptor& descriptor, Entity entity,
				YAML::Emitter& output, std::string& error)
			{
				YAML::Node properties;
				if (!ReadEncodedPropertyMap(descriptor, entity, properties, error))
					return false;
				const int32_t type = RequireEncodedProperty(descriptor, properties,
					"BodyType").as<int32_t>();
				const char* typeName = nullptr;
				switch (static_cast<Rigidbody2D::BodyType>(type))
				{
					case Rigidbody2D::BodyType::Static: typeName = "Static"; break;
					case Rigidbody2D::BodyType::Dynamic: typeName = "Dynamic"; break;
					case Rigidbody2D::BodyType::Kinematic: typeName = "Kinematic"; break;
					default: throw std::runtime_error("Rigidbody2D.BodyType is invalid");
				}
				properties["BodyType"] = typeName;
				output << YAML::Key << "Rigidbody2D" << YAML::Value << properties;
				return output.good();
			};
		}

		PropertyValue ReadLegacyPropertyValue(const YAML::Node& node,
			PropertyKind kind)
		{
			switch (kind)
			{
				case PropertyKind::Bool: return node.as<bool>();
				case PropertyKind::Int32: return node.as<int32_t>();
				case PropertyKind::Int64: return node.as<int64_t>();
				case PropertyKind::UInt32: return node.as<uint32_t>();
				case PropertyKind::UInt64: return node.as<uint64_t>();
				case PropertyKind::Float: return node.as<float>();
				case PropertyKind::Double: return node.as<double>();
				case PropertyKind::String: return node.as<std::string>();
				case PropertyKind::Vector2: return ReadVector2(node);
				case PropertyKind::Vector3: return ReadVector3(node);
				case PropertyKind::Vector4: return ReadVector4(node);
			}
			throw std::runtime_error("unsupported property kind");
		}

		bool ValidateLegacyMap(const YAML::Node& node, const std::string& context,
			const std::vector<std::string>& required,
			const std::vector<std::string>& optional, std::string& error)
		{
			if (!node || !node.IsMap())
			{
				error = context + " must be a map";
				return false;
			}
			std::vector<std::string> seen;
			for (const auto& item : node)
			{
				if (!item.first.IsScalar())
				{
					error = context + " contains a non-scalar field name";
					return false;
				}
				const std::string name = item.first.as<std::string>();
				const bool known = std::find(required.begin(), required.end(), name)
					!= required.end() || std::find(optional.begin(), optional.end(), name)
					!= optional.end();
				if (!known || std::find(seen.begin(), seen.end(), name) != seen.end())
				{
					error = context + " contains unknown or duplicate field '" + name + "'";
					return false;
				}
				seen.push_back(name);
			}
			for (const std::string& name : required)
			{
				if (std::find(seen.begin(), seen.end(), name) == seen.end())
				{
					error = context + " is missing required field '" + name + "'";
					return false;
				}
			}
			return true;
		}

		bool ApplyLegacyPropertyMap(const ComponentDescriptor& descriptor,
			Entity entity, const YAML::Node& properties, std::string& error)
		{
			bool added = false;
			if (!descriptor.Has(entity))
			{
				if (!descriptor.Add(entity, error) || !descriptor.Has(entity))
				{
					if (error.empty())
						error = descriptor.StableName
							+ " provider did not add its component";
					return false;
				}
				added = true;
			}
			try
			{
				for (const PropertyDescriptor& property : descriptor.Properties)
				{
					const YAML::Node value = properties[property.StableName];
					if (!value)
						continue;
					if (!property.Set(entity,
						ReadLegacyPropertyValue(value, property.Kind), error))
					{
						if (error.empty())
							error = descriptor.StableName + "." + property.StableName
								+ " rejected its legacy value";
						throw std::runtime_error(error);
					}
				}
				return true;
			}
			catch (const std::exception& exception)
			{
				if (error.empty())
					error = descriptor.StableName + ": " + exception.what();
				if (added)
				{
					std::string rollbackError;
					descriptor.Remove(entity, rollbackError);
				}
				return false;
			}
		}

		std::string LegacyPropertyName(const std::string& stableName,
			const std::vector<std::pair<std::string, std::string>>& renames)
		{
			for (const auto& [source, destination] : renames)
				if (source == stableName)
					return destination;
			return stableName;
		}

		ComponentDescriptor::LegacyDecodeFn LegacyFlatDecode(std::string legacyKey,
			bool componentRequired = false,
			std::initializer_list<std::pair<std::string, std::string>> renames = {},
			std::initializer_list<std::string> optionalProperties = {})
		{
			std::vector<std::pair<std::string, std::string>> ownedRenames(renames);
			std::vector<std::string> ownedOptional(optionalProperties);
			return [legacyKey = std::move(legacyKey), componentRequired,
				ownedRenames = std::move(ownedRenames),
				ownedOptional = std::move(ownedOptional)](
					const ComponentDescriptor& descriptor, Entity entity,
					const YAML::Node& entityNode, std::string& error)
			{
				const YAML::Node legacy = entityNode[legacyKey];
				if (!legacy)
				{
					if (componentRequired)
					{
						error = descriptor.StableName
							+ " is missing required legacy field '" + legacyKey + "'";
						return false;
					}
					return true;
				}

				std::vector<std::string> required;
				std::vector<std::string> optional;
				for (const PropertyDescriptor& property : descriptor.Properties)
				{
					const std::string name = LegacyPropertyName(property.StableName,
						ownedRenames);
					if (std::find(ownedOptional.begin(), ownedOptional.end(),
						property.StableName) != ownedOptional.end())
						optional.push_back(name);
					else
						required.push_back(name);
				}
				if (!ValidateLegacyMap(legacy, descriptor.StableName, required,
					optional, error))
					return false;

				YAML::Node canonical(YAML::NodeType::Map);
				for (const PropertyDescriptor& property : descriptor.Properties)
				{
					const YAML::Node value = legacy[LegacyPropertyName(
						property.StableName, ownedRenames)];
					if (value)
						canonical[property.StableName] = value;
				}
				return ApplyLegacyPropertyMap(descriptor, entity, canonical, error);
			};
		}

		ComponentDescriptor::LegacyDecodeFn LegacyEntityMetadataDecode()
		{
			return [](const ComponentDescriptor& descriptor, Entity entity,
				const YAML::Node& entityNode, std::string& error)
			{
				const YAML::Node legacy = entityNode["EntityMetadata"];
				if (!ValidateLegacyMap(legacy, "EntityMetadata",
					{ "GameplayTag", "Layer", "HierarchyIcon" }, {}, error))
					return false;
				YAML::Node canonical(YAML::NodeType::Map);
				canonical["GameplayTag"] = legacy["GameplayTag"];
				canonical["Layer"] = legacy["Layer"];
				const std::string icon = legacy["HierarchyIcon"].as<std::string>();
				int32_t iconValue = -1;
				if (icon == "Automatic") iconValue = static_cast<int32_t>(EntityIconMode::Automatic);
				else if (icon == "Entity") iconValue = static_cast<int32_t>(EntityIconMode::Entity);
				else if (icon == "Camera") iconValue = static_cast<int32_t>(EntityIconMode::Camera);
				else if (icon == "Sprite") iconValue = static_cast<int32_t>(EntityIconMode::Sprite);
				else if (icon == "Rigidbody2D") iconValue = static_cast<int32_t>(EntityIconMode::Rigidbody2D);
				else if (icon == "Collider2D") iconValue = static_cast<int32_t>(EntityIconMode::Collider2D);
				else
				{
					error = "Unknown Entity icon mode '" + icon + "'";
					return false;
				}
				canonical["HierarchyIcon"] = iconValue;
				return ApplyLegacyPropertyMap(descriptor, entity, canonical, error);
			};
		}

		ComponentDescriptor::LegacyDecodeFn LegacyTransformDecode()
		{
			return [](const ComponentDescriptor& descriptor, Entity entity,
				const YAML::Node& entityNode, std::string& error)
			{
				const YAML::Node world = entityNode["Transform"];
				const YAML::Node local = entityNode["LocalTransform"];
				const std::vector<std::string> fields{
					"Translation", "Rotation", "Scale" };
				if (!ValidateLegacyMap(world, "Transform", fields, {}, error)
					|| !ValidateLegacyMap(local, "LocalTransform", fields, {}, error))
					return false;
				YAML::Node canonical(YAML::NodeType::Map);
				canonical["Translation"] = world["Translation"];
				canonical["Rotation"] = world["Rotation"];
				canonical["Scale"] = world["Scale"];
				canonical["LocalTranslation"] = local["Translation"];
				canonical["LocalRotation"] = local["Rotation"];
				canonical["LocalScale"] = local["Scale"];
				return ApplyLegacyPropertyMap(descriptor, entity, canonical, error);
			};
		}

		ComponentDescriptor::LegacyDecodeFn LegacyCameraDecode()
		{
			return [](const ComponentDescriptor& descriptor, Entity entity,
				const YAML::Node& entityNode, std::string& error)
			{
				const YAML::Node legacy = entityNode["Camera"];
				if (!legacy)
					return true;
				if (!ValidateLegacyMap(legacy, "Camera",
					{ "Camera", "Primary", "FixedAspectRatio", "BackgroundColor" },
					{ "Enabled", "Exposure", "Saturation", "Vignette" }, error))
					return false;
				const YAML::Node projection = legacy["Camera"];
				if (!ValidateLegacyMap(projection, "Camera.Camera",
					{ "ProjectionType", "PerspectiveFOV", "PerspectiveNear",
						"PerspectiveFar", "OrthographicSize", "OrthographicNear",
						"OrthographicFar" }, {}, error))
					return false;
				YAML::Node canonical(YAML::NodeType::Map);
				canonical["Primary"] = legacy["Primary"];
                for (const char* name : {"Exposure","Saturation","Vignette"}) if(legacy[name]) canonical[name]=legacy[name];
				canonical["FixedAspectRatio"] = legacy["FixedAspectRatio"];
				canonical["BackgroundColor"] = legacy["BackgroundColor"];
				if (legacy["Enabled"])
					canonical["Enabled"] = legacy["Enabled"];
				canonical["ProjectionType"] = projection["ProjectionType"];
				canonical["PerspectiveVerticalFov"] = projection["PerspectiveFOV"];
				canonical["PerspectiveNearClip"] = projection["PerspectiveNear"];
				canonical["PerspectiveFarClip"] = projection["PerspectiveFar"];
				// Legacy Camera data stores the full visible height; the
				// canonical property is Unity-style half height.
				canonical["OrthographicSize"] =
					projection["OrthographicSize"].as<float>() * 0.5f;
				float nearClip = projection["OrthographicNear"].as<float>();
				float farClip = projection["OrthographicFar"].as<float>();
				if (!std::isfinite(nearClip) || !std::isfinite(farClip) || nearClip < 0.0f || farClip <= nearClip)
                { error = "Invalid orthographic clip range"; return false; }
				canonical["OrthographicNearClip"] = nearClip;
				canonical["OrthographicFarClip"] = farClip;
				return ApplyLegacyPropertyMap(descriptor, entity, canonical, error);
			};
		}

		ComponentDescriptor::LegacyDecodeFn LegacyStructuredDecode(
			std::string legacyKey, std::vector<std::string> required,
			std::vector<std::string> optional = {})
		{
			return [legacyKey = std::move(legacyKey), required = std::move(required),
				optional = std::move(optional)](const ComponentDescriptor& descriptor,
				Entity entity, const YAML::Node& entityNode, std::string& error)
			{
				const YAML::Node legacy = entityNode[legacyKey];
				if (!legacy)
					return true;
				if (!ValidateLegacyMap(legacy, descriptor.StableName, required,
					optional, error))
					return false;
				bool added = false;
				if (!descriptor.Has(entity))
				{
					if (!descriptor.Add(entity, error) || !descriptor.Has(entity))
						return false;
					added = true;
				}
				if (descriptor.Decode(descriptor, entity, legacy, error))
					return true;
				if (added)
				{
					std::string rollbackError;
					descriptor.Remove(entity, rollbackError);
				}
				return false;
			};
		}

		ComponentDescriptor::LegacyDecodeFn LegacySpriteAnimatorDecode()
		{
			auto structured = LegacyStructuredDecode("SpriteAnimator",
				{ "Enabled", "PlayOnStart", "InitialClip", "Speed", "Clips" },
				{ "ControllerHandle", "InitialState", "Parameters", "States", "Transitions" });
			return [structured = std::move(structured)](
				const ComponentDescriptor& descriptor, Entity entity,
				const YAML::Node& entityNode, std::string& error)
			{
				if (!entityNode["SpriteAnimator"])
					return true;
				YAML::Node normalized = YAML::Load(YAML::Dump(entityNode));
				YAML::Node animator = normalized["SpriteAnimator"];
				if (!animator["ControllerHandle"]) animator["ControllerHandle"] = uint64_t(0);
				if (!animator["InitialState"]) animator["InitialState"] = "";
				if (!animator["Parameters"])
					animator["Parameters"] = YAML::Node(YAML::NodeType::Sequence);
				if (!animator["States"])
					animator["States"] = YAML::Node(YAML::NodeType::Sequence);
				if (!animator["Transitions"])
					animator["Transitions"] = YAML::Node(YAML::NodeType::Sequence);
				return structured(descriptor, entity, normalized, error);
			};
		}

		ComponentDescriptor::LegacyDecodeFn LegacyRigidbody2DDecode()
		{
			return [](const ComponentDescriptor& descriptor, Entity entity,
				const YAML::Node& entityNode, std::string& error)
			{
				const YAML::Node legacy = entityNode["Rigidbody2D"];
				if (!legacy)
					return true;
				if (!ValidateLegacyMap(legacy, "Rigidbody2D",
					{ "Enabled", "BodyType", "FixedRotation" }, { "GravityScale" }, error))
					return false;
				const std::string type = legacy["BodyType"].as<std::string>();
				int32_t typeValue = -1;
				if (type == "Static") typeValue = static_cast<int32_t>(Rigidbody2D::BodyType::Static);
				else if (type == "Dynamic") typeValue = static_cast<int32_t>(Rigidbody2D::BodyType::Dynamic);
				else if (type == "Kinematic") typeValue = static_cast<int32_t>(Rigidbody2D::BodyType::Kinematic);
				else
				{
					error = "Unknown Rigidbody2D body type '" + type + "'";
					return false;
				}
				YAML::Node canonical(YAML::NodeType::Map);
				canonical["Enabled"] = legacy["Enabled"];
				canonical["BodyType"] = typeValue;
				canonical["FixedRotation"] = legacy["FixedRotation"];
				if (legacy["GravityScale"]) canonical["GravityScale"] = legacy["GravityScale"];
				return ApplyLegacyPropertyMap(descriptor, entity, canonical, error);
			};
		}

		ComponentDescriptor MakeIDDescriptor()
		{
			auto descriptor = BaseDescriptor<ID>(ComponentIds::ID,
				"TomCat.ID", "ID", false);
			descriptor.InspectorVisible = false;
			descriptor.Copy = [](Entity source, Entity destination, std::string& error)
			{
				if (!source || !destination || !source.HasComponent<ID>()
					|| !destination.HasComponent<ID>())
				{
					error = "Cannot preserve entity identity while copying invalid entities";
					return false;
				}
				return true;
			};
			descriptor.Properties.push_back(Property(ComponentIds::IDProperties::Value,
				"Value", PropertyKind::UInt64,
				[](Entity entity) -> PropertyValue
				{ return static_cast<uint64_t>(entity.GetComponent<ID>().id); },
				[](Entity entity, const PropertyValue& value, std::string& error)
				{
					if (static_cast<uint64_t>(entity.GetComponent<ID>().id)
						!= std::get<uint64_t>(value))
					{
						error = "ID.Value does not match the enclosing entity";
						return false;
					}
					return true;
				}));
			return descriptor;
		}

		ComponentDescriptor MakeTagDescriptor()
		{
			auto descriptor = BaseDescriptor<Tag>(ComponentIds::Tag,
				"TomCat.Tag", "Tag", false);
			descriptor.InspectorVisible = false;
			descriptor.EncodeLegacyFields = LegacyFlatMap("Tag", { { "Name", "Tag" } });
			descriptor.DecodeLegacyFields = LegacyFlatDecode("Tag", true,
				{ { "Name", "Tag" } });
			descriptor.Copy = [](Entity source, Entity destination, std::string& error)
			{
				if (!source || !destination || !source.HasComponent<Tag>()
					|| !destination.HasComponent<Tag>())
				{
					error = "Cannot copy Tag from invalid entities";
					return false;
				}
				destination.GetComponent<Tag>().ActiveSelf =
					source.GetComponent<Tag>().ActiveSelf;
				return true;
			};
			auto activeSelf = BoolProperty<Tag>(
				ComponentIds::TagProperties::ActiveSelf, "Visible", &Tag::ActiveSelf);
			activeSelf.DisplayName = "Active Self";
			 descriptor.Properties = {
				Property(ComponentIds::TagProperties::Name, "Name", PropertyKind::String,
					[](Entity entity) -> PropertyValue { return entity.ReadComponent<Tag>()._Tag; },
					[](Entity entity, const PropertyValue& value, std::string& error)
					{
						const std::string& name = std::get<std::string>(value);
						if (name.empty()) { error = "Tag.Name cannot be empty"; return false; }
						entity.GetComponent<Tag>()._Tag = name;
						return true;
					}),
				std::move(activeSelf)
			};
			return descriptor;
		}

		ComponentDescriptor MakeEditorVisibilityDescriptor()
		{
			auto descriptor = BaseDescriptor<EditorVisibility>(
				ComponentIds::EditorVisibility, "TomCat.EditorVisibility",
				"Editor Visibility");
			descriptor.InspectorVisible = false;
			descriptor.UseGenericInspector = false;
			descriptor.AddableInInspector = false;
			descriptor.Properties = {
				BoolProperty<EditorVisibility>(
					ComponentIds::EditorVisibilityProperties::Hidden,
					"Hidden", &EditorVisibility::Hidden)
			};
			return descriptor;
		}

		ComponentDescriptor MakeEntityMetadataDescriptor()
		{
			auto descriptor = BaseDescriptor<EntityMetadata>(ComponentIds::EntityMetadata,
				"TomCat.EntityMetadata", "Entity Metadata", false);
			descriptor.InspectorVisible = false;
			descriptor.EncodeLegacyFields = LegacyEntityMetadata();
			descriptor.DecodeLegacyFields = LegacyEntityMetadataDecode();
			descriptor.Properties = {
				Property(ComponentIds::EntityMetadataProperties::GameplayTag,
					"GameplayTag", PropertyKind::String,
					[](Entity entity) -> PropertyValue
					{ return entity.ReadComponent<EntityMetadata>().GameplayTag; },
					[](Entity entity, const PropertyValue& value, std::string& error)
					{
						const std::string& tag = std::get<std::string>(value);
						if (tag.empty()) { error = "GameplayTag cannot be empty"; return false; }
						entity.GetComponent<EntityMetadata>().GameplayTag = tag;
						return true;
					}),
				Property(ComponentIds::EntityMetadataProperties::Layer, "Layer",
					PropertyKind::UInt32,
					[](Entity entity) -> PropertyValue
					{ return static_cast<uint32_t>(entity.GetComponent<EntityMetadata>().Layer); },
					[](Entity entity, const PropertyValue& value, std::string& error)
					{
						const uint32_t layer = std::get<uint32_t>(value);
						if (layer >= Physics2DLayerCount) { error = "Layer must be in [0, 15]"; return false; }
						entity.GetComponent<EntityMetadata>().Layer = static_cast<uint8_t>(layer);
						return true;
					}),
				Property(ComponentIds::EntityMetadataProperties::HierarchyIcon,
					"HierarchyIcon", PropertyKind::Int32,
					[](Entity entity) -> PropertyValue
					{ return static_cast<int32_t>(entity.GetComponent<EntityMetadata>().HierarchyIcon); },
					[](Entity entity, const PropertyValue& value, std::string& error)
					{
						const int32_t icon = std::get<int32_t>(value);
						if (icon < 0 || icon > static_cast<int32_t>(EntityIconMode::Collider2D))
						{ error = "HierarchyIcon is invalid"; return false; }
						entity.GetComponent<EntityMetadata>().HierarchyIcon = static_cast<EntityIconMode>(icon);
						return true;
					})
			};
			return descriptor;
		}

		ComponentDescriptor MakeTransformDescriptor()
		{
			auto descriptor = BaseDescriptor<Transform>(ComponentIds::Transform,
				"TomCat.Transform", "Transform", false);
			descriptor.PreservesEntityNames = true;
			descriptor.ScriptAccessible = true;
			descriptor.EncodeLegacyFields = LegacyTransform();
			descriptor.DecodeLegacyFields = LegacyTransformDecode();
			descriptor.Properties = {
				Vector3Property<Transform>(ComponentIds::TransformProperties::Translation,
					"Translation", &Transform::_Translation),
				Vector3Property<Transform>(ComponentIds::TransformProperties::Rotation,
					"Rotation", &Transform::_Rotation),
				Vector3Property<Transform>(ComponentIds::TransformProperties::Scale,
					"Scale", &Transform::_Scale),
				Vector3Property<Transform>(ComponentIds::TransformProperties::LocalTranslation,
					"LocalTranslation", &Transform::_LocalTranslation),
				Vector3Property<Transform>(ComponentIds::TransformProperties::LocalRotation,
					"LocalRotation", &Transform::_LocalRotation),
				Vector3Property<Transform>(ComponentIds::TransformProperties::LocalScale,
					"LocalScale", &Transform::_LocalScale)
			};
			return descriptor;
		}

		ComponentDescriptor MakeCameraDescriptor()
		{
			auto descriptor = BaseDescriptor<C_Camera>(ComponentIds::Camera,
				"TomCat.Camera", "Camera");
			descriptor.ScriptAccessible = true;
			// Schema 5: OrthographicSize became Unity-style half height;
			// schema 4 payloads store the full visible height and halve on
			// load (PrepareComponentRecord migrates them).
			descriptor.SchemaVersion = 5;



			descriptor.EncodeLegacyFields = LegacyCamera();
			descriptor.DecodeLegacyFields = LegacyCameraDecode();
			descriptor.Add = [](Entity entity, std::string& error)
			{
				if (!entity)
				{
					error = "Cannot add Camera to an invalid entity";
					return false;
				}
				if (entity.HasComponent<C_Camera>())
					return true;
				Scene* scene = entity.GetScene();
				const bool alreadyHasPrimary = scene
					&& scene->HasAuthoredPrimaryCamera();
				auto& camera = entity.AddComponent<C_Camera>();
				camera.Primary = !alreadyHasPrimary;
				return true;
			};
			descriptor.Properties = {
				Property(ComponentIds::CameraProperties::Primary, "Primary",
					PropertyKind::Bool,
					[](Entity entity) -> PropertyValue
					{ return entity.ReadComponent<C_Camera>().Primary; },
					[](Entity entity, const PropertyValue& value, std::string& error)
					{
						Scene* scene = entity.GetScene();
						if (!scene || !scene->SetCameraPrimary(entity,
							std::get<bool>(value)))
						{
							error = "Camera.Primary target is invalid";
							return false;
						}
						return true;
					}),
				BoolProperty<C_Camera>(ComponentIds::CameraProperties::FixedAspectRatio,
					"FixedAspectRatio", &C_Camera::FixedAspectRatio),
				ColorProperty<C_Camera>(ComponentIds::CameraProperties::BackgroundColor,
					"BackgroundColor", &C_Camera::BackgroundColor),
				Property(ComponentIds::CameraProperties::ProjectionType, "ProjectionType",
					PropertyKind::Int32,
					[](Entity entity) -> PropertyValue
					{ return static_cast<int32_t>(entity.GetComponent<C_Camera>()._Camera.GetProjectionType()); },
					[](Entity entity, const PropertyValue& value, std::string& error)
					{
						const int32_t type = std::get<int32_t>(value);
						if (type < 0 || type > 1 || !entity.GetComponent<C_Camera>()._Camera.SetProjectionType(
							static_cast<SceneCamera::ProjectionType>(type)))
						{ error = "ProjectionType is invalid"; return false; }
						return true;
					}),
				Property(ComponentIds::CameraProperties::OrthographicSize, "OrthographicSize", PropertyKind::Float,
					[](Entity e) -> PropertyValue { return e.ReadComponent<C_Camera>()._Camera.GetOrthographicSize(); },
					[](Entity e, const PropertyValue& v, std::string& error) { if (!e.GetComponent<C_Camera>()._Camera.SetOrthographicSize(std::get<float>(v))) { error = "OrthographicSize is invalid"; return false; } return true; }),
				Property(ComponentIds::CameraProperties::OrthographicNear, "OrthographicNearClip", PropertyKind::Float,
					[](Entity e) -> PropertyValue { return e.ReadComponent<C_Camera>()._Camera.GetOrthographicNearClip(); },
					[](Entity e, const PropertyValue& v, std::string& error) { if (!e.GetComponent<C_Camera>()._Camera.SetOrthographicNearClip(std::get<float>(v))) { error = "OrthographicNearClip is invalid"; return false; } return true; }),
				Property(ComponentIds::CameraProperties::OrthographicFar, "OrthographicFarClip", PropertyKind::Float,
					[](Entity e) -> PropertyValue { return e.ReadComponent<C_Camera>()._Camera.GetOrthographicFarClip(); },
					[](Entity e, const PropertyValue& v, std::string& error) { if (!e.GetComponent<C_Camera>()._Camera.SetOrthographicFarClip(std::get<float>(v))) { error = "OrthographicFarClip is invalid"; return false; } return true; }),
				Property(ComponentIds::CameraProperties::PerspectiveFov, "PerspectiveVerticalFov", PropertyKind::Float,
					[](Entity e) -> PropertyValue { return e.ReadComponent<C_Camera>()._Camera.GetPerspectiveVerticalFOV(); },
					[](Entity e, const PropertyValue& v, std::string& error) { if (!e.GetComponent<C_Camera>()._Camera.SetPerspectiveVerticalFOV(std::get<float>(v))) { error = "PerspectiveVerticalFov is invalid"; return false; } return true; }),
				Property(ComponentIds::CameraProperties::PerspectiveNear, "PerspectiveNearClip", PropertyKind::Float,
					[](Entity e) -> PropertyValue { return e.ReadComponent<C_Camera>()._Camera.GetPerspectiveNearClip(); },
					[](Entity e, const PropertyValue& v, std::string& error) { if (!e.GetComponent<C_Camera>()._Camera.SetPerspectiveNearClip(std::get<float>(v))) { error = "PerspectiveNearClip is invalid"; return false; } return true; }),
				Property(ComponentIds::CameraProperties::PerspectiveFar, "PerspectiveFarClip", PropertyKind::Float,
					[](Entity e) -> PropertyValue { return e.ReadComponent<C_Camera>()._Camera.GetPerspectiveFarClip(); },
					[](Entity e, const PropertyValue& v, std::string& error) { if (!e.GetComponent<C_Camera>()._Camera.SetPerspectiveFarClip(std::get<float>(v))) { error = "PerspectiveFarClip is invalid"; return false; } return true; }),
				BoolProperty<C_Camera>(ComponentIds::CameraProperties::Enabled,
					"Enabled", &C_Camera::Enabled),
                FloatProperty<C_Camera>(ComponentIds::CameraProperties::Exposure,"Exposure",&C_Camera::Exposure,-10.f,10.f),
                FloatProperty<C_Camera>(ComponentIds::CameraProperties::Saturation,"Saturation",&C_Camera::Saturation,0.f,2.f),
                FloatProperty<C_Camera>(ComponentIds::CameraProperties::Vignette,"Vignette",&C_Camera::Vignette,0.f,1.f)
			};
			const C_Camera cameraDefaults;
			SetPropertyDefault(descriptor, ComponentIds::CameraProperties::Primary,
				cameraDefaults.Primary);
			SetPropertyDefault(descriptor, ComponentIds::CameraProperties::ProjectionType,
				static_cast<int32_t>(cameraDefaults._Camera.GetProjectionType()));
			SetPropertyDefault(descriptor, ComponentIds::CameraProperties::OrthographicSize,
				cameraDefaults._Camera.GetOrthographicSize());
			SetPropertyDefault(descriptor, ComponentIds::CameraProperties::OrthographicNear,
				cameraDefaults._Camera.GetOrthographicNearClip());
			SetPropertyDefault(descriptor, ComponentIds::CameraProperties::OrthographicFar,
				cameraDefaults._Camera.GetOrthographicFarClip());
			SetPropertyDefault(descriptor, ComponentIds::CameraProperties::PerspectiveFov,
				cameraDefaults._Camera.GetPerspectiveVerticalFOV());
			SetPropertyDefault(descriptor, ComponentIds::CameraProperties::PerspectiveNear,
				cameraDefaults._Camera.GetPerspectiveNearClip());
			SetPropertyDefault(descriptor, ComponentIds::CameraProperties::PerspectiveFar,
				cameraDefaults._Camera.GetPerspectiveFarClip());
			return descriptor;
		}

		template<class C>
        PropertyDescriptor MorphWeightsProperty(uint64_t id)
        {
            return Property(id, "MorphWeights", PropertyKind::String,
                    [](Entity e) -> PropertyValue {
                        std::ostringstream out;
                        out.imbue(std::locale::classic());
                        out.precision(9);
                        for (float weight : e.ReadComponent<C>().MorphWeights) out << weight << ' ';
                        return out.str();
                    }, [](Entity e, const PropertyValue& value, std::string& error) {
                        std::istringstream input(std::get<std::string>(value));
                        input.imbue(std::locale::classic());
                        std::vector<float> weights;
                        while ((input >> std::ws) && !input.eof()) {
                            float w;
                            if (!(input >> w) || !std::isfinite(w) || w < 0 || w > 1 || weights.size() >= 256) {
                                error = "MorphWeights requires at most 256 values in [0,1]";
                                return false;
                            }
                            weights.push_back(w);
                        }
                        e.GetComponent<C>().MorphWeights = std::move(weights);
                        return true;
                    }, false, std::string{});
        }

        ComponentDescriptor MakeMeshDescriptor()
		{
			auto descriptor = BaseDescriptor<MeshComponent>(ComponentIds::MeshRenderer,
				"TomCat.MeshRenderer", "Mesh Renderer");
			descriptor.UseGenericInspector = true;
			descriptor.ScriptAccessible = true;
			auto primitive = IntProperty<MeshComponent>(1603, "Primitive", &MeshComponent::PrimitiveType);
			primitive.Set = [](Entity entity, const PropertyValue& value, std::string& error) {
				const int32_t type = std::get<int32_t>(value);
				if (type < 0 || type > 6) { error = "Primitive must be None (0), Cube (1), Quad (2), Sphere (3), Capsule (4), Cylinder (5), or Plane (6)"; return false; }
				entity.GetComponent<MeshComponent>().PrimitiveType = type;
				return true;
			};
			descriptor.Properties = {
				BoolProperty<MeshComponent>(1600, "Enabled", &MeshComponent::Enabled),
				ColorProperty<MeshComponent>(1601, "Color", &MeshComponent::Color),
				AssetProperty<MeshComponent>(1602, "Mesh", AssetType::Mesh, &MeshComponent::MeshHandle),
				std::move(primitive),
				AssetProperty<MeshComponent>(1604, "Albedo", AssetType::Texture2D, &MeshComponent::AlbedoHandle),
				BoolProperty<MeshComponent>(1605, "UseTexture", &MeshComponent::UseTexture),
                FloatProperty<MeshComponent>(1606, "Metallic", &MeshComponent::Metallic, 0.0f, 1.0f),
                FloatProperty<MeshComponent>(1607, "Roughness", &MeshComponent::Roughness, 0.045f, 1.0f),
                FloatProperty<MeshComponent>(1608, "AmbientOcclusion", &MeshComponent::AmbientOcclusion, 0.0f, 1.0f),
                ColorProperty<MeshComponent>(1609, "Emission", &MeshComponent::Emission),
                FloatProperty<MeshComponent>(1610, "EmissionIntensity", &MeshComponent::EmissionIntensity, 0.0f, 10000.0f),
                BoolProperty<MeshComponent>(1611, "CastShadows", &MeshComponent::CastShadows),
                BoolProperty<MeshComponent>(1612, "ReceiveShadows", &MeshComponent::ReceiveShadows),
                BoolProperty<MeshComponent>(1614, "ContributeGI", &MeshComponent::ContributeGI),
                BoolProperty<MeshComponent>(1615, "ReceiveLightmap", &MeshComponent::ReceiveLightmap),
                IntProperty<MeshComponent>(1616, "LightmapIndex", &MeshComponent::LightmapIndex),
                Property(1617, "LightmapScaleOffset", PropertyKind::Vector4,
                    [](Entity e) -> PropertyValue { return e.ReadComponent<MeshComponent>().LightmapScaleOffset; },
                    [](Entity e, const PropertyValue& v, std::string& error) {
                        const glm::vec4 val = std::get<glm::vec4>(v);
                        if (!std::isfinite(val.x) || !std::isfinite(val.y) || !std::isfinite(val.z) || !std::isfinite(val.w)) {
                            error = "LightmapScaleOffset must be finite";
                            return false;
                        }
                        e.GetComponent<MeshComponent>().LightmapScaleOffset = val;
                        return true;
                    }, false, glm::vec4{ 1.0f, 1.0f, 0.0f, 0.0f }),
                AssetProperty<MeshComponent>(1618, "LightmapAtlas", AssetType::Texture2D, &MeshComponent::LightmapAtlasHandle),
                MorphWeightsProperty<MeshComponent>(1619)
			};
            descriptor.SchemaVersion = 3;
            descriptor.AssetList=AssetListProperty{1613,"MaterialSlots",AssetType::Material,
                [](Entity e)->const std::vector<AssetHandle>& { return e.ReadComponent<MeshComponent>().MaterialSlots; },
                [](Entity e,std::vector<AssetHandle> slots) { e.GetComponent<MeshComponent>().MaterialSlots=std::move(slots); }};
			return descriptor;
		}

        template<class C> PropertyDescriptor BoneNameProperty(uint64_t id,const char* name,std::string C::* member) {
            return Property(id,name,PropertyKind::String,[member](Entity e)->PropertyValue{return e.ReadComponent<C>().*member;},
                [member](Entity e,const PropertyValue& value,std::string& error){const auto& n=std::get<std::string>(value);
                    if(n.size()>4096){error="Name exceeds the asset limit";return false;}
                    e.GetComponent<C>().*member=n;return true;
                },false,std::string{});
        }
        ComponentDescriptor MakeSkinnedDescriptor() {
            using C=SkinnedMeshComponent;
            auto d=BaseDescriptor<C>(ComponentIds::SkinnedMesh,"TomCat.SkinnedMesh","Skinned Mesh");
            d.ScriptAccessible=d.UseGenericInspector=true;
            d.Properties={
                BoolProperty<C>(2100,"Enabled",&C::Enabled),
                AssetProperty<C>(2101,"Mesh",AssetType::Mesh,&C::MeshHandle),
                AssetProperty<C>(2102,"Skeleton",AssetType::Skeleton,&C::Skeleton),
                FloatProperty<C>(2103,"BoundsPadding",&C::BoundsPadding,0.f,100000.f),
                BoolProperty<C>(2104,"CastShadows",&C::CastShadows),BoolProperty<C>(2105,"ReceiveShadows",&C::ReceiveShadows),
                MorphWeightsProperty<C>(2107)};
            d.AssetList=AssetListProperty{2106,"MaterialSlots",AssetType::Material,
                [](Entity e)->const std::vector<AssetHandle>&{return e.ReadComponent<C>().MaterialSlots;},
                [](Entity e,std::vector<AssetHandle> slots){e.GetComponent<C>().MaterialSlots=std::move(slots);}};
            return d;
        }
        ComponentDescriptor MakeAnimator3DDescriptor() {
            using C=Animator3DComponent;
            auto d=BaseDescriptor<C>(ComponentIds::Animator3D,"TomCat.Animator3D","Animator 3D");
            d.ScriptAccessible=d.UseGenericInspector=true;
            d.Properties={BoolProperty<C>(2200,"Enabled",&C::Enabled),BoolProperty<C>(2201,"Playing",&C::Playing),
                BoolProperty<C>(2202,"Loop",&C::Loop),BoolProperty<C>(2203,"AlwaysUpdate",&C::AlwaysUpdate),
                FloatProperty<C>(2204,"Speed",&C::Speed,0.f,100.f),FloatProperty<C>(2205,"BlendDuration",&C::BlendDuration,0.f,3600.f),
                AssetProperty(2206,"Clip",AssetType::SkeletalClip,[](Entity e)->AssetHandle&{return e.GetComponent<C>().Clip;}),
                BoneNameProperty<C>(2207,"ClipName",&C::ClipName),
                BoolProperty<C>(2208,"EnableAnimationLOD",&C::EnableAnimationLOD),
                BoolProperty<C>(2209,"EnableHumanoidRetargeting",&C::EnableHumanoidRetargeting),
                Property(2210, "AvatarMapping", PropertyKind::String,
                    [](Entity e) -> PropertyValue { return e.ReadComponent<C>().AvatarMapping; },
                    [](Entity e, const PropertyValue& v, std::string& error) {
                        const auto& text = std::get<std::string>(v);
                        if (text.size() > 128 * 1024) { error = "Avatar mapping exceeds limit"; return false; }
                        auto& a=e.GetComponent<C>();
                        a.AvatarMapping = text;
                        ++a.Runtime.PoseRevision;
                        return true;
                    }, false, std::string{})};
            return d;
        }
        ComponentDescriptor MakeBoneAttachmentDescriptor() {
            using C=BoneAttachmentComponent;
            auto d=BaseDescriptor<C>(ComponentIds::BoneAttachment,"TomCat.BoneAttachment","Bone Attachment");
            d.UseGenericInspector=d.ScriptAccessible=true;
            d.Properties={BoolProperty<C>(2300,"Enabled",&C::Enabled),Property(2301,"Target",PropertyKind::UInt64,
                [](Entity e)->PropertyValue{return uint64_t(e.GetComponent<C>().Target);},
                [](Entity e,const PropertyValue& v,std::string& error){auto id=std::get<uint64_t>(v);
                    if(id==uint64_t(e.GetUUID())){error="Socket target cannot be itself";return false;}
                    e.GetComponent<C>().Target=UUID(id);return true;},true,uint64_t(0)),
                BoneNameProperty<C>(2302,"Bone",&C::Bone),Vector3Property<C>(2303,"Offset",&C::Offset),
                Vector3Property<C>(2304,"Rotation",&C::Rotation),Vector3Property<C>(2305,"Scale",&C::Scale)};
            return d;
        }

        ComponentDescriptor MakeParticle3DDescriptor() {
            auto d=BaseDescriptor<ParticleSystem3D>(ComponentIds::ParticleSystem3D,"TomCat.ParticleSystem3D","Particle System 3D");
            d.UseGenericInspector=d.ScriptAccessible=true;
            d.Properties={
                BoolProperty<ParticleSystem3D>(2000,"Enabled",&ParticleSystem3D::Enabled),
                BoolProperty<ParticleSystem3D>(2001,"Emitting",&ParticleSystem3D::Emitting),
                BoolProperty<ParticleSystem3D>(2002,"Preview",&ParticleSystem3D::Preview),
                BoolProperty<ParticleSystem3D>(2003,"Additive",&ParticleSystem3D::Additive),
                IntProperty<ParticleSystem3D>(2004,"Shape",&ParticleSystem3D::Shape),
                IntProperty<ParticleSystem3D>(2005,"RenderMode",&ParticleSystem3D::RenderMode),
                IntProperty<ParticleSystem3D>(2006,"Burst",&ParticleSystem3D::Burst),
                IntProperty<ParticleSystem3D>(2007,"MaxParticles",&ParticleSystem3D::MaxParticles),
                IntProperty<ParticleSystem3D>(2008,"Columns",&ParticleSystem3D::Columns),
                IntProperty<ParticleSystem3D>(2009,"Rows",&ParticleSystem3D::Rows),
                FloatProperty<ParticleSystem3D>(2010,"Rate",&ParticleSystem3D::Rate),
                FloatProperty<ParticleSystem3D>(2011,"Lifetime",&ParticleSystem3D::Lifetime),
                FloatProperty<ParticleSystem3D>(2012,"Speed",&ParticleSystem3D::Speed),
                FloatProperty<ParticleSystem3D>(2013,"EndSpeed",&ParticleSystem3D::EndSpeed),
                FloatProperty<ParticleSystem3D>(2014,"Drag",&ParticleSystem3D::Drag),
                FloatProperty<ParticleSystem3D>(2015,"Radius",&ParticleSystem3D::Radius),
                FloatProperty<ParticleSystem3D>(2016,"ConeAngle",&ParticleSystem3D::ConeAngle),
                FloatProperty<ParticleSystem3D>(2017,"StartSize",&ParticleSystem3D::StartSize),
                FloatProperty<ParticleSystem3D>(2018,"EndSize",&ParticleSystem3D::EndSize),
                FloatProperty<ParticleSystem3D>(2019,"Stretch",&ParticleSystem3D::Stretch),
                Vector3Property<ParticleSystem3D>(2020,"Gravity",&ParticleSystem3D::Gravity),
                ColorProperty<ParticleSystem3D>(2021,"StartColor",&ParticleSystem3D::StartColor),
                ColorProperty<ParticleSystem3D>(2022,"EndColor",&ParticleSystem3D::EndColor),
                AssetProperty(2023,"Texture",AssetType::Texture2D,[](Entity e)->AssetHandle& {return e.GetComponent<ParticleSystem3D>().Texture;}),
                AssetProperty(2024,"MeshAsset",AssetType::Mesh,[](Entity e)->AssetHandle& {return e.GetComponent<ParticleSystem3D>().MeshAsset;}),
                BoolProperty<ParticleSystem3D>(2025,"WorldSpace",&ParticleSystem3D::WorldSpace),
                BoolProperty<ParticleSystem3D>(2026,"Loop",&ParticleSystem3D::Loop),
                FloatProperty<ParticleSystem3D>(2027,"Duration",&ParticleSystem3D::Duration,0.01f,3600.f),
                FloatProperty<ParticleSystem3D>(2028,"SpeedVariance",&ParticleSystem3D::SpeedVariance,0.f,1000.f),
                FloatProperty<ParticleSystem3D>(2029,"LifetimeVariance",&ParticleSystem3D::LifetimeVariance,0.f,3600.f),
                FloatProperty<ParticleSystem3D>(2030,"SizeVariance",&ParticleSystem3D::SizeVariance,0.f,100.f),
                FloatProperty<ParticleSystem3D>(2031,"AngularVelocity",&ParticleSystem3D::AngularVelocity,-720.f,720.f)
            };
            return d;
        }

        ComponentDescriptor MakeTrailRenderer3DDescriptor() {
            using C = TrailRenderer3D;
            auto d = BaseDescriptor<C>(ComponentIds::TrailRenderer3D, "TomCat.TrailRenderer3D", "Trail Renderer 3D");
            d.UseGenericInspector = d.ScriptAccessible = true;
            d.Properties = {
                BoolProperty<C>(2400, "Enabled", &C::Enabled),
                BoolProperty<C>(2401, "Emitting", &C::Emitting),
                BoolProperty<C>(2402, "Additive", &C::Additive),
                FloatProperty<C>(2403, "Time", &C::Time, 0.01f, 60.0f),
                FloatProperty<C>(2404, "MinVertexDistance", &C::MinVertexDistance, 0.001f, 100.0f),
                FloatProperty<C>(2405, "StartWidth", &C::StartWidth, 0.0f, 100.0f),
                FloatProperty<C>(2406, "EndWidth", &C::EndWidth, 0.0f, 100.0f),
                FloatProperty<C>(2407, "EmissionIntensity", &C::EmissionIntensity, 0.0f, 100.0f),
                ColorProperty<C>(2408, "StartColor", &C::StartColor),
                ColorProperty<C>(2409, "EndColor", &C::EndColor)
            };
            return d;
        }

        ComponentDescriptor MakeLight3DDescriptor()
        {
            auto d = BaseDescriptor<Light3D>(ComponentIds::Light3D, "TomCat.Light3D", "Light 3D");
            d.UseGenericInspector = d.ScriptAccessible = true;
            auto type = IntProperty<Light3D>(1701, "Type", &Light3D::Type);
            type.Set = [](Entity e, const PropertyValue& v, std::string& error) {
                int value = std::get<int32_t>(v);
                if(value < 0 || value > 2) { error = "Light type must be Directional (0), Point (1), or Spot (2)"; return false; }
                e.GetComponent<Light3D>().Type = value; return true;
            };
            d.Properties = {
                BoolProperty<Light3D>(1700, "Enabled", &Light3D::Enabled), std::move(type),
                ColorProperty<Light3D>(1702, "Color", &Light3D::Color),
                FloatProperty<Light3D>(1703, "Intensity", &Light3D::Intensity, 0.0f, 10000.0f),
                FloatProperty<Light3D>(1704, "Range", &Light3D::Range, 0.01f, 100000.0f),
                FloatProperty<Light3D>(1705, "InnerAngle", &Light3D::InnerAngle, 0.0f, 88.99f),
                FloatProperty<Light3D>(1706, "OuterAngle", &Light3D::OuterAngle, 0.1f, 89.0f),
                BoolProperty<Light3D>(1707, "CastShadows", &Light3D::CastShadows),
                FloatProperty<Light3D>(1708, "ShadowBias", &Light3D::ShadowBias, 0.0f, 0.1f),
                FloatProperty<Light3D>(1709, "ShadowExtent", &Light3D::ShadowExtent, 1.0f, 10000.0f)
            };
            return d;
        }
        ComponentDescriptor MakeEnvironment3DDescriptor()
        {
            auto d = BaseDescriptor<Environment3D>(ComponentIds::Environment3D, "TomCat.Environment3D", "Environment 3D");
            auto aa = IntProperty<Environment3D>(1824, "AntiAliasingMode", &Environment3D::AntiAliasingMode);
            aa.Set = [](Entity entity, const PropertyValue& v, std::string& error) {
                const auto mode = std::get<int32_t>(v);
                if (mode < 0 || mode > 2) { error = "AntiAliasingMode must be FXAA (0), TAA (1) or TSR (2)"; return false; }
                entity.GetComponent<Environment3D>().AntiAliasingMode = mode;
                return true;
            };
            d.UseGenericInspector = d.ScriptAccessible = true;
            d.Properties = {
                BoolProperty<Environment3D>(1800, "Enabled", &Environment3D::Enabled),
                BoolProperty<Environment3D>(1801, "ShowSky", &Environment3D::ShowSky),
                AssetProperty(1802, "Panorama", AssetType::Texture2D, [](Entity e) -> AssetHandle& { return e.GetComponent<Environment3D>().Panorama; }),
                ColorProperty<Environment3D>(1803, "SkyColor", &Environment3D::SkyColor),
                ColorProperty<Environment3D>(1804, "GroundColor", &Environment3D::GroundColor),
                FloatProperty<Environment3D>(1805, "Intensity", &Environment3D::Intensity, 0.0f, 10000.0f),
                FloatProperty<Environment3D>(1806, "AmbientIntensity", &Environment3D::AmbientIntensity, 0.0f, 10000.0f),
                FloatProperty<Environment3D>(1807, "Rotation", &Environment3D::Rotation, -360.0f, 360.0f),
                FloatProperty<Environment3D>(1808, "Exposure", &Environment3D::Exposure, 0.0f, 1000.0f),
                FloatProperty<Environment3D>(1809, "BloomStrength", &Environment3D::BloomStrength, 0.0f, 4.0f),
                FloatProperty<Environment3D>(1810, "AOStrength", &Environment3D::AOStrength, 0.0f, 4.0f),
                IntProperty<Environment3D>(1820, "RenderQuality", &Environment3D::RenderQuality),
                BoolProperty<Environment3D>(1811, "FogEnabled", &Environment3D::FogEnabled),
                ColorProperty<Environment3D>(1812, "FogColor", &Environment3D::FogColor),
                FloatProperty<Environment3D>(1813, "FogStart", &Environment3D::FogStart, 0.0f, 100000.0f),
                FloatProperty<Environment3D>(1814, "FogEnd", &Environment3D::FogEnd, 0.01f, 100000.0f),
                BoolProperty<Environment3D>(1815, "OutlineEnabled", &Environment3D::OutlineEnabled),
                ColorProperty<Environment3D>(1816, "OutlineColor", &Environment3D::OutlineColor),
                FloatProperty<Environment3D>(1817, "OutlineThickness", &Environment3D::OutlineThickness, 0.25f, 8.0f),
                FloatProperty<Environment3D>(1818, "OutlineDepthSensitivity", &Environment3D::OutlineDepthSensitivity, 0.0f, 8.0f),
                FloatProperty<Environment3D>(1819, "OutlineNormalSensitivity", &Environment3D::OutlineNormalSensitivity, 0.0f, 8.0f),
                BoolProperty<Environment3D>(1821, "RealtimeGIEnabled", &Environment3D::RealtimeGIEnabled),
                FloatProperty<Environment3D>(1822, "RealtimeGIIntensity", &Environment3D::RealtimeGIIntensity, 0.0f, 4.0f),
                Property(1823, "LightmapDataPath", PropertyKind::String,
                    [](Entity e) -> PropertyValue { return e.ReadComponent<Environment3D>().LightmapDataPath; },
                    [](Entity e, const PropertyValue& v, std::string& error) {
                        const auto& s = std::get<std::string>(v);
                        if (s.size() > 4096) { error = "LightmapDataPath exceeds path limit"; return false; }
                        e.GetComponent<Environment3D>().LightmapDataPath = s;
                        return true;
                    }, false, std::string{}),
                aa,
                FloatProperty<Environment3D>(1825, "TemporalBlend", &Environment3D::TemporalBlend, 0.f, 1.f),
                FloatProperty<Environment3D>(1826, "Sharpness", &Environment3D::Sharpness, 0.f, 1.f)
            };
            return d;
        }

		ComponentDescriptor MakeSpriteRendererDescriptor()
		{
			auto descriptor = BaseDescriptor<SpriteRenderer>(ComponentIds::SpriteRenderer,
				"TomCat.SpriteRenderer", "Sprite Renderer");
			descriptor.PreservesEntityNames = true;
			descriptor.ScriptAccessible = true;
            descriptor.SchemaVersion=3;


			descriptor.EncodeLegacyFields = LegacyFlatMap("SpriteRenderer",
				{ { "Sprite", "SpriteHandle" } });
			descriptor.DecodeLegacyFields = LegacyFlatDecode("SpriteRenderer", false,
				{ { "Sprite", "SpriteHandle" } },
				{ "SortingLayer", "OrderInLayer", "NormalMap", "CastShadows", "Material", "FlipX", "FlipY" });
			auto sprite = AssetProperty(ComponentIds::SpriteRendererProperties::Sprite,
				"Sprite", AssetType::Texture2D,
				[](Entity entity) -> AssetHandle& { return entity.GetComponent<SpriteRenderer>().SpriteHandle; });
			auto originalSet = sprite.Set;
			sprite.Set = [originalSet](Entity entity, const PropertyValue& value, std::string& error)
			{
				const AssetHandle before = entity.GetComponent<SpriteRenderer>().SpriteHandle;
				if (!originalSet(entity, value, error)) return false;
				if (before != entity.GetComponent<SpriteRenderer>().SpriteHandle)
					entity.GetComponent<SpriteRenderer>().Sprite.reset();
				return true;
			};
			descriptor.Properties = {
				BoolProperty<SpriteRenderer>(ComponentIds::SpriteRendererProperties::Enabled,
					"Enabled", &SpriteRenderer::Enabled),
				ColorProperty<SpriteRenderer>(ComponentIds::SpriteRendererProperties::Color,
					"Color", &SpriteRenderer::_Color),
				std::move(sprite),
				FloatProperty<SpriteRenderer>(ComponentIds::SpriteRendererProperties::TilingFactor,
					"TilingFactor", &SpriteRenderer::TilingFactor, 0.0f),
				IntProperty<SpriteRenderer>(ComponentIds::SpriteRendererProperties::SortingLayer,
					"SortingLayer", &SpriteRenderer::SortingLayer),
				IntProperty<SpriteRenderer>(ComponentIds::SpriteRendererProperties::OrderInLayer,
					"OrderInLayer", &SpriteRenderer::OrderInLayer),
                AssetProperty(ComponentIds::SpriteRendererProperties::NormalMap, "NormalMap", AssetType::Texture2D,
                    [](Entity entity) -> AssetHandle& { return entity.GetComponent<SpriteRenderer>().NormalMap; }),
                BoolProperty<SpriteRenderer>(ComponentIds::SpriteRendererProperties::CastShadows, "CastShadows", &SpriteRenderer::CastShadows),
                AssetProperty(ComponentIds::SpriteRendererProperties::Material,"Material",AssetType::Material,
                    [](Entity entity) -> AssetHandle& { return entity.GetComponent<SpriteRenderer>().MaterialHandle; }),
                BoolProperty<SpriteRenderer>(ComponentIds::SpriteRendererProperties::FlipX,
					"FlipX", &SpriteRenderer::FlipX),
                BoolProperty<SpriteRenderer>(ComponentIds::SpriteRendererProperties::FlipY,
					"FlipY", &SpriteRenderer::FlipY)
			};
			return descriptor;
		}

		bool EncodeSpriteAnimator(const ComponentDescriptor&, Entity entity,
			YAML::Emitter& output, std::string& error)
		{
			try
			{
				const SpriteAnimator& animator = entity.GetComponent<SpriteAnimator>();
				output << YAML::BeginMap;
				output << YAML::Key << "Enabled" << YAML::Value << animator.Enabled;
				output << YAML::Key << "ControllerHandle" << YAML::Value
					<< static_cast<uint64_t>(animator.ControllerHandle);
				output << YAML::Key << "PlayOnStart" << YAML::Value << animator.PlayOnStart;
				output << YAML::Key << "InitialClip" << YAML::Value << animator.InitialClip;
				output << YAML::Key << "Speed" << YAML::Value << animator.Speed;
				output << YAML::Key << "Clips" << YAML::Value << YAML::BeginSeq;
				for (const SpriteAnimationClip& clip : animator.Clips)
				{
					output << YAML::BeginMap << YAML::Key << "Name" << YAML::Value << clip.Name
						<< YAML::Key << "Loop" << YAML::Value << clip.Loop
						<< YAML::Key << "Frames" << YAML::Value << YAML::BeginSeq;
					for (const SpriteAnimationFrame& frame : clip.Frames)
						output << YAML::BeginMap << YAML::Key << "SpriteHandle" << YAML::Value
							<< static_cast<uint64_t>(frame.SpriteHandle)
							<< YAML::Key << "DurationSeconds" << YAML::Value
							<< frame.DurationSeconds << YAML::EndMap;
					output << YAML::EndSeq << YAML::EndMap;
				}
				output << YAML::EndSeq;
				output << YAML::Key << "InitialState" << YAML::Value << animator.InitialState;
				output << YAML::Key << "Parameters" << YAML::Value << YAML::BeginSeq;
				for (const AnimatorParameter& parameter : animator.Parameters)
					output << YAML::BeginMap << YAML::Key << "Name" << YAML::Value << parameter.Name
						<< YAML::Key << "Type" << YAML::Value << static_cast<uint32_t>(parameter.Type)
						<< YAML::Key << "BoolValue" << YAML::Value << parameter.BoolValue
						<< YAML::Key << "IntValue" << YAML::Value << parameter.IntValue
						<< YAML::Key << "FloatValue" << YAML::Value << parameter.FloatValue
						<< YAML::EndMap;
				output << YAML::EndSeq;
				output << YAML::Key << "States" << YAML::Value << YAML::BeginSeq;
				for (const AnimatorState& state : animator.States)
					output << YAML::BeginMap << YAML::Key << "Name" << YAML::Value << state.Name
						<< YAML::Key << "Clip" << YAML::Value << state.Clip
						<< YAML::Key << "Speed" << YAML::Value << state.Speed << YAML::EndMap;
				output << YAML::EndSeq;
				output << YAML::Key << "Transitions" << YAML::Value << YAML::BeginSeq;
				for (const AnimatorTransition& transition : animator.Transitions)
				{
					output << YAML::BeginMap
						<< YAML::Key << "FromState" << YAML::Value << transition.FromState
						<< YAML::Key << "ToState" << YAML::Value << transition.ToState
						<< YAML::Key << "AnyState" << YAML::Value << transition.AnyState
						<< YAML::Key << "ExitTime" << YAML::Value << transition.ExitTime
						<< YAML::Key << "Conditions" << YAML::Value << YAML::BeginSeq;
					for (const AnimatorCondition& condition : transition.Conditions)
						output << YAML::BeginMap
							<< YAML::Key << "Parameter" << YAML::Value << condition.Parameter
							<< YAML::Key << "Mode" << YAML::Value << static_cast<uint32_t>(condition.Mode)
							<< YAML::Key << "Threshold" << YAML::Value << condition.Threshold
							<< YAML::EndMap;
					output << YAML::EndSeq << YAML::EndMap;
				}
				output << YAML::EndSeq << YAML::EndMap;
				return output.good();
			}
			catch (const std::exception& exception)
			{
				error = exception.what();
				return false;
			}
		}

		bool DecodeSpriteAnimator(const ComponentDescriptor&, Entity entity,
			const YAML::Node& node, std::string& error)
		{
			try
			{
				if (!ValidateLegacyMap(node, "SpriteAnimator.Properties",
					{ "Enabled", "PlayOnStart", "InitialClip", "Speed", "Clips",
						"InitialState", "Parameters", "States", "Transitions" },
					{ "ControllerHandle" }, error))
					return false;
				SpriteAnimator animator;
				animator.Enabled = node["Enabled"].as<bool>();
				animator.ControllerHandle = node["ControllerHandle"]
					? AssetHandle(node["ControllerHandle"].as<uint64_t>())
					: AssetHandle(0);
				animator.PlayOnStart = node["PlayOnStart"].as<bool>();
				animator.InitialClip = node["InitialClip"].as<std::string>();
				animator.Speed = node["Speed"].as<float>();
				if (!IsFinite(animator.Speed) || animator.Speed < 0.0f)
					throw std::runtime_error("SpriteAnimator.Speed is invalid");
				const YAML::Node clips = node["Clips"];
				if (!clips.IsSequence() || clips.size() == 0)
					throw std::runtime_error("SpriteAnimator.Clips must be a nonempty sequence");
				std::vector<std::string> clipNames;
				for (const YAML::Node& clipNode : clips)
				{
					if (!ValidateLegacyMap(clipNode, "SpriteAnimator clip",
						{ "Name", "Loop", "Frames" }, {}, error))
						return false;
					SpriteAnimationClip clip;
					clip.Name = clipNode["Name"].as<std::string>();
					clip.Loop = clipNode["Loop"].as<bool>();
					if (clip.Name.empty() || std::find(clipNames.begin(), clipNames.end(), clip.Name) != clipNames.end())
						throw std::runtime_error("SpriteAnimator clip names must be nonempty and unique");
					clipNames.push_back(clip.Name);
					const YAML::Node frames = clipNode["Frames"];
					if (!frames.IsSequence() || frames.size() == 0)
						throw std::runtime_error("SpriteAnimator clip frames must be nonempty");
					for (const YAML::Node& frameNode : frames)
					{
						if (!ValidateLegacyMap(frameNode, "SpriteAnimator frame",
							{ "SpriteHandle", "DurationSeconds" }, {}, error))
							return false;
						SpriteAnimationFrame frame;
						frame.SpriteHandle = AssetHandle(frameNode["SpriteHandle"].as<uint64_t>());
						frame.DurationSeconds = frameNode["DurationSeconds"].as<float>();
						if (!IsFinite(frame.DurationSeconds) || frame.DurationSeconds <= 0.0f)
							throw std::runtime_error("SpriteAnimator frame duration is invalid");
						clip.Frames.push_back(frame);
					}
					animator.Clips.push_back(std::move(clip));
				}
				if (!animator.InitialClip.empty()
					&& std::find(clipNames.begin(), clipNames.end(), animator.InitialClip) == clipNames.end())
					throw std::runtime_error("SpriteAnimator.InitialClip is missing");
				animator.InitialState = node["InitialState"].as<std::string>();
				const YAML::Node parameters = node["Parameters"];
				if (!parameters.IsSequence()) throw std::runtime_error("SpriteAnimator.Parameters must be a sequence");
				std::vector<std::string> parameterNames;
				for (const YAML::Node& parameterNode : parameters)
				{
					if (!ValidateLegacyMap(parameterNode, "SpriteAnimator parameter",
						{ "Name", "Type", "BoolValue", "IntValue", "FloatValue" },
						{}, error))
						return false;
					AnimatorParameter parameter;
					parameter.Name = parameterNode["Name"].as<std::string>();
					const uint32_t type = parameterNode["Type"].as<uint32_t>();
					if (parameter.Name.empty() || type > static_cast<uint32_t>(AnimatorParameterType::Trigger)
						|| std::find(parameterNames.begin(), parameterNames.end(), parameter.Name) != parameterNames.end())
						throw std::runtime_error("SpriteAnimator parameter is invalid");
					parameterNames.push_back(parameter.Name);
					parameter.Type = static_cast<AnimatorParameterType>(type);
					parameter.BoolValue = parameterNode["BoolValue"].as<bool>();
					parameter.IntValue = parameterNode["IntValue"].as<int32_t>();
					parameter.FloatValue = parameterNode["FloatValue"].as<float>();
					if (!IsFinite(parameter.FloatValue)) throw std::runtime_error("Animator parameter value is invalid");
					animator.Parameters.push_back(std::move(parameter));
				}
				const YAML::Node states = node["States"];
				if (!states.IsSequence()) throw std::runtime_error("SpriteAnimator.States must be a sequence");
				std::vector<std::string> stateNames;
				for (const YAML::Node& stateNode : states)
				{
					if (!ValidateLegacyMap(stateNode, "SpriteAnimator state",
						{ "Name", "Clip", "Speed" }, {}, error))
						return false;
					AnimatorState state{ stateNode["Name"].as<std::string>(),
						stateNode["Clip"].as<std::string>(), stateNode["Speed"].as<float>() };
					if (state.Name.empty() || !IsFinite(state.Speed) || state.Speed <= 0.0f
						|| std::find(stateNames.begin(), stateNames.end(), state.Name) != stateNames.end()
						|| std::find(clipNames.begin(), clipNames.end(), state.Clip) == clipNames.end())
						throw std::runtime_error("SpriteAnimator state is invalid");
					stateNames.push_back(state.Name);
					animator.States.push_back(std::move(state));
				}
				if (!animator.InitialState.empty()
					&& std::find(stateNames.begin(), stateNames.end(), animator.InitialState) == stateNames.end())
					throw std::runtime_error("SpriteAnimator.InitialState is missing");
				const YAML::Node transitions = node["Transitions"];
				if (!transitions.IsSequence()) throw std::runtime_error("SpriteAnimator.Transitions must be a sequence");
				for (const YAML::Node& transitionNode : transitions)
				{
					if (!ValidateLegacyMap(transitionNode, "SpriteAnimator transition",
						{ "FromState", "ToState", "AnyState", "ExitTime",
							"Conditions" }, {}, error))
						return false;
					AnimatorTransition transition;
					transition.FromState = transitionNode["FromState"].as<std::string>();
					transition.ToState = transitionNode["ToState"].as<std::string>();
					transition.AnyState = transitionNode["AnyState"].as<bool>();
					transition.ExitTime = transitionNode["ExitTime"].as<float>();
					if (!IsFinite(transition.ExitTime) || transition.ExitTime < -1.0f || transition.ExitTime > 1.0f)
						throw std::runtime_error("SpriteAnimator transition exit time is invalid");
					const YAML::Node conditions = transitionNode["Conditions"];
					if (!conditions.IsSequence()) throw std::runtime_error("Animator conditions must be a sequence");
					for (const YAML::Node& conditionNode : conditions)
					{
						if (!ValidateLegacyMap(conditionNode,
							"SpriteAnimator condition",
							{ "Parameter", "Mode", "Threshold" }, {}, error))
							return false;
						AnimatorCondition condition;
						condition.Parameter = conditionNode["Parameter"].as<std::string>();
						const uint32_t mode = conditionNode["Mode"].as<uint32_t>();
						condition.Threshold = conditionNode["Threshold"].as<float>();
						if (mode > static_cast<uint32_t>(AnimatorConditionMode::NotEqual)
							|| !IsFinite(condition.Threshold)) throw std::runtime_error("Animator condition is invalid");
						condition.Mode = static_cast<AnimatorConditionMode>(mode);
						transition.Conditions.push_back(std::move(condition));
					}
					animator.Transitions.push_back(std::move(transition));
				}
				ResetRuntime(animator);
				entity.AddOrReplaceComponent<SpriteAnimator>(std::move(animator));
				return true;
			}
			catch (const std::exception& exception)
			{
				error = exception.what();
				return false;
			}
		}

		bool EncodeAnimatorComponent(const ComponentDescriptor&, Entity entity,
			YAML::Emitter& output, std::string& error)
		{
			try
			{
				const AnimatorComponent& a = entity.GetComponent<AnimatorComponent>();
				output << YAML::BeginMap
					<< YAML::Key << "Enabled" << YAML::Value << a.Enabled
					<< YAML::Key << "BindingKind" << YAML::Value << static_cast<int32_t>(a.BindingKind)
					<< YAML::Key << "ControllerHandle" << YAML::Value << static_cast<uint64_t>(a.ControllerHandle)
					<< YAML::Key << "PlayOnStart" << YAML::Value << a.PlayOnStart
					<< YAML::Key << "Speed" << YAML::Value << a.Speed
					<< YAML::Key << "LoopOverride" << YAML::Value << static_cast<int32_t>(a.LoopOverride)
					<< YAML::Key << "AlwaysUpdate" << YAML::Value << a.AlwaysUpdate
					<< YAML::Key << "RootMotion" << YAML::Value << a.RootMotion
					<< YAML::Key << "RootBone" << YAML::Value << a.RootBone
					<< YAML::Key << "RootMotionTarget" << YAML::Value << a.RootMotionTarget
					<< YAML::Key << "BlendDuration" << YAML::Value << a.BlendDuration
					<< YAML::Key << "DefaultMotion" << YAML::Value << YAML::BeginMap
						<< YAML::Key << "Kind" << YAML::Value << static_cast<int32_t>(a.DefaultMotion.Kind)
						<< YAML::Key << "Asset" << YAML::Value << static_cast<uint64_t>(a.DefaultMotion.Asset)
						<< YAML::Key << "Name" << YAML::Value << a.DefaultMotion.Name
						<< YAML::Key << "EntryId" << YAML::Value << a.DefaultMotion.EntryId
					<< YAML::EndMap
					<< YAML::Key << "ClipOverrides" << YAML::Value << YAML::BeginSeq;
				for (const auto& ov : a.ClipOverrides)
				{
					output << YAML::BeginMap
						<< YAML::Key << "StateId" << YAML::Value << ov.StateId
						<< YAML::Key << "StateName" << YAML::Value << ov.StateName
						<< YAML::Key << "Kind" << YAML::Value << static_cast<int32_t>(ov.Motion.Kind)
						<< YAML::Key << "Asset" << YAML::Value << static_cast<uint64_t>(ov.Motion.Asset)
						<< YAML::Key << "Name" << YAML::Value << ov.Motion.Name
						<< YAML::Key << "EntryId" << YAML::Value << ov.Motion.EntryId
						<< YAML::EndMap;
				}
				output << YAML::EndSeq
					<< YAML::Key << "EmbeddedClips" << YAML::Value << YAML::BeginSeq;
				for (const auto& clip : a.EmbeddedClips)
				{
					output << YAML::BeginMap
						<< YAML::Key << "Name" << YAML::Value << clip.Name
						<< YAML::Key << "Loop" << YAML::Value << clip.Loop
						<< YAML::Key << "EntryId" << YAML::Value << clip.EntryId
						<< YAML::Key << "Frames" << YAML::Value << YAML::BeginSeq;
					for (const auto& f : clip.Frames)
					{
						output << YAML::BeginMap
							<< YAML::Key << "SpriteHandle" << YAML::Value << static_cast<uint64_t>(f.SpriteHandle)
							<< YAML::Key << "DurationSeconds" << YAML::Value << f.DurationSeconds
							<< YAML::EndMap;
					}
					output << YAML::EndSeq << YAML::EndMap;
				}
				output << YAML::EndSeq
					<< YAML::Key << "EmbeddedInitialState" << YAML::Value << a.EmbeddedInitialState
					<< YAML::Key << "EmbeddedParameters" << YAML::Value << YAML::BeginSeq;
				for (const auto& p : a.EmbeddedParameters)
				{
					output << YAML::BeginMap
						<< YAML::Key << "Id" << YAML::Value << p.Id
						<< YAML::Key << "Name" << YAML::Value << p.Name
						<< YAML::Key << "Type" << YAML::Value << static_cast<uint32_t>(p.Type)
						<< YAML::Key << "BoolValue" << YAML::Value << p.BoolValue
						<< YAML::Key << "IntValue" << YAML::Value << p.IntValue
						<< YAML::Key << "FloatValue" << YAML::Value << p.FloatValue
						<< YAML::EndMap;
				}
				output << YAML::EndSeq
					<< YAML::Key << "EmbeddedStates" << YAML::Value << YAML::BeginSeq;
				for (const auto& s : a.EmbeddedStates)
				{
					output << YAML::BeginMap
						<< YAML::Key << "Id" << YAML::Value << s.Id
						<< YAML::Key << "Name" << YAML::Value << s.Name
						<< YAML::Key << "Clip" << YAML::Value << s.Clip
						<< YAML::Key << "Speed" << YAML::Value << s.Speed
						<< YAML::EndMap;
				}
				output << YAML::EndSeq
					<< YAML::Key << "EmbeddedTransitions" << YAML::Value << YAML::BeginSeq;
				for (const auto& t : a.EmbeddedTransitions)
				{
					output << YAML::BeginMap
						<< YAML::Key << "Id" << YAML::Value << t.Id
						<< YAML::Key << "FromState" << YAML::Value << t.FromState
						<< YAML::Key << "ToState" << YAML::Value << t.ToState
						<< YAML::Key << "AnyState" << YAML::Value << t.AnyState
						<< YAML::Key << "ExitTime" << YAML::Value << t.ExitTime
						<< YAML::Key << "DurationSeconds" << YAML::Value << t.DurationSeconds
						<< YAML::Key << "Order" << YAML::Value << t.Order
						<< YAML::Key << "Conditions" << YAML::Value << YAML::BeginSeq;
					for (const auto& c : t.Conditions)
					{
						output << YAML::BeginMap
							<< YAML::Key << "Parameter" << YAML::Value << c.Parameter
							<< YAML::Key << "Mode" << YAML::Value << static_cast<uint32_t>(c.Mode)
							<< YAML::Key << "Threshold" << YAML::Value << c.Threshold
							<< YAML::EndMap;
					}
					output << YAML::EndSeq << YAML::EndMap;
				}
				output << YAML::EndSeq << YAML::EndMap;
				return output.good();
			}
			catch (const std::exception& e) { error = e.what(); return false; }
		}

		bool DecodeAnimatorComponent(const ComponentDescriptor&, Entity entity,
			const YAML::Node& node, std::string& error)
		{
			try
			{
				if (!node || !node.IsMap()) { error = "Animator payload must be a map"; return false; }
				AnimatorComponent a;
				if (node["Enabled"]) a.Enabled = node["Enabled"].as<bool>();
				if (node["BindingKind"])
				{
					const int32_t kind = node["BindingKind"].as<int32_t>();
					if (kind != 0 && kind != 1) { error = "Animator.BindingKind is unsupported"; return false; }
					a.BindingKind = static_cast<AnimatorTargetKind>(kind);
				}
				if (node["ControllerHandle"]) a.ControllerHandle = AssetHandle(node["ControllerHandle"].as<uint64_t>());
				if (node["PlayOnStart"]) a.PlayOnStart = node["PlayOnStart"].as<bool>();
				if (node["Speed"])
				{
					a.Speed = node["Speed"].as<float>();
					if (!IsFinite(a.Speed) || a.Speed < 0.0f) { error = "Animator.Speed must be finite and >= 0"; return false; }
				}
				if (node["LoopOverride"])
				{
					const int32_t lo = node["LoopOverride"].as<int32_t>();
					if (lo < 0 || lo > 2) { error = "Animator.LoopOverride is unsupported"; return false; }
					a.LoopOverride = static_cast<AnimatorLoopOverride>(lo);
				}
				if (node["RootMotion"]) a.RootMotion=node["RootMotion"].as<bool>();
				if (node["RootBone"]) a.RootBone=node["RootBone"].as<int32_t>();
				if (node["RootMotionTarget"]) a.RootMotionTarget=node["RootMotionTarget"].as<int32_t>();
				if (node["AlwaysUpdate"]) a.AlwaysUpdate = node["AlwaysUpdate"].as<bool>();
				if (node["BlendDuration"])
				{
					a.BlendDuration = node["BlendDuration"].as<float>();
					if (!IsFinite(a.BlendDuration) || a.BlendDuration < 0.0f) { error = "Animator.BlendDuration is invalid"; return false; }
				}
				if (const YAML::Node dm = node["DefaultMotion"]; dm && dm.IsMap())
				{
					if (dm["Kind"]) a.DefaultMotion.Kind = static_cast<AnimatorMotionKind>(dm["Kind"].as<int32_t>());
					if (dm["Asset"]) a.DefaultMotion.Asset = AssetHandle(dm["Asset"].as<uint64_t>());
					if (dm["Name"]) a.DefaultMotion.Name = dm["Name"].as<std::string>();
					if (dm["EntryId"]) a.DefaultMotion.EntryId = dm["EntryId"].as<uint64_t>();
				}
				if (const YAML::Node ovs = node["ClipOverrides"]; ovs && ovs.IsSequence())
				{
					for (const auto& ovNode : ovs)
					{
						AnimatorClipOverride ov;
						if (ovNode["StateId"]) ov.StateId = ovNode["StateId"].as<uint64_t>();
						if (ovNode["StateName"]) ov.StateName = ovNode["StateName"].as<std::string>();
						if (ovNode["Kind"]) ov.Motion.Kind = static_cast<AnimatorMotionKind>(ovNode["Kind"].as<int32_t>());
						if (ovNode["Asset"]) ov.Motion.Asset = AssetHandle(ovNode["Asset"].as<uint64_t>());
						if (ovNode["Name"]) ov.Motion.Name = ovNode["Name"].as<std::string>();
						if (ovNode["EntryId"]) ov.Motion.EntryId = ovNode["EntryId"].as<uint64_t>();
						a.ClipOverrides.push_back(std::move(ov));
					}
				}
				if (const YAML::Node clips = node["EmbeddedClips"]; clips && clips.IsSequence())
				{
					for (const auto& clipNode : clips)
					{
						SpriteAnimationClip clip;
						if (clipNode["Name"]) clip.Name = clipNode["Name"].as<std::string>();
						if (clipNode["Loop"]) clip.Loop = clipNode["Loop"].as<bool>();
						if (clipNode["EntryId"]) clip.EntryId = clipNode["EntryId"].as<uint64_t>();
						if (const YAML::Node frames = clipNode["Frames"]; frames && frames.IsSequence())
						{
							for (const auto& fNode : frames)
							{
								SpriteAnimationFrame f;
								f.SpriteHandle = AssetHandle(fNode["SpriteHandle"].as<uint64_t>());
								f.DurationSeconds = fNode["DurationSeconds"].as<float>();
								if (!IsFinite(f.DurationSeconds) || f.DurationSeconds <= 0.0f)
								{ error = "Animator embedded frame duration is invalid"; return false; }
								clip.Frames.push_back(f);
							}
						}
						a.EmbeddedClips.push_back(std::move(clip));
					}
				}
				if (node["EmbeddedInitialState"]) a.EmbeddedInitialState = node["EmbeddedInitialState"].as<std::string>();
				if (const YAML::Node params = node["EmbeddedParameters"]; params && params.IsSequence())
				{
					for (const auto& pNode : params)
					{
						AnimatorParameter p;
						if (pNode["Id"]) p.Id = pNode["Id"].as<uint64_t>();
						p.Name = pNode["Name"].as<std::string>();
						p.Type = static_cast<AnimatorParameterType>(pNode["Type"].as<uint32_t>());
						p.BoolValue = pNode["BoolValue"].as<bool>();
						p.IntValue = pNode["IntValue"].as<int32_t>();
						p.FloatValue = pNode["FloatValue"].as<float>();
						a.EmbeddedParameters.push_back(std::move(p));
					}
				}
				if (const YAML::Node states = node["EmbeddedStates"]; states && states.IsSequence())
				{
					for (const auto& sNode : states)
					{
						AnimatorState s;
						if (sNode["Id"]) s.Id = sNode["Id"].as<uint64_t>();
						s.Name = sNode["Name"].as<std::string>();
						s.Clip = sNode["Clip"].as<std::string>();
						s.Speed = sNode["Speed"].as<float>();
						a.EmbeddedStates.push_back(std::move(s));
					}
				}
				if (const YAML::Node trs = node["EmbeddedTransitions"]; trs && trs.IsSequence())
				{
					for (const auto& tNode : trs)
					{
						AnimatorTransition t;
						if (tNode["Id"]) t.Id = tNode["Id"].as<uint64_t>();
						t.FromState = tNode["FromState"].as<std::string>();
						t.ToState = tNode["ToState"].as<std::string>();
						t.AnyState = tNode["AnyState"].as<bool>();
						t.ExitTime = tNode["ExitTime"].as<float>();
						if (tNode["DurationSeconds"]) t.DurationSeconds = tNode["DurationSeconds"].as<float>();
						if (tNode["Order"]) t.Order = tNode["Order"].as<int32_t>();
						if (a.BindingKind == AnimatorTargetKind::Sprite && t.DurationSeconds > 0.0f)
						{ error = "Sprite Animator cannot have non-zero transition duration"; return false; }
						if (const YAML::Node conds = tNode["Conditions"]; conds && conds.IsSequence())
						{
							for (const auto& cNode : conds)
							{
								AnimatorCondition c;
								c.Parameter = cNode["Parameter"].as<std::string>();
								c.Mode = static_cast<AnimatorConditionMode>(cNode["Mode"].as<uint32_t>());
								c.Threshold = cNode["Threshold"].as<float>();
								t.Conditions.push_back(std::move(c));
							}
						}
						a.EmbeddedTransitions.push_back(std::move(t));
					}
				}
				ResetRuntime(a);
				entity.AddOrReplaceComponent<AnimatorComponent>(std::move(a));
				return true;
			}
			catch (const std::exception& e) { error = e.what(); return false; }
		}

		ComponentDescriptor MakeAnimatorDescriptor()
		{
			using C = AnimatorComponent;
			namespace P = ComponentIds::AnimatorProperties;
			auto d = BaseDescriptor<C>(ComponentIds::Animator, "TomCat.Animator", "Animator");
			d.ScriptAccessible = true;
			d.UseGenericInspector = true;
			d.Encode = &EncodeAnimatorComponent;
			d.Decode = &DecodeAnimatorComponent;
			d.Properties = {
				BoolProperty<C>(P::Enabled, "Enabled", &C::Enabled),
				Property(P::BindingKind, "BindingKind", PropertyKind::Int32,
					[](Entity e) -> PropertyValue { return static_cast<int32_t>(e.ReadComponent<C>().BindingKind); },
					[](Entity e, const PropertyValue& v, std::string& err) {
						const int32_t k = std::get<int32_t>(v);
						if (k != 0 && k != 1) { err = "BindingKind must be Sprite (0) or Skeletal (1)"; return false; }
						auto& c = e.GetComponent<C>();
						c.BindingKind = static_cast<AnimatorTargetKind>(k);
						c.Runtime = {};
						return true;
					}, false, int32_t(0)),
				AssetProperty(P::Controller, "Controller", AssetType::AnimatorController,
					[](Entity e) -> AssetHandle& { return e.GetComponent<C>().ControllerHandle; }),
				BoolProperty<C>(P::PlayOnStart, "PlayOnStart", &C::PlayOnStart),
				FloatProperty<C>(P::Speed, "Speed", &C::Speed, 0.0f, 100.0f),
				Property(P::LoopOverride, "LoopOverride", PropertyKind::Int32,
					[](Entity e) -> PropertyValue { return static_cast<int32_t>(e.ReadComponent<C>().LoopOverride); },
					[](Entity e, const PropertyValue& v, std::string& err) {
						const int32_t lo = std::get<int32_t>(v);
						if (lo < 0 || lo > 2) { err = "LoopOverride must be Inherit (0), Loop (1), or Once (2)"; return false; }
						e.GetComponent<C>().LoopOverride = static_cast<AnimatorLoopOverride>(lo);
						return true;
					}, false, int32_t(0)),
				BoolProperty<C>(P::RootMotion,"RootMotion",&C::RootMotion),
				IntProperty<C>(P::RootBone,"RootBone",&C::RootBone),
				IntProperty<C>(P::RootMotionTarget,"RootMotionTarget",&C::RootMotionTarget),
				BoolProperty<C>(P::AlwaysUpdate, "AlwaysUpdate", &C::AlwaysUpdate),
				FloatProperty<C>(P::BlendDuration, "BlendDuration", &C::BlendDuration, 0.0f, 3600.0f),
				Property(P::DefaultMotionKind, "DefaultMotionKind", PropertyKind::Int32,
					[](Entity e) -> PropertyValue { return static_cast<int32_t>(e.ReadComponent<C>().DefaultMotion.Kind); },
					[](Entity e, const PropertyValue& v, std::string& err) {
						const int32_t k = std::get<int32_t>(v);
						if (k < 0 || k > 4) { err = "DefaultMotionKind out of range"; return false; }
						e.GetComponent<C>().DefaultMotion.Kind = static_cast<AnimatorMotionKind>(k);
						return true;
					}, false, int32_t(0)),
				Property(P::DefaultMotionAsset, "DefaultMotionAsset", PropertyKind::UInt64,
					[](Entity e) -> PropertyValue { return static_cast<uint64_t>(e.ReadComponent<C>().DefaultMotion.Asset); },
					[](Entity e, const PropertyValue& v, std::string&) {
						e.GetComponent<C>().DefaultMotion.Asset = AssetHandle(std::get<uint64_t>(v));
						return true;
					}, false, uint64_t(0)),
				Property(P::DefaultMotionName, "DefaultMotionName", PropertyKind::String,
					[](Entity e) -> PropertyValue { return e.ReadComponent<C>().DefaultMotion.Name; },
					[](Entity e, const PropertyValue& v, std::string&) {
						e.GetComponent<C>().DefaultMotion.Name = std::get<std::string>(v);
						return true;
					}, false, std::string{}),
				Property(P::DefaultMotionEntryId, "DefaultMotionEntryId", PropertyKind::UInt64,
					[](Entity e) -> PropertyValue { return e.ReadComponent<C>().DefaultMotion.EntryId; },
					[](Entity e, const PropertyValue& v, std::string&) {
						e.GetComponent<C>().DefaultMotion.EntryId = std::get<uint64_t>(v);
						return true;
					}, false, uint64_t(0))
			};
			return d;
		}

		ComponentDescriptor MakeParticleSystemDescriptor()
		{
			using C = ParticleSystemComponent;
			namespace P = ComponentIds::ParticleSystemProperties;
			auto d = BaseDescriptor<C>(ComponentIds::ParticleSystem, "TomCat.ParticleSystem", "Particle System");
			d.ScriptAccessible = true;
			d.UseGenericInspector = true;
			auto boolCfg = [](uint64_t id, const char* name, bool ParticleSystemConfig::* field, bool def)
			{
				return Property(id, name, PropertyKind::Bool,
					[field](Entity e) -> PropertyValue { return e.ReadComponent<C>().Config.*field; },
					[field](Entity e, const PropertyValue& v, std::string&) { e.GetComponent<C>().Config.*field = std::get<bool>(v); return true; },
					false, def);
			};
			auto intCfg = [](uint64_t id, const char* name, int32_t ParticleSystemConfig::* field, int32_t def, int32_t lo, int32_t hi)
			{
				return Property(id, name, PropertyKind::Int32,
					[field](Entity e) -> PropertyValue { return e.ReadComponent<C>().Config.*field; },
					[field, lo, hi, name](Entity e, const PropertyValue& v, std::string& err) {
						const int32_t val = std::get<int32_t>(v);
						if (val < lo || val > hi) { err = std::string(name) + " out of range"; return false; }
						e.GetComponent<C>().Config.*field = val;
						return true;
					}, false, def);
			};
			auto floatCfg = [](uint64_t id, const char* name, float ParticleSystemConfig::* field, float def, float lo, float hi)
			{
				return Property(id, name, PropertyKind::Float,
					[field](Entity e) -> PropertyValue { return e.ReadComponent<C>().Config.*field; },
					[field, lo, hi, name](Entity e, const PropertyValue& v, std::string& err) {
						const float val = std::get<float>(v);
						if (!IsFinite(val) || val < lo || val > hi) { err = std::string(name) + " out of range"; return false; }
						e.GetComponent<C>().Config.*field = val;
						return true;
					}, false, def);
			};
			d.Properties = {
				boolCfg(P::Enabled, "Enabled", &ParticleSystemConfig::Enabled, true),
				boolCfg(P::PlayOnStart, "PlayOnStart", &ParticleSystemConfig::PlayOnStart, true),
				Property(P::Dimension, "Dimension", PropertyKind::Int32,
					[](Entity e) -> PropertyValue { return static_cast<int32_t>(e.ReadComponent<C>().Config.Dimension); },
					[](Entity e, const PropertyValue& v, std::string& err) {
						const int32_t val = std::get<int32_t>(v);
						if (val != 0 && val != 1) { err = "Dimension must be XY (0) or XYZ (1)"; return false; }
						auto& cfg = e.GetComponent<C>().Config;
						cfg.Dimension = static_cast<ParticleDimension>(val);
						if (!ParticleCore::IsSupportedCombination(cfg.Dimension, cfg.SimulationSpace, cfg.RenderMode))
							cfg.RenderMode = (cfg.Dimension == ParticleDimension::XY) ? ParticleRenderMode::Sprite : ParticleRenderMode::Billboard;
						return true;
					}, false, int32_t(1)),
				Property(P::SimulationSpace, "SimulationSpace", PropertyKind::Int32,
					[](Entity e) -> PropertyValue { return static_cast<int32_t>(e.ReadComponent<C>().Config.SimulationSpace); },
					[](Entity e, const PropertyValue& v, std::string& err) {
						const int32_t val = std::get<int32_t>(v);
						if (val != 0 && val != 1) { err = "SimulationSpace must be Local (0) or World (1)"; return false; }
						e.GetComponent<C>().Config.SimulationSpace = static_cast<ParticleSimulationSpace>(val);
						return true;
					}, false, int32_t(0)),
				Property(P::SemanticPolicy, "SemanticPolicy", PropertyKind::Int32,
					[](Entity e) -> PropertyValue { return static_cast<int32_t>(e.ReadComponent<C>().Config.SemanticPolicy); },
					[](Entity e, const PropertyValue& v, std::string& err) {
						const int32_t val = std::get<int32_t>(v);
						if (val < 0 || val > 2) { err = "SemanticPolicy out of range"; return false; }
						e.GetComponent<C>().Config.SemanticPolicy = static_cast<ParticleSemanticPolicy>(val);
						return true;
					}, false, int32_t(0)),
				floatCfg(P::Duration, "Duration", &ParticleSystemConfig::Duration, 5.0f, 0.001f, 3600.0f),
				boolCfg(P::Loop, "Loop", &ParticleSystemConfig::Loop, true),
				intCfg(P::Capacity, "Capacity", &ParticleSystemConfig::Capacity, 256, 0, ParticleCore::MaxCapacity),
				floatCfg(P::Lifetime, "Lifetime", &ParticleSystemConfig::Lifetime, 1.0f, 0.001f, 3600.0f),
				floatCfg(P::StartSpeed, "StartSpeed", &ParticleSystemConfig::StartSpeed, 1.0f, -10000.0f, 10000.0f),
				floatCfg(P::StartSize, "StartSize", &ParticleSystemConfig::StartSize, 0.2f, 0.0f, 10000.0f),
				Property(P::Seed, "Seed", PropertyKind::UInt32,
					[](Entity e) -> PropertyValue { return e.ReadComponent<C>().Config.Seed; },
					[](Entity e, const PropertyValue& v, std::string&) { e.GetComponent<C>().Config.Seed = std::get<uint32_t>(v); return true; },
					false, uint32_t(1)),
				boolCfg(P::EmissionEnabled, "EmissionEnabled", &ParticleSystemConfig::EmissionEnabled, true),
				floatCfg(P::EmissionRate, "EmissionRate", &ParticleSystemConfig::EmissionRate, 10.0f, 0.0f, 1e6f),
				intCfg(P::BurstCount, "BurstCount", &ParticleSystemConfig::BurstCount, 0, 0, ParticleCore::MaxCapacity),
				Property(P::DirectionXY, "DirectionXY", PropertyKind::Vector2,
					[](Entity e) -> PropertyValue { return e.ReadComponent<C>().Config.DirectionXY; },
					[](Entity e, const PropertyValue& v, std::string& err) {
						const glm::vec2 val = std::get<glm::vec2>(v);
						if (!IsFinite(val.x) || !IsFinite(val.y)) { err = "DirectionXY must be finite"; return false; }
						e.GetComponent<C>().Config.DirectionXY = val;
						return true;
					}, false, glm::vec2(1.0f, 0.0f)),
				floatCfg(P::SpreadDegrees, "SpreadDegrees", &ParticleSystemConfig::SpreadDegrees, 25.0f, 0.0f, 360.0f),
				Property(P::Shape3D, "Shape3D", PropertyKind::Int32,
					[](Entity e) -> PropertyValue { return static_cast<int32_t>(e.ReadComponent<C>().Config.Shape3D); },
					[](Entity e, const PropertyValue& v, std::string& err) {
						const int32_t val = std::get<int32_t>(v);
						if (val < 0 || val > 4) { err = "Shape3D out of range"; return false; }
						e.GetComponent<C>().Config.Shape3D = static_cast<ParticleShape3D>(val);
						return true;
					}, false, int32_t(0)),
				floatCfg(P::ShapeRadius, "ShapeRadius", &ParticleSystemConfig::ShapeRadius, 0.1f, 0.0f, 10000.0f),
				floatCfg(P::ConeAngle, "ConeAngle", &ParticleSystemConfig::ConeAngle, 25.0f, 0.0f, 179.0f),
				Property(P::Gravity, "Gravity", PropertyKind::Vector3,
					[](Entity e) -> PropertyValue { return e.ReadComponent<C>().Config.Gravity; },
					[](Entity e, const PropertyValue& v, std::string& err) {
						const glm::vec3 val = std::get<glm::vec3>(v);
						if (!IsFinite(val.x) || !IsFinite(val.y) || !IsFinite(val.z)) { err = "Gravity must be finite"; return false; }
						e.GetComponent<C>().Config.Gravity = val;
						return true;
					}, false, glm::vec3(0.0f, -1.0f, 0.0f)),
				floatCfg(P::Drag, "Drag", &ParticleSystemConfig::Drag, 0.0f, 0.0f, 1000.0f),
				floatCfg(P::EndSpeedFactor, "EndSpeedFactor", &ParticleSystemConfig::EndSpeedFactor, 1.0f, -100.0f, 100.0f),
				floatCfg(P::AngularVelocity, "AngularVelocity", &ParticleSystemConfig::AngularVelocity, 0.0f, -7200.0f, 7200.0f),
				Property(P::StartColor, "StartColor", PropertyKind::Vector4,
					[](Entity e) -> PropertyValue { return e.ReadComponent<C>().Config.StartColor; },
					[](Entity e, const PropertyValue& v, std::string& err) {
						const glm::vec4 val = std::get<glm::vec4>(v);
						if (!IsUnitColor(val)) { err = "StartColor must contain RGBA values in [0, 1]"; return false; }
						e.GetComponent<C>().Config.StartColor = val;
						return true;
					}, false, glm::vec4(1.0f)),
				Property(P::EndColor, "EndColor", PropertyKind::Vector4,
					[](Entity e) -> PropertyValue { return e.ReadComponent<C>().Config.EndColor; },
					[](Entity e, const PropertyValue& v, std::string& err) {
						const glm::vec4 val = std::get<glm::vec4>(v);
						if (!IsUnitColor(val)) { err = "EndColor must contain RGBA values in [0, 1]"; return false; }
						e.GetComponent<C>().Config.EndColor = val;
						return true;
					}, false, glm::vec4(1.0f, 1.0f, 1.0f, 0.0f)),
				floatCfg(P::EndSize, "EndSize", &ParticleSystemConfig::EndSize, 0.0f, 0.0f, 10000.0f),
				floatCfg(P::SpeedVariance, "SpeedVariance", &ParticleSystemConfig::SpeedVariance, 0.0f, 0.0f, 1000.0f),
				floatCfg(P::LifetimeVariance, "LifetimeVariance", &ParticleSystemConfig::LifetimeVariance, 0.0f, 0.0f, 3600.0f),
				floatCfg(P::SizeVariance, "SizeVariance", &ParticleSystemConfig::SizeVariance, 0.0f, 0.0f, 100.0f),
				Property(P::RenderMode, "RenderMode", PropertyKind::Int32,
					[](Entity e) -> PropertyValue { return static_cast<int32_t>(e.ReadComponent<C>().Config.RenderMode); },
					[](Entity e, const PropertyValue& v, std::string& err) {
						const int32_t val = std::get<int32_t>(v);
						if (val < 0 || val > 3) { err = "RenderMode out of range"; return false; }
						auto& cfg = e.GetComponent<C>().Config;
						const auto candidate = static_cast<ParticleRenderMode>(val);
						if (!ParticleCore::IsSupportedCombination(cfg.Dimension, cfg.SimulationSpace, candidate, &err))
							return false;
						cfg.RenderMode = candidate;
						return true;
					}, false, int32_t(1)),
				AssetProperty(P::SpriteAsset, "SpriteAsset", AssetType::Texture2D,
					[](Entity e) -> AssetHandle& { return e.GetComponent<C>().Config.SpriteAsset; }),
				intCfg(P::SortingLayer, "SortingLayer", &ParticleSystemConfig::SortingLayer, 0, -10000, 10000),
				intCfg(P::OrderInLayer, "OrderInLayer", &ParticleSystemConfig::OrderInLayer, 0, -10000, 10000),
				AssetProperty(P::TextureAsset, "TextureAsset", AssetType::Texture2D,
					[](Entity e) -> AssetHandle& { return e.GetComponent<C>().Config.TextureAsset; }),
				AssetProperty(P::MeshAsset, "MeshAsset", AssetType::Mesh,
					[](Entity e) -> AssetHandle& { return e.GetComponent<C>().Config.MeshAsset; }),
				floatCfg(P::Stretch, "Stretch", &ParticleSystemConfig::Stretch, 1.0f, 0.0f, 1000.0f),
				boolCfg(P::Additive, "Additive", &ParticleSystemConfig::Additive, false),
				intCfg(P::TextureSheetColumns, "TextureSheetColumns", &ParticleSystemConfig::TextureSheetColumns, 1, 1, 256),
				intCfg(P::TextureSheetRows, "TextureSheetRows", &ParticleSystemConfig::TextureSheetRows, 1, 1, 256)
			};
			return d;
		}

		ComponentDescriptor MakeSpriteAnimatorDescriptor()
		{
			auto descriptor = BaseDescriptor<SpriteAnimator>(ComponentIds::SpriteAnimator,
				"TomCat.SpriteAnimator", "Sprite Animator");
			descriptor.EncodeLegacyFields = LegacyFlatMap("SpriteAnimator");
			descriptor.DecodeLegacyFields = LegacySpriteAnimatorDecode();
			descriptor.ScriptAccessible = true;
			descriptor.Encode = &EncodeSpriteAnimator;
			descriptor.Decode = &DecodeSpriteAnimator;
			descriptor.Add = [](Entity entity, std::string& error)
			{
				if (!entity) { error = "Cannot add Sprite Animator to an invalid entity"; return false; }
				if (!entity.HasComponent<SpriteRenderer>()) entity.AddComponent<SpriteRenderer>();
				if (!entity.HasComponent<SpriteAnimator>())
				{
					SpriteAnimator animator;
					SpriteAnimationClip clip;
					clip.Name = "Default";
					clip.Frames.push_back({ entity.GetComponent<SpriteRenderer>().SpriteHandle, 1.0f / 12.0f });
					animator.Clips.push_back(std::move(clip));
					entity.AddComponent<SpriteAnimator>(std::move(animator));
				}
				return true;
			};
				descriptor.Properties = {
				BoolProperty<SpriteAnimator>(ComponentIds::SpriteAnimatorProperties::Enabled,
					"Enabled", &SpriteAnimator::Enabled),
				AssetProperty(ComponentIds::SpriteAnimatorProperties::Controller,
					"Controller", AssetType::AnimatorController, [](Entity entity)
						-> AssetHandle& { return entity.GetComponent<SpriteAnimator>().ControllerHandle; }),
				FloatProperty<SpriteAnimator>(ComponentIds::SpriteAnimatorProperties::Speed,
					"Speed", &SpriteAnimator::Speed, 0.0f),
				BoolProperty<SpriteAnimator>(ComponentIds::SpriteAnimatorProperties::PlayOnStart,
					"PlayOnStart", &SpriteAnimator::PlayOnStart),
				Property(ComponentIds::SpriteAnimatorProperties::InitialClip, "InitialClip",
					PropertyKind::String,
					[](Entity entity) -> PropertyValue { return entity.ReadComponent<SpriteAnimator>().InitialClip; },
					[](Entity entity, const PropertyValue& value, std::string& error)
					{
						const std::string& name = std::get<std::string>(value);
						const auto& clips = entity.GetComponent<SpriteAnimator>().Clips;
						if (!name.empty() && std::none_of(clips.begin(), clips.end(),
							[&name](const SpriteAnimationClip& clip) { return clip.Name == name; }))
						{ error = "InitialClip must name an existing clip"; return false; }
						entity.GetComponent<SpriteAnimator>().InitialClip = name;
						return true;
					})
			};
			SetPropertyDefault(descriptor,
				ComponentIds::SpriteAnimatorProperties::InitialClip, std::string{});
			return descriptor;
		}

		ComponentDescriptor MakeLineRendererDescriptor()
		{
			auto descriptor = BaseDescriptor<LineRenderer>(ComponentIds::LineRenderer,
				"TomCat.LineRenderer", "Line Renderer");
			descriptor.SchemaVersion = 2;
			descriptor.ScriptAccessible = true;
			descriptor.EncodeLegacyFields = LegacyFlatMap("LineRenderer");
			descriptor.DecodeLegacyFields = LegacyFlatDecode("LineRenderer", false, {}, { "WorldSpace" });
			descriptor.Properties = {
				BoolProperty<LineRenderer>(ComponentIds::LineRendererProperties::Enabled,
					"Enabled", &LineRenderer::Enabled),
				ColorProperty<LineRenderer>(ComponentIds::LineRendererProperties::Color,
					"Color", &LineRenderer::_Color),
				Vector3Property<LineRenderer>(ComponentIds::LineRendererProperties::Start,
					"Start", &LineRenderer::Start),
				Vector3Property<LineRenderer>(ComponentIds::LineRendererProperties::End,
					"End", &LineRenderer::End),
				FloatProperty<LineRenderer>(ComponentIds::LineRendererProperties::Width,
					"Width", &LineRenderer::Width, 0.0f,
					std::numeric_limits<float>::max(), false),
				BoolProperty<LineRenderer>(ComponentIds::LineRendererProperties::WorldSpace,
					"WorldSpace", &LineRenderer::WorldSpace)
			};
			return descriptor;
		}

		bool IsFieldId(std::string_view value)
		{
			if (value.size() != 32) return false;
			return std::all_of(value.begin(), value.end(), [](unsigned char character)
			{
				return (character >= '0' && character <= '9')
					|| (character >= 'a' && character <= 'f');
			});
		}

		bool EncodeCSharpScripts(const ComponentDescriptor&, Entity entity,
			YAML::Emitter& output, std::string& error)
		{
			try
			{
				const CSharpScripts& scripts = entity.GetComponent<CSharpScripts>();
				output << YAML::BeginMap << YAML::Key << "Scripts" << YAML::Value
					<< YAML::BeginSeq;
				for (const CSharpScriptEntry& script : scripts.Scripts)
				{
					if (static_cast<uint64_t>(script.AttachmentID) == 0)
						throw std::runtime_error("C# AttachmentID must be nonzero");
					output << YAML::BeginMap
						<< YAML::Key << "AttachmentID" << YAML::Value
						<< static_cast<uint64_t>(script.AttachmentID)
						<< YAML::Key << "Enabled" << YAML::Value << script.Enabled
						<< YAML::Key << "ScriptHandle" << YAML::Value
						<< static_cast<uint64_t>(script.ScriptAsset)
						<< YAML::Key << "ClassName" << YAML::Value
						<< script.LastKnownClassName
						<< YAML::Key << "Fields" << YAML::Value << YAML::BeginSeq;
					for (const ScriptField& field : script.Fields)
					{
						if (!IsFieldId(field.FieldID) || field.Name.empty())
							throw std::runtime_error("C# script field identity is invalid");
						output << YAML::BeginMap
							<< YAML::Key << "FieldID" << YAML::Value << field.FieldID
							<< YAML::Key << "Name" << YAML::Value << field.Name
							<< YAML::Key << "Type" << YAML::Value
							<< ScriptFieldTypeToString(field.Type);
						if (!field.TypeName.empty())
							output << YAML::Key << "TypeName" << YAML::Value << field.TypeName;
						output << YAML::Key << "Value" << YAML::Value;
						EmitScriptFieldValue(output, field);
						output << YAML::EndMap;
					}
					output << YAML::EndSeq;
					// Events are emitted only when populated so scenes saved by
					// older encoders (no Events key) still mirror-match exactly.
					if (!script.Events.empty())
					{
						output << YAML::Key << "Events" << YAML::Value << YAML::BeginSeq;
						for (const ScriptEvent& event : script.Events)
						{
							output << YAML::BeginMap
								<< YAML::Key << "FieldID" << YAML::Value << event.FieldID
								<< YAML::Key << "Name" << YAML::Value << event.Name
								<< YAML::Key << "Listeners" << YAML::Value << YAML::BeginSeq;
							for (const ScriptEventListener& listener : event.Listeners)
							{
								output << YAML::BeginMap
									<< YAML::Key << "Enabled" << YAML::Value << listener.Enabled
									<< YAML::Key << "TargetEntity" << YAML::Value
									<< static_cast<uint64_t>(listener.TargetEntity)
									<< YAML::Key << "TargetAttachmentID" << YAML::Value
									<< static_cast<uint64_t>(listener.TargetAttachmentID)
									<< YAML::Key << "ScriptHandle" << YAML::Value
									<< static_cast<uint64_t>(listener.ScriptAsset)
									<< YAML::Key << "MethodName" << YAML::Value << listener.MethodName
									<< YAML::EndMap;
							}
							output << YAML::EndSeq << YAML::EndMap;
						}
						output << YAML::EndSeq;
					}
					output << YAML::EndMap;
					}
					output << YAML::EndSeq << YAML::EndMap;
					return output.good();
			}
			catch (const std::exception& exception)
			{
				error = exception.what();
				return false;
			}
		}

		bool DecodeCSharpScripts(const ComponentDescriptor&, Entity entity,
			const YAML::Node& node, std::string& error)
		{
			try
			{
				if (!ValidateLegacyMap(node, "CSharpScripts.Properties",
					{ "Scripts" }, {}, error))
					return false;
				if (!node["Scripts"].IsSequence())
					throw std::runtime_error("CSharpScripts.Properties.Scripts must be a sequence");
				CSharpScripts decoded;
				std::vector<uint64_t> attachmentIds;
				for (const YAML::Node& scriptNode : node["Scripts"])
				{
					if (!ValidateLegacyMap(scriptNode, "CSharpScripts script",
						{ "AttachmentID", "Enabled", "ScriptHandle", "ClassName",
							"Fields" }, { "Events" }, error))
						return false;
					CSharpScriptEntry script;
					const uint64_t attachmentId = scriptNode["AttachmentID"].as<uint64_t>();
					if (attachmentId == 0 || std::find(attachmentIds.begin(),
						attachmentIds.end(), attachmentId) != attachmentIds.end())
						throw std::runtime_error("C# AttachmentID must be nonzero and unique");
					attachmentIds.push_back(attachmentId);
					script.AttachmentID = UUID(attachmentId);
					script.Enabled = scriptNode["Enabled"].as<bool>();
					script.ScriptAsset = AssetHandle(scriptNode["ScriptHandle"].as<uint64_t>());
					script.LastKnownClassName = scriptNode["ClassName"].as<std::string>();
					const YAML::Node fields = scriptNode["Fields"];
					if (!fields.IsSequence()) throw std::runtime_error("C# Fields must be a sequence");
					std::vector<std::string> fieldIds;
					for (const YAML::Node& fieldNode : fields)
					{
						if (!ValidateLegacyMap(fieldNode, "CSharpScripts field",
							{ "FieldID", "Name", "Type", "Value" },
							{ "TypeName" }, error))
							return false;
						ScriptField field;
						field.FieldID = fieldNode["FieldID"].as<std::string>();
						field.Name = fieldNode["Name"].as<std::string>();
						if (!IsFieldId(field.FieldID) || field.Name.empty()
							|| std::find(fieldIds.begin(), fieldIds.end(), field.FieldID) != fieldIds.end())
							throw std::runtime_error("C# field identity must be valid and unique per attachment");
						fieldIds.push_back(field.FieldID);
						const std::string typeName = fieldNode["Type"].as<std::string>();
						if (!TryParseScriptFieldType(typeName, field.Type))
							throw std::runtime_error("C# field Type is invalid");
						if (fieldNode["TypeName"])
							field.TypeName = fieldNode["TypeName"].as<std::string>();
						field.Value = ReadScriptFieldValue(fieldNode["Value"], field.Type);
						if (!IsScriptFieldValueCompatible(field.Type, field.Value))
							throw std::runtime_error("C# field Value does not match Type");
						script.Fields.push_back(std::move(field));
					}
						if (scriptNode["Events"])
						{
							const YAML::Node events = scriptNode["Events"];
							if (!events.IsSequence())
								throw std::runtime_error("C# Events must be a sequence");
							for (const YAML::Node& eventNode : events)
							{
								if (!ValidateLegacyMap(eventNode, "CSharpScripts event",
									{ "FieldID", "Name", "Listeners" }, {}, error))
									return false;
								ScriptEvent event;
								event.FieldID = eventNode["FieldID"].as<std::string>();
								event.Name = eventNode["Name"].as<std::string>();
								const auto ownerField = std::find_if(script.Fields.begin(),
									script.Fields.end(), [&event](const ScriptField& candidate)
									{ return candidate.FieldID == event.FieldID; });
								if (!IsFieldId(event.FieldID) || event.Name.empty()
									|| ownerField == script.Fields.end()
									|| ownerField->Type != ScriptFieldType::Event
									|| ownerField->Name != event.Name
									|| std::any_of(script.Events.begin(), script.Events.end(),
										[&event](const ScriptEvent& candidate)
										{ return candidate.FieldID == event.FieldID; }))
									throw std::runtime_error(
										"C# event must reference a unique Event-typed field of the same script");
								const YAML::Node listeners = eventNode["Listeners"];
								if (!listeners.IsSequence())
									throw std::runtime_error("C# event Listeners must be a sequence");
								for (const YAML::Node& listenerNode : listeners)
								{
									if (!ValidateLegacyMap(listenerNode, "CSharpScripts listener",
										{ "Enabled", "TargetEntity", "TargetAttachmentID",
											"ScriptHandle", "MethodName" }, {}, error))
										return false;
									ScriptEventListener listener;
									listener.Enabled = listenerNode["Enabled"].as<bool>();
									listener.TargetEntity =
										UUID(listenerNode["TargetEntity"].as<uint64_t>());
									listener.TargetAttachmentID = UUID(
										listenerNode["TargetAttachmentID"].as<uint64_t>());
									listener.ScriptAsset = AssetHandle(
										listenerNode["ScriptHandle"].as<uint64_t>());
									listener.MethodName =
										listenerNode["MethodName"].as<std::string>();
									if (listener.MethodName.empty() || listener.MethodName.size() > 512
										|| listener.MethodName.find('\0') != std::string::npos)
										throw std::runtime_error(
											"C# listener MethodName is invalid");
									event.Listeners.push_back(std::move(listener));
								}
								script.Events.push_back(std::move(event));
							}
						}
						decoded.Scripts.push_back(std::move(script));
				}
				entity.AddOrReplaceComponent<CSharpScripts>(std::move(decoded));
				return true;
			}
			catch (const std::exception& exception)
			{
				error = exception.what();
				return false;
			}
		}

		ComponentDescriptor MakeCSharpScriptsDescriptor()
		{
			auto descriptor = BaseDescriptor<CSharpScripts>(ComponentIds::CSharpScripts,
				"TomCat.CSharpScripts", "C# Scripts");
			descriptor.AddableInInspector = false;
			descriptor.EncodeLegacyFields = LegacyFlatMap("CSharpScripts");
			descriptor.DecodeLegacyFields = LegacyStructuredDecode("CSharpScripts",
				{ "Scripts" });
			descriptor.Encode = &EncodeCSharpScripts;
			descriptor.Decode = &DecodeCSharpScripts;
			descriptor.RemapEntityReferences = [](Entity entity,
				const EntityReferenceMapper& remap, std::string& error)
			{
				for (CSharpScriptEntry& script :
					entity.GetComponent<CSharpScripts>().Scripts)
				{
					for (ScriptField& field : script.Fields)
					{
						if (field.Type != ScriptFieldType::Entity)
							continue;
						if (!std::holds_alternative<uint64_t>(field.Value))
						{
							error = "C# Entity field '" + field.Name
								+ "' has an incompatible value";
							return false;
						}
						uint64_t value = std::get<uint64_t>(field.Value);
						const std::string context = "C# Entity field '" + field.Name + "'";
						if (!remap(value, context, error))
							return false;
						field.Value = value;
					}
					for (ScriptEvent& event : script.Events)
					{
						for (ScriptEventListener& listener : event.Listeners)
						{
							uint64_t target = static_cast<uint64_t>(listener.TargetEntity);
							if (target == 0)
								continue;
							const std::string eventContext =
								"C# event listener target of field '"
								+ event.Name + "'";
							if (!remap(target, eventContext, error))
								return false;
							listener.TargetEntity = UUID(target);
						}
					}
				}
				return true;
		};
			return descriptor;
		}

		ComponentDescriptor MakeAudioSourceDescriptor()
		{
			auto descriptor = BaseDescriptor<AudioSource>(ComponentIds::AudioSource,
				"TomCat.AudioSource", "Audio Source");
			descriptor.ScriptAccessible = true;
			descriptor.SchemaVersion=3;

            descriptor.EncodeLegacyFields = LegacyFlatMap("AudioSource");
			descriptor.DecodeLegacyFields = LegacyFlatDecode("AudioSource", false, {},
				{ "Streaming", "SpatialBlend", "MinDistance", "MaxDistance", "Bus", "SpatialMode" });
			descriptor.Remove = [](Entity entity, std::string& error)
			{
				if (!entity || !entity.HasComponent<AudioSource>())
				{ error = "Audio Source is not present on the entity"; return false; }
				AudioSceneRuntime::DeferDestroySource(entity);
				entity.RemoveComponent<AudioSource>();
				return true;
			};
			auto clip = AssetProperty(ComponentIds::AudioSourceProperties::Clip, "Clip",
				AssetType::Audio, [](Entity entity) -> AssetHandle&
				{ return entity.GetComponent<AudioSource>().Clip; });
			auto enabled = BoolProperty<AudioSource>(
				ComponentIds::AudioSourceProperties::Enabled, "Enabled",
				&AudioSource::Enabled);
			auto loop = BoolProperty<AudioSource>(
				ComponentIds::AudioSourceProperties::Loop, "Loop", &AudioSource::Loop);
			auto streaming = BoolProperty<AudioSource>(
				ComponentIds::AudioSourceProperties::Streaming, "Streaming",
				&AudioSource::Streaming);
			auto minDistance = Property(
				ComponentIds::AudioSourceProperties::MinDistance, "MinDistance",
				PropertyKind::Float,
				[](Entity entity) -> PropertyValue
				{ return entity.ReadComponent<AudioSource>().MinDistance; },
				[](Entity entity, const PropertyValue& value, std::string& error)
				{
					const float distance = std::get<float>(value);
					auto& source = entity.GetComponent<AudioSource>();
					if (!IsFinite(distance) || distance < 0.0f
						|| distance >= source.MaxDistance)
					{
						error = "MinDistance must be finite, non-negative, and less than MaxDistance";
						return false;
					}
					source.MinDistance = distance;
					return true;
				});
			auto maxDistance = Property(
				ComponentIds::AudioSourceProperties::MaxDistance, "MaxDistance",
				PropertyKind::Float,
				[](Entity entity) -> PropertyValue
				{ return entity.ReadComponent<AudioSource>().MaxDistance; },
				[](Entity entity, const PropertyValue& value, std::string& error)
				{
					const float distance = std::get<float>(value);
					auto& source = entity.GetComponent<AudioSource>();
					if (!IsFinite(distance) || distance <= source.MinDistance)
					{
						error = "MaxDistance must be finite and greater than MinDistance";
						return false;
					}
					source.MaxDistance = distance;
					return true;
				});
			auto mixerGroup = Property(
				ComponentIds::AudioSourceProperties::MixerGroup, "MixerGroup",
				PropertyKind::UInt32,
				[](Entity entity) -> PropertyValue
				{ return static_cast<uint32_t>(entity.GetComponent<AudioSource>().MixerGroup); },
				[](Entity entity, const PropertyValue& value, std::string& error)
				{
					const uint32_t group = std::get<uint32_t>(value);
					if (group > 2)
					{
						error = "MixerGroup is invalid";
						return false;
					}
					entity.GetComponent<AudioSource>().MixerGroup =
						static_cast<uint8_t>(group);
					return true;
				});
			descriptor.Properties = {
				std::move(enabled), std::move(clip),
				BoolProperty<AudioSource>(ComponentIds::AudioSourceProperties::PlayOnStart,
					"PlayOnStart", &AudioSource::PlayOnStart),
				std::move(loop), std::move(streaming),
				FloatProperty<AudioSource>(
					ComponentIds::AudioSourceProperties::Volume,
					"Volume", &AudioSource::Volume, 0.0f, 4.0f),
				FloatProperty<AudioSource>(
					ComponentIds::AudioSourceProperties::Pitch,
					"Pitch", &AudioSource::Pitch, MinimumAudioPitch, MaximumAudioPitch),
				FloatProperty<AudioSource>(ComponentIds::AudioSourceProperties::SpatialBlend,
					"SpatialBlend", &AudioSource::SpatialBlend, 0.0f, 1.0f),
				std::move(minDistance), std::move(maxDistance),
				std::move(mixerGroup),
                UIntProperty<AudioSource>(ComponentIds::AudioSourceProperties::Bus,"Bus",&AudioSource::Bus),
                Property(ComponentIds::AudioSourceProperties::SpatialMode,"SpatialMode",PropertyKind::UInt32,
                    [](Entity e)->PropertyValue { return e.ReadComponent<AudioSource>().SpatialMode; },
                    [](Entity e,const PropertyValue& value,std::string& error) {
                        const auto mode=std::get<uint32_t>(value);
                        if(mode>2) {error="Unknown audio spatial mode"; return false;}
                        e.GetComponent<AudioSource>().SpatialMode=mode; return true;
                    })
			};
			const AudioSource audioDefaults;
            SetPropertyDefault(descriptor,ComponentIds::AudioSourceProperties::SpatialMode,audioDefaults.SpatialMode);
			SetPropertyDefault(descriptor, ComponentIds::AudioSourceProperties::MinDistance,
				audioDefaults.MinDistance);
			SetPropertyDefault(descriptor, ComponentIds::AudioSourceProperties::MaxDistance,
				audioDefaults.MaxDistance);
			SetPropertyDefault(descriptor, ComponentIds::AudioSourceProperties::MixerGroup,
				static_cast<uint32_t>(audioDefaults.MixerGroup));
			return descriptor;
		}

		ComponentDescriptor MakeAudioListenerDescriptor()
		{
			auto descriptor = BaseDescriptor<AudioListener>(ComponentIds::AudioListener,
				"TomCat.AudioListener", "Audio Listener");
			descriptor.ScriptAccessible = true;
			descriptor.EncodeLegacyFields = LegacyFlatMap("AudioListener");
			descriptor.DecodeLegacyFields = LegacyFlatDecode("AudioListener");
			descriptor.Properties = {
				BoolProperty<AudioListener>(ComponentIds::AudioListenerProperties::Enabled,
					"Enabled", &AudioListener::Enabled),
				BoolProperty<AudioListener>(ComponentIds::AudioListenerProperties::Primary,
					"Primary", &AudioListener::Primary)
			};
			return descriptor;
		}

		ComponentDescriptor MakeRigidbodyDescriptor()
		{
			auto descriptor = BaseDescriptor<Rigidbody2D>(ComponentIds::Rigidbody2D,
				"TomCat.Rigidbody2D", "Rigidbody 2D");
			descriptor.SchemaVersion = 2;
			descriptor.ScriptAccessible = true;
			descriptor.EncodeLegacyFields = LegacyRigidbody2D();
			descriptor.DecodeLegacyFields = LegacyRigidbody2DDecode();
			descriptor.Properties = {
				BoolProperty<Rigidbody2D>(ComponentIds::Rigidbody2DProperties::Enabled,
					"Enabled", &Rigidbody2D::Enabled),
				Property(ComponentIds::Rigidbody2DProperties::BodyType, "BodyType",
					PropertyKind::Int32,
					[](Entity entity) -> PropertyValue { return static_cast<int32_t>(entity.GetComponent<Rigidbody2D>().Type); },
					[](Entity entity, const PropertyValue& value, std::string& error)
					{
						const int32_t type = std::get<int32_t>(value);
						if (type < 0 || type > 2) { error = "BodyType is invalid"; return false; }
						entity.GetComponent<Rigidbody2D>().Type = static_cast<Rigidbody2D::BodyType>(type);
						return true;
					}),
				BoolProperty<Rigidbody2D>(ComponentIds::Rigidbody2DProperties::FixedRotation,
					"FixedRotation", &Rigidbody2D::FixedRotation),
				FloatProperty<Rigidbody2D>(ComponentIds::Rigidbody2DProperties::GravityScale,
					"GravityScale", &Rigidbody2D::GravityScale)
			};
			SetPropertyDefault(descriptor, ComponentIds::Rigidbody2DProperties::GravityScale, 1.0f);
			SetPropertyDefault(descriptor, ComponentIds::Rigidbody2DProperties::BodyType,
				static_cast<int32_t>(Rigidbody2D{}.Type));
			return descriptor;
		}

		PropertyDescriptor CollisionBitsProperty(uint64_t id, const char* name,
			std::function<uint16_t&(Entity)> access, bool allowZero)
		{
			PropertyDescriptor property = Property(id, name, PropertyKind::UInt32,
				[access](Entity entity) -> PropertyValue { return static_cast<uint32_t>(access(entity)); },
				[access, allowZero, name](Entity entity, const PropertyValue& value, std::string& error)
				{
					const uint32_t bits = std::get<uint32_t>(value);
					if (bits > 0xffff || (!allowZero && bits == 0))
					{ error = std::string(name) + " is invalid"; return false; }
					access(entity) = static_cast<uint16_t>(bits);
					return true;
				});
			property.DefaultValue = allowZero ? uint32_t(0xffff) : uint32_t(1);
			return property;
		}

		// Member form: reads do not mark the entity dirty (see AssetProperty).
		template<typename Component>
		PropertyDescriptor CollisionBitsProperty(uint64_t id, const char* name,
			uint16_t Component::* member, bool allowZero)
		{
			PropertyDescriptor property = CollisionBitsProperty(id, name,
				[member](Entity entity) -> uint16_t&
				{ return entity.GetComponent<Component>().*member; }, allowZero);
			property.Get = [member](Entity entity) -> PropertyValue
			{ return static_cast<uint32_t>(entity.ReadComponent<Component>().*member); };
			return property;
		}

		ComponentDescriptor MakeBoxColliderDescriptor()
		{
			auto descriptor = BaseDescriptor<BoxCollider2D>(ComponentIds::BoxCollider2D,
				"TomCat.BoxCollider2D", "Box Collider 2D");
			descriptor.ScriptAccessible = true;
			descriptor.EncodeLegacyFields = LegacyFlatMap("BoxCollider2D");
			descriptor.DecodeLegacyFields = LegacyFlatDecode("BoxCollider2D");
			descriptor.Properties = {
				BoolProperty<BoxCollider2D>(ComponentIds::BoxCollider2DProperties::Enabled, "Enabled", &BoxCollider2D::Enabled),
				BoolProperty<BoxCollider2D>(ComponentIds::BoxCollider2DProperties::IsTrigger, "IsTrigger", &BoxCollider2D::IsTrigger),
				CollisionBitsProperty(ComponentIds::BoxCollider2DProperties::CollisionLayer, "CollisionLayer", [](Entity e) -> uint16_t& { return e.GetComponent<BoxCollider2D>().CollisionLayer; }, false),
				CollisionBitsProperty(ComponentIds::BoxCollider2DProperties::CollisionMask, "CollisionMask", [](Entity e) -> uint16_t& { return e.GetComponent<BoxCollider2D>().CollisionMask; }, true),
				Vector2Property<BoxCollider2D>(ComponentIds::BoxCollider2DProperties::Offset, "Offset", &BoxCollider2D::Offset),
				Vector2Property<BoxCollider2D>(ComponentIds::BoxCollider2DProperties::Size, "Size", &BoxCollider2D::Size, true),
				FloatProperty<BoxCollider2D>(ComponentIds::BoxCollider2DProperties::Density, "Density", &BoxCollider2D::Density, 0.0f),
				FloatProperty<BoxCollider2D>(ComponentIds::BoxCollider2DProperties::Friction, "Friction", &BoxCollider2D::Friction, 0.0f),
				FloatProperty<BoxCollider2D>(ComponentIds::BoxCollider2DProperties::Restitution, "Restitution", &BoxCollider2D::Restitution, 0.0f, 1.0f),
				FloatProperty<BoxCollider2D>(ComponentIds::BoxCollider2DProperties::RestitutionThreshold, "RestitutionThreshold", &BoxCollider2D::RestitutionThreshold, 0.0f)
			};
			return descriptor;
		}

		ComponentDescriptor MakeCircleColliderDescriptor()
		{
			auto descriptor = BaseDescriptor<CircleCollider2D>(ComponentIds::CircleCollider2D,
				"TomCat.CircleCollider2D", "Circle Collider 2D");
			descriptor.ScriptAccessible = true;
			descriptor.EncodeLegacyFields = LegacyFlatMap("CircleCollider2D");
			descriptor.DecodeLegacyFields = LegacyFlatDecode("CircleCollider2D");
			descriptor.Properties = {
				BoolProperty<CircleCollider2D>(ComponentIds::CircleCollider2DProperties::Enabled, "Enabled", &CircleCollider2D::Enabled),
				BoolProperty<CircleCollider2D>(ComponentIds::CircleCollider2DProperties::IsTrigger, "IsTrigger", &CircleCollider2D::IsTrigger),
				CollisionBitsProperty(ComponentIds::CircleCollider2DProperties::CollisionLayer, "CollisionLayer", [](Entity e) -> uint16_t& { return e.GetComponent<CircleCollider2D>().CollisionLayer; }, false),
				CollisionBitsProperty(ComponentIds::CircleCollider2DProperties::CollisionMask, "CollisionMask", [](Entity e) -> uint16_t& { return e.GetComponent<CircleCollider2D>().CollisionMask; }, true),
				Vector2Property<CircleCollider2D>(ComponentIds::CircleCollider2DProperties::Offset, "Offset", &CircleCollider2D::Offset),
				FloatProperty<CircleCollider2D>(ComponentIds::CircleCollider2DProperties::Radius, "Radius", &CircleCollider2D::Radius, 0.0f, std::numeric_limits<float>::max(), false),
				FloatProperty<CircleCollider2D>(ComponentIds::CircleCollider2DProperties::Density, "Density", &CircleCollider2D::Density, 0.0f),
				FloatProperty<CircleCollider2D>(ComponentIds::CircleCollider2DProperties::Friction, "Friction", &CircleCollider2D::Friction, 0.0f),
				FloatProperty<CircleCollider2D>(ComponentIds::CircleCollider2DProperties::Restitution, "Restitution", &CircleCollider2D::Restitution, 0.0f, 1.0f)
			};
			return descriptor;
		}

		ComponentDescriptor MakeDistanceJointDescriptor()
		{
			auto descriptor = BaseDescriptor<DistanceJoint2D>(ComponentIds::DistanceJoint2D,
				"TomCat.DistanceJoint2D", "Distance Joint 2D");
			descriptor.ScriptAccessible = true;
			descriptor.EncodeLegacyFields = LegacyFlatMap("DistanceJoint2D");
			descriptor.DecodeLegacyFields = LegacyFlatDecode("DistanceJoint2D");
			descriptor.Add = [](Entity entity, std::string& error)
			{
				if (!entity) { error = "Cannot add Distance Joint 2D to an invalid entity"; return false; }
				if (!entity.HasComponent<Rigidbody2D>()) entity.AddComponent<Rigidbody2D>();
				if (!entity.HasComponent<DistanceJoint2D>()) entity.AddComponent<DistanceJoint2D>();
				return true;
			};
			descriptor.Properties = {
				BoolProperty<DistanceJoint2D>(ComponentIds::DistanceJoint2DProperties::Enabled, "Enabled", &DistanceJoint2D::Enabled),
				Property(ComponentIds::DistanceJoint2DProperties::ConnectedEntity, "ConnectedEntity", PropertyKind::UInt64,
					[](Entity entity) -> PropertyValue { return static_cast<uint64_t>(entity.GetComponent<DistanceJoint2D>().ConnectedEntity); },
					[](Entity entity, const PropertyValue& value, std::string& error)
					{
						const uint64_t connected = std::get<uint64_t>(value);
						if (connected == static_cast<uint64_t>(entity.GetUUID())) { error = "ConnectedEntity cannot reference itself"; return false; }
						entity.GetComponent<DistanceJoint2D>().ConnectedEntity = UUID(connected);
						return true;
					}, true),
				Vector2Property<DistanceJoint2D>(ComponentIds::DistanceJoint2DProperties::Anchor, "Anchor", &DistanceJoint2D::Anchor),
				Vector2Property<DistanceJoint2D>(ComponentIds::DistanceJoint2DProperties::ConnectedAnchor, "ConnectedAnchor", &DistanceJoint2D::ConnectedAnchor),
				FloatProperty<DistanceJoint2D>(ComponentIds::DistanceJoint2DProperties::Distance, "Distance", &DistanceJoint2D::Distance, 0.0f, std::numeric_limits<float>::max(), false),
				FloatProperty<DistanceJoint2D>(ComponentIds::DistanceJoint2DProperties::Frequency, "Frequency", &DistanceJoint2D::Frequency, 0.0f),
				FloatProperty<DistanceJoint2D>(ComponentIds::DistanceJoint2DProperties::Damping, "Damping", &DistanceJoint2D::Damping, 0.0f, 1.0f),
				BoolProperty<DistanceJoint2D>(ComponentIds::DistanceJoint2DProperties::CollideConnected, "CollideConnected", &DistanceJoint2D::CollideConnected)
			};
			SetPropertyDefault(descriptor,
				ComponentIds::DistanceJoint2DProperties::ConnectedEntity, uint64_t(0));
			return descriptor;
		}

		ComponentDescriptor MakeRevoluteJointDescriptor()
		{
			auto descriptor = BaseDescriptor<RevoluteJoint2D>(ComponentIds::RevoluteJoint2D,
				"TomCat.RevoluteJoint2D", "Revolute Joint 2D");
			descriptor.ScriptAccessible = true;
			descriptor.EncodeLegacyFields = LegacyFlatMap("RevoluteJoint2D");
			descriptor.DecodeLegacyFields = LegacyFlatDecode("RevoluteJoint2D");
			descriptor.Add = [](Entity entity, std::string& error)
			{
				if (!entity) { error = "Cannot add Revolute Joint 2D to an invalid entity"; return false; }
				if (!entity.HasComponent<Rigidbody2D>()) entity.AddComponent<Rigidbody2D>();
				if (!entity.HasComponent<RevoluteJoint2D>()) entity.AddComponent<RevoluteJoint2D>();
				return true;
			};
			descriptor.Properties = {
				BoolProperty<RevoluteJoint2D>(ComponentIds::RevoluteJoint2DProperties::Enabled, "Enabled", &RevoluteJoint2D::Enabled),
				Property(ComponentIds::RevoluteJoint2DProperties::ConnectedEntity, "ConnectedEntity", PropertyKind::UInt64,
					[](Entity entity) -> PropertyValue { return static_cast<uint64_t>(entity.GetComponent<RevoluteJoint2D>().ConnectedEntity); },
					[](Entity entity, const PropertyValue& value, std::string& error)
					{
						const uint64_t connected = std::get<uint64_t>(value);
						if (connected == static_cast<uint64_t>(entity.GetUUID())) { error = "ConnectedEntity cannot reference itself"; return false; }
						entity.GetComponent<RevoluteJoint2D>().ConnectedEntity = UUID(connected);
						return true;
					}, true),
				Vector2Property<RevoluteJoint2D>(ComponentIds::RevoluteJoint2DProperties::Anchor, "Anchor", &RevoluteJoint2D::Anchor),
				Vector2Property<RevoluteJoint2D>(ComponentIds::RevoluteJoint2DProperties::ConnectedAnchor, "ConnectedAnchor", &RevoluteJoint2D::ConnectedAnchor),
				BoolProperty<RevoluteJoint2D>(ComponentIds::RevoluteJoint2DProperties::EnableLimit, "EnableLimit", &RevoluteJoint2D::EnableLimit),
				// Relative angle limits in radians, validated as a pair on save.
				FloatProperty<RevoluteJoint2D>(ComponentIds::RevoluteJoint2DProperties::LowerAngle, "LowerAngle", &RevoluteJoint2D::LowerAngle),
				FloatProperty<RevoluteJoint2D>(ComponentIds::RevoluteJoint2DProperties::UpperAngle, "UpperAngle", &RevoluteJoint2D::UpperAngle),
				BoolProperty<RevoluteJoint2D>(ComponentIds::RevoluteJoint2DProperties::EnableMotor, "EnableMotor", &RevoluteJoint2D::EnableMotor),
				FloatProperty<RevoluteJoint2D>(ComponentIds::RevoluteJoint2DProperties::MotorSpeed, "MotorSpeed", &RevoluteJoint2D::MotorSpeed),
				FloatProperty<RevoluteJoint2D>(ComponentIds::RevoluteJoint2DProperties::MaxMotorTorque, "MaxMotorTorque", &RevoluteJoint2D::MaxMotorTorque, 0.0f),
				BoolProperty<RevoluteJoint2D>(ComponentIds::RevoluteJoint2DProperties::CollideConnected, "CollideConnected", &RevoluteJoint2D::CollideConnected)
			};
			SetPropertyDefault(descriptor,
				ComponentIds::RevoluteJoint2DProperties::ConnectedEntity, uint64_t(0));
			return descriptor;
		}

		ComponentDescriptor MakeWeldJointDescriptor()
		{
			auto descriptor = BaseDescriptor<WeldJoint2D>(ComponentIds::WeldJoint2D,
				"TomCat.WeldJoint2D", "Weld Joint 2D");
			descriptor.ScriptAccessible = true;
			descriptor.EncodeLegacyFields = LegacyFlatMap("WeldJoint2D");
			descriptor.DecodeLegacyFields = LegacyFlatDecode("WeldJoint2D");
			descriptor.Add = [](Entity entity, std::string& error)
			{
				if (!entity) { error = "Cannot add Weld Joint 2D to an invalid entity"; return false; }
				if (!entity.HasComponent<Rigidbody2D>()) entity.AddComponent<Rigidbody2D>();
				if (!entity.HasComponent<WeldJoint2D>()) entity.AddComponent<WeldJoint2D>();
				return true;
			};
			descriptor.Properties = {
				BoolProperty<WeldJoint2D>(ComponentIds::WeldJoint2DProperties::Enabled, "Enabled", &WeldJoint2D::Enabled),
				Property(ComponentIds::WeldJoint2DProperties::ConnectedEntity, "ConnectedEntity", PropertyKind::UInt64,
					[](Entity entity) -> PropertyValue { return static_cast<uint64_t>(entity.GetComponent<WeldJoint2D>().ConnectedEntity); },
					[](Entity entity, const PropertyValue& value, std::string& error)
					{
						const uint64_t connected = std::get<uint64_t>(value);
						if (connected == static_cast<uint64_t>(entity.GetUUID())) { error = "ConnectedEntity cannot reference itself"; return false; }
						entity.GetComponent<WeldJoint2D>().ConnectedEntity = UUID(connected);
						return true;
					}, true),
				Vector2Property<WeldJoint2D>(ComponentIds::WeldJoint2DProperties::Anchor, "Anchor", &WeldJoint2D::Anchor),
				Vector2Property<WeldJoint2D>(ComponentIds::WeldJoint2DProperties::ConnectedAnchor, "ConnectedAnchor", &WeldJoint2D::ConnectedAnchor),
				FloatProperty<WeldJoint2D>(ComponentIds::WeldJoint2DProperties::Frequency, "Frequency", &WeldJoint2D::Frequency, 0.0f),
				FloatProperty<WeldJoint2D>(ComponentIds::WeldJoint2DProperties::Damping, "Damping", &WeldJoint2D::Damping, 0.0f, 1.0f),
				BoolProperty<WeldJoint2D>(ComponentIds::WeldJoint2DProperties::CollideConnected, "CollideConnected", &WeldJoint2D::CollideConnected)
			};
			SetPropertyDefault(descriptor,
				ComponentIds::WeldJoint2DProperties::ConnectedEntity, uint64_t(0));
			return descriptor;
		}

		bool EncodeTilemap2D(const ComponentDescriptor&, Entity entity,
			YAML::Emitter& output, std::string& error)
		{
			try
			{
				Tilemap2D tilemap = entity.GetComponent<Tilemap2D>();
				Tilemap2DRuntime::Normalize(tilemap);
				output << YAML::BeginMap
					<< YAML::Key << "Enabled" << YAML::Value << tilemap.Enabled
					<< YAML::Key << "CellSize" << YAML::Value;
				EmitVector(output, tilemap.CellSize);
				output << YAML::Key << "CellGap" << YAML::Value;
				EmitVector(output, tilemap.CellGap);
				output << YAML::Key << "SortingLayer" << YAML::Value << tilemap.SortingLayer
					<< YAML::Key << "OrderInLayer" << YAML::Value << tilemap.OrderInLayer
					<< YAML::Key << "Cells" << YAML::Value << YAML::BeginSeq;
				for (const TilemapCell& cell : tilemap.Cells)
				{
					output << YAML::BeginMap
						<< YAML::Key << "Coordinate" << YAML::Value << YAML::Flow
						<< YAML::BeginSeq << cell.Coordinate.x << cell.Coordinate.y
						<< YAML::EndSeq
						<< YAML::Key << "SpriteHandle" << YAML::Value
						<< static_cast<uint64_t>(cell.SpriteHandle)
						<< YAML::Key << "Tint" << YAML::Value;
					EmitVector(output, cell.Tint);
					output << YAML::Key << "FlipX" << YAML::Value << cell.FlipX
						<< YAML::Key << "FlipY" << YAML::Value << cell.FlipY
						<< YAML::Key << "RotationQuarterTurns" << YAML::Value
						<< cell.RotationQuarterTurns
						<< YAML::Key << "Collision" << YAML::Value
						<< static_cast<int32_t>(cell.Collision) << YAML::EndMap;
				}
				output << YAML::EndSeq << YAML::EndMap;
				return output.good();
			}
			catch (const std::exception& exception)
			{
				error = exception.what();
				return false;
			}
		}

		bool DecodeTilemap2D(const ComponentDescriptor&, Entity entity,
			const YAML::Node& node, std::string& error)
		{
			try
			{
				if (!ValidateLegacyMap(node, "Tilemap2D.Properties",
					{ "Enabled", "CellSize", "CellGap", "SortingLayer",
						"OrderInLayer", "Cells" }, {}, error))
					return false;
				Tilemap2D tilemap;
				tilemap.Enabled = node["Enabled"].as<bool>();
				tilemap.CellSize = ReadVector2(node["CellSize"]);
				tilemap.CellGap = ReadVector2(node["CellGap"]);
				tilemap.SortingLayer = node["SortingLayer"].as<int32_t>();
				tilemap.OrderInLayer = node["OrderInLayer"].as<int32_t>();
				if (!IsFinite(tilemap.CellSize) || tilemap.CellSize.x <= 0.0f
					|| tilemap.CellSize.y <= 0.0f || !IsFinite(tilemap.CellGap)
					|| tilemap.CellSize.x + tilemap.CellGap.x <= 0.0f
					|| tilemap.CellSize.y + tilemap.CellGap.y <= 0.0f)
					throw std::runtime_error("Tilemap2D cell size/gap is invalid");
				const YAML::Node cells = node["Cells"];
				if (!cells.IsSequence() || cells.size() > 1000000)
					throw std::runtime_error("Tilemap2D.Cells must be a bounded sequence");
				for (const YAML::Node& cellNode : cells)
				{
					if (!ValidateLegacyMap(cellNode, "Tilemap2D cell",
						{ "Coordinate", "SpriteHandle", "Tint", "FlipX", "FlipY",
							"RotationQuarterTurns" }, { "Collision" }, error))
						return false;
					const YAML::Node coordinate = cellNode["Coordinate"];
					if (!coordinate.IsSequence() || coordinate.size() != 2)
						throw std::runtime_error("Tilemap2D cell coordinate is invalid");
					TilemapCell cell;
					cell.Coordinate = { coordinate[0].as<int32_t>(),
						coordinate[1].as<int32_t>() };
					cell.SpriteHandle = AssetHandle(cellNode["SpriteHandle"].as<uint64_t>());
					cell.Tint = ReadVector4(cellNode["Tint"]);
					cell.FlipX = cellNode["FlipX"].as<bool>();
					cell.FlipY = cellNode["FlipY"].as<bool>();
					cell.RotationQuarterTurns = cellNode["RotationQuarterTurns"].as<int32_t>();
					// Collision is optional so scenes saved before the field
					// existed keep loading with every cell colliding as None.
					if (cellNode["Collision"])
					{
						const int32_t collision = cellNode["Collision"].as<int32_t>();
						if (collision < 0 || collision > 2)
							throw std::runtime_error("Tilemap2D cell collision is invalid");
						cell.Collision = static_cast<TilemapCollisionMode2D>(collision);
					}
					if (!IsUnitColor(cell.Tint))
						throw std::runtime_error("Tilemap2D cell tint is invalid");
					tilemap.Cells.push_back(std::move(cell));
				}
				Tilemap2DRuntime::Normalize(tilemap);
				entity.AddOrReplaceComponent<Tilemap2D>(std::move(tilemap));
				return true;
			}
			catch (const std::exception& exception)
			{
				error = exception.what();
				return false;
			}
		}

		ComponentDescriptor MakeTilemap2DDescriptor()
		{
			auto descriptor = BaseDescriptor<Tilemap2D>(ComponentIds::Tilemap2D,
				"TomCat.Tilemap2D", "Tilemap 2D");
			descriptor.Encode = &EncodeTilemap2D;
			descriptor.Decode = &DecodeTilemap2D;
			descriptor.UseGenericInspector = true;
			descriptor.Properties = {
				BoolProperty<Tilemap2D>(ComponentIds::Tilemap2DProperties::Enabled,
					"Enabled", &Tilemap2D::Enabled),
				Vector2Property<Tilemap2D>(ComponentIds::Tilemap2DProperties::CellSize,
					"CellSize", &Tilemap2D::CellSize, true),
				Vector2Property<Tilemap2D>(ComponentIds::Tilemap2DProperties::CellGap,
					"CellGap", &Tilemap2D::CellGap),
				IntProperty<Tilemap2D>(ComponentIds::Tilemap2DProperties::SortingLayer,
					"SortingLayer", &Tilemap2D::SortingLayer),
				IntProperty<Tilemap2D>(ComponentIds::Tilemap2DProperties::OrderInLayer,
					"OrderInLayer", &Tilemap2D::OrderInLayer)
			};
			return descriptor;
		}

		ComponentDescriptor MakeGrid2DDescriptor()
		{
			auto descriptor = BaseDescriptor<Grid2D>(ComponentIds::Grid2D,
				"TomCat.Grid2D", "Grid 2D");
			descriptor.UseGenericInspector = true;
			descriptor.Properties = {
				Vector2Property<Grid2D>(ComponentIds::Grid2DProperties::CellSize,
					"CellSize", &Grid2D::CellSize, true),
				Vector2Property<Grid2D>(ComponentIds::Grid2DProperties::CellGap,
					"CellGap", &Grid2D::CellGap),
				Property(ComponentIds::Grid2DProperties::Layout, "Layout",
					PropertyKind::Int32,
					[](Entity entity) -> PropertyValue
					{ return static_cast<int32_t>(entity.GetComponent<Grid2D>().Layout); },
					[](Entity entity, const PropertyValue& value, std::string& error)
					{
						const int32_t layout = std::get<int32_t>(value);
						if (layout < 0 || layout > static_cast<int32_t>(GridCellLayout2D::HexagonFlatTop))
						{
							error = "Grid2D.Layout is invalid";
							return false;
						}
						entity.GetComponent<Grid2D>().Layout =
							static_cast<GridCellLayout2D>(layout);
						return true;
					}, false, int32_t(0)),
				Property(ComponentIds::Grid2DProperties::Swizzle, "Swizzle",
					PropertyKind::Int32,
					[](Entity entity) -> PropertyValue
					{ return static_cast<int32_t>(entity.GetComponent<Grid2D>().Swizzle); },
					[](Entity entity, const PropertyValue& value, std::string& error)
					{
						const int32_t swizzle = std::get<int32_t>(value);
						if (swizzle < 0 || swizzle > 5)
						{
							error = "Grid2D.Swizzle is invalid";
							return false;
						}
						entity.GetComponent<Grid2D>().Swizzle =
							static_cast<GridCellSwizzle2D>(swizzle);
						return true;
					}, false, int32_t(0))
			};
			return descriptor;
		}

		ComponentDescriptor MakeTilemapRenderer2DDescriptor()
		{
			auto descriptor = BaseDescriptor<TilemapRenderer2D>(
				ComponentIds::TilemapRenderer2D, "TomCat.TilemapRenderer2D",
				"Tilemap Renderer 2D");
			descriptor.UseGenericInspector = true;
			auto enumProperty = [](uint64_t id, const char* name, int32_t maximum,
				auto get, auto set)
			{
				return Property(id, name, PropertyKind::Int32,
					[get](Entity entity) -> PropertyValue
					{ return static_cast<int32_t>(get(entity)); },
					[name, maximum, set](Entity entity, const PropertyValue& value,
						std::string& error)
					{
						const int32_t item = std::get<int32_t>(value);
						if (item < 0 || item > maximum)
						{
							error = std::string("TilemapRenderer2D.") + name
								+ " is invalid";
							return false;
						}
						set(entity, item);
						return true;
					}, false, int32_t(0));
			};
			auto material = AssetProperty(ComponentIds::TilemapRenderer2DProperties::Material,
				"Material", AssetType::Material, [](Entity entity) -> AssetHandle&
				{ return entity.GetComponent<TilemapRenderer2D>().MaterialHandle; });
			descriptor.Properties = {
				BoolProperty<TilemapRenderer2D>(
					ComponentIds::TilemapRenderer2DProperties::Enabled,
					"Enabled", &TilemapRenderer2D::Enabled),
				enumProperty(ComponentIds::TilemapRenderer2DProperties::SortOrder,
					"SortOrder", 3,
					[](Entity entity) { return entity.GetComponent<TilemapRenderer2D>().SortOrder; },
					[](Entity entity, int32_t value) { entity.GetComponent<TilemapRenderer2D>().SortOrder = static_cast<TilemapSortOrder2D>(value); }),
				enumProperty(ComponentIds::TilemapRenderer2DProperties::Mode,
					"Mode", 1,
					[](Entity entity) { return entity.GetComponent<TilemapRenderer2D>().Mode; },
					[](Entity entity, int32_t value) { entity.GetComponent<TilemapRenderer2D>().Mode = static_cast<TilemapRendererMode2D>(value); }),
				enumProperty(ComponentIds::TilemapRenderer2DProperties::DetectChunkCulling,
					"DetectChunkCulling", 1,
					[](Entity entity) { return entity.GetComponent<TilemapRenderer2D>().DetectChunkCulling; },
					[](Entity entity, int32_t value) { entity.GetComponent<TilemapRenderer2D>().DetectChunkCulling = static_cast<TilemapChunkCulling2D>(value); }),
				IntProperty<TilemapRenderer2D>(
					ComponentIds::TilemapRenderer2DProperties::SortingLayer,
					"SortingLayer", &TilemapRenderer2D::SortingLayer),
				IntProperty<TilemapRenderer2D>(
					ComponentIds::TilemapRenderer2DProperties::OrderInLayer,
					"OrderInLayer", &TilemapRenderer2D::OrderInLayer),
				std::move(material)
			};
			return descriptor;
		}

		ComponentDescriptor MakeTilemapCollider2DDescriptor()
		{
			auto descriptor = BaseDescriptor<TilemapCollider2D>(
				ComponentIds::TilemapCollider2D, "TomCat.TilemapCollider2D",
				"Tilemap Collider 2D");
			descriptor.UseGenericInspector = true;
			// Script-accessible so the generated managed proxy can retune the
			// merged fixture parameters at runtime.
			descriptor.ScriptAccessible = true;
			descriptor.Add = [](Entity entity, std::string& error)
			{
				if (!entity)
				{
					error = "Cannot add Tilemap Collider 2D to an invalid entity";
					return false;
				}
				if (!entity.HasComponent<Tilemap2D>())
				{
					error = "Tilemap Collider 2D requires a Tilemap 2D entity";
					return false;
				}
				if (!entity.HasComponent<TilemapCollider2D>())
					entity.AddComponent<TilemapCollider2D>();
				return true;
			};
			descriptor.Properties = {
				BoolProperty<TilemapCollider2D>(
					ComponentIds::TilemapCollider2DProperties::Enabled,
					"Enabled", &TilemapCollider2D::Enabled),
				CollisionBitsProperty(
					ComponentIds::TilemapCollider2DProperties::CollisionLayer,
					"CollisionLayer", [](Entity entity) -> uint16_t&
					{ return entity.GetComponent<TilemapCollider2D>().CollisionLayer; },
					false),
				CollisionBitsProperty(
					ComponentIds::TilemapCollider2DProperties::CollisionMask,
					"CollisionMask", [](Entity entity) -> uint16_t&
					{ return entity.GetComponent<TilemapCollider2D>().CollisionMask; },
					true),
				FloatProperty<TilemapCollider2D>(
					ComponentIds::TilemapCollider2DProperties::Friction,
					"Friction", &TilemapCollider2D::Friction, 0.0f),
				FloatProperty<TilemapCollider2D>(
					ComponentIds::TilemapCollider2DProperties::Restitution,
					"Restitution", &TilemapCollider2D::Restitution, 0.0f, 1.0f),
				FloatProperty<TilemapCollider2D>(
					ComponentIds::TilemapCollider2DProperties::RestitutionThreshold,
					"RestitutionThreshold", &TilemapCollider2D::RestitutionThreshold,
					0.0f)
			};
			return descriptor;
		}

		ComponentDescriptor MakeBrain()
		{
			using C = CameraBrain;
			auto d = BaseDescriptor<C>(ComponentIds::CameraBrain,"TomCat.CameraBrain","Camera Brain");
			d.UseGenericInspector = d.ScriptAccessible = true;
			d.Properties = {BoolProperty(3200,"Enabled",&C::Enabled),
				FloatProperty(3201,"DefaultBlend",&C::DefaultBlend,0),
				BoolProperty(3202,"Smooth",&C::Smooth)};
			return d;
		}

		ComponentDescriptor MakeVirtualCamera()
		{
			using C = VirtualCamera;
			auto d = BaseDescriptor<C>(ComponentIds::VirtualCamera,"TomCat.VirtualCamera","Virtual Camera");
			d.UseGenericInspector = d.ScriptAccessible = true;
			auto target = [](int id,const char* name,uint64_t C::* member) {
				return Property(id,name,PropertyKind::UInt64,
					[member](Entity e)->PropertyValue { return e.ReadComponent<C>().*member; },
					[member](Entity e,const PropertyValue& value,std::string&) {
						e.GetComponent<C>().*member = std::get<uint64_t>(value);
						return true;
					},true,uint64_t(0));
			};
			auto zone = Vector2Property(3311,"DeadZone",&C::DeadZone);
			zone.Set = [set=zone.Set](Entity e,const PropertyValue& v,std::string& error) {
				const auto z = std::get<glm::vec2>(v);
				if (z.x<0 || z.y<0 || z.x>1 || z.y>1) { error="Dead Zone must be in [0,1]"; return false; }
				return set(e,v,error);
			};
			d.Properties = {BoolProperty(3300,"Enabled",&C::Enabled),IntProperty(3301,"Priority",&C::Priority),
				BoolProperty(3302,"AllowGameplay",&C::AllowGameplay),BoolProperty(3303,"FollowEnabled",&C::FollowEnabled),
				target(3304,"Follow",&C::Follow),Vector3Property(3305,"Offset",&C::Offset),
				FloatProperty(3306,"Damping",&C::Damping,0),zone,
				BoolProperty(3307,"LookAtEnabled",&C::LookAtEnabled),target(3308,"LookAt",&C::LookAt),
				BoolProperty(3309,"OverrideLens",&C::OverrideLens),FloatProperty(3310,"FovDegrees",&C::FovDegrees,0.01f,179.99f),
				FloatProperty(3312,"OrthoSize",&C::OrthoSize,0.0001f),
				BoolProperty(3313,"Orbit",&C::Orbit),FloatProperty(3314,"Radius",&C::Radius,0.001f),
				FloatProperty(3315,"Azimuth",&C::Azimuth,-3600.f,3600.f),
				FloatProperty(3316,"Elevation",&C::Elevation,-89.9f,89.9f),
				FloatProperty(3317,"OrbitSpeed",&C::OrbitSpeed,-3600.f,3600.f),
				FloatProperty(3318,"ShakeAmplitude",&C::ShakeAmplitude,0.f,100.f),
				FloatProperty(3319,"ShakeFrequency",&C::ShakeFrequency,0.01f,120.f)};
			return d;
		}

		ComponentDescriptor MakeTimelineDirector()
		{
			using C = TimelineDirector;
			auto d = BaseDescriptor<C>(ComponentIds::TimelineDirector,"TomCat.TimelineDirector","Timeline Director");
			d.UseGenericInspector = d.ScriptAccessible = true;
			d.Properties = {BoolProperty(3400,"Enabled",&C::Enabled),
				AssetProperty(3401,"Timeline",AssetType::Timeline,&C::Timeline),
				IntProperty(3402,"Priority",&C::Priority),BoolProperty(3403,"PlayOnStart",&C::PlayOnStart),
				BoolProperty(3404,"Loop",&C::Loop),
				Property(3405,"Bindings",PropertyKind::String,[](Entity e)->PropertyValue {
					YAML::Node map(YAML::NodeType::Map);
					for (auto [slot,target] : e.ReadComponent<C>().Bindings) map[slot]=target;
					return YAML::Dump(map);
				},[](Entity e,const PropertyValue& v,std::string& error) {
					try
					{
						auto map = YAML::Load(std::get<std::string>(v));
						std::map<uint64_t,uint64_t> values;
						if (!map.IsMap()) { error="Expected slot bindings"; return false; }
						for (const auto& item : map)
						{
							auto id=item.first.as<uint64_t>();
							if (!id || !values.emplace(id,item.second.as<uint64_t>()).second)
							{ error="Invalid or duplicate slot"; return false; }
						}
						e.GetComponent<C>().Bindings=std::move(values);
						return true;
					}
					catch (const std::exception& ex) { error=ex.what(); return false; }
				},false,std::string("{}"))};
			d.RemapEntityReferences = [](Entity e,const EntityReferenceMapper& remap,std::string& error) {
				for (auto& [slot,id] : e.GetComponent<C>().Bindings)
					if (id && !remap(id,"Timeline binding " + std::to_string(slot),error)) return false;
				return true;
			};
			return d;
		}

		ComponentDescriptor MakePixelPerfectCamera2DDescriptor()
		{
			auto descriptor = BaseDescriptor<PixelPerfectCamera2D>(
				ComponentIds::PixelPerfectCamera2D, "TomCat.PixelPerfectCamera2D",
				"Pixel Perfect Camera 2D");
			descriptor.UseGenericInspector = true;
			descriptor.ScriptAccessible = true;
			const auto referenceSize = [](uint64_t id, const char* name,
				uint32_t PixelPerfectCamera2D::* member)
			{
				PropertyDescriptor property = UIntProperty<PixelPerfectCamera2D>(id, name, member);
				const auto set = property.Set;
				property.Set = [set, name](Entity entity, const PropertyValue& value,
					std::string& error)
				{
					const uint32_t size = std::get<uint32_t>(value);
					if (size == 0 || size > 8192)
					{
						error = std::string(name) + " must be 1-8192 pixels";
						return false;
					}
					return set(entity, value, error);
				};
				return property;
			};
			descriptor.Properties = {
				BoolProperty<PixelPerfectCamera2D>(
					ComponentIds::PixelPerfectCamera2DProperties::Enabled,
					"Enabled", &PixelPerfectCamera2D::Enabled),
				referenceSize(ComponentIds::PixelPerfectCamera2DProperties::ReferenceWidth,
					"ReferenceWidth", &PixelPerfectCamera2D::ReferenceWidth),
				referenceSize(ComponentIds::PixelPerfectCamera2DProperties::ReferenceHeight,
					"ReferenceHeight", &PixelPerfectCamera2D::ReferenceHeight),
				FloatProperty<PixelPerfectCamera2D>(
					ComponentIds::PixelPerfectCamera2DProperties::PixelsPerUnit,
					"PixelsPerUnit", &PixelPerfectCamera2D::PixelsPerUnit,
					0.0f, 100000.0f, false),
				ColorProperty<PixelPerfectCamera2D>(
					ComponentIds::PixelPerfectCamera2DProperties::LetterboxColor,
					"LetterboxColor", &PixelPerfectCamera2D::LetterboxColor),
				BoolProperty<PixelPerfectCamera2D>(
					ComponentIds::PixelPerfectCamera2DProperties::SnapToScreenPixels,
					"SnapToScreenPixels", &PixelPerfectCamera2D::SnapToScreenPixels)
			};
			return descriptor;
		}

		ComponentDescriptor MakePostProcess2DDescriptor()
		{
			auto descriptor = BaseDescriptor<PostProcess2D>(
				ComponentIds::PostProcess2D, "TomCat.PostProcess2D",
				"Post Process 2D");
			descriptor.SchemaVersion = 2;
			descriptor.UseGenericInspector = true;
			// Script-accessible so level scripts can switch the palette colors
			// and drive mask progress through the generated managed proxy.
			descriptor.ScriptAccessible = true;
			auto maskSprite = AssetProperty(ComponentIds::PostProcess2DProperties::MaskSprite,
				"MaskSprite", AssetType::Texture2D, [](Entity entity) -> AssetHandle&
				{ return entity.GetComponent<PostProcess2D>().MaskSprite; });
			descriptor.Properties = {
				BoolProperty<PostProcess2D>(ComponentIds::PostProcess2DProperties::Enabled,
					"Enabled", &PostProcess2D::Enabled),
				BoolProperty<PostProcess2D>(
					ComponentIds::PostProcess2DProperties::PaletteSwapEnabled,
					"PaletteSwapEnabled", &PostProcess2D::PaletteSwapEnabled),
				ColorProperty<PostProcess2D>(
					ComponentIds::PostProcess2DProperties::PaletteOldDark,
					"PaletteOldDark", &PostProcess2D::PaletteOldDark),
				ColorProperty<PostProcess2D>(
					ComponentIds::PostProcess2DProperties::PaletteOldLight,
					"PaletteOldLight", &PostProcess2D::PaletteOldLight),
				ColorProperty<PostProcess2D>(
					ComponentIds::PostProcess2DProperties::PaletteOldPrimary,
					"PaletteOldPrimary", &PostProcess2D::PaletteOldPrimary),
				ColorProperty<PostProcess2D>(
					ComponentIds::PostProcess2DProperties::PaletteOldSecondary,
					"PaletteOldSecondary", &PostProcess2D::PaletteOldSecondary),
				ColorProperty<PostProcess2D>(
					ComponentIds::PostProcess2DProperties::PaletteNewDark,
					"PaletteNewDark", &PostProcess2D::PaletteNewDark),
				ColorProperty<PostProcess2D>(
					ComponentIds::PostProcess2DProperties::PaletteNewLight,
					"PaletteNewLight", &PostProcess2D::PaletteNewLight),
				ColorProperty<PostProcess2D>(
					ComponentIds::PostProcess2DProperties::PaletteNewPrimary,
					"PaletteNewPrimary", &PostProcess2D::PaletteNewPrimary),
				ColorProperty<PostProcess2D>(
					ComponentIds::PostProcess2DProperties::PaletteNewSecondary,
					"PaletteNewSecondary", &PostProcess2D::PaletteNewSecondary),
				FloatProperty<PostProcess2D>(
					ComponentIds::PostProcess2DProperties::PaletteMatchThreshold,
					"PaletteMatchThreshold", &PostProcess2D::PaletteMatchThreshold,
					0.0f, 1.0f),
				BoolProperty<PostProcess2D>(
					ComponentIds::PostProcess2DProperties::MaskEnabled,
					"MaskEnabled", &PostProcess2D::MaskEnabled),
				FloatProperty<PostProcess2D>(
					ComponentIds::PostProcess2DProperties::MaskProgress,
					"MaskProgress", &PostProcess2D::MaskProgress, 0.0f, 1.0f),
				ColorProperty<PostProcess2D>(
					ComponentIds::PostProcess2DProperties::MaskColor,
					"MaskColor", &PostProcess2D::MaskColor),
				std::move(maskSprite),
				BoolProperty<PostProcess2D>(ComponentIds::PostProcess2DProperties::RotatingIris,
					"RotatingIris", &PostProcess2D::RotatingIris)
			};
			return descriptor;
		}

		ComponentDescriptor MakeParticleSystem2DDescriptor()
		{
			auto descriptor = BaseDescriptor<ParticleSystem2D>(
				ComponentIds::ParticleSystem2D, "TomCat.ParticleSystem2D",
				"Particle System 2D");
			descriptor.UseGenericInspector = true;
			// Script-accessible so gameplay can tune emitters through the
			// generated managed proxy and drive Play/Stop.
			descriptor.ScriptAccessible = true;
			auto sprite = AssetProperty(ComponentIds::ParticleSystem2DProperties::Sprite,
				"Sprite", AssetType::Texture2D, [](Entity entity) -> AssetHandle&
				{ return entity.GetComponent<ParticleSystem2D>().SpriteHandle; });
			descriptor.Properties = {
				BoolProperty<ParticleSystem2D>(ComponentIds::ParticleSystem2DProperties::Enabled,
					"Enabled", &ParticleSystem2D::Enabled),
				BoolProperty<ParticleSystem2D>(ComponentIds::ParticleSystem2DProperties::PlayOnStart,
					"PlayOnStart", &ParticleSystem2D::PlayOnStart),
				BoolProperty<ParticleSystem2D>(ComponentIds::ParticleSystem2DProperties::Loop,
					"Loop", &ParticleSystem2D::Loop),
				FloatProperty<ParticleSystem2D>(ComponentIds::ParticleSystem2DProperties::Duration,
					"Duration", &ParticleSystem2D::Duration, 0.0f),
				FloatProperty<ParticleSystem2D>(ComponentIds::ParticleSystem2DProperties::EmissionRate,
					"EmissionRate", &ParticleSystem2D::EmissionRate, 0.0f),
				Property(ComponentIds::ParticleSystem2DProperties::MaxParticles,
					"MaxParticles", PropertyKind::Int32,
					[](Entity entity) -> PropertyValue
					{ return entity.ReadComponent<ParticleSystem2D>().MaxParticles; },
					[](Entity entity, const PropertyValue& value, std::string& error)
					{
						const int32_t count = std::get<int32_t>(value);
						if (count < 0 || count > 100000)
						{
							error = "MaxParticles must be between 0 and 100000";
							return false;
						}
						entity.GetComponent<ParticleSystem2D>().MaxParticles = count;
						return true;
					}, false, int32_t(256)),
				FloatProperty<ParticleSystem2D>(ComponentIds::ParticleSystem2DProperties::StartLifetime,
					"StartLifetime", &ParticleSystem2D::StartLifetime, 0.0f,
					std::numeric_limits<float>::max(), false),
				FloatProperty<ParticleSystem2D>(ComponentIds::ParticleSystem2DProperties::StartSpeed,
					"StartSpeed", &ParticleSystem2D::StartSpeed, 0.0f),
				FloatProperty<ParticleSystem2D>(ComponentIds::ParticleSystem2DProperties::StartSize,
					"StartSize", &ParticleSystem2D::StartSize, 0.0f),
				FloatProperty<ParticleSystem2D>(ComponentIds::ParticleSystem2DProperties::EndSize,
					"EndSize", &ParticleSystem2D::EndSize, 0.0f),
				FloatProperty<ParticleSystem2D>(ComponentIds::ParticleSystem2DProperties::GravityScale,
					"GravityScale", &ParticleSystem2D::GravityScale),
				Vector2Property<ParticleSystem2D>(ComponentIds::ParticleSystem2DProperties::Direction,
					"Direction", &ParticleSystem2D::Direction),
				FloatProperty<ParticleSystem2D>(ComponentIds::ParticleSystem2DProperties::SpreadDegrees,
					"SpreadDegrees", &ParticleSystem2D::SpreadDegrees, 0.0f, 360.0f),
				ColorProperty<ParticleSystem2D>(ComponentIds::ParticleSystem2DProperties::StartColor,
					"StartColor", &ParticleSystem2D::StartColor),
				ColorProperty<ParticleSystem2D>(ComponentIds::ParticleSystem2DProperties::EndColor,
					"EndColor", &ParticleSystem2D::EndColor),
				std::move(sprite),
				IntProperty<ParticleSystem2D>(ComponentIds::ParticleSystem2DProperties::SortingLayer,
					"SortingLayer", &ParticleSystem2D::SortingLayer),
				IntProperty<ParticleSystem2D>(ComponentIds::ParticleSystem2DProperties::OrderInLayer,
					"OrderInLayer", &ParticleSystem2D::OrderInLayer),
				Property(ComponentIds::ParticleSystem2DProperties::Seed, "Seed",
					PropertyKind::UInt32,
					[](Entity entity) -> PropertyValue
					{ return entity.ReadComponent<ParticleSystem2D>().Seed; },
					[](Entity entity, const PropertyValue& value, std::string&)
					{
						entity.GetComponent<ParticleSystem2D>().Seed = std::get<uint32_t>(value);
						return true;
					}, false, uint32_t(1))
			};
			return descriptor;
		}

		ComponentDescriptor MakeLight2DDescriptor()
		{
			auto descriptor = BaseDescriptor<Light2D>(ComponentIds::Light2D,
				"TomCat.Light2D", "Light 2D");
			descriptor.UseGenericInspector = true;
			descriptor.Properties = {
				BoolProperty<Light2D>(ComponentIds::Light2DProperties::Enabled,
					"Enabled", &Light2D::Enabled),
				Property(ComponentIds::Light2DProperties::Type, "Type", PropertyKind::Int32,
					[](Entity entity) -> PropertyValue
					{ return static_cast<int32_t>(entity.GetComponent<Light2D>().Type); },
					[](Entity entity, const PropertyValue& value, std::string& error)
					{
						const int32_t type = std::get<int32_t>(value);
						if (type < 0 || type > 1)
						{
							error = "Light2D.Type must be Global (0) or Point (1)";
							return false;
						}
						entity.GetComponent<Light2D>().Type = static_cast<Light2DType>(type);
						return true;
					}, false, int32_t(1)),
				ColorProperty<Light2D>(ComponentIds::Light2DProperties::Color,
					"Color", &Light2D::Color),
				FloatProperty<Light2D>(ComponentIds::Light2DProperties::Intensity,
					"Intensity", &Light2D::Intensity, 0.0f),
				FloatProperty<Light2D>(ComponentIds::Light2DProperties::Radius,
					"Radius", &Light2D::Radius, 0.0f,
					std::numeric_limits<float>::max(), false),
				FloatProperty<Light2D>(ComponentIds::Light2DProperties::Falloff,
					"Falloff", &Light2D::Falloff, 0.0f,
					std::numeric_limits<float>::max(), false)
			};
			return descriptor;
		}

		ComponentDescriptor MakeRigidbody3DDescriptor()
		{
			using C = Rigidbody3D;
			auto d = BaseDescriptor<C>(ComponentIds::Rigidbody3D, "TomCat.Rigidbody3D", "Rigidbody 3D");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(2400, "Enabled", &C::Enabled),
				Property(2401, "Type", PropertyKind::Int32,
					[](Entity e) -> PropertyValue { return static_cast<int32_t>(e.GetComponent<C>().Type); },
					[](Entity e, const PropertyValue& v, std::string& error) {
						const int32_t t = std::get<int32_t>(v);
						if (t < 0 || t > 2) { error = "Rigidbody3D.Type must be Static (0), Dynamic (1) or Kinematic (2)"; return false; }
						e.GetComponent<C>().Type = static_cast<C::BodyType>(t);
						return true;
					}, false, int32_t(1)),
				FloatProperty<C>(2402, "Mass", &C::Mass, 0.0f),
				FloatProperty<C>(2403, "LinearDamping", &C::LinearDamping, 0.0f),
				FloatProperty<C>(2404, "AngularDamping", &C::AngularDamping, 0.0f),
				FloatProperty<C>(2405, "GravityScale", &C::GravityScale),
				Property(2406, "CollisionDetection", PropertyKind::Int32,
					[](Entity e) -> PropertyValue { return static_cast<int32_t>(e.GetComponent<C>().CollisionDetection); },
					[](Entity e, const PropertyValue& v, std::string& error) {
						const int32_t m = std::get<int32_t>(v);
						if (m < 0 || m > 1) { error = "Rigidbody3D.CollisionDetection must be Discrete (0) or Continuous (1)"; return false; }
						e.GetComponent<C>().CollisionDetection = static_cast<C::CollisionDetectionMode>(m);
						return true;
					}, false, int32_t(0)),
				BoolProperty<C>(2407, "FreezePositionX", &C::FreezePositionX),
				BoolProperty<C>(2408, "FreezePositionY", &C::FreezePositionY),
				BoolProperty<C>(2409, "FreezePositionZ", &C::FreezePositionZ),
				BoolProperty<C>(2410, "FreezeRotationX", &C::FreezeRotationX),
				BoolProperty<C>(2411, "FreezeRotationY", &C::FreezeRotationY),
				BoolProperty<C>(2412, "FreezeRotationZ", &C::FreezeRotationZ),
				BoolProperty<C>(2413, "AllowSleep", &C::AllowSleep)
			};
			return d;
		}

		ComponentDescriptor MakeBoxCollider3DDescriptor()
		{
			using C = BoxCollider3D;
			auto d = BaseDescriptor<C>(ComponentIds::BoxCollider3D, "TomCat.BoxCollider3D", "Box Collider 3D");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(2500, "Enabled", &C::Enabled),
				BoolProperty<C>(2501, "IsTrigger", &C::IsTrigger),
				CollisionBitsProperty<C>(2502, "CollisionLayer", &C::CollisionLayer, false),
				CollisionBitsProperty<C>(2503, "CollisionMask", &C::CollisionMask, true),
				Vector3Property<C>(2504, "Offset", &C::Offset),
				Vector3Property<C>(2505, "Size", &C::Size),
				FloatProperty<C>(2506, "Density", &C::Density, 0.0f),
				FloatProperty<C>(2507, "Friction", &C::Friction, 0.0f),
				FloatProperty<C>(2508, "Restitution", &C::Restitution, 0.0f, 1.0f)
			};
			return d;
		}

		ComponentDescriptor MakeSphereCollider3DDescriptor()
		{
			using C = SphereCollider3D;
			auto d = BaseDescriptor<C>(ComponentIds::SphereCollider3D, "TomCat.SphereCollider3D", "Sphere Collider 3D");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(2600, "Enabled", &C::Enabled),
				BoolProperty<C>(2601, "IsTrigger", &C::IsTrigger),
				CollisionBitsProperty<C>(2602, "CollisionLayer", &C::CollisionLayer, false),
				CollisionBitsProperty<C>(2603, "CollisionMask", &C::CollisionMask, true),
				Vector3Property<C>(2604, "Offset", &C::Offset),
				FloatProperty<C>(2605, "Radius", &C::Radius, 0.0f, std::numeric_limits<float>::max(), false),
				FloatProperty<C>(2606, "Density", &C::Density, 0.0f),
				FloatProperty<C>(2607, "Friction", &C::Friction, 0.0f),
				FloatProperty<C>(2608, "Restitution", &C::Restitution, 0.0f, 1.0f)
			};
			return d;
		}

		ComponentDescriptor MakeCapsuleCollider3DDescriptor()
		{
			using C = CapsuleCollider3D;
			auto d = BaseDescriptor<C>(ComponentIds::CapsuleCollider3D, "TomCat.CapsuleCollider3D", "Capsule Collider 3D");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(2700, "Enabled", &C::Enabled),
				BoolProperty<C>(2701, "IsTrigger", &C::IsTrigger),
				CollisionBitsProperty<C>(2702, "CollisionLayer", &C::CollisionLayer, false),
				CollisionBitsProperty<C>(2703, "CollisionMask", &C::CollisionMask, true),
				Vector3Property<C>(2704, "Offset", &C::Offset),
				FloatProperty<C>(2705, "Radius", &C::Radius, 0.0f, std::numeric_limits<float>::max(), false),
				FloatProperty<C>(2706, "Height", &C::Height, 0.0f, std::numeric_limits<float>::max(), false),
				Property(2707, "Direction", PropertyKind::Int32,
					[](Entity e) -> PropertyValue { return e.ReadComponent<C>().Direction; },
					[](Entity e, const PropertyValue& v, std::string& error) {
						const int32_t dir = std::get<int32_t>(v);
						if (dir < 0 || dir > 2) { error = "CapsuleCollider3D.Direction must be X (0), Y (1) or Z (2)"; return false; }
						e.GetComponent<C>().Direction = dir;
						return true;
					}, false, int32_t(1)),
				FloatProperty<C>(2708, "Density", &C::Density, 0.0f),
				FloatProperty<C>(2709, "Friction", &C::Friction, 0.0f),
				FloatProperty<C>(2710, "Restitution", &C::Restitution, 0.0f, 1.0f)
			};
			return d;
		}

        ComponentDescriptor MakeTerrainDescriptor()
        {
            using C=Terrain;
            auto d=BaseDescriptor<C>(ComponentIds::Terrain,"TomCat.Terrain","Terrain");
            d.AddableInInspector=false;
            d.Properties={
                BoolProperty<C>(5100,"Enabled",&C::Enabled),
                AssetProperty<C>(5101,"Data",AssetType::Mesh,&C::Data),
                AssetProperty<C>(5102,"Albedo",AssetType::Texture2D,&C::Albedo),
                BoolProperty<C>(5103,"CastShadows",&C::CastShadows),
                BoolProperty<C>(5104,"ReceiveShadows",&C::ReceiveShadows),
                BoolProperty<C>(5105,"ContributeGI",&C::ContributeGI),
                BoolProperty<C>(5106,"ReceiveLightmap",&C::ReceiveLightmap),
                IntProperty<C>(5107,"LightmapIndex",&C::LightmapIndex),
                AssetProperty<C>(5109,"Weights0",AssetType::Texture2D,&C::Weights0),
                AssetProperty<C>(5110,"Weights1",AssetType::Texture2D,&C::Weights1),
                AssetProperty<C>(5111,"LayerColors",AssetType::Texture2D,&C::LayerColors),
                AssetProperty<C>(5112,"LayerNormalsRoughness",AssetType::Texture2D,&C::LayerNormalsRoughness),
                BoolProperty<C>(5113,"DynamicLOD",&C::DynamicLOD),
                FloatProperty<C>(5114,"PixelError",&C::PixelError,0.5f,32.0f),
                Property(5108, "LightmapScaleOffset", PropertyKind::Vector4,
                    [](Entity e) -> PropertyValue { return e.ReadComponent<C>().LightmapScaleOffset; },
                    [](Entity e, const PropertyValue& v, std::string& error) {
                        const glm::vec4 val = std::get<glm::vec4>(v);
                        if (!std::isfinite(val.x) || !std::isfinite(val.y) || !std::isfinite(val.z) || !std::isfinite(val.w)) {
                            error = "LightmapScaleOffset must be finite";
                            return false;
                        }
                        e.GetComponent<C>().LightmapScaleOffset = val;
                        return true;
                    }, false, glm::vec4{ 1.0f, 1.0f, 0.0f, 0.0f })
            };
            return d;
        }

        ComponentDescriptor MakeLightProbeVolumeDescriptor()
        {
            using C = LightProbeVolume;
            auto d = BaseDescriptor<C>(ComponentIds::LightProbeVolume, "TomCat.LightProbeVolume", "Light Probe Volume");
            d.UseGenericInspector = d.ScriptAccessible = true;
            auto resProp = [](uint64_t id, const char* name, int32_t C::* member) {
                auto p = IntProperty<C>(id, name, member);
                p.Set = [member, name](Entity e, const PropertyValue& v, std::string& error) {
                    const int32_t val = std::get<int32_t>(v);
                    if (val < 1 || val > 32) { error = std::string(name) + " must be in [1, 32]"; return false; }
                    e.GetComponent<C>().*member = val;
                    return true;
                };
                return p;
            };
            d.Properties = {
                BoolProperty<C>(5300, "Enabled", &C::Enabled),
                Vector3Property<C>(5301, "Extents", &C::Extents),
                resProp(5302, "ResolutionX", &C::ResolutionX),
                resProp(5303, "ResolutionY", &C::ResolutionY),
                resProp(5304, "ResolutionZ", &C::ResolutionZ),
                FloatProperty<C>(5305, "BlendDistance", &C::BlendDistance, 0.0f, 1000.0f),
                FloatProperty<C>(5306, "Intensity", &C::Intensity, 0.0f, 100.0f),
                IntProperty<C>(5307, "Priority", &C::Priority)
            };
            return d;
        }

        ComponentDescriptor MakeDistantProxyDescriptor()
        {
            using C = DistantProxy;
            auto d = BaseDescriptor<C>(ComponentIds::DistantProxy, "TomCat.DistantProxy", "Distant Proxy (HLOD)");
            d.UseGenericInspector = d.ScriptAccessible = true;
            d.Properties = {
                BoolProperty<C>(5400, "Enabled", &C::Enabled),
                AssetProperty<C>(5401, "ProxyMesh", AssetType::Mesh, &C::ProxyMeshHandle),
                AssetProperty<C>(5402, "ProxyMaterial", AssetType::Material, &C::ProxyMaterialHandle),
                ColorProperty<C>(5403, "ProxyColor", &C::ProxyColor),
                FloatProperty<C>(5404, "ProxyStartDistance", &C::ProxyStartDistance, 1.0f, 100000.0f),
                FloatProperty<C>(5405, "FadeRange", &C::FadeRange, 0.0f, 10000.0f),
                BoolProperty<C>(5406, "HideChildrenWhenProxied", &C::HideChildrenWhenProxied),
                AssetProperty<C>(5407, "SourceScene", AssetType::Scene, &C::SourceScene)
            };
            return d;
        }

        ComponentDescriptor MakeFoliageDescriptor()
        {
            using C = FoliageComponent;
            auto d = BaseDescriptor<C>(ComponentIds::Foliage, "TomCat.Foliage", "Foliage");
            d.UseGenericInspector = d.ScriptAccessible = true;
            auto primitive = IntProperty<C>(5502, "Primitive", &C::PrimitiveType);
            primitive.Set = [](Entity e, const PropertyValue& v, std::string& error) {
                const int32_t t = std::get<int32_t>(v);
                if (t < 0 || t > 6) { error = "Primitive must be in [0, 6]"; return false; }
                e.GetComponent<C>().PrimitiveType = t;
                return true;
            };
            d.Properties = {
                BoolProperty<C>(5500, "Enabled", &C::Enabled),
                AssetProperty<C>(5501, "Mesh", AssetType::Mesh, &C::MeshHandle),
                std::move(primitive),
                AssetProperty<C>(5503, "Albedo", AssetType::Texture2D, &C::AlbedoHandle),
                AssetProperty<C>(5504, "Material", AssetType::Material, &C::MaterialHandle),
                ColorProperty<C>(5505, "Color", &C::Color),
                BoolProperty<C>(5506, "CastShadows", &C::CastShadows),
                BoolProperty<C>(5507, "ReceiveShadows", &C::ReceiveShadows),
                FloatProperty<C>(5508, "CullDistance", &C::CullDistance, 1.0f, 100000.0f),
                FloatProperty<C>(5509, "FadeStart", &C::FadeStart, 0.0f, 100000.0f),
                FloatProperty<C>(5510, "WindStrength", &C::WindStrength, 0.0f, 10.0f),
                FloatProperty<C>(5511, "WindSpeed", &C::WindSpeed, 0.0f, 20.0f),
                Vector3Property<C>(5512, "WindDirection", &C::WindDirection),
                IntProperty<C>(5513, "ScatterSeed", &C::ScatterSeed),
                FloatProperty<C>(5514, "Density", &C::Density, 0.0f, 100.0f),
                FloatProperty<C>(5515, "MinSlopeDegrees", &C::MinSlopeDegrees, 0.0f, 90.0f),
                FloatProperty<C>(5516, "MaxSlopeDegrees", &C::MaxSlopeDegrees, 0.0f, 90.0f),
                FloatProperty<C>(5517, "MinHeight", &C::MinHeight, -10000.0f, 100000.0f),
                FloatProperty<C>(5518, "MaxHeight", &C::MaxHeight, -10000.0f, 100000.0f),
                FloatProperty<C>(5519, "MinScale", &C::MinScale, 0.01f, 100.0f),
                FloatProperty<C>(5520, "MaxScale", &C::MaxScale, 0.01f, 100.0f),
                Property(5521, "EncodedInstances", PropertyKind::String,
                    [](Entity e) -> PropertyValue {
                        auto& fc = e.GetComponent<C>();
                        if (!fc.Instances.empty() && !fc.InstancesDirtyFromEncoded)
                            fc.SyncEncodedFromInstances();
                        return fc.EncodedInstances;
                    },
                    [](Entity e, const PropertyValue& v, std::string& error) {
                        const auto& s = std::get<std::string>(v);
                        if (s.size() > 8u * 1024u * 1024u) { error = "EncodedInstances exceeds limit"; return false; }
                        auto& fc = e.GetComponent<C>();
                        fc.EncodedInstances = s;
                        fc.InstancesDirtyFromEncoded = true;
                        fc.EnsureInstancesDecoded();
                        return true;
                    }, false, std::string{})
            };
            return d;
        }

        ComponentDescriptor MakeTerrainColliderDescriptor()
        {
            using C=TerrainCollider;
            auto d=BaseDescriptor<C>(ComponentIds::TerrainCollider,"TomCat.TerrainCollider","Terrain Collider");
            d.UseGenericInspector=true;
            d.Properties={
                BoolProperty<C>(5200,"Enabled",&C::Enabled),
                BoolProperty<C>(5201,"IsTrigger",&C::IsTrigger),
                CollisionBitsProperty<C>(5202,"CollisionLayer",&C::CollisionLayer,false),
                CollisionBitsProperty<C>(5203,"CollisionMask",&C::CollisionMask,true),
                FloatProperty<C>(5204,"Friction",&C::Friction,0.f),
                FloatProperty<C>(5205,"Restitution",&C::Restitution,0.f,1.f)
            };
            return d;
        }

		ComponentDescriptor MakeMeshCollider3DDescriptor()
		{
			using C = MeshCollider3D;
			auto d = BaseDescriptor<C>(ComponentIds::MeshCollider3D, "TomCat.MeshCollider3D", "Mesh Collider 3D");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(2800, "Enabled", &C::Enabled),
				BoolProperty<C>(2801, "IsTrigger", &C::IsTrigger),
				CollisionBitsProperty<C>(2802, "CollisionLayer", &C::CollisionLayer, false),
				CollisionBitsProperty<C>(2803, "CollisionMask", &C::CollisionMask, true),
				AssetProperty<C>(2804, "MeshHandle", AssetType::Mesh, &C::MeshHandle),
				BoolProperty<C>(2805, "Convex", &C::Convex),
				FloatProperty<C>(2806, "Density", &C::Density, 0.0f),
				FloatProperty<C>(2807, "Friction", &C::Friction, 0.0f),
				FloatProperty<C>(2808, "Restitution", &C::Restitution, 0.0f, 1.0f),
				AssetProperty<C>(2809, "CollisionAsset", AssetType::MeshCollider, &C::CollisionAsset)
			};
			return d;
		}

		ComponentDescriptor MakeCharacterController3DDescriptor()
		{
			using C = CharacterController3D;
			auto d = BaseDescriptor<C>(ComponentIds::CharacterController3D, "TomCat.CharacterController3D", "Character Controller 3D");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(2900, "Enabled", &C::Enabled),
				CollisionBitsProperty<C>(2901, "CollisionLayer", &C::CollisionLayer, false),
				CollisionBitsProperty<C>(2902, "CollisionMask", &C::CollisionMask, true),
				Vector3Property<C>(2903, "Offset", &C::Offset),
				FloatProperty<C>(2904, "Radius", &C::Radius, 0.0f, std::numeric_limits<float>::max(), false),
				FloatProperty<C>(2905, "Height", &C::Height, 0.0f, std::numeric_limits<float>::max(), false),
				FloatProperty<C>(2906, "SlopeLimit", &C::SlopeLimit, 0.0f, 89.0f),
				FloatProperty<C>(2907, "StepOffset", &C::StepOffset, 0.0f),
				FloatProperty<C>(2908, "SkinWidth", &C::SkinWidth, 0.001f, 0.5f),
				FloatProperty<C>(2909, "StickToFloorDistance", &C::StickToFloorDistance, 0.0f),
				FloatProperty<C>(2910, "PushForce", &C::PushForce, 0.0f)
			};
			return d;
		}

		template<typename JointT>
		PropertyDescriptor ConnectedEntity3DProperty(uint64_t id)
		{
			return Property(id, "ConnectedEntity", PropertyKind::UInt64,
				[](Entity e) -> PropertyValue { return static_cast<uint64_t>(e.GetComponent<JointT>().ConnectedEntity); },
				[](Entity e, const PropertyValue& v, std::string& error) {
					const uint64_t target = std::get<uint64_t>(v);
					if (target != 0 && target == static_cast<uint64_t>(e.GetUUID())) { error = "Joint cannot connect an entity to itself"; return false; }
					e.GetComponent<JointT>().ConnectedEntity = UUID(target);
					return true;
				}, true, uint64_t(0));
		}

		ComponentDescriptor MakeFixedJoint3DDescriptor()
		{
			using C = FixedJoint3D;
			auto d = BaseDescriptor<C>(ComponentIds::FixedJoint3D, "TomCat.FixedJoint3D", "Fixed Joint 3D");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(3000, "Enabled", &C::Enabled),
				ConnectedEntity3DProperty<C>(3001),
				Vector3Property<C>(3002, "Anchor", &C::Anchor),
				Vector3Property<C>(3003, "ConnectedAnchor", &C::ConnectedAnchor),
				BoolProperty<C>(3004, "CollideConnected", &C::CollideConnected)
			};
			return d;
		}

		ComponentDescriptor MakeHingeJoint3DDescriptor()
		{
			using C = HingeJoint3D;
			auto d = BaseDescriptor<C>(ComponentIds::HingeJoint3D, "TomCat.HingeJoint3D", "Hinge Joint 3D");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(3100, "Enabled", &C::Enabled),
				ConnectedEntity3DProperty<C>(3101),
				Vector3Property<C>(3102, "Anchor", &C::Anchor),
				Vector3Property<C>(3103, "ConnectedAnchor", &C::ConnectedAnchor),
				Vector3Property<C>(3104, "Axis", &C::Axis),
				BoolProperty<C>(3105, "EnableLimit", &C::EnableLimit),
				FloatProperty<C>(3106, "LowerAngle", &C::LowerAngle),
				FloatProperty<C>(3107, "UpperAngle", &C::UpperAngle),
				BoolProperty<C>(3108, "EnableMotor", &C::EnableMotor),
				FloatProperty<C>(3109, "MotorSpeed", &C::MotorSpeed),
				FloatProperty<C>(3110, "MaxMotorTorque", &C::MaxMotorTorque, 0.0f),
				BoolProperty<C>(3111, "CollideConnected", &C::CollideConnected)
			};
			return d;
		}

		ComponentDescriptor MakeDistanceJoint3DDescriptor()
		{
			using C = DistanceJoint3D;
			auto d = BaseDescriptor<C>(ComponentIds::DistanceJoint3D, "TomCat.DistanceJoint3D", "Distance Joint 3D");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(3200, "Enabled", &C::Enabled),
				ConnectedEntity3DProperty<C>(3201),
				Vector3Property<C>(3202, "Anchor", &C::Anchor),
				Vector3Property<C>(3203, "ConnectedAnchor", &C::ConnectedAnchor),
				FloatProperty<C>(3204, "MinDistance", &C::MinDistance, 0.0f),
				FloatProperty<C>(3205, "MaxDistance", &C::MaxDistance, 0.0f),
				FloatProperty<C>(3206, "Frequency", &C::Frequency, 0.0f),
				FloatProperty<C>(3207, "Damping", &C::Damping, 0.0f, 1.0f),
				BoolProperty<C>(3208, "CollideConnected", &C::CollideConnected)
			};
			return d;
		}

		ComponentDescriptor MakeBallSocketJoint3DDescriptor()
		{
			using C = BallSocketJoint3D;
			auto d = BaseDescriptor<C>(ComponentIds::BallSocketJoint3D, "TomCat.BallSocketJoint3D", "Ball Socket Joint 3D");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(3300, "Enabled", &C::Enabled),
				ConnectedEntity3DProperty<C>(3301),
				Vector3Property<C>(3302, "Anchor", &C::Anchor),
				Vector3Property<C>(3303, "ConnectedAnchor", &C::ConnectedAnchor),
				BoolProperty<C>(3304, "CollideConnected", &C::CollideConnected)
			};
			return d;
		}

		ComponentDescriptor MakeReflectionProbeDescriptor()
		{
			using C = ReflectionProbeComponent;
			auto d = BaseDescriptor<C>(ComponentIds::ReflectionProbe, "TomCat.ReflectionProbe", "Reflection Probe");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(3400, "Enabled", &C::Enabled),
				Vector3Property<C>(3401, "CaptureOffset", &C::CaptureOffset),
				Vector3Property<C>(3402, "InfluenceBoxSize", &C::InfluenceBoxSize),
				Vector3Property<C>(3403, "ProjectionBoxSize", &C::ProjectionBoxSize),
				IntProperty<C>(3404, "Priority", &C::Priority),
				FloatProperty<C>(3405, "BlendDistance", &C::BlendDistance, 0.0f),
				FloatProperty<C>(3406, "Intensity", &C::Intensity, 0.0f),
				IntProperty<C>(3407, "Resolution", &C::Resolution),
				BoolProperty<C>(3408, "BoxProjection", &C::BoxProjection)
			};
			return d;
		}

		ComponentDescriptor MakeDecalDescriptor()
		{
			using C = DecalComponent;
			auto d = BaseDescriptor<C>(ComponentIds::Decal, "TomCat.Decal", "Decal");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(3500, "Enabled", &C::Enabled),
				Vector3Property<C>(3501, "BoxSize", &C::BoxSize),
				ColorProperty<C>(3508, "Color", &C::Color),
				FloatProperty<C>(3502, "Roughness", &C::Roughness, 0.0f, 1.0f),
				FloatProperty<C>(3503, "MaxNormalAngleDeg", &C::MaxNormalAngleDeg, 0.0f, 89.0f),
				BoolProperty<C>(3504, "AffectsAlbedo", &C::AffectsAlbedo),
				BoolProperty<C>(3505, "AffectsNormal", &C::AffectsNormal),
				BoolProperty<C>(3506, "AffectsRoughness", &C::AffectsRoughness),
				IntProperty<C>(3507, "Priority", &C::Priority)
			};
			return d;
		}

		ComponentDescriptor MakeWaterSurfaceDescriptor()
		{
			using C = WaterSurfaceComponent;
			auto d = BaseDescriptor<C>(ComponentIds::WaterSurface, "TomCat.WaterSurface", "Water Surface");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(3600, "Enabled", &C::Enabled),
				Vector2Property<C>(3609, "Size", &C::Size, true),
				Vector3Property<C>(3601, "ShallowColor", &C::ShallowColor),
				Vector3Property<C>(3602, "DeepColor", &C::DeepColor),
				FloatProperty<C>(3603, "AbsorptionDepth", &C::AbsorptionDepth, 0.05f),
				FloatProperty<C>(3604, "RippleScale", &C::RippleScale, 0.01f),
				FloatProperty<C>(3605, "RippleSpeed", &C::RippleSpeed, 0.0f),
				FloatProperty<C>(3606, "FresnelPower", &C::FresnelPower, 1.0f),
				FloatProperty<C>(3607, "RefractionStrength", &C::RefractionStrength, 0.0f),
				BoolProperty<C>(3608, "EnableRefraction", &C::EnableRefraction)
			};
			return d;
		}

		ComponentDescriptor MakeVolumetricFogDescriptor()
		{
			using C = VolumetricFogComponent;
			auto d = BaseDescriptor<C>(ComponentIds::VolumetricFog, "TomCat.VolumetricFog", "Volumetric Fog");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(3700, "Enabled", &C::Enabled),
				Vector3Property<C>(3701, "Albedo", &C::Albedo),
				FloatProperty<C>(3702, "Density", &C::Density, 0.0f),
				FloatProperty<C>(3703, "Anisotropy", &C::Anisotropy, -0.8f, 0.8f),
				FloatProperty<C>(3704, "MaxDistance", &C::MaxDistance, 1.0f),
				FloatProperty<C>(3705, "TemporalBlend", &C::TemporalBlend, 0.0f, 0.95f)
			};
			return d;
		}

		ComponentDescriptor MakePortalRoomDescriptor()
		{
			using C = PortalRoomComponent;
			auto d = BaseDescriptor<C>(ComponentIds::PortalRoom, "TomCat.PortalRoom", "Portal Room");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(3800, "Enabled", &C::Enabled),
				Property(3802, "RoomId", PropertyKind::Int32,
					[](Entity e) -> PropertyValue { return static_cast<int32_t>(e.GetComponent<C>().RoomId); },
					[](Entity e, const PropertyValue& v, std::string& error) {
						const int32_t val = std::get<int32_t>(v);
						if (val < 0) { error = "RoomId must be >= 0"; return false; }
						e.GetComponent<C>().RoomId = static_cast<uint32_t>(val);
						return true;
					}, false, int32_t(0)),
				Vector3Property<C>(3801, "BoundsHalfExtents", &C::BoundsHalfExtents)
			};
			return d;
		}

		ComponentDescriptor MakePortalDescriptor()
		{
			using C = PortalComponent;
			auto d = BaseDescriptor<C>(ComponentIds::Portal, "TomCat.Portal", "Portal");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(3900, "Enabled", &C::Enabled),
				Property(3903, "RoomA", PropertyKind::Int32,
					[](Entity e) -> PropertyValue { return static_cast<int32_t>(e.GetComponent<C>().RoomA); },
					[](Entity e, const PropertyValue& v, std::string& error) {
						const int32_t val = std::get<int32_t>(v);
						if (val < 0) { error = "RoomA must be >= 0"; return false; }
						e.GetComponent<C>().RoomA = static_cast<uint32_t>(val);
						return true;
					}, false, int32_t(0)),
				Property(3904, "RoomB", PropertyKind::Int32,
					[](Entity e) -> PropertyValue { return static_cast<int32_t>(e.GetComponent<C>().RoomB); },
					[](Entity e, const PropertyValue& v, std::string& error) {
						const int32_t val = std::get<int32_t>(v);
						if (val < 0) { error = "RoomB must be >= 0"; return false; }
						e.GetComponent<C>().RoomB = static_cast<uint32_t>(val);
						return true;
					}, false, int32_t(1)),
				Vector2Property<C>(3905, "HalfSize", &C::HalfSize, true),
				BoolProperty<C>(3901, "IsOpen", &C::IsOpen),
				BoolProperty<C>(3902, "CrossCell", &C::CrossCell)
			};
			return d;
		}

		ComponentDescriptor MakeRagdollDescriptor()
		{
			using C = RagdollComponent;
			auto d = BaseDescriptor<C>(ComponentIds::Ragdoll, "TomCat.Ragdoll", "Ragdoll");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(4000, "Enabled", &C::Enabled),
				FloatProperty<C>(4001, "TotalMass", &C::TotalMass, 1.0f),
				FloatProperty<C>(4002, "RecoverBlendDuration", &C::RecoverBlendDuration, 0.05f),
				BoolProperty<C>(4003, "StartPhysical", &C::StartPhysical),
				AssetProperty<C>(4004, "PhysicsAsset", AssetType::PhysicsAsset, &C::PhysicsAsset)
			};
			return d;
		}

		ComponentDescriptor MakeVehicleDescriptor()
		{
			using C = VehicleComponent;
			auto d = BaseDescriptor<C>(ComponentIds::Vehicle, "TomCat.Vehicle", "Vehicle");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(4100, "Enabled", &C::Enabled),
				FloatProperty<C>(4101, "ChassisMass", &C::ChassisMass, 50.0f),
				FloatProperty<C>(4102, "MaxEngineForce", &C::MaxEngineForce, 0.0f),
				FloatProperty<C>(4103, "MaxBrakeForce", &C::MaxBrakeForce, 0.0f),
				FloatProperty<C>(4104, "MaxSteerAngleDeg", &C::MaxSteerAngleDeg, 1.0f, 75.0f),
				FloatProperty<C>(4105, "WheelRadius", &C::WheelRadius, 0.05f),
				FloatProperty<C>(4106, "SuspensionRestLength", &C::SuspensionRestLength, 0.05f),
				FloatProperty<C>(4107, "ThrottleInput", &C::ThrottleInput, -1.0f, 1.0f),
				FloatProperty<C>(4108, "BrakeInput", &C::BrakeInput, 0.0f, 1.0f),
				FloatProperty<C>(4109, "SteerInput", &C::SteerInput, -1.0f, 1.0f),
				BoolProperty<C>(4110, "Handbrake", &C::Handbrake),
				FloatProperty<C>(4111, "CurrentSpeed", &C::CurrentSpeed)
			};
			return d;
		}

		ComponentDescriptor MakeClothDescriptor()
		{
			using C = ClothComponent;
			auto d = BaseDescriptor<C>(ComponentIds::Cloth, "TomCat.Cloth", "Cloth");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(4200, "Enabled", &C::Enabled),
				IntProperty<C>(4201, "Columns", &C::Columns),
				IntProperty<C>(4202, "Rows", &C::Rows),
				FloatProperty<C>(4203, "Spacing", &C::Spacing, 0.02f),
				FloatProperty<C>(4204, "SleepDistance", &C::SleepDistance, 1.0f),
				IntProperty<C>(4205, "Substeps", &C::Substeps),
				IntProperty<C>(4206, "Iterations", &C::Iterations),
				Vector3Property<C>(4207, "Wind", &C::Wind)
			};
			return d;
		}

		ComponentDescriptor MakeSoftBodyDescriptor()
		{
			using C = SoftBodyComponent;
			auto d = BaseDescriptor<C>(ComponentIds::SoftBody, "TomCat.SoftBody", "Soft Body");
			d.ScriptAccessible = d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(4300, "Enabled", &C::Enabled),
				FloatProperty<C>(4301, "VolumeStiffness", &C::VolumeStiffness, 0.0f, 1.0f),
				FloatProperty<C>(4302, "Mass", &C::Mass, 0.1f),
				IntProperty<C>(4303, "Iterations", &C::Iterations),
				BoolProperty<C>(4304, "VolumeMode", &C::VolumeMode)
			};
			return d;
		}

		ComponentDescriptor MakeSceneInstanceAnchorDescriptor()
		{
			using C = SceneInstanceAnchor;
			auto d = BaseDescriptor<C>(ComponentIds::SceneInstanceAnchor, "TomCat.SceneInstanceAnchor", "Scene Instance Anchor");
			d.ScriptAccessible = true;
			d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(4400, "Enabled", &C::Enabled),
				AssetProperty<C>(4401, "TemplateScene", AssetType::Scene, &C::TemplateScene),
				StringProperty<C>(4402, "PlacementKey", &C::PlacementKey),
				BoolProperty<C>(4403, "AutoInstantiateOnStart", &C::AutoInstantiateOnStart),
				BoolProperty<C>(4404, "RestoreSavedState", &C::RestoreSavedState)
			};
			return d;
		}

		bool EncodeSplinePath(const ComponentDescriptor&, Entity entity,
			YAML::Emitter& output, std::string& error)
		{
			try
			{
				const auto& sp = entity.ReadComponent<SplinePathComponent>();
				output << YAML::BeginMap
					<< YAML::Key << "Enabled" << YAML::Value << sp.Enabled
					<< YAML::Key << "Interpolation" << YAML::Value << sp.Interpolation
					<< YAML::Key << "Closed" << YAML::Value << sp.Closed
					<< YAML::Key << "SubdivisionsPerSegment" << YAML::Value << sp.SubdivisionsPerSegment
					<< YAML::Key << "PublishToRuntimeBatch" << YAML::Value << sp.PublishToRuntimeBatch
					<< YAML::Key << "ShowInMinimap" << YAML::Value << sp.ShowInMinimap
					<< YAML::Key << "InstancerPrefab" << YAML::Value << static_cast<uint64_t>(sp.InstancerPrefab)
					<< YAML::Key << "GeneratorId" << YAML::Value << sp.GeneratorId
					<< YAML::Key << "Spacing" << YAML::Value << sp.Spacing
					<< YAML::Key << "LateralOffset" << YAML::Value << sp.LateralOffset
					<< YAML::Key << "AlignToTangent" << YAML::Value << sp.AlignToTangent
					<< YAML::Key << "Points" << YAML::Value << YAML::BeginSeq;
				for (const auto& pt : sp.Points)
				{
					output << YAML::BeginMap
						<< YAML::Key << "PointId" << YAML::Value << pt.PointId
						<< YAML::Key << "LocalPosition" << YAML::Value;
					EmitVector(output, pt.LocalPosition);
					output << YAML::Key << "InTangent" << YAML::Value;
					EmitVector(output, pt.InTangent);
					output << YAML::Key << "OutTangent" << YAML::Value;
					EmitVector(output, pt.OutTangent);
					output << YAML::Key << "Roll" << YAML::Value << pt.Roll
						<< YAML::EndMap;
				}
				output << YAML::EndSeq
					<< YAML::Key << "Events" << YAML::Value << YAML::BeginSeq;
				for (const auto& ev : sp.Events)
				{
					output << YAML::BeginMap
						<< YAML::Key << "EventId" << YAML::Value << ev.EventId
						<< YAML::Key << "Name" << YAML::Value << ev.Name
						<< YAML::Key << "Distance" << YAML::Value << ev.Distance
						<< YAML::Key << "Direction" << YAML::Value << ev.Direction
						<< YAML::Key << "TriggerOnce" << YAML::Value << ev.TriggerOnce
						<< YAML::EndMap;
				}
				output << YAML::EndSeq
					<< YAML::Key << "GeneratedEntities" << YAML::Value << YAML::BeginSeq;
				for (UUID id : sp.GeneratedEntities)
					output << static_cast<uint64_t>(id);
				output << YAML::EndSeq << YAML::EndMap;
				return output.good();
			}
			catch (const std::exception& ex)
			{
				error = ex.what();
				return false;
			}
		}

		bool DecodeSplinePath(const ComponentDescriptor&, Entity entity,
			const YAML::Node& node, std::string& error)
		{
			try
			{
				if (!node || !node.IsMap())
				{
					error = "SplinePath.Properties must be a map";
					return false;
				}
				SplinePathComponent sp;
				if (node["Enabled"]) sp.Enabled = node["Enabled"].as<bool>();
				if (node["Interpolation"]) sp.Interpolation = std::clamp(node["Interpolation"].as<int32_t>(), 0, 1);
				if (node["Closed"]) sp.Closed = node["Closed"].as<bool>();
				if (node["SubdivisionsPerSegment"]) sp.SubdivisionsPerSegment = std::clamp(node["SubdivisionsPerSegment"].as<uint32_t>(), 4u, 256u);
				if (node["PublishToRuntimeBatch"]) sp.PublishToRuntimeBatch = node["PublishToRuntimeBatch"].as<bool>();
				if (node["ShowInMinimap"]) sp.ShowInMinimap = node["ShowInMinimap"].as<bool>();
				if (node["InstancerPrefab"]) sp.InstancerPrefab = AssetHandle(node["InstancerPrefab"].as<uint64_t>());
				if (node["GeneratorId"]) sp.GeneratorId = node["GeneratorId"].as<std::string>();
				if (node["Spacing"]) sp.Spacing = std::max(0.05f, node["Spacing"].as<float>());
				if (node["LateralOffset"]) sp.LateralOffset = node["LateralOffset"].as<float>();
				if (node["AlignToTangent"]) sp.AlignToTangent = node["AlignToTangent"].as<bool>();

				if (const YAML::Node pts = node["Points"]; pts && pts.IsSequence())
				{
					for (const YAML::Node& p : pts)
					{
						SplinePathComponent::ControlPoint cp;
						if (p["PointId"]) cp.PointId = p["PointId"].as<uint64_t>();
						if (p["LocalPosition"]) cp.LocalPosition = ReadVector3(p["LocalPosition"]);
						if (p["InTangent"]) cp.InTangent = ReadVector3(p["InTangent"]);
						if (p["OutTangent"]) cp.OutTangent = ReadVector3(p["OutTangent"]);
						if (p["Roll"]) cp.Roll = p["Roll"].as<float>();
						sp.Points.push_back(cp);
					}
				}
				if (const YAML::Node evs = node["Events"]; evs && evs.IsSequence())
				{
					for (const YAML::Node& e : evs)
					{
						SplinePathComponent::EventMarker em;
						if (e["EventId"]) em.EventId = e["EventId"].as<uint64_t>();
						if (e["Name"]) em.Name = e["Name"].as<std::string>();
						if (e["Distance"]) em.Distance = std::max(0.0f, e["Distance"].as<float>());
						if (e["Direction"]) em.Direction = std::clamp(e["Direction"].as<int32_t>(), 0, 2);
						if (e["TriggerOnce"]) em.TriggerOnce = e["TriggerOnce"].as<bool>();
						sp.Events.push_back(std::move(em));
					}
				}
				if (const YAML::Node gen = node["GeneratedEntities"]; gen && gen.IsSequence())
				{
					for (const YAML::Node& g : gen)
						sp.GeneratedEntities.push_back(UUID(g.as<uint64_t>()));
				}
				entity.AddOrReplaceComponent<SplinePathComponent>(std::move(sp));
				return true;
			}
			catch (const std::exception& ex)
			{
				error = ex.what();
				return false;
			}
		}

		ComponentDescriptor MakeSplinePathDescriptor()
		{
			using C = SplinePathComponent;
			auto d = BaseDescriptor<C>(ComponentIds::SplinePath, "TomCat.SplinePath", "Spline Path");
			d.ScriptAccessible = true;
			d.UseGenericInspector = false;
			d.Encode = &EncodeSplinePath;
			d.Decode = &DecodeSplinePath;
			d.RemapEntityReferences = [](Entity entity, const EntityReferenceMapper& mapper, std::string& error)
			{
				auto& gen = entity.GetComponent<C>().GeneratedEntities;
				for (size_t i = 0; i < gen.size(); ++i)
				{
					uint64_t raw = static_cast<uint64_t>(gen[i]);
					if (!mapper(raw, "TomCat.SplinePath.GeneratedEntities[" + std::to_string(i) + "]", error))
						return false;
					gen[i] = UUID(raw);
				}
				return true;
			};
			d.Properties = {
				BoolProperty<C>(4500, "Enabled", &C::Enabled),
				IntProperty<C>(4501, "Interpolation", &C::Interpolation),
				BoolProperty<C>(4502, "Closed", &C::Closed),
				UIntProperty<C>(4503, "SubdivisionsPerSegment", &C::SubdivisionsPerSegment),
				BoolProperty<C>(4504, "PublishToRuntimeBatch", &C::PublishToRuntimeBatch),
				BoolProperty<C>(4505, "ShowInMinimap", &C::ShowInMinimap),
				AssetProperty<C>(4506, "InstancerPrefab", AssetType::Prefab, &C::InstancerPrefab),
				StringProperty<C>(4507, "GeneratorId", &C::GeneratorId),
				FloatProperty<C>(4508, "Spacing", &C::Spacing, 0.05f),
				FloatProperty<C>(4509, "LateralOffset", &C::LateralOffset),
				BoolProperty<C>(4510, "AlignToTangent", &C::AlignToTangent)
			};
			return d;
		}

		ComponentDescriptor MakePlayerInputDescriptor()
		{
			using C = PlayerInputComponent;
			auto d = BaseDescriptor<C>(ComponentIds::PlayerInput, "TomCat.PlayerInput", "Player Input");
			d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(5100, "Enabled", &C::Enabled),
				AssetProperty<C>(5101, "Actions", AssetType::InputActions, &C::Actions),
				Property(5102, "DefaultMap", PropertyKind::UInt64,
					[](Entity e) -> PropertyValue { return e.ReadComponent<C>().DefaultMap; },
					[](Entity e, const PropertyValue& value, std::string&) {
						e.GetComponent<C>().DefaultMap = std::get<uint64_t>(value);
						return true;
					}, false, uint64_t(0)),
				Property(5103, "PlayerSlot", PropertyKind::UInt32,
					[](Entity e) -> PropertyValue { return e.ReadComponent<C>().PlayerSlot; },
					[](Entity e, const PropertyValue& value, std::string& error) {
						auto slot = std::get<uint32_t>(value);
						if (slot >= 16) { error = "Player Slot must be between 0 and 15"; return false; }
						e.GetComponent<C>().PlayerSlot = slot;
						return true;
					}, false, uint32_t(0))
			};
			return d;
		}

		ComponentDescriptor MakeSplineFollowerDescriptor()
		{
			using C = SplineFollowerComponent;
			auto d = BaseDescriptor<C>(ComponentIds::SplineFollower, "TomCat.SplineFollower", "Spline Follower");
			d.ScriptAccessible = true;
			d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(4600, "Enabled", &C::Enabled),
				EntityRefProperty<C>(4601, "SplineEntity", &C::SplineEntity),
				StringProperty<C>(4602, "PlacementKey", &C::PlacementKey),
				FloatProperty<C>(4603, "Speed", &C::Speed, -200.0f, 200.0f),
				FloatProperty<C>(4604, "CurrentDistance", &C::CurrentDistance, 0.0f),
				FloatProperty<C>(4605, "LateralOffset", &C::LateralOffset),
				FloatProperty<C>(4606, "HeightOffset", &C::HeightOffset),
				BoolProperty<C>(4607, "Loop", &C::Loop),
				BoolProperty<C>(4608, "AlignRotation", &C::AlignRotation),
				BoolProperty<C>(4609, "AutoMove", &C::AutoMove)
			};
			return d;
		}

		ComponentDescriptor MakeMapAnchorDescriptor()
		{
			using C = MapAnchorComponent;
			auto d = BaseDescriptor<C>(ComponentIds::MapAnchor, "TomCat.MapAnchor", "Map Anchor");
			d.ScriptAccessible = true;
			d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(4700, "Enabled", &C::Enabled),
				IntProperty<C>(4701, "ProjectionPlane", &C::ProjectionPlane),
				IntProperty<C>(4702, "CalibrationMode", &C::CalibrationMode),
				Vector2Property<C>(4703, "WorldPointA", &C::WorldPointA),
				Vector2Property<C>(4704, "MapUVA", &C::MapUVA),
				Vector2Property<C>(4705, "WorldPointB", &C::WorldPointB),
				Vector2Property<C>(4706, "MapUVB", &C::MapUVB),
				Vector2Property<C>(4707, "WorldPointC", &C::WorldPointC),
				Vector2Property<C>(4708, "MapUVC", &C::MapUVC)
			};
			return d;
		}

		ComponentDescriptor MakeMapMarkerDescriptor()
		{
			using C = MapMarkerComponent;
			auto d = BaseDescriptor<C>(ComponentIds::MapMarker, "TomCat.MapMarker", "Map Marker");
			d.ScriptAccessible = true;
			d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(4800, "Enabled", &C::Enabled),
				UIntProperty<C>(4801, "IconId", &C::IconId),
				ColorProperty<C>(4802, "Color", &C::Color),
				FloatProperty<C>(4803, "IconSize", &C::IconSize, 2.0f, 128.0f),
				BoolProperty<C>(4804, "ClampToEdge", &C::ClampToEdge),
				BoolProperty<C>(4805, "FollowEntityHeading", &C::FollowEntityHeading)
			};
			return d;
		}

		ComponentDescriptor MakeUIMapViewDescriptor()
		{
			using C = UIMapViewComponent;
			auto d = BaseDescriptor<C>(ComponentIds::UIMapView, "TomCat.UIMapView", "UI Map View");
			d.ScriptAccessible = true;
			d.UseGenericInspector = true;
			d.Properties = {
				BoolProperty<C>(4900, "Enabled", &C::Enabled),
				AssetProperty<C>(4901, "MapTexture", AssetType::Texture2D, &C::MapTexture),
				EntityRefProperty<C>(4902, "FollowTargetEntity", &C::FollowTargetEntity),
				EntityRefProperty<C>(4903, "AnchorEntity", &C::AnchorEntity),
				FloatProperty<C>(4904, "PixelsPerMeter", &C::PixelsPerMeter, 0.1f, 200.0f),
				BoolProperty<C>(4905, "RotateWithTarget", &C::RotateWithTarget),
				BoolProperty<C>(4906, "ShowSplineRoute", &C::ShowSplineRoute),
				BoolProperty<C>(4907, "ShowEdgeIndicators", &C::ShowEdgeIndicators),
				FloatProperty<C>(4908, "MarkerHitRadius", &C::MarkerHitRadius, 2.0f, 128.0f),
				ColorProperty<C>(4909, "BackgroundColor", &C::BackgroundColor),
				ColorProperty<C>(4910, "RouteColor", &C::RouteColor),
				ColorProperty<C>(4911, "BorderColor", &C::BorderColor)
			};
			return d;
		}

	}

	std::vector<ComponentDescriptor> MakeBuiltInComponentDescriptors()
	{
		std::vector<ComponentDescriptor> result;
		result.reserve(21);
		result.emplace_back(MakeIDDescriptor());
		result.emplace_back(MakeTagDescriptor());
		result.emplace_back(MakeEntityMetadataDescriptor());
		result.emplace_back(MakeTransformDescriptor());
		result.emplace_back(MakeCameraDescriptor());
		result.emplace_back(MakeSpriteRendererDescriptor());
		result.emplace_back(MakeMeshDescriptor());
        result.emplace_back(MakeLight3DDescriptor());
        result.emplace_back(MakeParticle3DDescriptor());
        result.emplace_back(MakeTrailRenderer3DDescriptor());
        result.emplace_back(MakeSkinnedDescriptor());result.emplace_back(MakeAnimator3DDescriptor());result.emplace_back(MakeBoneAttachmentDescriptor());
        result.emplace_back(MakeEnvironment3DDescriptor());
		result.emplace_back(MakeAnimatorDescriptor());
		result.emplace_back(MakeParticleSystemDescriptor());
		result.emplace_back(MakeSpriteAnimatorDescriptor());
		result.emplace_back(MakeLineRendererDescriptor());
		result.emplace_back(MakeCSharpScriptsDescriptor());
		result.emplace_back(MakeAudioSourceDescriptor());
		result.emplace_back(MakeAudioListenerDescriptor());
		result.emplace_back(MakeRigidbodyDescriptor());
		result.emplace_back(MakeBoxColliderDescriptor());
		result.emplace_back(MakeCircleColliderDescriptor());
		result.emplace_back(MakeDistanceJointDescriptor());
		result.emplace_back(MakeRevoluteJointDescriptor());
		result.emplace_back(MakeWeldJointDescriptor());
		result.emplace_back(MakeEditorVisibilityDescriptor());
		result.emplace_back(MakeTilemap2DDescriptor());
		result.emplace_back(MakeParticleSystem2DDescriptor());
		result.emplace_back(MakeLight2DDescriptor());
		result.emplace_back(MakeGrid2DDescriptor());
		result.emplace_back(MakeTilemapRenderer2DDescriptor());
		result.emplace_back(MakeTilemapCollider2DDescriptor());
		result.emplace_back(MakePostProcess2DDescriptor());
		result.emplace_back(MakePixelPerfectCamera2DDescriptor());
		result.emplace_back(MakeBrain());
		result.emplace_back(MakeVirtualCamera());
		result.emplace_back(MakeTimelineDirector());
		result.emplace_back(MakeRigidbody3DDescriptor());
		result.emplace_back(MakeBoxCollider3DDescriptor());
		result.emplace_back(MakeSphereCollider3DDescriptor());
		result.emplace_back(MakeCapsuleCollider3DDescriptor());
		result.emplace_back(MakeMeshCollider3DDescriptor());
        result.emplace_back(MakeTerrainDescriptor());
        result.emplace_back(MakeTerrainColliderDescriptor());
        result.emplace_back(MakeLightProbeVolumeDescriptor());
        result.emplace_back(MakeDistantProxyDescriptor());
        result.emplace_back(MakeFoliageDescriptor());
		result.emplace_back(MakeCharacterController3DDescriptor());
		result.emplace_back(MakeFixedJoint3DDescriptor());
		result.emplace_back(MakeHingeJoint3DDescriptor());
		result.emplace_back(MakeDistanceJoint3DDescriptor());
		result.emplace_back(MakeBallSocketJoint3DDescriptor());
		result.emplace_back(MakeReflectionProbeDescriptor());
		result.emplace_back(MakeDecalDescriptor());
		result.emplace_back(MakeWaterSurfaceDescriptor());
		result.emplace_back(MakeVolumetricFogDescriptor());
		result.emplace_back(MakePortalRoomDescriptor());
		result.emplace_back(MakePortalDescriptor());
		result.emplace_back(MakeRagdollDescriptor());
		result.emplace_back(MakeVehicleDescriptor());
		result.emplace_back(MakeClothDescriptor());
		result.emplace_back(MakeSoftBodyDescriptor());
		result.emplace_back(MakeSceneInstanceAnchorDescriptor());
		result.emplace_back(MakeSplinePathDescriptor());
		result.emplace_back(MakePlayerInputDescriptor());
		result.emplace_back(MakeSplineFollowerDescriptor());
		result.emplace_back(MakeMapAnchorDescriptor());
		result.emplace_back(MakeMapMarkerDescriptor());
		result.emplace_back(MakeUIMapViewDescriptor());
		return result;
	}

}
