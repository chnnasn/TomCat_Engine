#pragma once

#include "TomCat/Asset/Asset.h"
#include "TomCat/Asset/SkeletonArtifact.h"
#include "AnimatorCore.h"
#include "Cinematics.h"
#include "ParticleCore.h"
#include "SceneCamera.h"
#include "TomCat/Core/UUID.h"
#include "TomCat/Math/Math.h"
#include "TomCat/Renderer/Texture.h"
#include "TomCat/Scripting/ScriptField.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>


#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/quaternion.hpp>



namespace TomCat {

	class Mesh;
	class Model;
	struct PBRMaterial3D;
	struct SkeletonArtifact;
	struct TerrainRenderState;
	struct AvatarRuntimeCache;
    // One open surface. Data is the baked grid used by rendering and collision.
    // Its editable non-negative height samples live beside the mesh in the project.
    struct Terrain {
        bool Enabled=true;
        AssetHandle Data{0}, Albedo{0};
        AssetHandle Weights0{0}, Weights1{0}, LayerColors{0}, LayerNormalsRoughness{0};
        bool DynamicLOD = false;
        float PixelError = 2.0f;
        std::shared_ptr<TerrainRenderState> RenderState;
        bool CastShadows=true, ReceiveShadows=true;
        bool ContributeGI=true, ReceiveLightmap=false;
        int32_t LightmapIndex=-1;
        glm::vec4 LightmapScaleOffset{1.0f, 1.0f, 0.0f, 0.0f};
        Ref<Texture2D> LightmapTexture;
        std::shared_ptr<void> MeshLease, TextureLease;
        AssetHandle LeasedData{0}, LeasedTexture{0};
    };

    struct TerrainCollider {
        bool Enabled=true;
        bool IsTrigger=false;
        uint16_t CollisionLayer=1, CollisionMask=0xffff;
        float Friction=.6f, Restitution=0;
    };

	struct MeshComponent
	{
		bool Enabled = true;
		AssetHandle MeshHandle = AssetHandle(0);
		AssetHandle AlbedoHandle = AssetHandle(0);
		glm::vec4 Color{ 1.0f };
		bool UseTexture = false;
		int32_t PrimitiveType = 0; // None=0, Cube=1, Quad (legacy Plane)=2, Sphere=3, Capsule=4, Cylinder=5, Plane=6
		float Metallic = 0.0f;
		float Roughness = 0.5f;
		float AmbientOcclusion = 1.0f;
		glm::vec4 Emission{ 0.0f, 0.0f, 0.0f, 1.0f };
		float EmissionIntensity = 0.0f;
		bool CastShadows = true;
		bool ReceiveShadows = true;
		bool ContributeGI = true;
		bool ReceiveLightmap = false;
		int32_t LightmapIndex = -1;
		glm::vec4 LightmapScaleOffset{ 1.0f, 1.0f, 0.0f, 0.0f };
		AssetHandle LightmapAtlasHandle = AssetHandle(0);
		Ref<Texture2D> LightmapTexture;
        std::vector<AssetHandle> MaterialSlots, ResolvedMaterialSlots;
        std::vector<Ref<PBRMaterial3D>> ResolvedMaterials, InstanceMaterials;
        Ref<PBRMaterial3D> SlotMaterial(size_t index) const {
            if(index<InstanceMaterials.size() && InstanceMaterials[index]) return InstanceMaterials[index];
            return index<ResolvedMaterials.size()?ResolvedMaterials[index]:nullptr;
        }
        uint64_t MaterialOverrideRevision=~uint64_t(0);
        uint64_t MaterialRevision=~uint64_t(0), MaterialTextureRevision=~uint64_t(0);
		Ref<Mesh> MeshAsset;
		Ref<Texture2D> AlbedoTexture;
		Ref<TomCat::Model> Model;
		AssetHandle ResolvedAlbedoHandle = AssetHandle(0);
		uint64_t AlbedoImportRevision = ~uint64_t(0);
		AssetHandle ResolvedHandle = AssetHandle(0);
		int32_t ResolvedPrimitive = -1;
		uint64_t ImportRevision = ~uint64_t(0);
		// Blend Shapes / Morph Target weights (driven by animation, Inspector, or C#)
		std::vector<float> MorphWeights;
		// Runtime evaluated deformed submeshes (non-serialized)
		std::vector<Ref<Mesh>> MorphedSubmeshes;
		uint64_t AppliedMorphHash = 0;
		const TomCat::Model* AppliedMorphModel = nullptr;
		uint32_t ActiveMorphTargets = 0;
		bool SetMorphWeight(size_t index, float weight) {
			if (index >= 256 || !std::isfinite(weight)) return false;
			if (MorphWeights.size() <= index) MorphWeights.resize(index + 1, 0.0f);
			MorphWeights[index] = std::clamp(weight, 0.0f, 1.0f);
			return true;
		}
	};

    struct SkinnedMeshComponent : MeshComponent {
        AssetHandle Skeleton{0};
        float BoundsPadding=1;
        Ref<std::vector<glm::mat4>> Palette;
        std::vector<glm::mat4> Bones;
        AssetHandle CheckedSkeleton{0}, SkeletonOwner{0};
        uint64_t SkeletonRevision=~uint64_t(0);
    };
    enum class AnimationLODTier : uint8_t
    {
        Full = 0,        // 0..10m: 60 Hz, full IK
        Reduced30Hz = 1, // 10..25m: 30 Hz, simplified IK (FootPlacement only)
        Low15Hz = 2,     // 25..50m: 15 Hz, disable non-essential IK
        Distant10Hz = 3  // >50m: 7.5 Hz, disable all IK
    };

    // Per-animator reusable pose buffers and compiled skeleton bindings.
    // Eliminates steady-state heap allocations and per-frame hash-map lookups.
    struct AnimationScratchBuffer
    {
        struct ResolvedClipEntry
        {
            const SkeletonArtifact* Rig = nullptr;
            Ref<const SkeletonArtifact> ExternalOwner;
            int ClipIndex = -1;
            bool External = false;
            bool Valid = false;
        };
        struct FootContact
        {
            glm::vec3 Point{ 0.0f }, Normal{ 0.0f, 1.0f, 0.0f };
            float Drop = 0.0f;
            bool Valid = false;
            bool Evaluated = false;
        };
        struct PendingFootQuery
        {
            int32_t NodeIndex = -1;
            int32_t PartnerIndex = -1;
            glm::vec3 AnkleWorld{ 0.0f };
            glm::vec3 HipWorld{ 0.0f };
            glm::vec3 KneeWorld{ 0.0f };
            float Weight = 0.0f;
        };

        std::vector<BonePose> BasePose;
        std::vector<BonePose> BlendPose;
        std::vector<BonePose> TransitionPose;
        std::vector<BonePose> OverlayPose;
        std::vector<BonePose> ReferencePose;
        std::vector<BonePose> ShotPose;
        std::vector<BonePose> DirectedA;
        std::vector<BonePose> DirectedB;
        std::vector<BonePose> RootA;
        std::vector<BonePose> RootB;
        std::array<std::vector<BonePose>, 10> BlendTreeScratch;

        // Contiguous Pose Graph evaluation state (indexed by compiled node index).
        std::vector<std::vector<BonePose>> GraphPoses;
        std::vector<uint32_t> GraphUses;
        std::vector<uint8_t> GraphInvalid;
        std::vector<FootContact> Contacts;
        std::vector<PendingFootQuery> PendingFootQueries;
        std::vector<glm::vec3> PreResolvedTargets;
        std::vector<uint8_t> PreResolvedTargetValid;
        int32_t PausedNodeIndex = -1;
        glm::mat4 CachedWorld{ 1.0f };
        glm::mat4 CachedInverseWorld{ 1.0f };
        bool CachedWorldValid = false;

        // Compile-time bound clip indices for the active (Graph, Rig, MeshHandle).
        const CompiledAnimatorGraph* BoundGraph = nullptr;
        const SkeletonArtifact* BoundRig = nullptr;
        AssetHandle BoundMeshHandle{ 0 };
        uint64_t BoundImportRevision = ~uint64_t(0);
        std::vector<ResolvedClipEntry> PoseNodeClips;
        std::vector<std::array<ResolvedClipEntry, 32>> BlendTreeChildClips;
        std::vector<ResolvedClipEntry> StateClips;
        std::vector<int32_t> BoneOverrideIndices;
        uint64_t BoneOverrideRigGeneration = 0;

        void InvalidateBindings()
        {
            BoundGraph = nullptr;
            BoundRig = nullptr;
            BoundImportRevision = ~uint64_t(0);
            PoseNodeClips.clear();
            BlendTreeChildClips.clear();
            StateClips.clear();
        }
    };

