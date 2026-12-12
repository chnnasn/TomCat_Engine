#pragma once
#include "AnimatorCore.h"
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <map>
#include <memory>

namespace TomCat {
	struct CameraPose
	{
		glm::vec3 Position{0};
		glm::quat Rotation{1,0,0,0};
		float Lens = 0;
		glm::mat4 Transform() const;
		static CameraPose Mix(const CameraPose& a, const CameraPose& b, float t);
	};

	class Scene;
	class Entity;
	CameraPose ResolveVirtualPose(Scene& scene, Entity camera, Entity output,
		const CameraPose* previous=nullptr, double delta=0);

	struct CameraBrain
	{
		bool Enabled = true;
		float DefaultBlend = 0.35f;
		bool Smooth = true;
		struct State
		{
			bool Valid = false, Directed = false, Ortho = false;
			uint64_t Current = 0, Gameplay = 0;
			CameraPose Output, From, Destination;
			float Elapsed = 0, Weight = 1;
			uint64_t Owner = 0, ShotA = 0, ShotB = 0;
			float ShotMix = 0;
			double ShotTime=0;
			bool Cut = false;
			std::string Diagnostic;
		} Runtime;
	};

	struct VirtualCamera
	{
		bool Enabled = true, AllowGameplay = true;
		int32_t Priority = 10;
		bool FollowEnabled = false, LookAtEnabled = false, OverrideLens = false;
		uint64_t Follow = 0, LookAt = 0;
		glm::vec3 Offset{0};
		float Damping = 0, FovDegrees = 60, OrthoSize = 5;
		glm::vec2 DeadZone{0};
		bool Orbit=false;
		float Radius=5, Azimuth=0, Elevation=15, OrbitSpeed=0;
		float ShakeAmplitude=0, ShakeFrequency=8;
		bool ResetDamping = false;
		double RuntimeTime=0;
	};

	struct TimelineAsset;
	struct TimelineEvent
	{
		uint64_t Id = 0;
		std::string Key;
		bool Finished = false, Skipped = false;
	};

	struct TimelineDirector
	{
		bool Enabled = true, PlayOnStart = false, Loop = false;
		int32_t Priority = 0;
		AssetHandle Timeline{0};
		std::map<uint64_t,uint64_t> Bindings;
		struct State
		{
			Ref<const TimelineAsset> Asset;
			AssetHandle Handle{0};
			uint64_t Revision = 0;
			int64_t Tick = 0;
			double Fraction = 0;
			struct ControllerCache
			{
				uint64_t Revision = 0;
				Ref<const struct AnimatorControllerAsset> Asset;
			};
			std::map<uint64_t,ControllerCache> Controllers;
			bool Loop = false;
			uint64_t Restart=0;
			size_t Delivered = 0;
			bool Playing = false, Paused = false, First = false, Cut = false;
			std::vector<TimelineEvent> Events;
			std::string Diagnostic;
			void Play();
			void Stop();
			void Skip();
			void Seek(double seconds);
			void Advance(double delta);
		} Runtime;
	};

	struct TimelineOutputs
	{
		struct Voice
		{
			uint64_t Handle=0, Generation=0, Restart=0;
			double LastTime=0, Duration=0;
			bool Paused=false;
		};
		std::map<std::pair<uint64_t,uint64_t>,Voice> Audio;
		struct Original { glm::vec3 Position, Rotation, Scale; };
		std::map<uint64_t,Original> Transforms;
	};

	struct DirectedAnimation
	{
		struct Sample
		{
			AnimatorMotionRef Motion;
			Ref<const BlendTree1D> Tree;
			float Parameter = 0;
			Ref<const struct AnimatorControllerAsset> Controller;
			double Time = 0;
			bool Loop = true;
		} A, B;
		uint64_t Owner = 0;
		float Mix = 0, Weight = 0;
	};
}
