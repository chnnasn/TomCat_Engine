#include "tcpch.h"
#include "TomCat/Physics3D/Physics3DAdvanced.h"
#include "TomCat/Asset/SkeletonArtifact.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace TomCat {

	namespace {
		bool ResolvePointAgainstCollider(const DynamicRigidCollider& col, glm::vec3& worldPos, float pointRadius, glm::vec3& outNormal, float& outPenetration)
		{
			if (col.Shape == 0) // Sphere
			{
				const glm::vec3 diff = worldPos - col.Center;
				const float d = glm::length(diff);
				const float minD = col.Radius + pointRadius;
				if (d >= minD) return false;
				outNormal = d > 1e-6f ? (diff / d) : glm::vec3(0.0f, 1.0f, 0.0f);
				outPenetration = minD - d;
				worldPos = col.Center + outNormal * minD;
				return true;
			}
			if (col.Shape == 2) // Capsule (local Y axis)
			{
				const glm::vec3 axis = col.Rotation * glm::vec3(0.0f, 1.0f, 0.0f);
				const glm::vec3 a = col.Center - axis * col.HalfHeight;
				const glm::vec3 b = col.Center + axis * col.HalfHeight;
				const glm::vec3 ab = b - a;
				const float abSq = std::max(1e-6f, glm::dot(ab, ab));
				const float t = std::clamp(glm::dot(worldPos - a, ab) / abSq, 0.0f, 1.0f);
				const glm::vec3 closest = a + ab * t;
				const glm::vec3 diff = worldPos - closest;
				const float d = glm::length(diff);
				const float minD = col.Radius + pointRadius;
				if (d >= minD) return false;
				outNormal = d > 1e-6f ? (diff / d) : glm::vec3(0.0f, 1.0f, 0.0f);
				outPenetration = minD - d;
				worldPos = closest + outNormal * minD;
				return true;
			}
			// Shape == 1: Oriented Box
			const glm::quat invRot = glm::inverse(col.Rotation);
			const glm::vec3 local = invRot * (worldPos - col.Center);
			const glm::vec3 ext = col.HalfExtents + glm::vec3(pointRadius);
			if (std::abs(local.x) >= ext.x || std::abs(local.y) >= ext.y || std::abs(local.z) >= ext.z)
				return false;
			const float dx = ext.x - std::abs(local.x);
			const float dy = ext.y - std::abs(local.y);
			const float dz = ext.z - std::abs(local.z);
			glm::vec3 localOut = local;
			glm::vec3 localN(0.0f);
			if (dx <= dy && dx <= dz) {
				const float s = local.x >= 0.0f ? 1.0f : -1.0f;
				localOut.x = s * ext.x;
				localN = { s, 0.0f, 0.0f };
				outPenetration = dx;
			} else if (dy <= dz) {
				const float s = local.y >= 0.0f ? 1.0f : -1.0f;
				localOut.y = s * ext.y;
				localN = { 0.0f, s, 0.0f };
				outPenetration = dy;
			} else {
				const float s = local.z >= 0.0f ? 1.0f : -1.0f;
				localOut.z = s * ext.z;
				localN = { 0.0f, 0.0f, s };
				outPenetration = dz;
			}
			outNormal = glm::normalize(col.Rotation * localN);
			worldPos = col.Center + col.Rotation * localOut;
			return true;
		}
	}

	// ---- 1. PhysicsDebugBuffer ----

	void PhysicsDebugBuffer::BeginWrite(uint64_t stepIndex)
	{
		if (!m_Enabled)
			return;
		m_Back.StepIndex = stepIndex;
		m_Back.Bodies.clear();
		m_Back.Constraints.clear();
		m_Back.Contacts.clear();
		m_Back.TruncatedContacts = 0;
	}

	void PhysicsDebugBuffer::WriteBody(const PhysicsDebugBody& body)
	{
		if (!m_Enabled) return;
		m_Back.Bodies.push_back(body);
	}

	void PhysicsDebugBuffer::WriteConstraint(const PhysicsDebugConstraint& constraint)
	{
		if (!m_Enabled) return;
		m_Back.Constraints.push_back(constraint);
	}

	void PhysicsDebugBuffer::WriteContact(const PhysicsDebugContact& contact)
	{
		if (!m_Enabled) return;
		if (m_Back.Contacts.size() < MaxContactsPerSnapshot)
			m_Back.Contacts.push_back(contact);
		else
			m_Back.TruncatedContacts++;
	}

	void PhysicsDebugBuffer::Publish()
	{
		if (!m_Enabled || m_Frozen)
			return;
		std::lock_guard lock(m_Mutex);
		m_Front = m_Back;
	}

	PhysicsDebugSnapshot PhysicsDebugBuffer::GetReadSnapshot(
		const PhysicsDebugFilter& filter, const glm::vec3& cameraPos) const
	{
		PhysicsDebugSnapshot out;
		if (!filter.Enabled)
			return out;
		std::lock_guard lock(m_Mutex);
		out.StepIndex = m_Front.StepIndex;
		out.TruncatedContacts = m_Front.TruncatedContacts;
		const float maxDistSq = filter.MaxDistance * filter.MaxDistance;
		const bool filterSel = !filter.SelectedOnly.empty();

		for (const auto& b : m_Front.Bodies)
		{
			if ((b.CollisionLayer & filter.LayerMask) == 0) continue;
			if (b.IsTrigger && !filter.ShowTriggers) continue;
			if (!b.IsTrigger && b.IsDynamic && !filter.ShowDynamic) continue;
			if (!b.IsTrigger && !b.IsDynamic && !filter.ShowStatic) continue;
			if (filterSel && filter.SelectedOnly.count(static_cast<uint64_t>(b.EntityId)) == 0) continue;
			const glm::vec3 d = b.Position - cameraPos;
			if (glm::dot(d, d) > maxDistSq) continue;
			out.Bodies.push_back(b);
		}
		if (filter.ShowConstraints)
		{
			for (const auto& c : m_Front.Constraints)
			{
				const glm::vec3 d = c.AnchorA - cameraPos;
				if (glm::dot(d, d) <= maxDistSq)
					out.Constraints.push_back(c);
			}
		}
		if (filter.ShowContacts)
		{
			for (const auto& ct : m_Front.Contacts)
			{
				const glm::vec3 d = ct.Point - cameraPos;
				if (glm::dot(d, d) <= maxDistSq)
					out.Contacts.push_back(ct);
			}
		}
		return out;
	}

	// ---- 2. RagdollController ----

	RagdollWizardReport RagdollController::AutoFitWizard(
		const std::vector<std::pair<std::string, float>>& boneLengths, float totalMass)
	{
		RagdollWizardReport rep;
		if (boneLengths.empty() || totalMass <= 0.0f)
		{
			rep.Valid = false;
			rep.Warnings.push_back("Skeleton has no bones or non-positive total mass.");
			return rep;
		}
		float sumLen = 0.0f;
		for (const auto& [name, len] : boneLengths)
		{
			if (len <= 1e-3f)
				rep.Warnings.push_back("Bone '" + name + "' has zero/degenerate length; clamped to minimum capsule.");
			sumLen += std::max(0.05f, len);
		}
		for (size_t i = 0; i < boneLengths.size(); ++i)
		{
			const float safeLen = std::max(0.05f, boneLengths[i].second);
			RagdollBoneConfig cfg;
			cfg.BoneName = boneLengths[i].first;
			cfg.ParentBone = (i > 0) ? boneLengths[i - 1].first : "";
			cfg.MassFraction = safeLen / sumLen;
			cfg.CapsuleRadius = std::clamp(safeLen * 0.22f, 0.04f, 0.25f);
			cfg.CapsuleHalfHeight = std::max(0.02f, safeLen * 0.5f - cfg.CapsuleRadius);
			rep.Bones.push_back(std::move(cfg));
		}
		return rep;
	}

	RagdollWizardReport RagdollController::AutoFitFromSkeleton(
		const SkeletonArtifact& skeleton, float totalMass)
	{
		RagdollWizardReport rep;
		if (skeleton.Bones.empty() || totalMass <= 0.0f)
		{
			rep.Valid = false;
			rep.Warnings.push_back("Skeleton has no bones or non-positive total mass.");
			return rep;
		}
		const size_t n = skeleton.Bones.size();
		std::vector<float> lengths(n, 0.25f);
		std::vector<bool> hasChildLen(n, false);
		for (size_t i = 0; i < n; ++i)
		{
			const int32_t parent = skeleton.Bones[i].Parent;
			const float localLen = glm::length(skeleton.Bones[i].Rest.Translation);
			if (parent >= 0 && static_cast<size_t>(parent) < n && localLen > 0.02f)
			{
				if (!hasChildLen[parent])
				{
					lengths[parent] = localLen;
					hasChildLen[parent] = true;
				}
				else
				{
					lengths[parent] = std::max(lengths[parent], localLen);
				}
			}
			if (localLen > 0.02f)
				lengths[i] = localLen;
		}
		float sumLen = 0.0f;
		for (float l : lengths) sumLen += std::max(0.05f, l);
		rep.Bones.reserve(n);
		for (size_t i = 0; i < n; ++i)
		{
			const auto& sb = skeleton.Bones[i];
			const float safeLen = std::max(0.05f, lengths[i]);
			RagdollBoneConfig cfg;
			cfg.BoneName = sb.Name;
			cfg.ParentBone = (sb.Parent >= 0 && static_cast<size_t>(sb.Parent) < n)
				? skeleton.Bones[sb.Parent].Name : "";
			cfg.MassFraction = safeLen / sumLen;
			cfg.CapsuleRadius = std::clamp(safeLen * 0.22f, 0.04f, 0.25f);
			cfg.CapsuleHalfHeight = std::max(0.02f, safeLen * 0.5f - cfg.CapsuleRadius);
			rep.Bones.push_back(std::move(cfg));
		}
		return rep;
	}

	void RagdollController::Configure(const std::vector<RagdollBoneConfig>& bones, float totalMass)
	{
		m_Config = bones;
		m_TotalMass = std::max(1.0f, totalMass);
		m_ParentIndices.assign(m_Config.size(), -1);
		std::unordered_map<std::string, int32_t> nameToIdx;
		for (size_t i = 0; i < m_Config.size(); ++i)
			nameToIdx[m_Config[i].BoneName] = static_cast<int32_t>(i);
		for (size_t i = 0; i < m_Config.size(); ++i)
		{
			if (!m_Config[i].ParentBone.empty())
			{
				auto it = nameToIdx.find(m_Config[i].ParentBone);
				if (it != nameToIdx.end() && it->second != static_cast<int32_t>(i))
					m_ParentIndices[i] = it->second;
			}
		}
		m_RestParentDistances.assign(m_Config.size(), 0.0f);
		ClearBodies();
	}

	bool RagdollController::ActivatePhysical(
		const std::vector<RagdollBonePose>& prevFramePoses,
		const std::vector<RagdollBonePose>& currFramePoses,
		float dt)
	{
		if (m_Config.empty() || currFramePoses.size() < m_Config.size() || dt <= 1e-5f)
			return false;
		m_Bodies.clear();
		m_Bodies.reserve(m_Config.size());
		for (size_t i = 0; i < m_Config.size(); ++i)
		{
			RagdollBoneBody body;
			body.BoneName = m_Config[i].BoneName;
			body.Position = currFramePoses[i].Position;
			body.Rotation = currFramePoses[i].Rotation;
			body.Mass = std::max(0.25f, m_TotalMass * std::max(0.01f, m_Config[i].MassFraction));
			if (i < prevFramePoses.size())
			{
				body.LinearVelocity = (currFramePoses[i].Position - prevFramePoses[i].Position) / dt;
				const glm::quat dq = currFramePoses[i].Rotation * glm::inverse(prevFramePoses[i].Rotation);
				const float angle = 2.0f * std::acos(std::clamp(dq.w, -1.0f, 1.0f));
				const glm::vec3 axis(dq.x, dq.y, dq.z);
				const float axisLen = glm::length(axis);
				if (axisLen > 1e-5f)
					body.AngularVelocity = (axis / axisLen) * (angle / dt);
			}
			m_Bodies.push_back(std::move(body));
		}
		m_RestParentDistances.assign(m_Bodies.size(), 0.0f);
		m_RestRelativeRotations.assign(m_Bodies.size(), glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
		m_RestLocalDirections.assign(m_Bodies.size(), glm::vec3(0.0f, 1.0f, 0.0f));
		m_Diagnostics = RagdollDiagnostics{};
		for (const auto& body : m_Bodies)
			m_Diagnostics.EffectiveTotalMass += body.Mass;
		for (size_t i = 0; i < m_Bodies.size(); ++i)
		{
			const int32_t p = (i < m_ParentIndices.size()) ? m_ParentIndices[i] : -1;
			if (p >= 0 && static_cast<size_t>(p) < m_Bodies.size())
			{
				const glm::vec3 diff = m_Bodies[i].Position - m_Bodies[p].Position;
				const float dist = glm::length(diff);
				m_RestParentDistances[i] = std::max(0.04f, dist);
				const glm::quat invP = glm::inverse(glm::normalize(m_Bodies[p].Rotation));
				m_RestRelativeRotations[i] = glm::normalize(invP * glm::normalize(m_Bodies[i].Rotation));
				if (dist > 1e-4f)
					m_RestLocalDirections[i] = glm::normalize(invP * (diff / dist));
			}
		}
		m_State = RagdollState::Physical;
		m_RecoverAlpha = 0.0f;
		return true;
	}

	void RagdollController::Step(float dt, float groundY,
		const std::vector<RagdollBonePose>* targetGetUpPose,
		const std::vector<DynamicRigidCollider>* dynamicColliders,
		std::vector<PhysicsImpulseFeedback>* outImpulses)
	{
		if (dt <= 0.0f || m_Bodies.empty())
			return;
		if (m_State == RagdollState::Physical)
		{
			std::vector<glm::vec3> prevPos(m_Bodies.size());
			for (size_t i = 0; i < m_Bodies.size(); ++i)
			{
				auto& b = m_Bodies[i];
				prevPos[i] = b.Position;
				b.LinearVelocity.y -= 9.81f * dt;
				b.Position += b.LinearVelocity * dt;
				const float angSpeed = glm::length(b.AngularVelocity);
				if (angSpeed > 1e-4f)
				{
					const glm::quat dq = glm::angleAxis(angSpeed * dt, b.AngularVelocity / angSpeed);
					b.Rotation = glm::normalize(dq * b.Rotation);
					b.AngularVelocity *= std::max(0.0f, 1.0f - 2.0f * dt);
				}
			}

			for (int iter = 0; iter < 3; ++iter)
			{
				for (size_t i = 0; i < m_Bodies.size(); ++i)
				{
					const int32_t pIdx = (i < m_ParentIndices.size()) ? m_ParentIndices[i] : -1;
					if (pIdx < 0 || static_cast<size_t>(pIdx) >= m_Bodies.size()) continue;
					const float restLen = m_RestParentDistances[i];
					if (restLen <= 1e-4f) continue;
					auto& child = m_Bodies[i];
					auto& parent = m_Bodies[pIdx];
					const glm::vec3 delta = child.Position - parent.Position;
					const float d = glm::length(delta);
					if (d <= 1e-6f) continue;
					const float wP = 1.0f / std::max(0.1f, parent.Mass);
					const float wC = 1.0f / std::max(0.1f, child.Mass);
					const glm::vec3 corr = (delta / d) * ((d - restLen) / (wP + wC));
					parent.Position += corr * wP;
					child.Position -= corr * wC;
				}
				for (size_t i = 0; i < m_Bodies.size(); ++i)
				{
					auto& b = m_Bodies[i];
					const float minR = i < m_Config.size() ? m_Config[i].CapsuleRadius : 0.1f;
					if (b.Position.y < groundY + minR)
					{
						m_Diagnostics.MaxGroundPenetration = std::max(
							m_Diagnostics.MaxGroundPenetration, (groundY + minR) - b.Position.y);
						b.Position.y = groundY + minR;
					}
					if (dynamicColliders)
					{
						for (const auto& col : *dynamicColliders)
						{
							glm::vec3 normal(0.0f);
							float pen = 0.0f;
							if (ResolvePointAgainstCollider(col, b.Position, minR, normal, pen))
							{
								const glm::vec3 relVel = b.LinearVelocity - col.Velocity;
								const float vn = glm::dot(relVel, normal);
								if (vn < 0.0f)
								{
									const float invM1 = 1.0f / std::max(0.25f, b.Mass);
									const float invM2 = col.IsDynamic ? (1.0f / std::max(0.25f, col.Mass)) : 0.0f;
									const float j = -(1.0f + 0.2f) * vn / std::max(1e-5f, invM1 + invM2);
									b.LinearVelocity += normal * (j * invM1);
									if (outImpulses && col.IsDynamic && iter == 0)
										outImpulses->push_back({ col.EntityId, -normal * j, b.Position });
								}
							}
						}
					}
				}
			}

			for (size_t i = 0; i < m_Bodies.size(); ++i)
			{
				auto& b = m_Bodies[i];
				b.LinearVelocity = (b.Position - prevPos[i]) / dt;
				const float minR = i < m_Config.size() ? m_Config[i].CapsuleRadius : 0.1f;
				if (b.Position.y <= groundY + minR + 1e-3f)
				{
					if (b.LinearVelocity.y < 0.0f) b.LinearVelocity.y = 0.0f;
					b.LinearVelocity.x *= std::max(0.0f, 1.0f - 6.0f * dt);
					b.LinearVelocity.z *= std::max(0.0f, 1.0f - 6.0f * dt);
				}
				const int32_t pIdx = (i < m_ParentIndices.size()) ? m_ParentIndices[i] : -1;
				if (pIdx >= 0 && static_cast<size_t>(pIdx) < m_Bodies.size())
				{
					const auto& parent = m_Bodies[pIdx];
					const glm::vec3 dir = b.Position - parent.Position;
					const float len = glm::length(dir);
					if (i < m_RestParentDistances.size() && m_RestParentDistances[i] > 1e-4f)
						m_Diagnostics.MaxBoneLengthError = std::max(
							m_Diagnostics.MaxBoneLengthError, std::abs(len - m_RestParentDistances[i]));

					if (i < m_Config.size() && m_Config[i].LimitsEnabled
						&& i < m_RestRelativeRotations.size() && i < m_RestLocalDirections.size())
					{
						// Real Swing/Twist angular limit solver relative to parent + rest pose.
						const glm::quat pRot = glm::normalize(parent.Rotation);
						const glm::quat cRot = glm::normalize(b.Rotation);
						const glm::quat qRel = glm::normalize(glm::inverse(pRot) * cRot);
						glm::quat qDelta = glm::normalize(glm::inverse(m_RestRelativeRotations[i]) * qRel);
						if (qDelta.w < 0.0f) qDelta = -qDelta;

						// Twist around local Y bone axis.
						glm::quat qTwist(qDelta.w, 0.0f, qDelta.y, 0.0f);
						const float twistNorm = glm::length(qTwist);
						if (twistNorm > 1e-5f) qTwist /= twistNorm;
						else qTwist = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);

						glm::quat qSwing = glm::normalize(qDelta * glm::inverse(qTwist));
						if (qSwing.w < 0.0f) qSwing = -qSwing;

						bool clamped = false;
						float twistAngle = 2.0f * std::atan2(qTwist.y, qTwist.w);
						const float minTwist = glm::radians(m_Config[i].TwistMinDeg);
						const float maxTwist = glm::radians(m_Config[i].TwistMaxDeg);
						if (twistAngle < minTwist || twistAngle > maxTwist)
						{
							twistAngle = std::clamp(twistAngle, minTwist, maxTwist);
							qTwist = glm::angleAxis(twistAngle, glm::vec3(0.0f, 1.0f, 0.0f));
							clamped = true;
						}

						const float swingAngle = 2.0f * std::acos(std::clamp(qSwing.w, -1.0f, 1.0f));
						const float maxSwing = glm::radians(std::clamp(m_Config[i].SwingConeDeg, 0.0f, 175.0f));
						if (swingAngle > maxSwing && swingAngle > 1e-5f)
						{
							const glm::vec3 sAxis(qSwing.x, qSwing.y, qSwing.z);
							const float sLen = glm::length(sAxis);
							if (sLen > 1e-5f)
								qSwing = glm::angleAxis(maxSwing, sAxis / sLen);
							else
								qSwing = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
							clamped = true;
						}

						if (clamped)
						{
							const glm::quat qFinal = glm::normalize(qSwing * qTwist);
							b.Rotation = glm::normalize(pRot * m_RestRelativeRotations[i] * qFinal);
							b.AngularVelocity *= 0.25f;
							++m_Diagnostics.JointLimitClamps;
						}

						// Also clamp positional swing cone of bone vector relative to parent rest direction.
						if (len > 1e-4f)
						{
							const glm::vec3 restWorldDir = glm::normalize(pRot * m_RestLocalDirections[i]);
							const glm::vec3 curDir = dir / len;
							const float coneAngle = std::acos(std::clamp(glm::dot(restWorldDir, curDir), -1.0f, 1.0f));
							if (coneAngle > maxSwing && coneAngle > 1e-4f)
							{
								glm::vec3 axis = glm::cross(restWorldDir, curDir);
								const float aLen = glm::length(axis);
								if (aLen > 1e-5f)
								{
									const glm::vec3 clampedDir = glm::normalize(glm::angleAxis(maxSwing, axis / aLen) * restWorldDir);
									const float targetDist = (i < m_RestParentDistances.size() && m_RestParentDistances[i] > 1e-4f)
										? m_RestParentDistances[i] : len;
									b.Position = parent.Position + clampedDir * targetDist;
									b.LinearVelocity = (b.Position - prevPos[i]) / dt;
									++m_Diagnostics.JointLimitClamps;
								}
							}
						}
					}
					else if (len > 1e-4f)
					{
						const glm::vec3 curUp = b.Rotation * glm::vec3(0.0f, 1.0f, 0.0f);
						const glm::vec3 targetUp = dir / len;
						const float dotV = std::clamp(glm::dot(curUp, targetUp), -1.0f, 1.0f);
						if (dotV < 0.9999f)
						{
							const glm::vec3 axis = glm::cross(curUp, targetUp);
							if (glm::dot(axis, axis) > 1e-8f)
								b.Rotation = glm::normalize(glm::angleAxis(std::acos(dotV) * 0.35f, glm::normalize(axis)) * b.Rotation);
						}
					}
				}
			}
		}
		else if (m_State == RagdollState::Recovering)
		{
			m_RecoverElapsed += dt;
			++m_Diagnostics.RecoverFrameCount;
			m_RecoverAlpha = std::clamp(m_RecoverElapsed / std::max(1e-3f, m_RecoverDuration), 0.0f, 1.0f);
			if (targetGetUpPose)
			{
				for (size_t i = 0; i < m_Bodies.size() && i < targetGetUpPose->size(); ++i)
				{
					m_Bodies[i].Position = glm::mix(m_Bodies[i].Position, (*targetGetUpPose)[i].Position, m_RecoverAlpha);
					m_Bodies[i].Rotation = glm::normalize(glm::slerp(m_Bodies[i].Rotation, (*targetGetUpPose)[i].Rotation, m_RecoverAlpha));
				}
			}
			if (m_RecoverAlpha >= 1.0f)
				ReturnToAnimated();
		}
	}

	bool RagdollController::BeginRecover(bool standingClearanceFree, float blendDuration)
	{
		if (m_State != RagdollState::Physical || !standingClearanceFree)
			return false;
		m_State = RagdollState::Recovering;
		m_RecoverElapsed = 0.0f;
		m_RecoverDuration = std::max(0.05f, blendDuration);
		m_RecoverAlpha = 0.0f;
		return true;
	}

	void RagdollController::ReturnToAnimated()
	{
		ClearBodies();
		m_State = RagdollState::Animated;
		m_RecoverAlpha = 0.0f;
	}

	void RagdollController::ClearBodies()
	{
		m_Bodies.clear();
	}

	// ---- 3. VehicleSimulation3D ----

	VehicleSimulation3D VehicleSimulation3D::CreateFourWheelSedan()
	{
		VehicleSimulation3D v;
		v.Wheels = {
			{ { -0.85f, -0.25f,  1.35f }, 0.35f, 0.30f, 35000.0f, 4500.0f, 1.15f, true,  false }, // FL
			{ {  0.85f, -0.25f,  1.35f }, 0.35f, 0.30f, 35000.0f, 4500.0f, 1.15f, true,  false }, // FR
			{ { -0.85f, -0.25f, -1.35f }, 0.35f, 0.30f, 35000.0f, 4500.0f, 1.20f, false, true  }, // RL
			{ {  0.85f, -0.25f, -1.35f }, 0.35f, 0.30f, 35000.0f, 4500.0f, 1.20f, false, true  }  // RR
		};
		v.WheelStates.resize(v.Wheels.size());
		return v;
	}

	void VehicleSimulation3D::StepFixed(float fixedDt, const VehicleInput& input,
		const std::function<float(float x, float z)>& groundHeightFn)
	{
		if (fixedDt <= 0.0f) return;
		m_PrevPosition = Position;
		if (WheelStates.size() != Wheels.size())
			WheelStates.resize(Wheels.size());

		const glm::vec3 forward(std::sin(YawRad), 0.0f, std::cos(YawRad));
		const glm::vec3 right(std::cos(YawRad), 0.0f, -std::sin(YawRad));
		const float throttle = std::clamp(input.Throttle, -1.0f, 1.0f);
		const float brake = std::clamp(input.Brake, 0.0f, 1.0f);
		const float steerAngle = std::clamp(input.Steer, -1.0f, 1.0f) * MaxSteerAngleRad;

		glm::vec3 totalForce(0.0f, -9.81f * ChassisMass, 0.0f);
		int groundedDriven = 0;
		for (size_t i = 0; i < Wheels.size(); ++i)
		{
			const auto& w = Wheels[i];
			auto& st = WheelStates[i];
			const glm::vec3 attachWorld = Position + right * w.LocalAttachOffset.x
				+ glm::vec3(0.0f, w.LocalAttachOffset.y, 0.0f) + forward * w.LocalAttachOffset.z;
			const float groundY = groundHeightFn ? groundHeightFn(attachWorld.x, attachWorld.z) : 0.0f;
			const float distToGround = attachWorld.y - groundY;
			const float maxReach = w.SuspensionRestLength + w.Radius;

			if (distToGround <= maxReach)
			{
				st.Grounded = true;
				const float prevComp = st.Compression;
				st.Compression = std::clamp(maxReach - distToGround, 0.0f, w.SuspensionRestLength);
				const float compVel = (st.Compression - prevComp) / fixedDt;
				const float springForce = std::max(0.0f, st.Compression * w.SuspensionStiffness + compVel * w.SuspensionDamping);
				st.VerticalLoad = springForce;
				totalForce.y += springForce;
				st.ContactPoint = { attachWorld.x, groundY, attachWorld.z };
				if (w.Driven) groundedDriven++;
			}
			else
			{
				st.Grounded = false;
				st.Compression = 0.0f;
				st.VerticalLoad = 0.0f;
			}
			st.SteerAngleRad = w.Steerable ? steerAngle : 0.0f;
			st.VisualLocalPosition = w.LocalAttachOffset - glm::vec3(0.0f, w.SuspensionRestLength - st.Compression, 0.0f);
		}

		const float forwardSpeed = glm::dot(Velocity, forward);
		const float lateralSpeed = glm::dot(Velocity, right);
		for (size_t i = 0; i < Wheels.size(); ++i)
		{
			auto& st = WheelStates[i];
			st.SpinAngleRad += (forwardSpeed / std::max(0.05f, Wheels[i].Radius)) * fixedDt;
			st.LateralSlip = st.Grounded ? std::clamp(lateralSpeed / std::max(1.0f, std::abs(forwardSpeed) + 1.0f), -1.0f, 1.0f) : 0.0f;
		}

		if (groundedDriven > 0)
		{
			totalForce += forward * (throttle * MaxEngineForce);
		}
		if (brake > 0.0f || input.Handbrake)
		{
			const float brakeMag = (input.Handbrake ? 1.0f : brake) * MaxBrakeForce;
			if (std::abs(forwardSpeed) > 0.05f)
				totalForce -= forward * ((forwardSpeed > 0.0f ? 1.0f : -1.0f) * brakeMag);
			else
			{
				// Static brake hold (slope parking!).
				Velocity.x *= 0.1f;
				Velocity.z *= 0.1f;
			}
		}
		// Lateral tire grip damping.
		totalForce -= right * (lateralSpeed * ChassisMass * 6.0f);

		Velocity += (totalForce / std::max(1.0f, ChassisMass)) * fixedDt;
		// Prevent braking from reversing direction across zero.
		const float newForwardSpeed = glm::dot(Velocity, forward);
		if ((brake > 0.0f || input.Handbrake) && forwardSpeed * newForwardSpeed < 0.0f)
			Velocity -= forward * newForwardSpeed;

		Position += Velocity * fixedDt;
		if (std::abs(forwardSpeed) > 0.15f && std::abs(steerAngle) > 1e-4f)
			YawRad += (forwardSpeed / 2.7f) * std::tan(steerAngle) * fixedDt;
	}

	glm::vec3 VehicleSimulation3D::GetInterpolatedPosition(float alpha) const
	{
		return glm::mix(m_PrevPosition, Position, std::clamp(alpha, 0.0f, 1.0f));
	}

	// ---- 4. ClothSimulator ----

	ClothSimulator ClothSimulator::CreateFlagGrid(uint32_t cols, uint32_t rows, float spacing, bool pinLeftEdge)
	{
		ClothSimulator sim;
		cols = std::max<uint32_t>(2, cols);
		rows = std::max<uint32_t>(2, rows);
		sim.m_Columns = cols;
		sim.m_Rows = rows;
		sim.m_Vertices.resize(static_cast<size_t>(cols) * rows);
		for (uint32_t y = 0; y < rows; ++y)
		{
			for (uint32_t x = 0; x < cols; ++x)
			{
				const size_t idx = static_cast<size_t>(y) * cols + x;
				const glm::vec3 p(x * spacing, -static_cast<float>(y) * spacing, 0.0f);
				sim.m_Vertices[idx] = { p, p, (pinLeftEdge && x == 0) ? 0.0f : 1.0f };
			}
		}
		auto addC = [&](uint32_t a, uint32_t b, float stiff) {
			const float rest = glm::length(sim.m_Vertices[a].Position - sim.m_Vertices[b].Position);
			sim.m_Constraints.push_back({ a, b, rest, stiff });
		};
		for (uint32_t y = 0; y < rows; ++y)
		{
			for (uint32_t x = 0; x < cols; ++x)
			{
				const uint32_t i = y * cols + x;
				if (x + 1 < cols) addC(i, i + 1, 0.95f);
				if (y + 1 < rows) addC(i, i + cols, 0.95f);
				if (x + 2 < cols) addC(i, i + 2, 0.35f); // bending
				if (y + 2 < rows) addC(i, i + cols * 2, 0.35f);
			}
		}
		return sim;
	}

	void ClothSimulator::TeleportReset(const glm::vec3& worldDelta)
	{
		for (auto& v : m_Vertices)
		{
			v.Position += worldDelta;
			v.PrevPosition = v.Position;
		}
	}

	uint32_t ClothSimulator::CollideWithRigidBodies(const std::vector<DynamicRigidCollider>& colliders,
		const glm::vec3& clothWorldOrigin, float dt, std::vector<PhysicsImpulseFeedback>* outImpulses)
	{
		if (m_Sleeping || colliders.empty() || m_Vertices.empty() || dt <= 1e-6f)
			return 0;
		uint32_t hits = 0;
		const float particleMass = 0.05f;
		for (auto& v : m_Vertices)
		{
			if (v.InvMass <= 0.0f) continue;
			glm::vec3 worldP = clothWorldOrigin + v.Position;
			const glm::vec3 vel = (v.Position - v.PrevPosition) / dt;
			for (const auto& col : colliders)
			{
				glm::vec3 normal(0.0f);
				float pen = 0.0f;
				if (ResolvePointAgainstCollider(col, worldP, 0.02f, normal, pen))
				{
					v.Position = worldP - clothWorldOrigin;
					++hits;
					if (outImpulses && col.IsDynamic)
					{
						const float vn = glm::dot(vel - col.Velocity, normal);
						if (vn < 0.0f)
							outImpulses->push_back({ col.EntityId, normal * (vn * particleMass * 0.5f), worldP });
					}
				}
			}
		}
		return hits;
	}

	void ClothSimulator::BuildRenderMesh(std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices) const
	{
		outVertices.clear();
		outIndices.clear();
		if (m_Columns < 2 || m_Rows < 2 || m_Vertices.size() < static_cast<size_t>(m_Columns) * m_Rows)
			return;
		const size_t n = static_cast<size_t>(m_Columns) * m_Rows;
		outVertices.resize(n);
		std::vector<glm::vec3> accumN(n, glm::vec3(0.0f));

		outIndices.reserve(static_cast<size_t>(m_Columns - 1) * (m_Rows - 1) * 12u);
		for (uint32_t y = 0; y < m_Rows - 1; ++y)
		{
			for (uint32_t x = 0; x < m_Columns - 1; ++x)
			{
				const uint32_t i00 = y * m_Columns + x;
				const uint32_t i10 = i00 + 1;
				const uint32_t i01 = i00 + m_Columns;
				const uint32_t i11 = i01 + 1;
				const glm::vec3 p00 = m_Vertices[i00].Position;
				const glm::vec3 p10 = m_Vertices[i10].Position;
				const glm::vec3 p01 = m_Vertices[i01].Position;
				const glm::vec3 p11 = m_Vertices[i11].Position;
				const glm::vec3 n1 = glm::cross(p10 - p00, p01 - p00);
				const glm::vec3 n2 = glm::cross(p11 - p10, p01 - p10);
				accumN[i00] += n1; accumN[i10] += n1 + n2; accumN[i01] += n1 + n2; accumN[i11] += n2;
				outIndices.insert(outIndices.end(), { i00, i10, i01, i10, i11, i01, i00, i01, i10, i10, i01, i11 });
			}
		}
		const float invW = 1.0f / static_cast<float>(m_Columns - 1);
		const float invH = 1.0f / static_cast<float>(m_Rows - 1);
		for (uint32_t y = 0; y < m_Rows; ++y)
		{
			for (uint32_t x = 0; x < m_Columns; ++x)
			{
				const size_t i = static_cast<size_t>(y) * m_Columns + x;
				const glm::vec3 n = glm::dot(accumN[i], accumN[i]) > 1e-8f ? glm::normalize(accumN[i]) : glm::vec3(0.0f, 0.0f, 1.0f);
				outVertices[i] = Vertex(m_Vertices[i].Position, n, { x * invW, y * invH });
			}
		}
	}

	void ClothSimulator::Step(float dt, const glm::vec3& gravity, const glm::vec3& wind,
		const std::vector<ClothCapsuleCollider>& capsules,
		uint32_t substeps, uint32_t iterations, float cameraDistance)
	{
		if (cameraDistance > SleepDistance)
		{
			m_Sleeping = true;
			return;
		}
		m_Sleeping = false;
		if (dt <= 0.0f || m_Vertices.empty()) return;

		const uint32_t steps = std::clamp<uint32_t>(substeps, 1, 8);
		const float subDt = dt / static_cast<float>(steps);
		const uint32_t iters = std::clamp<uint32_t>(iterations, 1, 16);

		for (uint32_t s = 0; s < steps; ++s)
		{
			for (auto& v : m_Vertices)
			{
				if (v.InvMass <= 0.0f) continue;
				const glm::vec3 vel = (v.Position - v.PrevPosition) * 0.99f;
				v.PrevPosition = v.Position;
				v.Position += vel + (gravity + wind) * (subDt * subDt);
			}

			m_MaxConstraintError = 0.0f;
			for (uint32_t it = 0; it < iters; ++it)
			{
				for (const auto& c : m_Constraints)
				{
					auto& va = m_Vertices[c.A];
					auto& vb = m_Vertices[c.B];
					const float wSum = va.InvMass + vb.InvMass;
					if (wSum <= 0.0f) continue;
					const glm::vec3 delta = vb.Position - va.Position;
					const float dist = glm::length(delta);
					if (dist <= 1e-6f) continue;
					const float err = (dist - c.RestLength);
					if (it + 1 == iters)
						m_MaxConstraintError = std::max(m_MaxConstraintError, std::abs(err));
					const glm::vec3 corr = (delta / dist) * (err * c.Stiffness / wSum);
					if (va.InvMass > 0.0f) va.Position += corr * va.InvMass;
					if (vb.InvMass > 0.0f) vb.Position -= corr * vb.InvMass;
				}
				// Bone capsule collision pushout.
				for (const auto& cap : capsules)
				{
					const glm::vec3 ab = cap.End - cap.Start;
					const float abSq = std::max(1e-6f, glm::dot(ab, ab));
					for (auto& v : m_Vertices)
					{
						if (v.InvMass <= 0.0f) continue;
						const float t = std::clamp(glm::dot(v.Position - cap.Start, ab) / abSq, 0.0f, 1.0f);
						const glm::vec3 closest = cap.Start + ab * t;
						const glm::vec3 diff = v.Position - closest;
						const float d = glm::length(diff);
						if (d < cap.Radius && d > 1e-6f)
							v.Position = closest + (diff / d) * cap.Radius;
					}
				}
			}
		}
	}

	// ---- 5. SoftBodySimulator ----

	SoftBodyValidation SoftBodySimulator::ValidateClosedMesh(const std::vector<uint32_t>& indices)
	{
		SoftBodyValidation v;
		if (indices.size() < 12 || (indices.size() % 3) != 0)
		{
			v.IsClosedManifold = false;
			v.Diagnostic = "SoftBody volume mode requires a closed triangle mesh with at least 4 triangles.";
			return v;
		}
		auto packEdge = [](uint32_t a, uint32_t b) -> uint64_t {
			return (static_cast<uint64_t>(a) << 32) | static_cast<uint64_t>(b);
		};
		std::unordered_map<uint64_t, int> directedCount;
		for (size_t i = 0; i < indices.size(); i += 3)
		{
			const uint32_t i0 = indices[i], i1 = indices[i + 1], i2 = indices[i + 2];
			directedCount[packEdge(i0, i1)]++;
			directedCount[packEdge(i1, i2)]++;
			directedCount[packEdge(i2, i0)]++;
		}
		uint32_t openEdges = 0;
		for (const auto& [edge, cnt] : directedCount)
		{
			const uint32_t a = static_cast<uint32_t>(edge >> 32);
			const uint32_t b = static_cast<uint32_t>(edge & 0xFFFFFFFFu);
			auto rev = directedCount.find(packEdge(b, a));
			if (rev == directedCount.end() || rev->second != cnt)
				openEdges++;
		}
		v.OpenBoundaryEdges = openEdges;
		v.IsClosedManifold = (openEdges == 0);
		if (!v.IsClosedManifold)
			v.Diagnostic = "Non-closed mesh rejected for volume mode (" + std::to_string(openEdges) + " open boundary edges).";
		return v;
	}

	bool SoftBodySimulator::Initialize(const std::vector<glm::vec3>& restPositions,
		const std::vector<uint32_t>& triangleIndices, float volumeStiffness, std::string* outError)
	{
		const auto val = ValidateClosedMesh(triangleIndices);
		if (!val.IsClosedManifold)
		{
			if (outError) *outError = val.Diagnostic;
			return false;
		}
		m_Positions = restPositions;
		m_PrevPositions = restPositions;
		m_Indices = triangleIndices;
		m_VolumeStiffness = std::clamp(volumeStiffness, 0.0f, 1.0f);
		m_EdgeConstraints.clear();
		for (size_t i = 0; i < m_Indices.size(); i += 3)
		{
			const uint32_t tri[3] = { m_Indices[i], m_Indices[i + 1], m_Indices[i + 2] };
			for (int e = 0; e < 3; ++e)
			{
				const uint32_t a = tri[e], b = tri[(e + 1) % 3];
				if (a < b && a < m_Positions.size() && b < m_Positions.size())
					m_EdgeConstraints.push_back({ a, b, glm::length(m_Positions[a] - m_Positions[b]), 0.8f });
			}
		}
		m_RestVolume = std::abs(ComputeCurrentVolume());
		if (m_RestVolume <= 1e-6f)
		{
			if (outError) *outError = "SoftBody mesh has zero rest volume.";
			return false;
		}
		m_Sleeping = false;
		return true;
	}

	float SoftBodySimulator::ComputeCurrentVolume() const
	{
		double vol6 = 0.0;
		for (size_t i = 0; i + 2 < m_Indices.size(); i += 3)
		{
			const glm::vec3& a = m_Positions[m_Indices[i]];
			const glm::vec3& b = m_Positions[m_Indices[i + 1]];
			const glm::vec3& c = m_Positions[m_Indices[i + 2]];
			vol6 += static_cast<double>(glm::dot(a, glm::cross(b, c)));
		}
		return static_cast<float>(vol6 / 6.0);
	}

	float SoftBodySimulator::GetVolumeErrorRatio() const
	{
		if (m_RestVolume <= 1e-6f) return 0.0f;
		return std::abs(std::abs(ComputeCurrentVolume()) - m_RestVolume) / m_RestVolume;
	}

	void SoftBodySimulator::Step(float dt, const glm::vec3& gravity, float floorY, uint32_t iterations)
	{
		if (dt <= 0.0f || m_Positions.empty()) return;
		m_MaxSpeed = 0.0f;
		for (size_t i = 0; i < m_Positions.size(); ++i)
		{
			const glm::vec3 vel = (m_Positions[i] - m_PrevPositions[i]) * 0.985f;
			m_PrevPositions[i] = m_Positions[i];
			m_Positions[i] += vel + gravity * (dt * dt);
		}
		for (uint32_t it = 0; it < std::max<uint32_t>(1, iterations); ++it)
		{
			for (const auto& c : m_EdgeConstraints)
			{
				const glm::vec3 delta = m_Positions[c.B] - m_Positions[c.A];
				const float d = glm::length(delta);
				if (d <= 1e-6f) continue;
				const glm::vec3 corr = (delta / d) * ((d - c.RestLength) * 0.5f * c.Stiffness);
				m_Positions[c.A] += corr;
				m_Positions[c.B] -= corr;
			}
			// Volume-preserving uniform radial pressure correction.
			const float curVol = std::abs(ComputeCurrentVolume());
			if (curVol > 1e-6f && m_RestVolume > 1e-6f)
			{
				glm::vec3 centroid(0.0f);
				for (const auto& p : m_Positions) centroid += p;
				centroid /= static_cast<float>(m_Positions.size());
				const float targetScale = std::cbrt(m_RestVolume / curVol);
				const float scale = glm::mix(1.0f, std::clamp(targetScale, 0.85f, 1.15f), m_VolumeStiffness);
				for (auto& p : m_Positions)
					p = centroid + (p - centroid) * scale;
			}
			for (auto& p : m_Positions)
				if (p.y < floorY) p.y = floorY;
		}
		for (size_t i = 0; i < m_Positions.size(); ++i)
			m_MaxSpeed = std::max(m_MaxSpeed, glm::length(m_Positions[i] - m_PrevPositions[i]) / dt);
		m_Sleeping = (m_MaxSpeed < 0.02f);
	}

	uint32_t SoftBodySimulator::CollideWithRigidBodies(const std::vector<DynamicRigidCollider>& colliders, float dt,
		std::vector<PhysicsImpulseFeedback>* outImpulses)
	{
		if (colliders.empty() || m_Positions.empty() || dt <= 1e-6f)
			return 0;
		uint32_t hits = 0;
		const float nodeMass = 1.0f / std::max<float>(1.0f, static_cast<float>(m_Positions.size()));
		for (size_t i = 0; i < m_Positions.size(); ++i)
		{
			const glm::vec3 vel = (m_Positions[i] - m_PrevPositions[i]) / dt;
			for (const auto& col : colliders)
			{
				glm::vec3 normal(0.0f);
				float pen = 0.0f;
				if (ResolvePointAgainstCollider(col, m_Positions[i], 0.03f, normal, pen))
				{
					++hits;
					m_Sleeping = false;
					if (outImpulses && col.IsDynamic)
					{
						const float vn = glm::dot(vel - col.Velocity, normal);
						if (vn < 0.0f)
							outImpulses->push_back({ col.EntityId, normal * (vn * nodeMass * 4.0f), m_Positions[i] });
					}
				}
			}
		}
		return hits;
	}

	void SoftBodySimulator::BuildRenderMesh(std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices,
		const glm::vec3& localOrigin) const
	{
		outVertices.clear();
		outIndices = m_Indices;
		if (m_Positions.empty() || m_Indices.size() < 3)
			return;
		std::vector<glm::vec3> accumN(m_Positions.size(), glm::vec3(0.0f));
		for (size_t i = 0; i + 2 < m_Indices.size(); i += 3)
		{
			const uint32_t a = m_Indices[i], b = m_Indices[i + 1], c = m_Indices[i + 2];
			if (a >= m_Positions.size() || b >= m_Positions.size() || c >= m_Positions.size()) continue;
			const glm::vec3 fn = glm::cross(m_Positions[b] - m_Positions[a], m_Positions[c] - m_Positions[a]);
			accumN[a] += fn;
			accumN[b] += fn;
			accumN[c] += fn;
		}
		outVertices.resize(m_Positions.size());
		for (size_t i = 0; i < m_Positions.size(); ++i)
		{
			const glm::vec3 lp = m_Positions[i] - localOrigin;
			const glm::vec3 n = glm::dot(accumN[i], accumN[i]) > 1e-8f ? glm::normalize(accumN[i]) : glm::vec3(0.0f, 1.0f, 0.0f);
			outVertices[i] = Vertex(lp, n, { lp.x * 0.5f + 0.5f, lp.y * 0.5f + 0.5f });
		}
	}

} // namespace TomCat