    struct Animator3DComponent {
        bool Enabled=true,Playing=true,Loop=true,AlwaysUpdate=false,EnableAnimationLOD=false,EnableHumanoidRetargeting=false;
        std::string AvatarMapping;
        std::shared_ptr<AvatarRuntimeCache> AvatarCache;
        float Speed=1,BlendDuration=0;
        AssetHandle Clip{0};
        std::string ClipName;
        AssetHandle ControllerHandle{0};
        struct OverlayLayer {
            AssetHandle Clip{0};
            std::string ClipName;
            std::string MaskRootBone;
            float Weight = 0.0f;
            float Speed = 1.0f;
            float Time = 0.0f;
            bool Loop = true;
            Ref<const SkeletonArtifact> ExternalSkeleton;
            AssetHandle CheckedClip{0}, ClipOwner{0};
            uint64_t ClipRevision = ~uint64_t(0);
            std::string ResolvedClipName;
        };
        struct BoneOverride {
            std::string BoneName;
            glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
            float Weight = 1.0f;
            bool Additive = true;
        };
        struct State {
            const Model* ModelIdentity=nullptr;
            const SkeletonArtifact* CurrentRig=nullptr;
            AssetHandle CheckedClip{0},ClipOwner{0};
            Ref<const SkeletonArtifact> ExternalSkeleton;
            Ref<const SkeletonArtifact> PreviousSkeleton;
            std::string ResolvedClipName;
            uint64_t ClipRevision=~uint64_t(0);
            int Current=-1,Previous=-1;
            float Time=0,PreviousTime=0,BlendTime=0;
            uint64_t Restart=0,AppliedRestart=0;
            uint64_t PoseRevision=1,EvaluatedPoseRevision=0;
            uint32_t PoseEvaluations=0;
            AnimatorGraphInstance Graph;
            AssetHandle BoundController{0};
            uint64_t ControllerRevision=~uint64_t(0);
            OverlayLayer Overlay;
            std::vector<BoneOverride> BoneOverrides;
            AnimationScratchBuffer Scratch;
            AnimationLODTier CurrentLODTier = AnimationLODTier::Full;
            float LODAccumulator = 0.0f;
        } Runtime;
    };
    struct BoneAttachmentComponent {
        bool Enabled=true;
        UUID Target{0};
        std::string Bone;
        glm::vec3 Offset{0}, Rotation{0}, Scale{1};
    };

	struct Light3D
	{
		bool Enabled = true;
		int32_t Type = 0; // Directional, Point, Spot; local +Z is the light direction.
		glm::vec4 Color{ 1.0f };
		float Intensity = 3.0f;
		float Range = 10.0f;
		float InnerAngle = 20.0f;
		float OuterAngle = 30.0f;
		bool CastShadows = true;
		float ShadowBias = 0.002f;
		float ShadowExtent = 30.0f;
	};

	struct Environment3D
	{
		bool Enabled = true;
		bool ShowSky = true;
		AssetHandle Panorama = AssetHandle(0);
		glm::vec4 SkyColor{ 0.3f, 0.5f, 0.8f, 1.0f };
		glm::vec4 GroundColor{ 0.08f, 0.07f, 0.06f, 1.0f };
		float Intensity = 1.0f;
		float AmbientIntensity = 0.3f;
		float Rotation = 0.0f; // Degrees about world Y.
		float Exposure = 1.0f;
		float BloomStrength = 0.06f;
		float AOStrength = 0.8f;
		int32_t RenderQuality = 0;
		bool FogEnabled = false;
		glm::vec4 FogColor{ 0.55f, 0.62f, 0.72f, 1.0f };
		float FogStart = 20.0f;
		float FogEnd = 100.0f;
		bool OutlineEnabled = false;
		glm::vec4 OutlineColor{ 0.05f, 0.05f, 0.08f, 1.0f };
		float OutlineThickness = 1.0f;
		float OutlineDepthSensitivity = 0.8f;
		float OutlineNormalSensitivity = 0.45f;
		bool RealtimeGIEnabled = false;
		float RealtimeGIIntensity = 1.0f;
		// 0 = FXAA (default), 1 = TAA, 2 = TSR (TAA + contrast-adaptive sharpening)
		int32_t AntiAliasingMode = 0;
		float TemporalBlend = 0.90f;
		float Sharpness = 0.35f;
		std::string LightmapDataPath;
	};

	struct LightProbeVolume
	{
		bool Enabled = true;
		glm::vec3 Extents{ 10.0f, 5.0f, 10.0f };
		int32_t ResolutionX = 4;
		int32_t ResolutionY = 2;
		int32_t ResolutionZ = 4;
		float BlendDistance = 1.0f;
		float Intensity = 1.0f;
		int32_t Priority = 0;

		// Runtime baked L2 Spherical Harmonics (9 RGB coefficients per grid probe).
		std::vector<std::array<glm::vec3, 9>> BakedSH;
		uint64_t BakedRevision = 0;
	};

	struct DistantProxy
	{
		bool Enabled = true;
		AssetHandle ProxyMeshHandle = AssetHandle(0);
		AssetHandle ProxyMaterialHandle = AssetHandle(0);
		glm::vec4 ProxyColor{ 1.0f };
		float ProxyStartDistance = 60.0f;
		float FadeRange = 8.0f;
		bool HideChildrenWhenProxied = true;
		AssetHandle SourceScene{0};
		std::vector<UUID> RuntimeSources;
		std::shared_ptr<void> ProxyLease;
		bool Observed = false;
		bool DetailWasReady = false;

		// Runtime state (non-persisted).
		Ref<Mesh> RuntimeProxyMesh;
		Ref<TomCat::Model> RuntimeProxyModel;
		Ref<PBRMaterial3D> RuntimeProxyMaterial;
		AssetHandle ResolvedProxyMesh = AssetHandle(0);
		uint64_t ProxyImportRevision = ~uint64_t(0);
		bool ActiveInLastFrame = false;
	};

	struct FoliageInstance
	{
		glm::vec3 Position{ 0.0f };
		float Yaw = 0.0f;
		float Scale = 1.0f;
		float Phase = 0.0f;
	};

	struct FoliageComponent
	{
		bool Enabled = true;
		AssetHandle MeshHandle = AssetHandle(0);
		int32_t PrimitiveType = 1; // Defaults to Cube/Quad/Cylinder or custom Mesh
		AssetHandle AlbedoHandle = AssetHandle(0);
		AssetHandle MaterialHandle = AssetHandle(0);
		glm::vec4 Color{ 0.35f, 0.65f, 0.28f, 1.0f };
		bool CastShadows = true;
		bool ReceiveShadows = true;
		float CullDistance = 120.0f;
		float FadeStart = 90.0f;
		float WindStrength = 0.15f;
		float WindSpeed = 1.6f;
		glm::vec3 WindDirection{ 1.0f, 0.0f, 0.35f };
		int32_t ScatterSeed = 1337;
		float Density = 0.25f;
		float MinSlopeDegrees = 0.0f;
		float MaxSlopeDegrees = 35.0f;
		float MinHeight = 0.0f;
		float MaxHeight = 1000.0f;
		float MinScale = 0.75f;
		float MaxScale = 1.35f;
		std::string EncodedInstances;

		// Runtime instance list and resolved GPU assets.
		std::vector<FoliageInstance> Instances;
		bool InstancesDirtyFromEncoded = true;
		Ref<Mesh> MeshAsset;
		Ref<TomCat::Model> ModelAsset;
		Ref<Texture2D> AlbedoTexture;
		Ref<PBRMaterial3D> MaterialAsset;
		AssetHandle ResolvedMeshHandle = AssetHandle(0);
		int32_t ResolvedPrimitive = -1;
		uint64_t ImportRevision = ~uint64_t(0);
		uint32_t VisibleInLastFrame = 0;

		void SyncEncodedFromInstances();
		void EnsureInstancesDecoded();
	};
	

	struct ID
	{
		UUID id;

		ID() = default;
		ID(const ID&) = default;
		ID(const UUID& uuid)
			: id(uuid) {}
	};

	struct Tag
	{
		std::string _Tag;
		// Gameplay activation. The persisted property is still named "Visible" for
		// Scene 9-11 compatibility, but its runtime meaning has always matched
		// Unity-style ActiveSelf.
		bool ActiveSelf = true;

		Tag() = default;
		Tag(const Tag&) = default;
		Tag(const std::string& tag)
			: _Tag(tag) {
		}
	};


	struct Transform
	{
		// World-space transform.
		glm::vec3 _Translation{ 0.0f, 0.0f, 0.0f };
		glm::vec3 _Rotation{ 0.0f, 0.0f, 0.0f };
		glm::vec3 _Scale{ 1.0f, 1.0f, 1.0f };

		// Local transform relative to the direct parent.
		glm::vec3 _LocalTranslation{ 0.0f, 0.0f, 0.0f };
		glm::vec3 _LocalRotation{ 0.0f, 0.0f, 0.0f };
		glm::vec3 _LocalScale{ 1.0f, 1.0f, 1.0f };

		Transform() = default;
		Transform(const Transform&) = default;
		Transform(const glm::vec3& translation)
			: _Translation(translation), _LocalTranslation(translation) {
		}

		glm::mat4 GetTransform() const
		{
			return Math::ComposeTransform(_Translation, _Rotation, _Scale);
		}

		glm::mat4 GetLocalTransform() const
		{
			return Math::ComposeTransform(_LocalTranslation, _LocalRotation, _LocalScale);
		}

		bool SetTransform(const glm::mat4& transform)
		{
			return Math::DecomposeTransform(transform, _Translation, _Rotation, _Scale);
		}

		bool SetLocalTransform(const glm::mat4& transform)
		{
			return Math::DecomposeTransform(transform, _LocalTranslation, _LocalRotation, _LocalScale);
		}

	};

