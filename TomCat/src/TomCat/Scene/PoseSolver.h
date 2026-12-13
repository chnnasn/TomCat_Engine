#pragma once
#include "TomCat/Asset/SkeletonArtifact.h"
#include <algorithm>
#include <cmath>

namespace TomCat::PoseSolver {
	using Pose = std::vector<BonePose>;

	inline int Resolve(const SkeletonArtifact& rig, const std::string& path)
	{
		int result = -1;
		const auto slash = path.find_last_of('/');
		for (size_t i = 0; i < rig.Bones.size(); ++i)
		{
			if (rig.Bones[i].Name != path.substr(slash == std::string::npos ? 0 : slash+1)) continue;
			if (slash != std::string::npos)
			{
				std::string full = rig.Bones[i].Name;
				for (int j = rig.Bones[i].Parent; j >= 0; j = rig.Bones[j].Parent)
					full = rig.Bones[j].Name + "/" + full;
				if (path != full) continue;
			}
			if (result >= 0) return -1;
			result = int(i);
		}
		return result;
	}

	inline bool Layer(BonePose& dst, const BonePose& src, const BonePose* reference, float w)
	{
		if (w <= 0) return true;
		if (reference)
		{
			if (glm::any(glm::lessThan(glm::abs(reference->Scale),glm::vec3(1e-6f)))) return false;
			dst.Translation += (src.Translation - reference->Translation) * w;
			dst.Scale *= glm::mix(glm::vec3(1), src.Scale / reference->Scale, w);
			auto diff = glm::inverse(reference->Rotation) * src.Rotation;
			dst.Rotation = glm::normalize(dst.Rotation * glm::slerp(glm::quat(1,0,0,0),diff,w));
		}
		else
		{
			dst.Translation = glm::mix(dst.Translation, src.Translation, w);
			dst.Scale = glm::mix(dst.Scale, src.Scale, w);
			dst.Rotation = glm::normalize(glm::slerp(dst.Rotation, src.Rotation, w));
		}
		return true;
	}

	inline BonePose Global(const SkeletonArtifact& rig, const Pose& pose, int i)
	{
		BonePose result;
		for (; i >= 0; i = rig.Bones[i].Parent)
		{
			result.Translation = pose[i].Translation + pose[i].Rotation * (pose[i].Scale * result.Translation);
			result.Rotation = pose[i].Rotation * result.Rotation;
		}
		return result;
	}

	inline glm::vec3 Perpendicular(glm::vec3 axis)
	{
		return glm::normalize(glm::cross(axis, std::abs(axis.y)<.95f ? glm::vec3(0,1,0) : glm::vec3(1,0,0)));
	}

	inline glm::quat Arc(glm::vec3 a, glm::vec3 b)
	{
		if (glm::length(a)<1e-6f || glm::length(b)<1e-6f) return {1,0,0,0};
		a = glm::normalize(a); b = glm::normalize(b);
		float d = glm::dot(a,b);
		if (d < -.999999f) return glm::quat(0,Perpendicular(a));
		return glm::normalize(glm::quat(1+d,glm::cross(a,b)));
	}

	inline void Turn(const SkeletonArtifact& rig, Pose& pose, int bone, glm::quat rotation)
	{
		auto parent = Global(rig,pose,rig.Bones[bone].Parent).Rotation;
		pose[bone].Rotation = glm::normalize(glm::inverse(parent)*rotation*parent*pose[bone].Rotation);
	}

	inline bool Aim(const SkeletonArtifact& rig, Pose& pose, int bone, glm::vec3 axis,
		glm::vec3 point, float yaw, float pitch, float weight)
	{
		auto base = Global(rig,pose,bone);
		auto d = glm::inverse(base.Rotation)*(point-base.Translation);
		if (glm::length(d)<1e-6f || glm::length(axis)<1e-6f) return false;
		auto frame = Arc({0,0,1},axis);
		d = glm::inverse(frame)*glm::normalize(d);
		float y = std::clamp(std::atan2(d.x,d.z),-yaw,yaw);
		float p = std::clamp(std::asin(std::clamp(d.y,-1.f,1.f)),-pitch,pitch);
		auto desired = frame * glm::vec3(std::sin(y)*std::cos(p),std::sin(p),std::cos(y)*std::cos(p));
		auto q = pose[bone].Rotation;
		pose[bone].Rotation = glm::normalize(glm::slerp(q, q*Arc(axis,desired), weight));
		return true;
	}

	// Vertical correction required for a target below the reach sphere.
	// A target too far sideways should not pull the pelvis to ground level.
	inline float HipDrop(glm::vec3 hip, glm::vec3 knee, glm::vec3 ankle, glm::vec3 target)
	{
		const float reach = glm::length(knee-hip) + glm::length(ankle-knee);
		const auto d = hip-target;
		const float vertical = reach*reach - d.x*d.x - d.z*d.z;
		if (vertical <= 0 || d.y <= 0) return 0;
		return std::clamp(d.y-std::sqrt(vertical),0.f,.3f);
	}

	inline bool TwoBone(const SkeletonArtifact& rig, Pose& pose, int root, int mid, int tip,
		glm::vec3 target, glm::vec3 pole, float weight)
	{
		if (root<0 || mid<0 || tip<0 || rig.Bones[mid].Parent!=root || rig.Bones[tip].Parent!=mid) return false;
		auto a=Global(rig,pose,root).Translation, b=Global(rig,pose,mid).Translation, c=Global(rig,pose,tip).Translation;
		float l=glm::length(b-a), r=glm::length(c-b), distance=glm::length(target-a);
		if (l<1e-5f || r<1e-5f || distance<1e-6f) return false;
		auto dir=(target-a)/distance;
		float d=std::clamp(distance,std::max(1e-6f,std::abs(l-r)),l+r);
		auto project=[&](glm::vec3 x) { return x-dir*glm::dot(dir,x); };
		auto up=project(pole-a);
		if (glm::length(up)<1e-5f) up=project(b-a);
		if (glm::length(up)<1e-5f) up=Perpendicular(dir);
		float x=(l*l-r*r+d*d)/(2*d);
		auto elbow=a+dir*x+glm::normalize(up)*std::sqrt(std::max(0.f,l*l-x*x));
		auto q0=pose[root].Rotation, q1=pose[mid].Rotation;
		Turn(rig,pose,root,Arc(b-a,elbow-a));
		b=Global(rig,pose,mid).Translation;
		Turn(rig,pose,mid,Arc(Global(rig,pose,tip).Translation-b,a+dir*d-b));
		pose[root].Rotation=glm::normalize(glm::slerp(q0,pose[root].Rotation,weight));
		pose[mid].Rotation=glm::normalize(glm::slerp(q1,pose[mid].Rotation,weight));
		return true;
	}
}