	struct SpriteRenderer
	{
		bool Enabled = true;
		glm::vec4 _Color{ 1.0f, 1.0f, 1.0f, 1.0f };
		AssetHandle SpriteHandle = AssetHandle(0);
		AssetHandle NormalMap = AssetHandle(0);
        AssetHandle MaterialHandle = AssetHandle(0);
        bool CastShadows = false;
        // Runtime-only resolved sprite. SpriteHandle is the serialized source of truth.
		Ref<Texture2D> Sprite;
		// Editor animation preview uses a runtime-only handle so scrubbing never
		// mutates the serialized SpriteHandle (and therefore cannot leak into Save).
		bool RuntimeSpriteOverrideActive = false;
		AssetHandle RuntimeSpriteOverrideHandle = AssetHandle(0);
		float TilingFactor = 1.0f;
		// Render-time UV mirroring. Unlike a negative Transform scale it never
		// propagates to child entities, so attached bars and effects keep their
		// orientation while the sprite itself faces the other way.
		bool FlipX = false;
		bool FlipY = false;
		// Lower layers/orders are submitted first. Numeric layer identities stay
		// stable if an editor-facing display name is renamed later.
		int32_t SortingLayer = 0;
		int32_t OrderInLayer = 0;

		SpriteRenderer() = default;
		SpriteRenderer(const SpriteRenderer&) = default;
		SpriteRenderer(const glm::vec4& color)
			: _Color(color) {
		}
	};

	// Authoring-only Scene visibility. This optional component is added only when
	// an Entity is hidden in the Editor; runtime systems deliberately ignore it.
	// Keeping this state separate from Tag::ActiveSelf lets authors hide a subtree
	// without disabling scripts, rendering in Game view, audio, or physics.
	struct EditorVisibility
	{
		bool Hidden = true;
	};

	struct SpriteAnimationFrame
	{
		// Stable source/sub-asset identity. Paths never enter animation data.
		AssetHandle SpriteHandle = AssetHandle(0);
		float DurationSeconds = 1.0f / 12.0f;
	};

	struct SpriteAnimationClip
	{
		std::string Name = "Default";
		bool Loop = true;
		std::vector<SpriteAnimationFrame> Frames;
		uint64_t EntryId = 0;
	};

	struct SpriteAnimator
	{
		static constexpr uint32_t InvalidClipIndex = 0xffffffffu;

		bool Enabled = true;
		// Optional external graph. At runtime the controller and its referenced
		// Animation Clip assets replace the embedded authoring snapshot below.
		AssetHandle ControllerHandle = AssetHandle(0);
		bool PlayOnStart = true;
		// Empty selects the first clip. Names are unique inside one Animator.
		std::string InitialClip;
		float Speed = 1.0f;
		std::vector<SpriteAnimationClip> Clips;
		// Empty States preserves V1 direct-clip playback exactly. A state machine
		// reuses Clips as its immutable frame sources.
		std::string InitialState;
		std::vector<AnimatorParameter> Parameters;
		std::vector<AnimatorState> States;
		std::vector<AnimatorTransition> Transitions;

		// Shared AnimatorCore runtime instance (transient, never serialized).
		AnimatorGraphInstance RuntimeGraph;

		// Transient playback state mirrored from RuntimeGraph; never serialized.
		uint32_t RuntimeClipIndex = InvalidClipIndex;
		uint32_t RuntimeFrameIndex = 0;
		double RuntimeFrameElapsed = 0.0;
		bool RuntimePlaying = false;
		bool RuntimeInitialized = false;
		uint32_t RuntimeStateIndex = InvalidClipIndex;
		double RuntimeStateElapsed = 0.0;
	};

	// Unified Animator component (Sprite or Skeletal target bound to the same Entity).
	struct MontagePlayer;
	struct AnimatorComponent
	{
		bool Enabled = true;
		AnimatorTargetKind BindingKind = AnimatorTargetKind::Sprite;
		AssetHandle ControllerHandle = AssetHandle(0);
		AnimatorMotionRef DefaultMotion;
		bool PlayOnStart = true;
		float Speed = 1.0f;
		AnimatorLoopOverride LoopOverride = AnimatorLoopOverride::Inherit;
		std::vector<AnimatorClipOverride> ClipOverrides;

		// Skeletal-only authoring settings (retained on mode switch; ignored on Sprite).
		bool AlwaysUpdate = false;
		bool EnableAnimationLOD = false;
		bool RootMotion = false;
		int32_t RootBone = 0;
		int32_t RootMotionTarget = 0; // 0 local transform, 1 character, 2 managed receiver
		float BlendDuration = 0.0f;

		// Embedded Sprite clips/graph retained when migrated from legacy embedded SpriteAnimator.
		std::vector<SpriteAnimationClip> EmbeddedClips;
		std::string EmbeddedInitialState;
		std::vector<AnimatorParameter> EmbeddedParameters;
		std::vector<AnimatorState> EmbeddedStates;
		std::vector<AnimatorTransition> EmbeddedTransitions;

		struct State
		{
			AnimatorGraphInstance Graph;
			AssetHandle BoundController = AssetHandle(0);
			uint64_t BoundControllerRevision = ~uint64_t(0);
			uint64_t BoundDependencyRevision = ~uint64_t(0);
			// Hydrated Sprite clips when using an external Sprite Controller asset.
			std::vector<SpriteAnimationClip> HydratedSpriteClips;
			std::unordered_map<uint64_t, uint32_t> HydratedClipHandleToIndex;
			uint32_t CurrentFrameIndex = 0;
			double CurrentFrameElapsed = 0.0;

			// Skeletal adapter runtime cache (never serialized).
			const Model* ModelIdentity = nullptr;
			const SkeletonArtifact* CurrentRig = nullptr;
			AssetHandle CheckedClip{ 0 };
			AssetHandle ClipOwner{ 0 };
			Ref<const SkeletonArtifact> ExternalSkeleton;
			Ref<const SkeletonArtifact> PreviousSkeleton;
			std::string ResolvedClipName;
			uint64_t ClipRevision = ~uint64_t(0);
			int Current = -1;
			int Previous = -1;
			float Time = 0.0f;
			float PreviousTime = 0.0f;
			float BlendTime = 0.0f;
			uint64_t Restart = 0;
			uint64_t AppliedRestart = 0;
			DirectedAnimation Directed;
			Ref<MontagePlayer> Montage;
			int ExtractBone=-1;
			struct MotionSnapshot {
				uint64_t StepId = 0;
				glm::vec3 Requested{0}, Actual{0};
				glm::quat Rotation{1,0,0,0};
				std::string Status;
				bool Prepared = false;
			} Motion;
			struct LayerState {
				double Time = 0;
				bool Trigger = false;
				uint64_t Platform = 0;
				glm::vec3 Anchor{0}, Origin{0};
				int Root = -1, Middle = -1, Tip = -1;
				std::vector<uint16_t> Mask;
				std::vector<float> BoneWeights;
				bool InvalidMask = false;
				Ref<AnimatorGraphInstance> Machine;
			};
			// Contiguous per-node layer state indexed directly by CompiledAnimatorGraph::PoseProgram index.
			std::vector<LayerState> Layers;
			float IKResidual = 0;
			AnimationScratchBuffer Scratch;
			AnimationLODTier CurrentLODTier = AnimationLODTier::Full;
			float LODAccumulator = 0.0f;


			uint64_t PoseRevision = 1;
			uint64_t EvaluatedPoseRevision = 0;
			uint32_t PoseEvaluations = 0;
			bool DirectSkeletalOverrideActive = false;
			AssetHandle DirectSkeletalClip{ 0 };
			std::string DirectSkeletalClipName;
			Animator3DComponent::OverlayLayer Overlay;
			std::vector<Animator3DComponent::BoneOverride> BoneOverrides;
		} Runtime;
	};

	// Stable scene data used by the editor to choose an Entity icon. Entity is the
	// Unity-style default; Automatic may be selected explicitly to resolve from the
	// current components.
	enum class EntityIconMode : uint8_t
	{
		Automatic = 0,
		Entity,
		Camera,
		Sprite,
		Rigidbody2D,
		Collider2D
	};

	// Project-defined gameplay identity shared by every Entity, including entities
	// that currently have no renderer or collider. Layer is a stable 0-based slot;
	// the project's Physics2DSettings decides which entity layers may interact.
	struct EntityMetadata
	{
		std::string GameplayTag = "Untagged";
		uint8_t Layer = 0;
		EntityIconMode HierarchyIcon = EntityIconMode::Entity;

		EntityMetadata() = default;
		EntityMetadata(const EntityMetadata&) = default;
	};

	struct LineRenderer
	{
		bool Enabled = true;
		glm::vec4 _Color{ 1.0f, 1.0f, 1.0f, 1.0f };
		glm::vec3 Start{ -0.5f, 0.0f, 0.0f };
		glm::vec3 End{ 0.5f, 0.0f, 0.0f };
		float Width = 1.0f;
		bool WorldSpace = false;
		std::vector<glm::vec3> Points;

		LineRenderer() = default;
		LineRenderer(const LineRenderer&) = default;
		LineRenderer(const glm::vec4& color)
			: _Color(color) {
		}
	};

	// Per-cell collision authoring. Cells default to None so legacy scenes keep
	// rendering identically until a TilemapCollider2D opts the tilemap in.
	enum class TilemapCollisionMode2D : int32_t
	{
		None = 0,
		Solid,
		// Stored for v1 but never merged into fixtures: one-way platforms need a
		// pre-solve contact filter the 2D contact pipeline does not expose yet.
		OneWay
	};

	// A sparse authoring grid. Each occupied coordinate owns one stable Sprite
	// reference, so atlased sub-sprites work without introducing a second asset
	// identity system. Cells are kept in deterministic row-major order by the
	// Tilemap2D authoring helpers.
	struct TilemapCell
	{
		glm::ivec2 Coordinate{ 0, 0 };
		AssetHandle SpriteHandle = AssetHandle(0);
		glm::vec4 Tint{ 1.0f };
		bool FlipX = false;
		bool FlipY = false;
		int32_t RotationQuarterTurns = 0;
		// Collision is authored per cell, not per sprite, because the same
		// sprite can be a wall in one scene and decoration in another.
		TilemapCollisionMode2D Collision = TilemapCollisionMode2D::None;
	};

	enum class GridCellLayout2D : int32_t
	{
		Rectangle = 0,
		Isometric,
		IsometricZAsY,
		Hexagon, // pointed top, staggered rows (serialized value 3)
		HexagonFlatTop // staggered columns
	};

	enum class GridCellSwizzle2D : int32_t
	{
		XYZ = 0,
		XZY,
		YXZ,
		YZX,
		ZXY,
		ZYX
	};

	// Unity-style layout owner. Tilemaps normally live below an Entity carrying
	// this component. Tilemap2D keeps its original CellSize/CellGap fields so old
	// scenes continue to load and render when no Grid2D is present.
	struct Grid2D
	{
		glm::vec2 CellSize{ 1.0f, 1.0f };
		glm::vec2 CellGap{ 0.0f, 0.0f };
		GridCellLayout2D Layout = GridCellLayout2D::Rectangle;
		GridCellSwizzle2D Swizzle = GridCellSwizzle2D::XYZ;
	};

	enum class TilemapSortOrder2D : int32_t
	{
		BottomLeft = 0,
		BottomRight,
		TopLeft,
		TopRight
	};

	enum class TilemapRendererMode2D : int32_t
	{
		Chunk = 0,
		Individual
	};

	enum class TilemapChunkCulling2D : int32_t
	{
		Auto = 0,
		Manual
	};

	// Rendering policy is deliberately separate from sparse tile data. The
	// legacy fields on Tilemap2D remain the fallback when this component is absent.
	struct TilemapRenderer2D
	{
		bool Enabled = true;
		TilemapSortOrder2D SortOrder = TilemapSortOrder2D::BottomLeft;
		TilemapRendererMode2D Mode = TilemapRendererMode2D::Chunk;
		TilemapChunkCulling2D DetectChunkCulling = TilemapChunkCulling2D::Auto;
		int32_t SortingLayer = 0;
		int32_t OrderInLayer = 0;
		AssetHandle MaterialHandle = AssetHandle(0);
	};

	struct Tilemap2D
	{
		bool Enabled = true;
		glm::vec2 CellSize{ 1.0f, 1.0f };
		glm::vec2 CellGap{ 0.0f, 0.0f };
		int32_t SortingLayer = 0;
		int32_t OrderInLayer = 0;
		std::vector<TilemapCell> Cells;
	};

	// Opt-in collision generation for a Tilemap2D entity. Adding this
	// component makes runtime physics merge every Collision == Solid cell into
	// a minimal set of static box fixtures at Play time. Generated fixtures are
	// runtime-only: they never serialize back into the scene or a prefab. Field
	// names and semantics intentionally mirror BoxCollider2D. Only Rectangle
	// grids merge correctly in v1; other layouts skip generation with a warning.
	struct TilemapCollider2D
	{
		bool Enabled = true;
		// Box2D category/mask bits. CollisionLayer must contain at least one bit.
		uint16_t CollisionLayer = 0x0001;
		uint16_t CollisionMask = 0xFFFF;
		float Friction = 0.5f;
		float Restitution = 0.0f;
		float RestitutionThreshold = 0.5f;

		TilemapCollider2D() = default;
		TilemapCollider2D(const TilemapCollider2D&) = default;
	};

    struct ParticleSystem3D {
        bool Enabled=true, Emitting=true, Preview=false, Additive=false;
        bool WorldSpace=false, Loop=true;
        int32_t Shape=0, RenderMode=0, Burst=0, MaxParticles=256, Columns=1, Rows=1;
        float Rate=10, Lifetime=1, Speed=1, EndSpeed=1, Drag=0, Radius=.1f, ConeAngle=25;
        float StartSize=.2f, EndSize=0, Stretch=1;
        float Duration=5.0f, SpeedVariance=0.0f, LifetimeVariance=0.0f, SizeVariance=0.0f, AngularVelocity=0.0f;
        glm::vec3 Gravity{0,-1,0};
        glm::vec4 StartColor{1}, EndColor{1,1,1,0};
        AssetHandle Texture{0}, MeshAsset{0};
        struct Particle {
            glm::vec3 Position{}, Velocity{};
            float Age=0, MaxAge=1, SizeScale=1, Rotation=0;
        };
        struct State {
            std::vector<Particle> Live;
            double Accumulator=0;
            float Elapsed=0;
            uint32_t Random=1;
            bool Started=false;
            Ref<PBRMaterial3D> Material;
            AssetHandle ResolvedTexture{0};
            uint64_t TextureCacheRevision = 0;
            MeshComponent Geometry;
        } Runtime;
    };

    struct TrailRenderer3D {
        bool Enabled = true, Emitting = true, Additive = true;
        float Time = 0.5f, MinVertexDistance = 0.05f;
        float StartWidth = 0.25f, EndWidth = 0.0f, EmissionIntensity = 1.0f;
        glm::vec4 StartColor{ 1.0f, 1.0f, 1.0f, 1.0f };
        glm::vec4 EndColor{ 1.0f, 1.0f, 1.0f, 0.0f };
        struct Sample { glm::vec3 Position{}; float Age = 0.0f; };
        struct State {
            std::vector<Sample> Points;
            Ref<PBRMaterial3D> Material;
        } Runtime;
    };

	struct Particle2D
	{
		glm::vec2 Position{ 0.0f };
		glm::vec2 Velocity{ 0.0f };
		float Age = 0.0f;
		float Lifetime = 1.0f;
		float StartSize = 1.0f;
		float EndSize = 0.0f;
	};

	// CPU simulated and deterministically seeded. Runtime particles are omitted
	// from Scene/Prefab persistence by the component descriptor.
	struct ParticleSystem2D
	{
		bool Enabled = true;
		bool PlayOnStart = true;
		bool Loop = true;
		float Duration = 5.0f;
		float EmissionRate = 10.0f;
		int32_t MaxParticles = 256;
		float StartLifetime = 1.0f;
		float StartSpeed = 1.0f;
		float StartSize = 0.2f;
		float EndSize = 0.0f;
		float GravityScale = 0.0f;
		// 2D authored forward is local +X.
		glm::vec2 Direction{ 1.0f, 0.0f };
		float SpreadDegrees = 25.0f;
		glm::vec4 StartColor{ 1.0f };
		glm::vec4 EndColor{ 1.0f, 1.0f, 1.0f, 0.0f };
		AssetHandle SpriteHandle = AssetHandle(0);
		int32_t SortingLayer = 0;
		int32_t OrderInLayer = 0;
		uint32_t Seed = 1;

		bool RuntimePlaying = false;
		bool RuntimeInitialized = false;
		float RuntimeTime = 0.0f;
		float RuntimeEmissionAccumulator = 0.0f;
		uint32_t RuntimeRandomState = 1;
		std::vector<Particle2D> RuntimeParticles;
	};

	// Unified Particle System component (XY / XYZ dimension, Local / World space,
	// Sprite / Billboard / StretchedBillboard / Mesh render modes).
	struct ParticleSystemComponent
	{
		ParticleSystemConfig Config;

		struct State
		{
			ParticleRuntimeState Simulation;
			bool EditorPreviewActive = false;
			Ref<PBRMaterial3D> Material;
			AssetHandle ResolvedTexture{ 0 };
			uint64_t TextureCacheRevision = 0;
			MeshComponent Geometry;
		} Runtime;
	};

	enum class Light2DType : int32_t
	{
		Global = 0,
		Point = 1
	};

	struct Light2D
	{
		bool Enabled = true;
		Light2DType Type = Light2DType::Point;
		glm::vec4 Color{ 1.0f };
		float Intensity = 1.0f;
		float Radius = 5.0f;
		float Falloff = 1.0f;
	};

	struct C_Camera
	{
		SceneCamera _Camera;
		bool Enabled = true;
		bool Primary = true; // TODO: think about moving to Scene
		bool FixedAspectRatio = false;
		glm::vec4 BackgroundColor = glm::vec4(0.53f, 0.81f, 0.92f, 1.0f);  // 默认天蓝色

		float Exposure = 0.0f;
        float Saturation = 1.0f;
        float Vignette = 0.0f;

        C_Camera() = default;
		C_Camera(const C_Camera&) = default;
	};

	// Runtime full-screen post-processing for the camera entity it is attached
	// to. The chain runs after scene rendering and before gameplay UI, in a
	// fixed order: the camera's built-in ColorGrade, then PaletteSwap, then
	// MaskTransition. Kept as a separate component because Camera's legacy
	// Scene-11 mirror comparison requires its payload to stay byte-compatible,
	// while a new component has no legacy readers to keep in sync.
	// Pixel-perfect framing for the primary orthographic camera it sits on.
	// The camera shows ReferenceWidth x ReferenceHeight reference pixels at the
	// largest whole-number scale that fits the window, letterboxed with
	// LetterboxColor. Camera and sprite positions snap to the reference-pixel
	// grid (1 / PixelsPerUnit world units) and sprite UVs are inset by a
	// hundredth of a texel, which removes shimmer and atlas seams. OrthographicSize is ignored
	// while this is enabled. Pair it with filterMode: Nearest on pixel-art
	// textures. A separate component so Camera's Scene 11 payload is unchanged.
	struct PixelPerfectCamera2D
	{
		bool Enabled = true;
		bool SnapToScreenPixels = false;
		uint32_t ReferenceWidth = 320;
		uint32_t ReferenceHeight = 180;
		float PixelsPerUnit = 100.0f;
		glm::vec4 LetterboxColor{ 0.0f, 0.0f, 0.0f, 1.0f };
	};

	struct PostProcess2D
	{
		bool Enabled = true;

		// Exact palette swap: a screen pixel is repainted only when it matches
		// one of the four source colors within MatchThreshold; every other
		// color passes through untouched.
		bool PaletteSwapEnabled = false;
		glm::vec4 PaletteOldDark{ 0.078f, 0.125f, 0.173f, 1.0f };
		glm::vec4 PaletteOldLight{ 0.816f, 0.824f, 0.836f, 1.0f };
		glm::vec4 PaletteOldPrimary{ 0.373f, 0.549f, 0.376f, 1.0f };
		glm::vec4 PaletteOldSecondary{ 0.686f, 0.506f, 0.251f, 1.0f };
		glm::vec4 PaletteNewDark{ 0.078f, 0.125f, 0.173f, 1.0f };
		glm::vec4 PaletteNewLight{ 0.816f, 0.824f, 0.836f, 1.0f };
		glm::vec4 PaletteNewPrimary{ 0.373f, 0.549f, 0.376f, 1.0f };
		glm::vec4 PaletteNewSecondary{ 0.686f, 0.506f, 0.251f, 1.0f };
		float PaletteMatchThreshold = 0.05f;

		// Iris-style mask transition. Progress 0 leaves the image untouched and
		// 1 covers every pixel with MaskColor; the mask texture selects which
		// pixels survive at a given progress (mask alpha compared against it).
		bool MaskEnabled = false;
		bool RotatingIris = false;
		float MaskProgress = 0.0f;
		glm::vec4 MaskColor{ 0.0f, 0.0f, 0.0f, 1.0f };
		AssetHandle MaskSprite = AssetHandle(0);

		PostProcess2D() = default;
		PostProcess2D(const PostProcess2D&) = default;
	};

	// Authoring/serialization state only. CLR instances and handles are owned by
	// ScriptEngine and must never enter the ECS registry.
	struct CSharpScriptEntry
	{
		// UUID's default constructor produces a nonzero stable attachment identity.
		// Scene::Copy preserves it; DuplicateEntity regenerates it for the copy.
		UUID AttachmentID;
		bool Enabled = true;
		AssetHandle ScriptAsset{ 0 };
		std::string LastKnownClassName;
		ScriptFieldMap Fields;
		// SerializableEvent fields carry their listener lists here;
		// FieldID must match an Event-typed entry in Fields.
		std::vector<ScriptEvent> Events;
	};

	struct CSharpScripts
	{
		std::vector<CSharpScriptEntry> Scripts;
	};

	// First component implemented entirely through ComponentRegistry. It is kept
	// intentionally small so the registry's add/remove, property, copy and
	// persistence paths have an executable vertical-slice fixture.
	struct HealthComponent
	{
		int32_t Maximum = 100;
		int32_t Current = 100;
		bool Invulnerable = false;
	};

	// Audio references are stable AssetHandles. RuntimeVoice and
	// RuntimeClipHandle are transient and are always cleared while copying or
	// deserializing scene/prefab authoring data.
	struct AudioSource
	{
		bool Enabled = true;
		AssetHandle Clip = AssetHandle(0);
		bool PlayOnStart = true;
		bool Loop = false;
		bool Streaming = false;
		float Volume = 1.0f;
		float Pitch = 1.0f;
		// 0 is transform-independent 2D playback; 1 applies full panning and
		// distance attenuation against the primary active AudioListener.
        uint32_t SpatialMode=0; // planar, linear 3D, logarithmic 3D
		float SpatialBlend = 0.0f;
		float MinDistance = 1.0f;
		float MaxDistance = 25.0f;
		// Matches AudioMixerGroup: 0 Master, 1 Music, 2 SFX. Kept as a byte in
		// the scene component to avoid coupling Components.h to the backend.
		uint8_t MixerGroup = 2;
        uint32_t Bus = UINT32_MAX; // UINT32_MAX routes through the legacy MixerGroup.

		uint64_t RuntimeVoice = 0;
		AssetHandle RuntimeClipHandle = AssetHandle(0);
		bool RuntimeAutoPlayEvaluated = false;
		bool RuntimeStreaming = false;
		bool RuntimeRequestedStreaming = false;
	};

	struct AudioListener
	{
		bool Enabled = true;
		bool Primary = true;
	};

	// Runtime text/UI authoring data. These components are rendered by the
	// engine's Renderer2D path; ImGui remains Editor chrome only.
	enum class TextAlignment : int32_t
	{
		Left = 0,
		Center = 1,
		Right = 2
	};

	struct TextRenderer
	{
		bool Enabled = true;
		AssetHandle Font = AssetHandle(BuiltInLegacyRuntimeFontHandleValue);
		AssetHandle FallbackFont = AssetHandle(0);
		AssetHandle EmojiFont = AssetHandle(0);
		std::string Text = "Text";
		float FontSize = 1.0f;
		glm::vec4 Color{ 1.0f };
		TextAlignment Alignment = TextAlignment::Left;
		float MaxWidth = 0.0f;
		float LineSpacing = 1.0f;
	};

	enum class CanvasScaleMode : int32_t
	{
		ConstantPixelSize = 0,
		ScaleWithScreenSize = 1
	};

	enum class CanvasRenderMode : int32_t
	{
		ScreenSpaceOverlay = 0,
		WorldSpace = 1
	};

	struct Canvas
	{
		bool Enabled = true;
		CanvasRenderMode RenderMode = CanvasRenderMode::ScreenSpaceOverlay;
		CanvasScaleMode ScaleMode = CanvasScaleMode::ScaleWithScreenSize;
		glm::vec2 ReferenceResolution{ 1920.0f, 1080.0f };
		float MatchWidthOrHeight = 0.5f;
		float ScaleFactor = 1.0f;
		float ReferenceDPI = 96.0f;
		int32_t SortingOrder = 0;
		bool ScaleWithDPI = true;
		float WorldPixelsPerUnit = 100.0f;
		bool DepthTest = true;
	};

	enum class UIMaskShape : int32_t
	{
		Rect = 0,
		Circle = 1,
		RoundedRect = 2,
		TextureAlpha = 3
	};

	struct RectTransform
	{
		glm::vec2 AnchorMin{ 0.5f, 0.5f };
		glm::vec2 AnchorMax{ 0.5f, 0.5f };
		glm::vec2 Pivot{ 0.5f, 0.5f };
		glm::vec2 AnchoredPosition{ 0.0f };
		glm::vec2 SizeDelta{ 100.0f, 100.0f };
		bool ClipChildren = false;
		UIMaskShape MaskShape = UIMaskShape::Rect;
		float MaskCornerRadius = 0.0f;
		glm::vec2 MinSize{ 0.0f, 0.0f };
		glm::vec2 PreferredSize{ -1.0f, -1.0f };
		glm::vec2 FlexibleSize{ 0.0f, 0.0f };
		bool IgnoreLayout = false;

		// Layout-space rectangles written by RuntimeUISystem. RuntimeClipRect is a
		// compatibility/diagnostic AABB; exact transformed clipping is retained in
		// RuntimeUILayoutSnapshot. They are transient and deliberately omitted from
		// ComponentRegistry persistence.
		glm::vec4 RuntimeRect{ 0.0f };
		glm::vec4 RuntimeClipRect{ 0.0f };
		// Canvas scale applied to this rectangle: layout pixels per canvas unit.
		float RuntimeScale = 1.0f;
	};

	enum class UIImageFillMethod : int32_t
	{
		None = 0,
		Horizontal = 1,
		Vertical = 2,
		Radial360 = 3
	};

	enum class UIImageType : int32_t
	{
		Simple = 0,
		Sliced = 1
	};

	struct UIImage
	{
		bool Enabled = true;
		AssetHandle Image = AssetHandle(0);
		glm::vec4 Color{ 1.0f };
		bool RaycastTarget = true;
		bool PreserveAspect = false;
		UIImageType ImageType = UIImageType::Simple;
		bool FillCenter = true;
		// Fallback 9-slice border (left, bottom, right, top) in source pixels when sprite sub-asset has no border.
		glm::vec4 SliceBorder{ 0.0f };
		UIImageFillMethod FillMethod = UIImageFillMethod::None;
		float FillAmount = 1.0f;
	};

	enum class TextVerticalAlignment : int32_t { Top, Middle, Bottom, Midline };

	struct UIText
	{
		bool Enabled = true;
		AssetHandle Font = AssetHandle(BuiltInLegacyRuntimeFontHandleValue);
		AssetHandle FallbackFont = AssetHandle(0);
		AssetHandle EmojiFont = AssetHandle(0);
		std::string Text = "Text";
		float FontSize = 24.0f;
		glm::vec4 Color{ 1.0f };
		TextAlignment Alignment = TextAlignment::Left;
		bool Wrap = true;
		float LineSpacing = 1.0f;
		bool RaycastTarget = false;
		glm::vec4 OutlineColor{ 0.0f, 0.0f, 0.0f, 0.0f };
		float OutlineWidth = 0.0f;
		TextVerticalAlignment VerticalAlignment = TextVerticalAlignment::Top;
	};

	// Persistent, authoring-time listener for UIButton.OnClick. TargetAttachmentID
	// is the exact C# component identity; ScriptAsset is retained for authoring
	// metadata and for validating that a stale listener never calls another script.
	// An all-zero/empty target is retained as an unassigned UnityEvent-style slot.
	struct UIButtonOnClickListener
	{
		bool Enabled = true;
		UUID TargetEntity{ 0 };
		UUID TargetAttachmentID{ 0 };
		AssetHandle ScriptAsset{ 0 };
		std::string MethodName;
	};

	struct UIButton
	{
		bool Enabled = true;
		bool Interactable = true;
		glm::vec4 NormalColor{ 1.0f };
		glm::vec4 HoverColor{ 0.9f, 0.9f, 0.9f, 1.0f };
		glm::vec4 PressedColor{ 0.72f, 0.72f, 0.72f, 1.0f };
		glm::vec4 SelectedColor{ 0.82f, 0.9f, 1.0f, 1.0f };
		glm::vec4 DisabledColor{ 0.52f, 0.52f, 0.52f, 0.5f };
		float ColorMultiplier = 1.0f;
		std::vector<UIButtonOnClickListener> OnClick;
		UUID NavUp{ 0 };
		UUID NavDown{ 0 };
		UUID NavLeft{ 0 };
		UUID NavRight{ 0 };

		bool RuntimeHovered = false;
		bool RuntimePressed = false;
		bool RuntimeFocused = false;
		bool RuntimeClickedThisFrame = false;
		uint64_t RuntimeClickSerial = 0;
	};

	struct UIEventSystem
	{
		bool Enabled = true;
		bool ConsumeGameplayInput = true;
		bool WrapNavigation = true;
	};

	struct UISlider
	{
		bool Enabled = true;
		bool Interactable = true;
		float Minimum = 0.0f;
		float Maximum = 1.0f;
		float Value = 0.5f;
		float Step = 0.01f;
		bool WholeNumbers = false;
		bool Vertical = false;
		glm::vec4 TrackColor{ 0.2f, 0.2f, 0.2f, 1.0f };
		glm::vec4 FillColor{ 0.3f, 0.6f, 1.0f, 1.0f };
		bool RuntimeDragging = false;
		bool RuntimeFocused = false;
		uint64_t RuntimeChangeSerial = 0;
	};

	// The viewport owns its children's clipping and scroll offset. Combine with
	// UILayoutGroup for lists; ContentSize is authored in Canvas reference pixels.
	struct UIScrollView
	{
		bool Enabled = true;
		bool Horizontal = false;
		bool Vertical = true;
		glm::vec2 ContentSize{ 300.0f, 600.0f };
		glm::vec2 Offset{ 0.0f };
		float ScrollSpeed = 40.0f;
        bool Virtualized = false;
        uint32_t VirtualItemCount = 0;
        float VirtualItemHeight = 24.0f;
        uint32_t VirtualOverscan = 2;
        uint32_t RuntimeFirstVisibleIndex = 0;
        uint32_t RuntimeVisibleCount = 0;
	};

	struct UIInputField
	{
		bool Enabled = true;
		bool Interactable = true;
		std::string Text;
		std::string Placeholder = "Enter text";
		uint32_t CharacterLimit = 1024;
		bool Password = false;
		bool ReadOnly = false;
		bool RuntimeFocused = false;
		// UTF-8 byte boundaries. Kept transient so duplication never retains focus.
		uint32_t RuntimeCaret = 0;
		uint32_t RuntimeSelectionAnchor = 0;
		uint64_t RuntimeChangeSerial = 0;
		uint64_t RuntimeLastInputFrame = 0;
        std::string RuntimePreedit;
        uint32_t RuntimePreeditCaret = 0;
	};

	// Inherited by descendants. Authored image/text colors remain multiplicative
	// tints, allowing a theme change without rewriting component authoring data.
	struct UITheme
	{
		bool Enabled = true;
		glm::vec4 TextColor{ 1.0f };
		glm::vec4 ImageColor{ 1.0f };
		glm::vec4 AccentColor{ 0.3f, 0.6f, 1.0f, 1.0f };
		AssetHandle Font{ 0 };
		float FontScale = 1.0f;
	};

	struct UILocalization
	{
		bool Enabled = true;
		std::string Locale = "en";
		std::string FallbackLocale = "en";
		// YAML/JSON map: { en: { play: Play }, zh: { play: ... } }.
		std::string Table = "{}";
		std::string RuntimeTableSource;
		std::map<std::string, std::map<std::string, std::string>> RuntimeTranslations;
	};

	struct UILocalizedText
	{
		bool Enabled = true;
		std::string Key;
        std::string Parameters = "{}";
	};

	enum class UILayoutDirection : int32_t
	{
		Horizontal = 0,
		Vertical = 1,
		Grid = 2
	};

	struct UILayoutGroup
	{
		bool Enabled = true;
		UILayoutDirection Direction = UILayoutDirection::Vertical;
		float Spacing = 8.0f;
		// left, bottom, right, top
		glm::vec4 Padding{ 0.0f };
		bool ControlChildSize = false;
		glm::vec2 ChildSize{ 100.0f, 32.0f };
		int32_t GridColumns = 3;
	};

	struct CanvasGroup
	{
		bool Enabled = true;
		float Alpha = 1.0f;
		bool Interactable = true;
		bool BlocksRaycasts = true;
	};


	// Physics
	struct Rigidbody2D
	{
		bool Enabled = true;
		enum class BodyType { Static = 0, Dynamic, Kinematic };
		BodyType Type = BodyType::Static;
		bool FixedRotation = false;
		float GravityScale = 1.0f;

		// Storage for runtime
		void* RuntimeBody = nullptr;

		Rigidbody2D() = default;
		Rigidbody2D(const Rigidbody2D&) = default;
	};

	struct BoxCollider2D
	{
		bool Enabled = true;
		bool IsTrigger = false;
		// Box2D category/mask bits. CollisionLayer must contain at least one bit.
		uint16_t CollisionLayer = 0x0001;
		uint16_t CollisionMask = 0xFFFF;
		glm::vec2 Offset = { 0.0f, 0.0f };
		glm::vec2 Size = { 0.5f, 0.5f };

		// TODO(Yan): move into physics material in the future maybe
		float Density = 1.0f;
		float Friction = 0.5f;
		float Restitution = 0.0f;
		float RestitutionThreshold = 0.5f;

		// Storage for runtime
		void* RuntimeFixture = nullptr;

		BoxCollider2D() = default;
		BoxCollider2D(const BoxCollider2D&) = default;
	};

	struct CircleCollider2D
	{
		bool Enabled = true;
		bool IsTrigger = false;
		// Box2D category/mask bits. CollisionLayer must contain at least one bit.
		uint16_t CollisionLayer = 0x0001;
		uint16_t CollisionMask = 0xFFFF;
		glm::vec2 Offset = { 0.0f, 0.0f };
		float Radius = 0.5f;

		// Keep these rules in sync with BoxCollider2D. A Box2D circle cannot become
		// an ellipse, so runtime/editor geometry uses Radius multiplied by the
		// largest absolute world X/Y scale component. Offset uses the same 2D
		// transform as Box2D: translation XY, rotation Z, and signed scale XY.
		float Density = 1.0f;
		float Friction = 0.5f;
		float Restitution = 0.0f;

		// Storage for runtime
		void* RuntimeFixture = nullptr;

		CircleCollider2D() = default;
		CircleCollider2D(const CircleCollider2D&) = default;
	};

	struct DistanceJoint2D
	{
		bool Enabled = true;
		UUID ConnectedEntity{ 0 };
		// Local anchors, in each body's unscaled local coordinate system.
		glm::vec2 Anchor{ 0.0f, 0.0f };
		glm::vec2 ConnectedAnchor{ 0.0f, 0.0f };
		float Distance = 1.0f;
		float Frequency = 0.0f;
		// Box2D damping ratio in the inclusive [0, 1] range.
		float Damping = 0.0f;
		bool CollideConnected = false;

		// Storage for runtime
		void* RuntimeJoint = nullptr;

		DistanceJoint2D() = default;
		DistanceJoint2D(const DistanceJoint2D&) = default;
	};

	// Hinge: pins two bodies at a shared anchor point and lets them rotate
	// around it. Pendulums, doors and levers; angles are relative to the
	// endpoints' authored rotation at Play start and measured in radians.
	struct RevoluteJoint2D
	{
		bool Enabled = true;
		UUID ConnectedEntity{ 0 };
		// Local anchors, in each body's unscaled local coordinate system.
		glm::vec2 Anchor{ 0.0f, 0.0f };
		glm::vec2 ConnectedAnchor{ 0.0f, 0.0f };
		bool EnableLimit = false;
		// Relative angle limits in radians; LowerAngle must stay <= UpperAngle.
		float LowerAngle = 0.0f;
		float UpperAngle = 0.0f;
		bool EnableMotor = false;
		// Target angular speed in radians per second.
		float MotorSpeed = 0.0f;
		// Maximum motor torque in N*m; must stay non-negative.
		float MaxMotorTorque = 0.0f;
		bool CollideConnected = false;

		// Storage for runtime
		void* RuntimeJoint = nullptr;

		RevoluteJoint2D() = default;
		RevoluteJoint2D(const RevoluteJoint2D&) = default;
	};

	// Glues two bodies together at a shared anchor point. Frequency 0 keeps
	// the weld rigid; a positive frequency softens it like DistanceJoint2D.
	struct WeldJoint2D
	{
		bool Enabled = true;
		UUID ConnectedEntity{ 0 };
		// Local anchors, in each body's unscaled local coordinate system.
		glm::vec2 Anchor{ 0.0f, 0.0f };
		glm::vec2 ConnectedAnchor{ 0.0f, 0.0f };
		float Frequency = 0.0f;
		// Box2D damping ratio in the inclusive [0, 1] range.
		float Damping = 0.0f;
		bool CollideConnected = false;

		// Storage for runtime
		void* RuntimeJoint = nullptr;

		WeldJoint2D() = default;
		WeldJoint2D(const WeldJoint2D&) = default;
	};

	// 3D Physics (Jolt)
	struct Rigidbody3D
	{
		bool Enabled = true;
		enum class BodyType : int32_t { Static = 0, Dynamic = 1, Kinematic = 2 };
		enum class CollisionDetectionMode : int32_t { Discrete = 0, Continuous = 1 };

		BodyType Type = BodyType::Dynamic;
		float Mass = 1.0f; // <= 0 computes mass from collider density
		float LinearDamping = 0.05f;
		float AngularDamping = 0.05f;
		float GravityScale = 1.0f;
		CollisionDetectionMode CollisionDetection = CollisionDetectionMode::Discrete;
		bool FreezePositionX = false;
		bool FreezePositionY = false;
		bool FreezePositionZ = false;
		bool FreezeRotationX = false;
		bool FreezeRotationY = false;
		bool FreezeRotationZ = false;
		bool AllowSleep = true;

		// Runtime Jolt BodyID raw index+sequence (0xFFFFFFFF = invalid)
		uint32_t RuntimeBodyID = 0xFFFFFFFFu;

		Rigidbody3D() = default;
		Rigidbody3D(const Rigidbody3D&) = default;
	};

	struct BoxCollider3D
	{
		bool Enabled = true;
		bool IsTrigger = false;
		uint16_t CollisionLayer = 0x0001;
		uint16_t CollisionMask = 0xFFFF;
		glm::vec3 Offset{ 0.0f };
		// Half-extents (matches BoxCollider2D: 0.5 matches a unit 1x1x1 Cube).
		glm::vec3 Size{ 0.5f, 0.5f, 0.5f };
		float Density = 1.0f;
		float Friction = 0.5f;
		float Restitution = 0.0f;

		BoxCollider3D() = default;
		BoxCollider3D(const BoxCollider3D&) = default;
	};

	struct SphereCollider3D
	{
		bool Enabled = true;
		bool IsTrigger = false;
		uint16_t CollisionLayer = 0x0001;
		uint16_t CollisionMask = 0xFFFF;
		glm::vec3 Offset{ 0.0f };
		float Radius = 0.5f;
		float Density = 1.0f;
		float Friction = 0.5f;
		float Restitution = 0.0f;

		SphereCollider3D() = default;
		SphereCollider3D(const SphereCollider3D&) = default;
	};

	struct CapsuleCollider3D
	{
		bool Enabled = true;
		bool IsTrigger = false;
		uint16_t CollisionLayer = 0x0001;
		uint16_t CollisionMask = 0xFFFF;
		glm::vec3 Offset{ 0.0f };
		float Radius = 0.5f;
		// Total capsule height including hemispherical caps (Unity convention).
		float Height = 2.0f;
		// Axis orientation: 0 = X, 1 = Y (default), 2 = Z (Unity convention).
		int32_t Direction = 1;
		float Density = 1.0f;
		float Friction = 0.5f;
		float Restitution = 0.0f;

		CapsuleCollider3D() = default;
		CapsuleCollider3D(const CapsuleCollider3D&) = default;
	};

	struct MeshCollider3D
	{
		bool Enabled = true;
		bool IsTrigger = false;
		uint16_t CollisionLayer = 0x0001;
		uint16_t CollisionMask = 0xFFFF;
		// Empty falls back to the same entity's MeshComponent geometry.
		AssetHandle MeshHandle = AssetHandle(0);
		// Optional reusable .tccollider asset; when non-zero, overrides MeshHandle/Convex shape geometry.
		AssetHandle CollisionAsset = AssetHandle(0);
		// Dynamic rigidbodies automatically require convex hull shapes.
		bool Convex = false;
		float Density = 1.0f;
		float Friction = 0.5f;
		float Restitution = 0.0f;

		MeshCollider3D() = default;
		MeshCollider3D(const MeshCollider3D&) = default;
	};

	struct CharacterController3D
	{
		bool Enabled = true;
		uint16_t CollisionLayer = 0x0001;
		uint16_t CollisionMask = 0xFFFF;
		glm::vec3 Offset{ 0.0f };
		float Radius = 0.4f;
		float Height = 1.8f;
		float SlopeLimit = 45.0f;
		float StepOffset = 0.35f;
		float SkinWidth = 0.02f;
		float StickToFloorDistance = 0.2f;
		float PushForce = 100.0f;

		// Runtime read-only state synchronized after each step/Move.
		bool IsGrounded = false;
		glm::vec3 GroundNormal{ 0.0f, 1.0f, 0.0f };
		UUID GroundEntity{ 0 };
		glm::vec3 Velocity{ 0.0f };
		uint8_t CollisionFlags = 0;

		CharacterController3D() = default;
		CharacterController3D(const CharacterController3D&) = default;
	};

	struct FixedJoint3D
	{
		bool Enabled = true;
		UUID ConnectedEntity{ 0 };
		glm::vec3 Anchor{ 0.0f };
		glm::vec3 ConnectedAnchor{ 0.0f };
		bool CollideConnected = false;

		uint64_t RuntimeJoint = 0;

		FixedJoint3D() = default;
		FixedJoint3D(const FixedJoint3D&) = default;
	};

	struct HingeJoint3D
	{
		bool Enabled = true;
		UUID ConnectedEntity{ 0 };
		glm::vec3 Anchor{ 0.0f };
		glm::vec3 ConnectedAnchor{ 0.0f };
		glm::vec3 Axis{ 0.0f, 1.0f, 0.0f };
		bool EnableLimit = false;
		float LowerAngle = -1.5707963f;
		float UpperAngle = 1.5707963f;
		bool EnableMotor = false;
		float MotorSpeed = 0.0f;
		float MaxMotorTorque = 0.0f;
		bool CollideConnected = false;

		uint64_t RuntimeJoint = 0;

		HingeJoint3D() = default;
		HingeJoint3D(const HingeJoint3D&) = default;
	};

	struct DistanceJoint3D
	{
		bool Enabled = true;
		UUID ConnectedEntity{ 0 };
		glm::vec3 Anchor{ 0.0f };
		glm::vec3 ConnectedAnchor{ 0.0f };
		float MinDistance = 1.0f;
		float MaxDistance = 1.0f;
		float Frequency = 0.0f;
		float Damping = 0.0f;
		bool CollideConnected = false;

		uint64_t RuntimeJoint = 0;

		DistanceJoint3D() = default;
		DistanceJoint3D(const DistanceJoint3D&) = default;
	};

	struct BallSocketJoint3D
	{
		bool Enabled = true;
		UUID ConnectedEntity{ 0 };
		glm::vec3 Anchor{ 0.0f };
		glm::vec3 ConnectedAnchor{ 0.0f };
		bool CollideConnected = false;

		uint64_t RuntimeJoint = 0;

		BallSocketJoint3D() = default;
		BallSocketJoint3D(const BallSocketJoint3D&) = default;
	};

	// Advanced Rendering Components (P1-P3)
	enum class ReflectionProbeUpdateMode : int32_t
	{
		Baked = 0,
		ExternalCubemap = 1,
		OnDemand = 2,
		Realtime = 3
	};

	struct ReflectionProbeComponent
	{
		bool Enabled = true;
		glm::vec3 CaptureOffset{ 0.0f };
		glm::vec3 InfluenceBoxSize{ 10.0f, 10.0f, 10.0f };
		glm::vec3 ProjectionBoxSize{ 10.0f, 10.0f, 10.0f };
		int32_t Priority = 0;
		float BlendDistance = 1.0f;
		float Intensity = 1.0f;
		int32_t Resolution = 128;
		bool BoxProjection = true;
		ReflectionProbeUpdateMode UpdateMode = ReflectionProbeUpdateMode::Baked;
		bool NeedsCapture = true;
		AssetHandle ExternalCubemap{ 0 };
		uint32_t CullingMask = 0xFFFFFFFFu;
		std::string StaleReason;
	};

	struct DecalComponent
	{
		bool Enabled = true;
		glm::vec3 BoxSize{ 2.0f, 2.0f, 1.0f };
		AssetHandle AlbedoTexture{ 0 };
		AssetHandle NormalTexture{ 0 };
		glm::vec4 Color{ 1.0f };
		float Roughness = 0.5f;
		float MaxNormalAngleDeg = 60.0f;
		uint32_t ReceiverLayerMask = 0xFFFFFFFFu;
		bool AffectsAlbedo = true;
		bool AffectsNormal = true;
		bool AffectsRoughness = false;
		int32_t Priority = 0;
	};

	struct WaterSurfaceComponent
	{
		bool Enabled = true;
		glm::vec2 Size{ 32.0f, 32.0f };
		glm::vec3 ShallowColor{ 0.12f, 0.52f, 0.58f };
		glm::vec3 DeepColor{ 0.02f, 0.10f, 0.18f };
		float AbsorptionDepth = 4.0f;
		float RippleScale = 1.0f;
		float RippleSpeed = 0.8f;
		float FresnelPower = 5.0f;
		float RefractionStrength = 0.025f;
		bool EnableRefraction = true;
	};

	struct VolumetricFogComponent
	{
		bool Enabled = true;
		glm::vec3 Albedo{ 0.65f, 0.72f, 0.82f };
		float Density = 0.02f;
		float Anisotropy = 0.35f;
		float MaxDistance = 120.0f;
		float TemporalBlend = 0.85f;
	};

	struct PortalRoomComponent
	{
		bool Enabled = true;
		uint32_t RoomId = 0;
		glm::vec3 BoundsHalfExtents{ 8.0f, 4.0f, 8.0f };
	};

	struct PortalComponent
	{
		bool Enabled = true;
		uint32_t RoomA = 0;
		uint32_t RoomB = 1;
		glm::vec2 HalfSize{ 1.2f, 1.5f };
		bool IsOpen = true;
		bool CrossCell = false;
	};

	// Advanced Physics Components (P2-P3)
	struct RagdollComponent
	{
		bool Enabled = true;
		float TotalMass = 75.0f;
		float RecoverBlendDuration = 0.35f;
		bool StartPhysical = false;
		// Optional .tcphysics asset; when zero, falls back to AutoFitFromSkeleton.
		AssetHandle PhysicsAsset = AssetHandle(0);
		// Runtime read-only telemetry (not serialized): 0=Animated, 1=Physical, 2=Recovering
		int32_t RuntimeState = 0;
		float BlendWeight = 0.0f;
		int32_t ActiveBoneCount = 0;
	};

	struct VehicleComponent
	{
		bool Enabled = true;
		float ChassisMass = 1400.0f;
		float MaxEngineForce = 12000.0f;
		float MaxBrakeForce = 18000.0f;
		float MaxSteerAngleDeg = 30.0f;
		float WheelRadius = 0.35f;
		float SuspensionRestLength = 0.30f;
		// Runtime / scriptable control inputs
		float ThrottleInput = 0.0f;
		float BrakeInput = 0.0f;
		float SteerInput = 0.0f;
		bool Handbrake = false;
		// Runtime read-only telemetry
		float CurrentSpeed = 0.0f;
		int32_t GroundedWheels = 0;
	};

	struct ClothComponent
	{
		bool Enabled = true;
		int32_t Columns = 8;
		int32_t Rows = 6;
		float Spacing = 0.2f;
		float SleepDistance = 60.0f;
		int32_t Substeps = 2;
		int32_t Iterations = 4;
		glm::vec3 Wind{ 1.5f, 0.0f, 0.0f };
		bool UpdateMesh = true;
		// Runtime read-only telemetry
		bool IsSleeping = false;
		float MaxConstraintError = 0.0f;
		uint32_t ActiveCollisions = 0;
	};

	struct SoftBodyComponent
	{
		bool Enabled = true;
		float VolumeStiffness = 0.85f;
		float Mass = 10.0f;
		int32_t Iterations = 4;
		bool VolumeMode = true;
		bool UpdateMesh = true;
		// Runtime read-only telemetry
		float VolumeErrorRatio = 0.0f;
		bool IsSleeping = false;
		uint32_t ActiveCollisions = 0;
	};

	// Repeatable lightweight scene placement anchor (v1.3 I2).
	struct SceneInstanceAnchor
	{
		bool Enabled = true;
		AssetHandle TemplateScene{ 0 };
		std::string PlacementKey;
		bool AutoInstantiateOnStart = true;
		bool RestoreSavedState = true;
		// Runtime-only handle (packed slot/generation); not persisted.
		uint64_t RuntimeInstanceHandle = 0;
	};

	// Authored Spline curve + event markers + optional Prefab instancer (v1.3 I3).
	struct SplinePathComponent
	{
		struct ControlPoint
		{
			bool operator==(const ControlPoint&) const = default;
			uint64_t PointId = 0;
			glm::vec3 LocalPosition{ 0.0f };
			glm::vec3 InTangent{ 0.0f };
			glm::vec3 OutTangent{ 0.0f };
			float Roll = 0.0f;
		};

		struct EventMarker
		{
			bool operator==(const EventMarker&) const = default;
			uint64_t EventId = 0;
			std::string Name;
			float Distance = 0.0f;
			int32_t Direction = 0; // 0=Forward, 1=Backward, 2=Both
			bool TriggerOnce = true;
		};

		bool Enabled = true;
		int32_t Interpolation = 1; // 0=Linear, 1=CubicBezier
		bool Closed = false;
		uint32_t SubdivisionsPerSegment = 24;
		bool PublishToRuntimeBatch = true;
		bool ShowInMinimap = true;
		std::vector<ControlPoint> Points;
		std::vector<EventMarker> Events;

		// Optional deterministic Prefab placement along the curve.
		AssetHandle InstancerPrefab{ 0 };
		std::string GeneratorId = "SplineGen";
		float Spacing = 6.0f;
		float LateralOffset = 0.0f;
		bool AlignToTangent = true;
		std::vector<UUID> GeneratedEntities;
	};

	struct PlayerInputComponent
	{
		bool Enabled = true;
		AssetHandle Actions{ 0 };
		uint64_t DefaultMap = 0;
		uint32_t PlayerSlot = 0;
	};

	// Collision-aware character/actor follower on a SplinePathComponent (v1.3 I3).
	struct SplineFollowerComponent
	{
		bool Enabled = true;
		UUID SplineEntity{ 0 };
		std::string PlacementKey;
		float Speed = 4.0f;
		float CurrentDistance = 0.0f;
		float LateralOffset = 0.0f;
		float HeightOffset = 0.0f;
		bool Loop = false;
		bool AlignRotation = true;
		bool AutoMove = true;
		// Runtime-only event telemetry (cleared on copy/stop).
		std::string LastTriggeredEvent;
		uint32_t TriggeredEventCount = 0;
		std::vector<std::string> TriggeredKeys;
	};

	// World <-> Map UV calibration anchor (v1.3 I4).
	struct MapAnchorComponent
	{
		bool Enabled = true;
		int32_t ProjectionPlane = 0; // 0=XZ (3D), 1=XY (2D)
		int32_t CalibrationMode = 0; // 0=TwoPointAxisAligned, 1=ThreePointAffine
		glm::vec2 WorldPointA{ -30.0f, -30.0f };
		glm::vec2 MapUVA{ 0.0f, 0.0f };
		glm::vec2 WorldPointB{ 30.0f, 30.0f };
		glm::vec2 MapUVB{ 1.0f, 1.0f };
		glm::vec2 WorldPointC{ 30.0f, -30.0f };
		glm::vec2 MapUVC{ 1.0f, 0.0f };
	};

	// Entity marker published to RuntimeBatchService::MapMarkers() (v1.3 I4).
	struct MapMarkerComponent
	{
		bool Enabled = true;
		uint32_t IconId = 1; // 1=Player, 2=DoorClosed, 3=DoorOpen, 4=DoorLocked, 5=Room, 6=Waypoint
		glm::vec4 Color{ 1.0f, 1.0f, 1.0f, 1.0f };
		float IconSize = 14.0f;
		bool ClampToEdge = false;
		bool FollowEntityHeading = false;
	};

	// No-camera UI Minimap/Map widget rendered directly by RuntimeUISystem (v1.3 I4).
	struct UIMapViewComponent
	{
		bool Enabled = true;
		AssetHandle MapTexture{ 0 };
		UUID FollowTargetEntity{ 0 };
		UUID AnchorEntity{ 0 };
		float PixelsPerMeter = 4.0f;
		bool RotateWithTarget = false;
		bool ShowSplineRoute = true;
		bool ShowEdgeIndicators = true;
		float MarkerHitRadius = 14.0f;
		glm::vec4 BackgroundColor{ 0.08f, 0.12f, 0.16f, 0.90f };
		glm::vec4 RouteColor{ 0.95f, 0.78f, 0.25f, 0.95f };
		glm::vec4 BorderColor{ 0.35f, 0.65f, 0.90f, 0.90f };
		// Runtime-only telemetry updated by RuntimeUISystem.
		glm::vec2 LastClickedWorldPos{ 0.0f };
		uint64_t LastClickedTargetId = 0;
		uint32_t ClickSerial = 0;
		uint32_t LastRenderedMarkerCount = 0;
		uint32_t LastRenderedRouteSegments = 0;
	};

}
