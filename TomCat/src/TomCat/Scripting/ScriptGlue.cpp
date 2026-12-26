#include "tcpch.h"
#include "TomCat/Asset/TimelineAsset.h"
#include "TomCat/Scene/MontagePlayer.h"
#include "TomCat/Renderer/Model.h"
#include "ScriptGlue.h"
#include "ActionBridge.h"
#include "ScriptGlueInternal.h"

#include "ScriptEngine.h"
#include "ScriptDiagnosticSink.h"
#include "TomCat/Audio/AudioEngine.h"
#include "TomCat/Core/RuntimeBatchBuffer.h"
#include "TomCat/Audio/AudioSceneRuntime.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Core/Application.h"
#include "TomCat/Core/ApplicationPaths.h"
#include "TomCat/Core/Input.h"
#include "TomCat/Core/Log.h"
#include "TomCat/Math/Math.h"
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/SceneInstanceManager.h"
#include "TomCat/Scene/SceneManager.h"
#include "TomCat/Scene/Advanced2D.h"
#include "TomCat/Scene/SpriteAnimation.h"
#include "TomCat/Runtime/RuntimeUI.h"
#include "TomCat/Save/SaveDataStore.h"
#include "TomCat/Utils/PathUtils.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_set>

#include <glm/gtc/type_ptr.hpp>

namespace TomCat::Scripting {

	namespace detail {

		thread_local bool ApplyComponentPropertyImmediately = false;

		namespace {

		class ImmediateComponentPropertyScope
		{
		public:
			ImmediateComponentPropertyScope()
				: m_Previous(ApplyComponentPropertyImmediately)
			{
				ApplyComponentPropertyImmediately = true;
			}

			~ImmediateComponentPropertyScope()
			{
				ApplyComponentPropertyImmediately = m_Previous;
			}

		private:
			bool m_Previous = false;
		};

		}

		int32_t RejectDeferredMutation(const EntityHandleV1& context,
			ScriptStatus status, std::string reason)
		{
			if (!ApplyComponentPropertyImmediately && RequireMainThread())
				ScriptEngine::Get().MarkDeferredCommandBatchFailed(
					context, std::move(reason));
			return Code(status);
		}

		bool IsValidUtf8(std::string_view value)
		{
			const auto* bytes = reinterpret_cast<const uint8_t*>(value.data());
			const size_t size = value.size();
			auto continuation = [&](size_t index)
			{
				return index < size && (bytes[index] & 0xc0u) == 0x80u;
			};
			for (size_t index = 0; index < size;)
			{
				const uint8_t first = bytes[index];
				if (first <= 0x7fu)
				{
					++index;
					continue;
				}
				if (first >= 0xc2u && first <= 0xdfu
					&& continuation(index + 1))
				{
					index += 2;
					continue;
				}
				if (first == 0xe0u && index + 2 < size
					&& bytes[index + 1] >= 0xa0u && bytes[index + 1] <= 0xbfu
					&& continuation(index + 2))
				{
					index += 3;
					continue;
				}
				if (((first >= 0xe1u && first <= 0xecu)
					|| (first >= 0xeeu && first <= 0xefu))
					&& continuation(index + 1) && continuation(index + 2))
				{
					index += 3;
					continue;
				}
				if (first == 0xedu && index + 2 < size
					&& bytes[index + 1] >= 0x80u && bytes[index + 1] <= 0x9fu
					&& continuation(index + 2))
				{
					index += 3;
					continue;
				}
				if (first == 0xf0u && index + 3 < size
					&& bytes[index + 1] >= 0x90u && bytes[index + 1] <= 0xbfu
					&& continuation(index + 2) && continuation(index + 3))
				{
					index += 4;
					continue;
				}
				if (first >= 0xf1u && first <= 0xf3u
					&& continuation(index + 1) && continuation(index + 2)
					&& continuation(index + 3))
				{
					index += 4;
					continue;
				}
				if (first == 0xf4u && index + 3 < size
					&& bytes[index + 1] >= 0x80u && bytes[index + 1] <= 0x8fu
					&& continuation(index + 2) && continuation(index + 3))
				{
					index += 4;
					continue;
				}
				return false;
			}
			return true;
		}

		bool ReadUtf8(NativeUtf8View value, std::string& result)
		{
			if ((!value.Data && value.Length != 0)
				|| value.Length > static_cast<uint64_t>(std::numeric_limits<size_t>::max()))
				return false;
			if (value.Length == 0)
			{
				result.clear();
				return true;
			}
			result.assign(reinterpret_cast<const char*>(value.Data),
				static_cast<size_t>(value.Length));
			return result.find('\0') == std::string::npos && IsValidUtf8(result);
		}

		int32_t WriteUtf8(const std::string& value, uint8_t* buffer,
			uint32_t capacity, uint32_t* required)
		{
			if (!required || value.size() > std::numeric_limits<uint32_t>::max())
				return Code(ScriptStatus::InvalidArgument);
		*required = static_cast<uint32_t>(value.size());
		if (capacity < value.size() || (!buffer && !value.empty()))
			return Code(ScriptStatus::BufferTooSmall);
		if (!value.empty())
			std::memcpy(buffer, value.data(), value.size());
		return Code(ScriptStatus::Success);
	}

		Entity Resolve(EntityHandleV1 handle)
		{
			bool alive = false;
			if (!ScriptEngine::Get().GetProjectedEntityLiveness(handle, alive) || !alive)
				return {};
			return ScriptEngine::Get().ResolveEntity(handle);
		}

		Scene* ResolveScene(EntityHandleV1 handle)
		{
			return ScriptEngine::Get().ResolveScene(handle);
		}

		// An explicit context is never allowed to fall through to a different scene.
		Scene* ResolveInstanceHost(EntityHandleV1 context)
		{
			if (context.SceneSessionId || context.EntityId || context.RuntimeGeneration)
			{
				Entity entity = Resolve(context);
				return entity ? entity.GetScene() : nullptr;
			}
			auto* manager = SceneManager::GetRuntime();
			return manager ? manager->GetActiveScene().get() : nullptr;
		}

		namespace {

		int32_t LogCallback(int32_t level, const NativeUtf8View* message) noexcept
		{
			return Guard([&]()
			{
				std::string text;
				if (!message || !ReadUtf8(*message, text))
					return Code(ScriptStatus::InvalidArgument);
				switch (level)
				{
					case 0: TC_Trace("{0}", text); break;
					case 1: TC_Info("{0}", text); break;
					case 2: TC_Warn("{0}", text); break;
					case 3: TC_Error("{0}", text); break;
					default: TC_Error("{0}", text); break;
				}
				return Code(ScriptStatus::Success);
			});
		}

		int32_t EmitDiagnosticCallback(const NativeDiagnosticV1* value) noexcept
		{
			return Guard([&]()
			{
				if (!value) return Code(ScriptStatus::InvalidArgument);
				std::string message, file;
				if (!ReadUtf8(value->Message, message) || !ReadUtf8(value->File, file))
					return Code(ScriptStatus::InvalidArgument);
				std::string formatted = file.empty() ? message : file + ":"
					+ std::to_string(value->Line) + ":" + std::to_string(value->Column)
					+ ": " + message;
				if (value->Severity >= 2) TC_Error("C#: {0}", formatted);
				else if (value->Severity == 1) TC_Warn("C#: {0}", formatted);
				else TC_Info("C#: {0}", formatted);

				ScriptDiagnostic diagnostic;
				diagnostic.Severity = value->Severity >= 2
					? ScriptDiagnosticSeverity::Error
					: value->Severity == 1
						? ScriptDiagnosticSeverity::Warning
						: ScriptDiagnosticSeverity::Info;
				diagnostic.Message = std::move(message);
				diagnostic.File = file.empty() ? std::filesystem::path{} : UTF8ToPath(file);
				diagnostic.Line = value->Line > 0
					? static_cast<uint32_t>(value->Line) : 0;
				diagnostic.Column = value->Column > 0
					? static_cast<uint32_t>(value->Column) : 0;
				PublishScriptDiagnostic(diagnostic);
				return Code(ScriptStatus::Success);
			});
		}

		int32_t IsMainThreadCallback() noexcept
		{
			return ScriptEngine::Get().IsMainThread() ? 1 : 0;
		}

		}

		namespace {

		int32_t QueryCapabilityCallback(NativeUtf8View name, uint32_t minimumVersion,
			void* output, uint32_t capacity, uint32_t* required) noexcept
		{
			return Guard([&]()
			{
				std::string capability;
				if (!required || !ReadUtf8(name, capability))
					return Code(ScriptStatus::InvalidArgument);
				if (capability == "TomCat.VfxV1")
				{
					const VfxApi api = BuildVfxApi();
					*required = sizeof(api);
					if (minimumVersion > api.Version) return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api)) return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == "TomCat.GameplayAssetsV1")
				{
					const GameplayAssetsApi api = BuildGameplayAssetsApi();
					*required = sizeof(api);
					if (minimumVersion > api.Version) return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api)) return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == "TomCat.NavigationV1")
				{
					const NavigationApi api = BuildNavigationApi();
					*required = sizeof(api);
					if (minimumVersion > api.Version) return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api)) return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == "TomCat.PlayerActionsV1")
				{
					const PlayerActionsApi api = BuildPlayerActionsApi();
					*required = sizeof(api);
					if (minimumVersion > api.Version) return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api)) return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == TextureAssetsCapabilityName)
				{
					const NativeTextureAssetsApiV1 api = BuildTextureAssetsApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version) return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api)) return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
                if (capability == "TomCat.SceneQueriesApiV1")
                {
                    NativeSceneQueriesApiV1 api;
                    api.PlayClip=+[](EntityHandleV1 h,uint64_t clip,NativeUtf8View name,float blend) noexcept {
                        return Guard([&](){
                            if(!RequireMainThread())return Code(ScriptStatus::WrongThread);
                            auto entity=Resolve(h);if(!entity)return Code(ScriptStatus::NotFound);
                            std::string text;if(!ReadUtf8(name,text) || !std::isfinite(blend) || blend<0)return Code(ScriptStatus::InvalidArgument);
                            if (entity.HasComponent<AnimatorComponent>()) {
                                auto& a = entity.GetComponent<AnimatorComponent>();
                                if (a.BindingKind != AnimatorTargetKind::Skeletal) return Code(ScriptStatus::InvalidState);
                                a.Runtime.DirectSkeletalOverrideActive = true;
                                a.Runtime.DirectSkeletalClip = AssetHandle(clip);
                                a.Runtime.DirectSkeletalClipName = std::move(text);
                                a.BlendDuration = blend;
                                a.Runtime.Graph.Playing = true;
                                a.Runtime.Graph.Paused = false;
                                a.Runtime.Graph.Stopped = false;
                                ++a.Runtime.Restart;
                                ++a.Runtime.PoseRevision;
                                return Code(ScriptStatus::Success);
                            }
                            if(!entity.HasComponent<Animator3DComponent>())return Code(ScriptStatus::NotFound);
                            auto& a=entity.GetComponent<Animator3DComponent>();
                            a.Clip=AssetHandle(clip);a.ClipName=std::move(text);a.BlendDuration=blend;a.Playing=true;++a.Runtime.Restart;++a.Runtime.PoseRevision;
                            return Code(ScriptStatus::Success);
                        });
                    };
                    api.ClipClock=+[](EntityHandleV1 h,int32_t* clip,uint64_t* epoch,NativeVector3* clock) noexcept {
                        return Guard([&](){
                            if(!RequireMainThread())return Code(ScriptStatus::WrongThread);
                            if(!clip || !epoch || !clock)return Code(ScriptStatus::InvalidArgument);
                            auto e=Resolve(h);if(!e || !e.HasComponent<SkinnedMeshComponent>())return Code(ScriptStatus::NotFound);
                            const auto& m=e.GetComponent<SkinnedMeshComponent>();
                            *clip=-1;*epoch=0;*clock={};
                            if (e.HasComponent<AnimatorComponent>()) {
                                const auto& a = e.GetComponent<AnimatorComponent>();
                                if (a.BindingKind != AnimatorTargetKind::Skeletal) return Code(ScriptStatus::InvalidState);
                                *epoch = a.Runtime.AppliedRestart;
                                const SkeletonArtifact* activeRig = a.Runtime.CurrentRig ? a.Runtime.CurrentRig : (m.Model ? &m.Model->GetSkeleton() : nullptr);
                                if (activeRig && a.Runtime.Current >= 0 && size_t(a.Runtime.Current) < activeRig->Clips.size()) {
                                    const auto& c = activeRig->Clips[a.Runtime.Current];
                                    const bool loop = a.LoopOverride != AnimatorLoopOverride::Once;
                                    *clip = a.Runtime.Current;
                                    *clock = { loop ? a.Runtime.Time : std::min(a.Runtime.Time, c.Duration), c.Duration, c.FrameRate };
                                }
                                return Code(ScriptStatus::Success);
                            }
                            if(!e.HasComponent<Animator3DComponent>())return Code(ScriptStatus::NotFound);
                            const auto& a=e.GetComponent<Animator3DComponent>();
                            *epoch=a.Runtime.AppliedRestart;
                            const SkeletonArtifact* activeRig = a.Runtime.CurrentRig ? a.Runtime.CurrentRig : (m.Model ? &m.Model->GetSkeleton() : nullptr);
                            if(activeRig && a.Runtime.Current>=0 && size_t(a.Runtime.Current)<activeRig->Clips.size()){
                                const auto& c=activeRig->Clips[a.Runtime.Current];
                                *clip=a.Runtime.Current;*clock={a.Loop?a.Runtime.Time:std::min(a.Runtime.Time,c.Duration),c.Duration,c.FrameRate};
                            }
                            return Code(ScriptStatus::Success);
                        });
                    };
                    api.SetMaterialSlot=+[](EntityHandleV1 h,uint32_t index,uint64_t handle) noexcept {
                        return Guard([&](){
                            if(!RequireMainThread())return Code(ScriptStatus::WrongThread);
                            if(index>=4096)return Code(ScriptStatus::InvalidArgument);
                            auto e=Resolve(h);if(!e)return Code(ScriptStatus::NotFound);
                            MeshComponent* m=e.HasComponent<SkinnedMeshComponent>()?static_cast<MeshComponent*>(&e.GetComponent<SkinnedMeshComponent>()):
                                e.HasComponent<MeshComponent>()?&e.GetComponent<MeshComponent>():nullptr;
                            if(!m)return Code(ScriptStatus::NotFound);
                            if(m->MaterialSlots.size()<=index)m->MaterialSlots.resize(index+1,AssetHandle(0));
                            if(index<m->InstanceMaterials.size())m->InstanceMaterials[index].reset();
                            m->MaterialSlots[index]=AssetHandle(handle);return Code(ScriptStatus::Success);
                        });
                    };
                    api.SetInstanceValue=+[](EntityHandleV1 h,uint32_t slot,int32_t field,NativeVector4 v,uint64_t tex) noexcept {
                        return Guard([&](){
                            if(!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            auto scene=ResolveScene(h);auto e=Resolve(h);
                            if(!scene || !e) return Code(ScriptStatus::NotFound);
                            auto* mesh=e.HasComponent<SkinnedMeshComponent>()?static_cast<MeshComponent*>(&e.GetComponent<SkinnedMeshComponent>()):
                                e.HasComponent<MeshComponent>()?&e.GetComponent<MeshComponent>():nullptr;
                            if(!mesh) return Code(ScriptStatus::NotFound);
                            return Code(scene->SetMaterialInstanceValue(*mesh,slot,field,{v.X,v.Y,v.Z,v.W},AssetHandle(tex))?
                                ScriptStatus::Success:ScriptStatus::InvalidArgument);
                        });
                    };
                    api.ScreenRay = +[](EntityHandleV1 camera, NativeVector2 point, NativeVector3* origin, NativeVector3* direction) noexcept {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            if (!origin || !direction) return Code(ScriptStatus::InvalidArgument);
                            auto scene=ResolveScene(camera);
                            auto entity=Resolve(camera);
                            if (!scene || !entity) return Code(ScriptStatus::NotFound);
                            glm::vec3 a,b;
                            if (!scene->ScreenPointToRay(entity,ToGlm(point),a,b)) return Code(ScriptStatus::InvalidState);
                            *origin=ToNative(a); *direction=ToNative(b);
                            return Code(ScriptStatus::Success);
                        });
                    };
                    api.Raycast = +[](EntityHandleV1 context, NativeVector3 origin, NativeVector3 direction, float maxDistance, NativeMeshRayHit* result) noexcept {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            if (!result) return Code(ScriptStatus::InvalidArgument);
                            auto scene=ResolveScene(context);
                            if (!scene || !Resolve(context)) return Code(ScriptStatus::NotFound);
                            *result={};
                            if (auto hit=scene->RaycastMesh(ToGlm(origin),ToGlm(direction),maxDistance))
                                *result={ToHandle(context,scene->FindEntityByUUID(hit->EntityID)),ToNative(hit->Point),ToNative(hit->Normal),hit->Distance};
                            return Code(ScriptStatus::Success);
                        });
                    };
                    api.InstantiatePrefabEx = +[](EntityHandleV1 context, uint64_t prefabHandle,
                        NativeVector3 worldPosition, NativeVector3 worldRotationEuler, int32_t hasRotation,
                        EntityHandleV1 parent, EntityHandleV1* reservedRoot) noexcept {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            if (!reservedRoot) return Code(ScriptStatus::InvalidArgument);
                            *reservedRoot = {};
                            return ScriptEngine::Get().QueueInstantiatePrefabEx(context, prefabHandle,
                                worldPosition, worldRotationEuler, hasRotation != 0, parent, *reservedRoot)
                                ? Code(ScriptStatus::Success) : Code(ScriptStatus::InvalidArgument);
                        });
                    };
                    api.DebugDrawLine = +[](EntityHandleV1 context, NativeVector3 start,
                        NativeVector3 end, NativeVector4 color, float duration) noexcept {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            auto scene = ResolveScene(context);
                            if (!scene || !Resolve(context)) return Code(ScriptStatus::NotFound);
                            scene->AddDebugLine(ToGlm(start), ToGlm(end),
                                { color.X, color.Y, color.Z, color.W }, duration);
                            return Code(ScriptStatus::Success);
                        });
                    };
                    api.SetAnimationLayer = +[](EntityHandleV1 h, uint64_t clipHandle,
                        NativeUtf8View clipName, NativeUtf8View maskRootBone, float weight, float speed, int32_t loop) noexcept {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            auto e = Resolve(h);
                            if (!e) return Code(ScriptStatus::NotFound);
                            std::string nameText, maskText;
                            if (!ReadUtf8(clipName, nameText) || !ReadUtf8(maskRootBone, maskText)
                                || !std::isfinite(weight) || !std::isfinite(speed))
                                return Code(ScriptStatus::InvalidArgument);
                            Animator3DComponent::OverlayLayer* ovPtr = nullptr;
                            uint64_t* poseRevPtr = nullptr;
                            if (e.HasComponent<AnimatorComponent>()) {
                                auto& anim = e.GetComponent<AnimatorComponent>();
                                if (anim.BindingKind != AnimatorTargetKind::Skeletal) return Code(ScriptStatus::InvalidState);
                                ovPtr = &anim.Runtime.Overlay;
                                poseRevPtr = &anim.Runtime.PoseRevision;
                            } else if (e.HasComponent<Animator3DComponent>()) {
                                auto& anim = e.GetComponent<Animator3DComponent>();
                                ovPtr = &anim.Runtime.Overlay;
                                poseRevPtr = &anim.Runtime.PoseRevision;
                            } else return Code(ScriptStatus::NotFound);
                            auto& ov = *ovPtr;
                            const bool clipChanged = uint64_t(ov.Clip) != clipHandle || ov.ClipName != nameText;
                            ov.Clip = AssetHandle(clipHandle);
                            ov.ClipName = std::move(nameText);
                            ov.MaskRootBone = std::move(maskText);
                            ov.Weight = std::clamp(weight, 0.0f, 1.0f);
                            ov.Speed = std::clamp(speed, 0.0f, 100.0f);
                            ov.Loop = loop != 0;
                            if (clipChanged) ov.Time = 0.0f;
                            ++(*poseRevPtr);
                            return Code(ScriptStatus::Success);
                        });
                    };
                    api.SetBoneOverride = +[](EntityHandleV1 h, NativeUtf8View boneName,
                        NativeVector4 rotQuat, float weight, int32_t additive, int32_t clearAll) noexcept {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            auto e = Resolve(h);
                            if (!e) return Code(ScriptStatus::NotFound);
                            std::vector<Animator3DComponent::BoneOverride>* listPtr = nullptr;
                            uint64_t* poseRevPtr = nullptr;
                            if (e.HasComponent<AnimatorComponent>()) {
                                auto& anim = e.GetComponent<AnimatorComponent>();
                                if (anim.BindingKind != AnimatorTargetKind::Skeletal) return Code(ScriptStatus::InvalidState);
                                listPtr = &anim.Runtime.BoneOverrides;
                                poseRevPtr = &anim.Runtime.PoseRevision;
                            } else if (e.HasComponent<Animator3DComponent>()) {
                                auto& anim = e.GetComponent<Animator3DComponent>();
                                listPtr = &anim.Runtime.BoneOverrides;
                                poseRevPtr = &anim.Runtime.PoseRevision;
                            } else return Code(ScriptStatus::NotFound);
                            auto& list = *listPtr;
                            if (clearAll != 0) { list.clear(); ++(*poseRevPtr); return Code(ScriptStatus::Success); }
                            std::string nameText;
                            if (!ReadUtf8(boneName, nameText) || nameText.empty() || !std::isfinite(weight)
                                || !std::isfinite(rotQuat.X) || !std::isfinite(rotQuat.Y)
                                || !std::isfinite(rotQuat.Z) || !std::isfinite(rotQuat.W))
                                return Code(ScriptStatus::InvalidArgument);
                            glm::quat q(rotQuat.W, rotQuat.X, rotQuat.Y, rotQuat.Z);
                            const float qLenSq = glm::dot(q, q);
                            if (!std::isfinite(qLenSq) || qLenSq < 1e-6f) q = glm::quat(1, 0, 0, 0);
                            else q = glm::normalize(q);
                            for (auto& item : list) {
                                if (item.BoneName == nameText) {
                                    item.Rotation = q; item.Weight = std::clamp(weight, 0.0f, 1.0f); item.Additive = additive != 0;
                                    ++(*poseRevPtr);
                                    return Code(ScriptStatus::Success);
                                }
                            }
                            list.push_back({ std::move(nameText), q, std::clamp(weight, 0.0f, 1.0f), additive != 0 });
                            ++(*poseRevPtr);
                            return Code(ScriptStatus::Success);
                        });
                    };
                    api.ControlParticle3D = +[](EntityHandleV1 h, int32_t action, int32_t count, int32_t* outLiveCount) noexcept {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            auto scene = ResolveScene(h); auto e = Resolve(h);
                            if (!scene || !e) return Code(ScriptStatus::NotFound);
                            if (action < 0 || action > 4 || (action == 3 && count < 0))
                                return Code(ScriptStatus::InvalidArgument);
                            if (e.HasComponent<ParticleSystemComponent>() && !e.HasComponent<ParticleSystem3D>()) {
                                auto& ps = e.GetComponent<ParticleSystemComponent>();
                                if (ps.Config.Dimension != ParticleDimension::XYZ) return Code(ScriptStatus::InvalidState);
                                if (action == 0) { ps.Config.EmissionEnabled = true; ParticleCore::Play(ps.Runtime.Simulation, ps.Config); ScriptEngine::Get().NotifyImmediateMutation(); }
                                else if (action == 1) { ps.Config.EmissionEnabled = false; ParticleCore::StopEmitting(ps.Runtime.Simulation); ScriptEngine::Get().NotifyImmediateMutation(); }
                                else if (action == 2) { ParticleCore::StopAndClear(ps.Runtime.Simulation); }
                                else if (action == 3 && count > 0) {
                                    const bool ws = ps.Config.SimulationSpace == ParticleSimulationSpace::World;
                                    const glm::mat4 world = ws && e.HasComponent<Transform>() ? scene->GetRuntimeRenderTransform(e.GetUUID()) : glm::mat4(1.0f);
                                    ParticleCore::Emit(ps.Runtime.Simulation, ps.Config, count, ws ? &world : nullptr);
                                }
                                if (outLiveCount) *outLiveCount = static_cast<int32_t>(ps.Runtime.Simulation.LiveCount());
                                return Code(ScriptStatus::Success);
                            }
                            if (!e.HasComponent<ParticleSystem3D>()) return Code(ScriptStatus::NotFound);
                            auto& ps = e.GetComponent<ParticleSystem3D>();
                            if (action == 0) { ps.Emitting = true; ps.Runtime.Started = false; ps.Runtime.Elapsed = 0.0f; ScriptEngine::Get().NotifyImmediateMutation(); }
                            else if (action == 1) { ps.Emitting = false; ScriptEngine::Get().NotifyImmediateMutation(); }
                            else if (action == 2) { ps.Runtime.Live.clear(); ps.Runtime.Accumulator = 0.0; ps.Runtime.Elapsed = 0.0f; ps.Runtime.Started = false; }
                            else if (action == 3 && count > 0) {
                                const size_t limit = static_cast<size_t>(std::clamp(ps.MaxParticles, 0, 100000));
                                const glm::mat4 world = ps.WorldSpace && e.HasComponent<Transform>()
                                    ? scene->GetRuntimeRenderTransform(e.GetUUID()) : glm::mat4(1.0f);
                                glm::mat3 worldRot(1.0f);
                                if (ps.WorldSpace) {
                                    for (int col = 0; col < 3; ++col) {
                                        const glm::vec3 axis = glm::vec3(world[col]);
                                        const float len = glm::length(axis);
                                        worldRot[col] = len > 1e-6f ? (axis / len) : glm::vec3(col == 0, col == 1, col == 2);
                                    }
                                }
                                uint32_t& seed = ps.Runtime.Random;
                                auto rnd = [&]() { seed = 1664525u * seed + 1013904223u; return float(seed >> 8) * (1.f / 16777216.f); };
                                for (int32_t i = 0; i < count && ps.Runtime.Live.size() < limit; ++i) {
                                    const float az = rnd() * 6.2831853f;
                                    const float z = ps.Shape == 2 ? rnd()
                                        : (ps.Shape == 3
                                            ? glm::mix(std::cos(glm::radians(std::clamp(ps.ConeAngle, 0.0f, 179.0f))), 1.0f, rnd())
                                            : 2.0f * rnd() - 1.0f);
                                    const float r = std::sqrt(std::max(0.0f, 1.0f - z * z));
                                    glm::vec3 dir{ std::cos(az) * r, std::sin(az) * r, z };
                                    glm::vec3 off{ 0.0f };
                                    if (ps.Shape == 1 || ps.Shape == 2 || ps.Shape == 3)
                                        off = dir * std::cbrt(rnd()) * std::max(0.0f, ps.Radius);
                                    else if (ps.Shape == 4)
                                        off = (glm::vec3(rnd(), rnd(), rnd()) * 2.0f - 1.0f) * std::max(0.0f, ps.Radius);
                                    const float spd = std::max(0.0f, ps.Speed + (rnd() * 2.0f - 1.0f) * ps.SpeedVariance);
                                    const float life = std::max(0.01f, ps.Lifetime + (rnd() * 2.0f - 1.0f) * ps.LifetimeVariance);
                                    const float sizeMul = std::max(0.05f, 1.0f + (rnd() * 2.0f - 1.0f) * ps.SizeVariance);
                                    glm::vec3 vel = dir * spd;
                                    if (ps.WorldSpace) { off = glm::vec3(world * glm::vec4(off, 1.0f)); vel = worldRot * vel; }
                                    const float rot = (std::abs(ps.AngularVelocity) > 1e-4f) ? rnd() * 6.2831853f : 0.0f;
                                    ps.Runtime.Live.push_back({ off, vel, 0.0f, life, sizeMul, rot });
                                }
                            }
                            if (outLiveCount) *outLiveCount = static_cast<int32_t>(ps.Runtime.Live.size());
                            return Code(ScriptStatus::Success);
                        });
                    };
                    api.ControlTrail3D = +[](EntityHandleV1 h, int32_t clear) noexcept {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            auto e = Resolve(h);
                            if (!e || !e.HasComponent<TrailRenderer3D>()) return Code(ScriptStatus::NotFound);
                            if (clear != 0) e.GetComponent<TrailRenderer3D>().Runtime.Points.clear();
                            return Code(ScriptStatus::Success);
                        });
                    };
                    api.SetLinePoints = +[](EntityHandleV1 h, const NativeVector3* points, uint32_t count, int32_t worldSpace) noexcept {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            if (count > 0 && !points) return Code(ScriptStatus::InvalidArgument);
                            if (count > 16384) return Code(ScriptStatus::InvalidArgument);
                            for (uint32_t i = 0; i < count; ++i) {
                                if (!std::isfinite(points[i].X) || !std::isfinite(points[i].Y) || !std::isfinite(points[i].Z))
                                    return Code(ScriptStatus::InvalidArgument);
                            }
                            auto e = Resolve(h);
                            if (!e || !e.HasComponent<LineRenderer>()) return Code(ScriptStatus::NotFound);
                            auto& lr = e.GetComponent<LineRenderer>();
                            if (count > 0)
                                lr.WorldSpace = worldSpace != 0;
                            lr.Points.resize(count);
                            for (uint32_t i = 0; i < count; ++i)
                                lr.Points[i] = { points[i].X, points[i].Y, points[i].Z };
                            ScriptEngine::Get().NotifyImmediateMutation();
                            return Code(ScriptStatus::Success);
                        });
                    };
                    *required=sizeof(api);
                    if (minimumVersion>api.Version) return Code(ScriptStatus::VersionMismatch);
                    if (!output || capacity<sizeof(api)) return Code(ScriptStatus::BufferTooSmall);
                    std::memcpy(output,&api,sizeof(api));
                    return Code(ScriptStatus::Success);
                }
				if (capability == Physics3DCapabilityName)
				{
					NativePhysics3DApiV1 api;
					api.GetLinearVelocity = +[](EntityHandleV1 h, NativeVector3* value) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (!value) return Code(ScriptStatus::InvalidArgument);
							auto scene = ResolveScene(h); auto e = Resolve(h);
							if (!scene || !e) return Code(ScriptStatus::NotFound);
							auto v = scene->GetLinearVelocity3D(e.GetUUID());
							if (!v) return Code(ScriptStatus::NotFound);
							*value = ToNative(*v);
							return Code(ScriptStatus::Success);
						});
					};
					api.SetLinearVelocity = +[](EntityHandleV1 h, NativeVector3 value) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							auto scene = ResolveScene(h); auto e = Resolve(h);
							if (!scene || !e) return Code(ScriptStatus::NotFound);
							return Code(scene->SetLinearVelocity3D(e.GetUUID(), ToGlm(value)) ? ScriptStatus::Success : ScriptStatus::InvalidState);
						});
					};
					api.GetAngularVelocity = +[](EntityHandleV1 h, NativeVector3* value) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (!value) return Code(ScriptStatus::InvalidArgument);
							auto scene = ResolveScene(h); auto e = Resolve(h);
							if (!scene || !e) return Code(ScriptStatus::NotFound);
							auto v = scene->GetAngularVelocity3D(e.GetUUID());
							if (!v) return Code(ScriptStatus::NotFound);
							*value = ToNative(*v);
							return Code(ScriptStatus::Success);
						});
					};
					api.SetAngularVelocity = +[](EntityHandleV1 h, NativeVector3 value) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							auto scene = ResolveScene(h); auto e = Resolve(h);
							if (!scene || !e) return Code(ScriptStatus::NotFound);
							return Code(scene->SetAngularVelocity3D(e.GetUUID(), ToGlm(value)) ? ScriptStatus::Success : ScriptStatus::InvalidState);
						});
					};
					api.AddForce = +[](EntityHandleV1 h, NativeVector3 force, int32_t mode) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (mode < 0 || mode > 3) return Code(ScriptStatus::InvalidArgument);
							auto scene = ResolveScene(h); auto e = Resolve(h);
							if (!scene || !e) return Code(ScriptStatus::NotFound);
							return Code(scene->AddForce3D(e.GetUUID(), ToGlm(force), static_cast<ForceMode3D>(mode)) ? ScriptStatus::Success : ScriptStatus::InvalidState);
						});
					};
					api.AddForceAtPosition = +[](EntityHandleV1 h, NativeVector3 force, NativeVector3 position, int32_t mode) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (mode < 0 || mode > 3) return Code(ScriptStatus::InvalidArgument);
							auto scene = ResolveScene(h); auto e = Resolve(h);
							if (!scene || !e) return Code(ScriptStatus::NotFound);
							return Code(scene->AddForceAtPosition3D(e.GetUUID(), ToGlm(force), ToGlm(position), static_cast<ForceMode3D>(mode)) ? ScriptStatus::Success : ScriptStatus::InvalidState);
						});
					};
					api.AddTorque = +[](EntityHandleV1 h, NativeVector3 torque, int32_t mode) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (mode < 0 || mode > 3) return Code(ScriptStatus::InvalidArgument);
							auto scene = ResolveScene(h); auto e = Resolve(h);
							if (!scene || !e) return Code(ScriptStatus::NotFound);
							return Code(scene->AddTorque3D(e.GetUUID(), ToGlm(torque), static_cast<ForceMode3D>(mode)) ? ScriptStatus::Success : ScriptStatus::InvalidState);
						});
					};
					api.MovePosition = +[](EntityHandleV1 h, NativeVector3 position) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							auto scene = ResolveScene(h); auto e = Resolve(h);
							if (!scene || !e) return Code(ScriptStatus::NotFound);
							return Code(scene->MovePosition3D(e.GetUUID(), ToGlm(position)) ? ScriptStatus::Success : ScriptStatus::InvalidState);
						});
					};
					api.MoveRotation = +[](EntityHandleV1 h, NativeVector3 euler) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							auto scene = ResolveScene(h); auto e = Resolve(h);
							if (!scene || !e) return Code(ScriptStatus::NotFound);
							return Code(scene->MoveRotation3D(e.GetUUID(), ToGlm(euler)) ? ScriptStatus::Success : ScriptStatus::InvalidState);
						});
					};
					api.WakeUp = +[](EntityHandleV1 h) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							auto scene = ResolveScene(h); auto e = Resolve(h);
							if (!scene || !e) return Code(ScriptStatus::NotFound);
							return Code(scene->WakeUp3D(e.GetUUID()) ? ScriptStatus::Success : ScriptStatus::InvalidState);
						});
					};
					api.Sleep = +[](EntityHandleV1 h) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							auto scene = ResolveScene(h); auto e = Resolve(h);
							if (!scene || !e) return Code(ScriptStatus::NotFound);
							return Code(scene->Sleep3D(e.GetUUID()) ? ScriptStatus::Success : ScriptStatus::InvalidState);
						});
					};
					api.IsSleeping = +[](EntityHandleV1 h, int32_t* sleeping) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (!sleeping) return Code(ScriptStatus::InvalidArgument);
							auto scene = ResolveScene(h); auto e = Resolve(h);
							if (!scene || !e) return Code(ScriptStatus::NotFound);
							*sleeping = scene->IsSleeping3D(e.GetUUID()) ? 1 : 0;
							return Code(ScriptStatus::Success);
						});
					};
					api.MoveCharacter = +[](EntityHandleV1 h, NativeVector3 displacement, float dt) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							auto scene = ResolveScene(h); auto e = Resolve(h);
							if (!scene || !e) return Code(ScriptStatus::NotFound);
							return Code(scene->MoveCharacter3D(e.GetUUID(), ToGlm(displacement), dt) ? ScriptStatus::Success : ScriptStatus::InvalidState);
						});
					};
					api.TeleportCharacter = +[](EntityHandleV1 h, NativeVector3 position) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							auto scene = ResolveScene(h); auto e = Resolve(h);
							if (!scene || !e) return Code(ScriptStatus::NotFound);
							return Code(scene->TeleportCharacter3D(e.GetUUID(), ToGlm(position)) ? ScriptStatus::Success : ScriptStatus::InvalidState);
						});
					};
					api.GetCharacterState = +[](EntityHandleV1 h, NativeCharacterState3D* state) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (!state) return Code(ScriptStatus::InvalidArgument);
							auto scene = ResolveScene(h); auto e = Resolve(h);
							if (!scene || !e || !e.HasComponent<CharacterController3D>()) return Code(ScriptStatus::NotFound);
							const auto& cc = e.GetComponent<CharacterController3D>();
							state->IsGrounded = cc.IsGrounded ? 1 : 0;
							state->CollisionFlags = cc.CollisionFlags;
							state->GroundEntity = uint64_t(cc.GroundEntity) ? ToHandle(h, scene->FindEntityByUUID(cc.GroundEntity)) : EntityHandleV1{};
							state->GroundNormal = ToNative(cc.GroundNormal);
							state->Velocity = ToNative(cc.Velocity);
							return Code(ScriptStatus::Success);
						});
					};
					auto packHit = [](EntityHandleV1 ctx, Scene& scene, const RaycastHit3D& hit) -> NativeRaycastHit3D {
						return { ToHandle(ctx, scene.FindEntityByUUID(hit.Entity)), ToNative(hit.Point), ToNative(hit.Normal),
							hit.Distance, hit.IsTrigger ? 1 : 0, hit.CollisionLayer };
					};
					api.Raycast = +[](EntityHandleV1 ctx, NativeVector3 origin, NativeVector3 dir, float maxDist,
						uint32_t mask, int32_t triggers, NativeRaycastHit3D* result) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (!result) return Code(ScriptStatus::InvalidArgument);
							auto scene = ResolveScene(ctx);
							if (!scene || !Resolve(ctx)) return Code(ScriptStatus::NotFound);
							*result = {};
							if (auto hit = scene->Raycast3D(ToGlm(origin), ToGlm(dir), maxDist, static_cast<uint16_t>(mask), triggers != 0))
								*result = { ToHandle(ctx, scene->FindEntityByUUID(hit->Entity)), ToNative(hit->Point), ToNative(hit->Normal),
									hit->Distance, hit->IsTrigger ? 1 : 0, hit->CollisionLayer };
							return Code(ScriptStatus::Success);
						});
					};
					api.RaycastAll = +[](EntityHandleV1 ctx, NativeVector3 origin, NativeVector3 dir, float maxDist,
						uint32_t mask, int32_t triggers, NativeRaycastHit3D* hits, uint32_t capacity, uint32_t* required) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (!required) return Code(ScriptStatus::InvalidArgument);
							auto scene = ResolveScene(ctx);
							if (!scene || !Resolve(ctx)) return Code(ScriptStatus::NotFound);
							auto all = scene->RaycastAll3D(ToGlm(origin), ToGlm(dir), maxDist, static_cast<uint16_t>(mask), triggers != 0);
							*required = static_cast<uint32_t>(all.size());
							if (all.empty()) return Code(ScriptStatus::Success);
							if (!hits || capacity < all.size()) return Code(ScriptStatus::BufferTooSmall);
							for (size_t i = 0; i < all.size(); ++i)
								hits[i] = { ToHandle(ctx, scene->FindEntityByUUID(all[i].Entity)), ToNative(all[i].Point), ToNative(all[i].Normal),
									all[i].Distance, all[i].IsTrigger ? 1 : 0, all[i].CollisionLayer };
							return Code(ScriptStatus::Success);
						});
					};
					api.SphereCast = +[](EntityHandleV1 ctx, NativeVector3 origin, float radius, NativeVector3 dir,
						float maxDist, uint32_t mask, int32_t triggers, NativeRaycastHit3D* result) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (!result) return Code(ScriptStatus::InvalidArgument);
							auto scene = ResolveScene(ctx);
							if (!scene || !Resolve(ctx)) return Code(ScriptStatus::NotFound);
							*result = {};
							if (auto hit = scene->SphereCast3D(ToGlm(origin), radius, ToGlm(dir), maxDist, static_cast<uint16_t>(mask), triggers != 0))
								*result = { ToHandle(ctx, scene->FindEntityByUUID(hit->Entity)), ToNative(hit->Point), ToNative(hit->Normal),
									hit->Distance, hit->IsTrigger ? 1 : 0, hit->CollisionLayer };
							return Code(ScriptStatus::Success);
						});
					};
					api.BoxCast = +[](EntityHandleV1 ctx, NativeVector3 origin, NativeVector3 halfExtents, NativeVector3 euler,
						NativeVector3 dir, float maxDist, uint32_t mask, int32_t triggers, NativeRaycastHit3D* result) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (!result) return Code(ScriptStatus::InvalidArgument);
							auto scene = ResolveScene(ctx);
							if (!scene || !Resolve(ctx)) return Code(ScriptStatus::NotFound);
							*result = {};
							if (auto hit = scene->BoxCast3D(ToGlm(origin), ToGlm(halfExtents), ToGlm(euler), ToGlm(dir), maxDist, static_cast<uint16_t>(mask), triggers != 0))
								*result = { ToHandle(ctx, scene->FindEntityByUUID(hit->Entity)), ToNative(hit->Point), ToNative(hit->Normal),
									hit->Distance, hit->IsTrigger ? 1 : 0, hit->CollisionLayer };
							return Code(ScriptStatus::Success);
						});
					};
					api.CapsuleCast = +[](EntityHandleV1 ctx, NativeVector3 origin, float radius, float height, int32_t axis,
						NativeVector3 euler, NativeVector3 dir, float maxDist, uint32_t mask, int32_t triggers, NativeRaycastHit3D* result) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (!result) return Code(ScriptStatus::InvalidArgument);
							auto scene = ResolveScene(ctx);
							if (!scene || !Resolve(ctx)) return Code(ScriptStatus::NotFound);
							*result = {};
							if (auto hit = scene->CapsuleCast3D(ToGlm(origin), radius, height, axis, ToGlm(euler), ToGlm(dir), maxDist, static_cast<uint16_t>(mask), triggers != 0))
								*result = { ToHandle(ctx, scene->FindEntityByUUID(hit->Entity)), ToNative(hit->Point), ToNative(hit->Normal),
									hit->Distance, hit->IsTrigger ? 1 : 0, hit->CollisionLayer };
							return Code(ScriptStatus::Success);
						});
					};
					api.OverlapSphere = +[](EntityHandleV1 ctx, NativeVector3 center, float radius, uint32_t mask,
						int32_t triggers, NativePhysicsQueryHit3D* hits, uint32_t capacity, uint32_t* required) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (!required) return Code(ScriptStatus::InvalidArgument);
							auto scene = ResolveScene(ctx);
							if (!scene || !Resolve(ctx)) return Code(ScriptStatus::NotFound);
							auto all = scene->OverlapSphere3D(ToGlm(center), radius, static_cast<uint16_t>(mask), triggers != 0);
							*required = static_cast<uint32_t>(all.size());
							if (all.empty()) return Code(ScriptStatus::Success);
							if (!hits || capacity < all.size()) return Code(ScriptStatus::BufferTooSmall);
							for (size_t i = 0; i < all.size(); ++i)
								hits[i] = { ToHandle(ctx, scene->FindEntityByUUID(all[i].Entity)), all[i].IsTrigger ? 1 : 0, all[i].CollisionLayer };
							return Code(ScriptStatus::Success);
						});
					};
					api.OverlapBox = +[](EntityHandleV1 ctx, NativeVector3 center, NativeVector3 halfExtents, NativeVector3 euler,
						uint32_t mask, int32_t triggers, NativePhysicsQueryHit3D* hits, uint32_t capacity, uint32_t* required) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (!required) return Code(ScriptStatus::InvalidArgument);
							auto scene = ResolveScene(ctx);
							if (!scene || !Resolve(ctx)) return Code(ScriptStatus::NotFound);
							auto all = scene->OverlapBox3D(ToGlm(center), ToGlm(halfExtents), ToGlm(euler), static_cast<uint16_t>(mask), triggers != 0);
							*required = static_cast<uint32_t>(all.size());
							if (all.empty()) return Code(ScriptStatus::Success);
							if (!hits || capacity < all.size()) return Code(ScriptStatus::BufferTooSmall);
							for (size_t i = 0; i < all.size(); ++i)
								hits[i] = { ToHandle(ctx, scene->FindEntityByUUID(all[i].Entity)), all[i].IsTrigger ? 1 : 0, all[i].CollisionLayer };
							return Code(ScriptStatus::Success);
						});
					};
					api.OverlapCapsule = +[](EntityHandleV1 ctx, NativeVector3 center, float radius, float height, int32_t axis,
						NativeVector3 euler, uint32_t mask, int32_t triggers, NativePhysicsQueryHit3D* hits, uint32_t capacity, uint32_t* required) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (!required) return Code(ScriptStatus::InvalidArgument);
							auto scene = ResolveScene(ctx);
							if (!scene || !Resolve(ctx)) return Code(ScriptStatus::NotFound);
							auto all = scene->OverlapCapsule3D(ToGlm(center), radius, height, axis, ToGlm(euler), static_cast<uint16_t>(mask), triggers != 0);
							*required = static_cast<uint32_t>(all.size());
							if (all.empty()) return Code(ScriptStatus::Success);
							if (!hits || capacity < all.size()) return Code(ScriptStatus::BufferTooSmall);
							for (size_t i = 0; i < all.size(); ++i)
								hits[i] = { ToHandle(ctx, scene->FindEntityByUUID(all[i].Entity)), all[i].IsTrigger ? 1 : 0, all[i].CollisionLayer };
							return Code(ScriptStatus::Success);
						});
					};
					api.CheckSphere = +[](EntityHandleV1 ctx, NativeVector3 center, float radius, uint32_t mask,
						int32_t triggers, int32_t* hit) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (!hit) return Code(ScriptStatus::InvalidArgument);
							auto scene = ResolveScene(ctx);
							if (!scene || !Resolve(ctx)) return Code(ScriptStatus::NotFound);
							*hit = scene->CheckSphere3D(ToGlm(center), radius, static_cast<uint16_t>(mask), triggers != 0) ? 1 : 0;
							return Code(ScriptStatus::Success);
						});
					};
					api.CheckBox = +[](EntityHandleV1 ctx, NativeVector3 center, NativeVector3 halfExtents, NativeVector3 euler,
						uint32_t mask, int32_t triggers, int32_t* hit) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (!hit) return Code(ScriptStatus::InvalidArgument);
							auto scene = ResolveScene(ctx);
							if (!scene || !Resolve(ctx)) return Code(ScriptStatus::NotFound);
							*hit = scene->CheckBox3D(ToGlm(center), ToGlm(halfExtents), ToGlm(euler), static_cast<uint16_t>(mask), triggers != 0) ? 1 : 0;
							return Code(ScriptStatus::Success);
						});
					};
					api.CheckCapsule = +[](EntityHandleV1 ctx, NativeVector3 center, float radius, float height, int32_t axis,
						NativeVector3 euler, uint32_t mask, int32_t triggers, int32_t* hit) noexcept {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (!hit) return Code(ScriptStatus::InvalidArgument);
							auto scene = ResolveScene(ctx);
							if (!scene || !Resolve(ctx)) return Code(ScriptStatus::NotFound);
							*hit = scene->CheckCapsule3D(ToGlm(center), radius, height, axis, ToGlm(euler), static_cast<uint16_t>(mask), triggers != 0) ? 1 : 0;
							return Code(ScriptStatus::Success);
						});
					};
					(void)packHit;
					// Original V1 callers pass a table ending at OverlapCapsule.
					constexpr uint32_t legacySize = offsetof(NativePhysics3DApiV1, CheckSphere);
					if (output && capacity >= legacySize && capacity < sizeof(api))
						api.Size = legacySize;
					*required = api.Size;
					if (minimumVersion > api.Version) return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < api.Size) return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, api.Size);
					return Code(ScriptStatus::Success);
				}
				if (capability == SceneCapabilityName)
				{
					const NativeSceneApiV1 api = BuildSceneApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version) return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api)) return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == InputCapabilityName)
				{
					const NativeInputApiV1 api = BuildInputApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == InputEventsCapabilityName)
				{
					const NativeInputEventsApiV1 api = BuildInputEventsApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == ApplicationPathsCapabilityName)
				{
					const NativeApplicationPathsApiV1 api = BuildApplicationPathsApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == ApplicationCapabilityName)
				{
					const NativeApplicationApiV1 api = BuildApplicationApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == SaveDataCapabilityName)
				{
					const NativeSaveDataApiV1 api = BuildSaveDataApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == ComponentCapabilityName)
				{
					const NativeComponentApiV1 api = BuildComponentApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == ComponentStringCapabilityName)
				{
					const NativeComponentStringApiV1 api = BuildComponentStringApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == ComponentSchemaCapabilityName)
				{
					const NativeComponentSchemaApiV1 api =
						BuildComponentSchemaApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == DeferredCommandsCapabilityName)
				{
					const NativeDeferredCommandsApiV1 api =
						BuildDeferredCommandsApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == DeferredCallbackTransactionsCapabilityName)
				{
					// Mono's single-threaded browser runtime cannot synchronously re-enter
					// managed code while CompleteCallback is being invoked from managed code.
					// ScriptSceneRuntime retains its legacy projected-command path when this
					// optional capability is absent, so omit it on Web instead of trapping in
					// mono_wasm_get_interp_to_native_trampoline.
#ifdef __EMSCRIPTEN__
					*required = sizeof(NativeDeferredCallbackTransactionsApiV1);
					return Code(ScriptStatus::Unavailable);
#else
					const NativeDeferredCallbackTransactionsApiV1 api =
						BuildDeferredCallbackTransactionsApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
#endif
				}
				if (capability == MouseInjectionCapabilityName)
				{
					const NativeMouseInjectionApiV1 api = BuildMouseInjectionApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == RuntimeServicesCapabilityName)
				{
					const NativeRuntimeServicesApiV1 api = BuildRuntimeServicesApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
                if (capability == DataAssetCapabilityName) {
                    auto readCb = [](uint64_t rawHandle, uint8_t* buffer, uint32_t capacity, uint32_t* required) noexcept -> int32_t {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            if (!required || rawHandle == 0) return Code(ScriptStatus::InvalidArgument);
                            std::vector<uint8_t> bytes;
                            AssetType type = AssetType::None;
                            if (!AssetManager::Get().ReadAssetBytes(AssetHandle(rawHandle), bytes, &type))
                                return Code(ScriptStatus::NotFound);
                            *required = static_cast<uint32_t>(bytes.size());
                            if (!buffer || capacity < *required)
                                return Code(ScriptStatus::BufferTooSmall);
                            if (!bytes.empty())
                                std::memcpy(buffer, bytes.data(), bytes.size());
                            return Code(ScriptStatus::Success);
                        });
                    };
                    const NativeDataAssetApiV1 api{ 1, sizeof(NativeDataAssetApiV1), +readCb };
                    *required = sizeof(api);
                    if (minimumVersion > api.Version) return Code(ScriptStatus::VersionMismatch);
                    if (!output || capacity < sizeof(api)) return Code(ScriptStatus::BufferTooSmall);
                    std::memcpy(output, &api, sizeof(api));
                    return Code(ScriptStatus::Success);
                }
                if (capability == RuntimeBatchCapabilityName) {
                    auto acquireCb = [](uint32_t channelId, uint32_t expectedStride, uint32_t expectedLayoutVersion, NativeRuntimeBatchViewV1* outView) noexcept -> int32_t {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            if (!outView) return Code(ScriptStatus::InvalidArgument);
                            RuntimeBatchReadLease lease{};
                            if (!RuntimeBatchService::Get().AcquireRead(
                                static_cast<RuntimeBatchChannelId>(channelId),
                                expectedStride, expectedLayoutVersion, lease))
                                return Code(ScriptStatus::InvalidState);
                            outView->Data = lease.Data;
                            outView->Count = lease.Count;
                            outView->Stride = lease.Stride;
                            outView->LayoutVersion = lease.LayoutVersion;
                            outView->DataVersion = lease.DataVersion;
                            outView->SessionId = lease.SessionId;
                            outView->PublishGeneration = lease.PublishGeneration;
                            outView->LeaseToken = lease.LeaseToken;
                            return Code(ScriptStatus::Success);
                        });
                    };
                    auto releaseCb = [](uint32_t channelId, uint64_t leaseToken) noexcept -> int32_t {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            return RuntimeBatchService::Get().ReleaseRead(
                                static_cast<RuntimeBatchChannelId>(channelId), leaseToken)
                                ? Code(ScriptStatus::Success) : Code(ScriptStatus::InvalidState);
                        });
                    };
                    auto enqueueCb = [](const NativeRuntimeBatchCommandV1* cmd) noexcept -> int32_t {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            if (!cmd) return Code(ScriptStatus::InvalidArgument);
                            RuntimeBatchCommand nativeCmd;
                            nativeCmd.CommandType = cmd->CommandType;
                            nativeCmd.TargetGeneration = cmd->TargetGeneration;
                            nativeCmd.SequenceId = cmd->SequenceId;
                            nativeCmd.Flags = cmd->Flags;
                            nativeCmd.TargetInstanceId = cmd->TargetInstanceId;
                            nativeCmd.Param0 = cmd->Param0;
                            nativeCmd.Param1 = cmd->Param1;
                            return RuntimeBatchService::Get().Commands().Enqueue(nativeCmd)
                                ? Code(ScriptStatus::Success) : Code(ScriptStatus::BufferTooSmall);
                        });
                    };
                    const NativeRuntimeBatchApiV1 api{ 1, sizeof(NativeRuntimeBatchApiV1), +acquireCb, +releaseCb, +enqueueCb };
                    *required = sizeof(api);
                    if (minimumVersion > api.Version) return Code(ScriptStatus::VersionMismatch);
                    if (!output || capacity < sizeof(api)) return Code(ScriptStatus::BufferTooSmall);
                    std::memcpy(output, &api, sizeof(api));
                    return Code(ScriptStatus::Success);
                }
                if (capability == "TomCat.PathGameplayApiV1") {
                    NativePathGameplayApiV1 api{};
                    api.GetOwner = [](EntityHandleV1 context, uint8_t* buffer, uint32_t capacity,
                        uint32_t* requiredOut, uint64_t* localId) noexcept -> int32_t {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            if (!localId || !requiredOut) return Code(ScriptStatus::InvalidArgument);
                            Entity entity = Resolve(context);
                            if (!entity) return Code(ScriptStatus::NotFound);
                            auto* record = entity.GetScene()->GetSceneInstances().FindOwner(entity.GetUUID());
                            if (!record || record->PlacementKey.empty()) return Code(ScriptStatus::NotFound);
                            for (const auto& [local, live] : record->LocalIdToLiveUUID) {
                                if (live != entity.GetUUID()) continue;
                                *localId = local;
                                return WriteUtf8(record->PlacementKey, buffer, capacity, requiredOut);
                            }
                            return Code(ScriptStatus::NotFound);
                        });
                    };
                    api.SetFollowing = [](EntityHandleV1 context, int32_t enabled) noexcept -> int32_t {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            Entity entity = Resolve(context);
                            return entity && entity.GetScene()->SetSplineFollowing(entity.GetUUID(), enabled != 0)
                                ? Code(ScriptStatus::Success) : Code(ScriptStatus::NotFound);
                        });
                    };
                    api.TakeCommand = [](EntityHandleV1 context, NativeRuntimeBatchCommandV1* out) noexcept -> int32_t {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            if (!out) return Code(ScriptStatus::InvalidArgument);
                            Entity entity = Resolve(context);
                            RuntimeBatchCommand cmd{};
                            if (!entity || !entity.GetScene()->TakeRuntimeCommand(cmd)) return Code(ScriptStatus::NotFound);
                            *out = { cmd.CommandType, cmd.TargetGeneration, cmd.SequenceId, cmd.Flags,
                                cmd.TargetInstanceId, cmd.Param0, cmd.Param1 };
                            return Code(ScriptStatus::Success);
                        });
                    };
                    *required = sizeof(api);
                    if (minimumVersion > api.Version) return Code(ScriptStatus::VersionMismatch);
                    if (!output || capacity < sizeof(api)) return Code(ScriptStatus::BufferTooSmall);
                    std::memcpy(output, &api, sizeof(api));
                    return Code(ScriptStatus::Success);
                }
                if (capability == SceneInstanceCapabilityName) {
                    auto instantiateCb = [](EntityHandleV1 context, uint64_t sceneAssetHandle,
                        NativeUtf8View placementKey, NativeVector3 position, NativeVector3 rotation,
                        NativeVector3 scale, uint64_t* outPackedHandle) noexcept -> int32_t {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            if (!outPackedHandle || sceneAssetHandle == 0) return Code(ScriptStatus::InvalidArgument);
                            *outPackedHandle = 0;
                            Scene* scene = ResolveInstanceHost(context);
                            if (!scene) return Code(ScriptStatus::InvalidState);
                            std::string key;
                            if (!ReadUtf8(placementKey, key)) return Code(ScriptStatus::InvalidArgument);
                            SceneInstanceSpawnOptions opts{};
                            opts.PlacementKey = std::move(key);
                            opts.Position = ToGlm(position);
                            opts.Rotation = ToGlm(rotation);
                            opts.Scale = ToGlm(scale);
                            std::string err;
                            const SceneInstanceHandle handle = scene->GetSceneInstances().InstantiateFromSceneAsset(
                                *scene, AssetHandle(sceneAssetHandle), opts, err);
                            if (!handle.IsValid())
                            {
                                TC_Core_Error("SceneInstanceApiV1.InstantiateFromSceneAsset failed: {0}", err);
                                return Code(ScriptStatus::InvalidState);
                            }
                            *outPackedHandle = handle.Pack();
                            return Code(ScriptStatus::Success);
                        });
                    };
                    auto isAliveCb = [](EntityHandleV1 context, uint64_t packedHandle) noexcept -> int32_t {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            Scene* scene = ResolveInstanceHost(context);
                            if (!scene) return 0;
                            return scene->GetSceneInstances().IsAlive(SceneInstanceHandle::Unpack(packedHandle)) ? 1 : 0;
                        });
                    };
                    auto resolveByNameCb = [](EntityHandleV1 context, uint64_t packedHandle,
                        NativeUtf8View entityName, EntityHandleV1* outEntity) noexcept -> int32_t {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            if (!outEntity) return Code(ScriptStatus::InvalidArgument);
                            *outEntity = {};
                            Scene* scene = ResolveInstanceHost(context);
                            if (!scene) return Code(ScriptStatus::InvalidState);
                            std::string name;
                            if (!ReadUtf8(entityName, name) || name.empty()) return Code(ScriptStatus::InvalidArgument);
                            Entity found = scene->GetSceneInstances().ResolveEntityByName(
                                *scene, SceneInstanceHandle::Unpack(packedHandle), name);
                            if (!found) return Code(ScriptStatus::NotFound);
                            *outEntity = ScriptEngine::Get().HandleForSceneEntity(*scene, found.GetUUID());
                            if (!outEntity->SceneSessionId) return Code(ScriptStatus::InvalidState);
                            return Code(ScriptStatus::Success);
                        });
                    };
                    auto unloadCb = [](EntityHandleV1 context, uint64_t packedHandle, int32_t saveState) noexcept -> int32_t {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            Scene* scene = ResolveInstanceHost(context);
                            if (!scene) return Code(ScriptStatus::InvalidState);
                            return scene->GetSceneInstances().RequestUnload(
                                SceneInstanceHandle::Unpack(packedHandle), saveState != 0)
                                ? Code(ScriptStatus::Success) : Code(ScriptStatus::NotFound);
                        });
                    };
                    auto setStateCb = [](EntityHandleV1 context, NativeUtf8View placementKey,
                        NativeUtf8View key, NativeUtf8View value) noexcept -> int32_t {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            Scene* scene = ResolveInstanceHost(context);
                            if (!scene) return Code(ScriptStatus::InvalidState);
                            std::string pk, k, v;
                            if (!ReadUtf8(placementKey, pk) || !ReadUtf8(key, k) || !ReadUtf8(value, v) || pk.empty() || k.empty())
                                return Code(ScriptStatus::InvalidArgument);
                            scene->GetSceneInstances().SetInstanceStateValue(pk, k, v);
                            return Code(ScriptStatus::Success);
                        });
                    };
                    auto getStateCb = [](EntityHandleV1 context, NativeUtf8View placementKey,
                        NativeUtf8View key, uint8_t* buffer, uint32_t capacity, uint32_t* requiredOut) noexcept -> int32_t {
                        return Guard([&]() {
                            if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                            if (!requiredOut) return Code(ScriptStatus::InvalidArgument);
                            Scene* scene = ResolveInstanceHost(context);
                            if (!scene) return Code(ScriptStatus::InvalidState);
                            std::string pk, k;
                            if (!ReadUtf8(placementKey, pk) || !ReadUtf8(key, k) || pk.empty() || k.empty())
                                return Code(ScriptStatus::InvalidArgument);
                            std::string val;
                            if (!scene->GetSceneInstances().TryGetInstanceStateValue(pk, k, val))
                                return Code(ScriptStatus::NotFound);
                            return WriteUtf8(val, buffer, capacity, requiredOut);
                        });
                    };
                    const NativeSceneInstanceApiV1 api{
                        1, sizeof(NativeSceneInstanceApiV1),
                        +instantiateCb, +isAliveCb, +resolveByNameCb, +unloadCb, +setStateCb, +getStateCb
                    };
                    *required = sizeof(api);
                    if (minimumVersion > api.Version) return Code(ScriptStatus::VersionMismatch);
                    if (!output || capacity < sizeof(api)) return Code(ScriptStatus::BufferTooSmall);
                    std::memcpy(output, &api, sizeof(api));
                    return Code(ScriptStatus::Success);
                }
                if (capability == "TomCat.AudioBusApiV1") {
                    const auto api=BuildAudioBusApiV1(); *required=sizeof(api);
                    if (minimumVersion>api.Version) return Code(ScriptStatus::VersionMismatch);
                    if (!output || capacity<sizeof(api)) return Code(ScriptStatus::BufferTooSmall);
                    std::memcpy(output,&api,sizeof(api)); return Code(ScriptStatus::Success);
                }
                if (capability == "TomCat.AudioMixerApiV1") {
                    const auto api=BuildAudioMixerApiV1(); *required=sizeof(api);
                    if (minimumVersion>api.Version) return Code(ScriptStatus::VersionMismatch);
                    if (!output || capacity<sizeof(api)) return Code(ScriptStatus::BufferTooSmall);
                    std::memcpy(output,&api,sizeof(api)); return Code(ScriptStatus::Success);
                }
				if (capability == AudioCapabilityName)
				{
					const NativeAudioApiV1 api = BuildAudioApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == AudioSpatialCapabilityName)
				{
					const NativeAudioSpatialApiV1 api = BuildAudioSpatialApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == AudioOneShotCapabilityName)
				{
					const NativeAudioOneShotApiV1 api = BuildAudioOneShotApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == RuntimeUICapabilityName)
				{
					const NativeRuntimeUIApiV1 api = BuildRuntimeUIApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == GraphicsCapabilityName)
				{
					const NativeGraphicsApiV1 api = BuildGraphicsApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == GameplayCapabilityName)
				{
					const NativeGameplayApiV1 api = BuildGameplayApiV1();
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == "TomCat.MontageApiV1")
				{
					// The capability carries explicit version and size. Data slots are:
					// instance, section, iteration, notify ID, local tick, event kind, reason.
					MontageApi api;
					api.Command=+[](EntityHandleV1 h,int32_t op,uint64_t id,int32_t priority,double value,
						NativeUtf8View arg1,NativeUtf8View arg2,NativeUtf8View arg3,uint64_t* data,uint8_t* text) noexcept -> int32_t {
						return Guard([&](){
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							auto e=Resolve(h);
							if (!e || !e.HasComponent<AnimatorComponent>()) return Code(ScriptStatus::NotFound);
							if (!data || !text || !std::isfinite(value)) return Code(ScriptStatus::InvalidArgument);
							auto& a=e.GetComponent<AnimatorComponent>();
							auto& rt=a.Runtime;
							std::string first,second,window;
							if (!ReadUtf8(arg1,first) || !ReadUtf8(arg2,second) || !ReadUtf8(arg3,window))
								return Code(ScriptStatus::InvalidArgument);
							auto copy=[&](const std::string& s) {
								auto length=std::min<size_t>(s.size(),128);
								std::memcpy(text,s.data(),length);
								text[length]=0;
							};
							if (op==0)
							{
								if (!e.HasComponent<SkinnedMeshComponent>()) return Code(ScriptStatus::NotFound);
								data[0]=PlayMontage(a,e.ReadComponent<SkinnedMeshComponent>(),AssetHandle(id),first,priority,value);
								return Code(data[0] ? ScriptStatus::Success : ScriptStatus::InvalidArgument);
							}
							if (op==5 && !rt.Montage) rt.Montage=CreateRef<MontagePlayer>();
							if (!rt.Montage) return Code(ScriptStatus::NotFound);
							auto& m=*rt.Montage;
							if (op==5)
							{
								m.Listening=priority!=0;
								if (!m.Listening) m.Events.clear();
								return Code(ScriptStatus::Success);
							}
							if (op==6)
							{
								if (m.Events.empty()) return Code(ScriptStatus::NotFound);
								const auto& ev=m.Events.front();
								data[0]=ev.Instance; data[1]=ev.Section; data[2]=ev.Iteration; data[3]=ev.Id;
								data[4]=uint64_t(ev.Tick); data[5]=uint64_t(ev.Type); data[6]=uint64_t(ev.Exit);
								copy(ev.Key);
								m.Events.pop_front();
								return Code(ScriptStatus::Success);
							}
							if (!id || id!=m.Instance) return Code(ScriptStatus::NotFound);
							bool ok=false;
							switch (op)
							{
								case 1: ok=value>=-1 && value<=86400 && m.Stop(id,MontagePlayer::Reason::Stopped,
									value<0 ? -1 : std::llround(value*AnimationMontage::Ticks)); break;
								case 2: ok=m.Next(id,first,second,window); break;
								case 3: ok=m.Jump(id,first); break;
								case 4:
									data[0]=id; data[1]=m.Section().Id; data[4]=uint64_t(m.Section().Start+m.Time);
									copy(m.Section().Name);
									return Code(ScriptStatus::Success);
								default: return Code(ScriptStatus::InvalidArgument);
							}
							if (ok) ++rt.PoseRevision;
							return Code(ok ? ScriptStatus::Success : ScriptStatus::InvalidArgument);
						});
					};
					*required=sizeof(api);
					if (minimumVersion>1) return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity<sizeof(api)) return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output,&api,sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == "TomCat.CinematicsApiV1")
				{
					CinematicsApi api;
					api.Command=+[](EntityHandleV1 h,int32_t op,uint64_t slot,EntityHandleV1 target,double* value,
						uint64_t* id,uint8_t* text,uint32_t capacity,uint32_t* length) noexcept -> int32_t {
						return Guard([&](){
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							Entity e=Resolve(h);
							if (!e) return Code(ScriptStatus::NotFound);
							if (!value || !id || !length || !std::isfinite(*value)) return Code(ScriptStatus::InvalidArgument);
							if (op==10 || op==11)
							{
								if (!e.HasComponent<CameraBrain>()) return Code(ScriptStatus::NotFound);
								const auto& r=e.ReadComponent<CameraBrain>().Runtime;
								*id=r.Current;
								*value=op==10 ? r.Weight : r.Output.Lens;
								return Code(ScriptStatus::Success);
							}
							if (op==12)
							{
								if (!e.HasComponent<VirtualCamera>()) return Code(ScriptStatus::NotFound);
								e.GetComponent<VirtualCamera>().ResetDamping=true;
								return Code(ScriptStatus::Success);
							}
							if (!e.HasComponent<TimelineDirector>()) return Code(ScriptStatus::NotFound);
							auto& d=e.GetComponent<TimelineDirector>();
							auto& rt=d.Runtime;
							if (!d.Enabled || !rt.Asset || rt.Handle!=d.Timeline) return Code(ScriptStatus::NotFound);
							switch (op)
							{
								case 0: *value=double(rt.Tick)/TimelineAsset::Ticks; *id=rt.Playing ? (rt.Paused ? 2 : 1) : 0; break;
								case 1: rt.Play(); if (!rt.Playing) return Code(ScriptStatus::InvalidArgument); break;
								case 2: if (rt.Playing) rt.Paused=true; break;
								case 3: rt.Paused=false; break;
								case 4: rt.Stop(); break;
								case 5: rt.Skip(); break;
								case 6: rt.Seek(*value); break;
								case 7:
								{
									Entity bound=Resolve(target);
									if (!bound || bound.GetScene()!=e.GetScene()) return Code(ScriptStatus::InvalidArgument);
									auto& slots=rt.Asset->Slots;
									auto it=std::find_if(slots.begin(),slots.end(),[&](auto& s){return s.Id==slot;});
									using Kind=TimelineAsset::Kind;
									if (it==slots.end() ||
										(it->Type==Kind::Brain && (!bound.HasComponent<CameraBrain>() || !bound.HasComponent<C_Camera>())) ||
										(it->Type==Kind::Camera && !bound.HasComponent<VirtualCamera>()) ||
										(it->Type==Kind::Transform && !bound.HasComponent<Transform>()) ||
										(it->Type==Kind::Animator && (!bound.HasComponent<AnimatorComponent>() ||
											bound.ReadComponent<AnimatorComponent>().BindingKind!=AnimatorTargetKind::Skeletal)))
										return Code(ScriptStatus::InvalidArgument);
									d.Bindings[slot]=bound.GetUUID();
									break;
								}
								case 8:
								{
									*id=0;
									if (rt.Delivered>=rt.Events.size()) break;
									auto& event=rt.Events[rt.Delivered];
									*length=uint32_t(event.Key.size());
									if (*length>capacity || (*length && !text)) return Code(ScriptStatus::BufferTooSmall);
									if (*length) std::memcpy(text,event.Key.data(),*length);
									*id=event.Finished ? (event.Skipped ? 3 : 2) : 1;
									++rt.Delivered;
									break;
								}
								default: return Code(ScriptStatus::InvalidArgument);
							}
							return Code(ScriptStatus::Success);
						});
					};
					*required=sizeof(api);
					if (minimumVersion>1) return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity<sizeof(api)) return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output,&api,sizeof(api));
					return Code(ScriptStatus::Success);
				}
				if (capability == UnifiedAnimationParticleCapabilityName)
				{
					NativeUnifiedAnimationParticleApiV1 api;
					api.AnimatorPlayState = +[](EntityHandleV1 h, NativeUtf8View stateName, int32_t restart) noexcept -> int32_t
					{
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							Entity e = Resolve(h);
							if (!e || !e.HasComponent<AnimatorComponent>()) return Code(ScriptStatus::NotFound);
							std::string name;
							if (!ReadUtf8(stateName, name) || name.empty()) return Code(ScriptStatus::InvalidArgument);
							auto& anim = e.GetComponent<AnimatorComponent>();
							anim.Runtime.DirectSkeletalOverrideActive = false;
							auto query = [&](const AnimatorMotionRef& motion) -> AnimatorMotionMetrics {
								AnimatorMotionMetrics m;
								if (anim.BindingKind == AnimatorTargetKind::Sprite) {
									for (size_t i = 0; i < anim.EmbeddedClips.size(); ++i) {
										if (anim.EmbeddedClips[i].Name == motion.Name || (motion.EntryId != 0 && anim.EmbeddedClips[i].EntryId == motion.EntryId)) {
											m.Playable = SpriteAnimatorRuntime::IsPlayable(anim.EmbeddedClips[i]);
											m.DurationSeconds = SpriteAnimatorRuntime::ClipDuration(anim.EmbeddedClips[i]);
											m.DefaultLoop = anim.EmbeddedClips[i].Loop;
											m.ResolvedIndex = static_cast<uint32_t>(i);
											return m;
										}
									}
									auto it = anim.Runtime.HydratedClipHandleToIndex.find(static_cast<uint64_t>(motion.Asset));
									if (it != anim.Runtime.HydratedClipHandleToIndex.end() && it->second < anim.Runtime.HydratedSpriteClips.size()) {
										const auto& c = anim.Runtime.HydratedSpriteClips[it->second];
										m.Playable = SpriteAnimatorRuntime::IsPlayable(c);
										m.DurationSeconds = SpriteAnimatorRuntime::ClipDuration(c);
										m.DefaultLoop = c.Loop;
										m.ResolvedIndex = it->second;
									}
									return m;
								}
								if (e.HasComponent<SkinnedMeshComponent>()) {
									const auto& sm = e.GetComponent<SkinnedMeshComponent>();
									if (sm.Model) {
										const auto& rig = sm.Model->GetSkeleton();
										const int idx = motion.Name.empty() ? 0 : rig.FindClip(motion.Name);
										if (idx >= 0 && size_t(idx) < rig.Clips.size()) {
											m.Playable = true;
											m.DurationSeconds = rig.Clips[idx].Duration;
											m.DefaultLoop = anim.LoopOverride != AnimatorLoopOverride::Once;
											m.ResolvedIndex = static_cast<uint32_t>(idx);
										}
									}
								}
								return m;
							};
							const bool ok = AnimatorCore::PlayState(anim.Runtime.Graph, name, restart != 0, anim.LoopOverride, query);
							if (ok) { ++anim.Runtime.PoseRevision; ScriptEngine::Get().NotifyImmediateMutation(); }
							return ok ? Code(ScriptStatus::Success) : Code(ScriptStatus::NotFound);
						});
					};
					api.AnimatorPlayMotion = +[](EntityHandleV1 h, int32_t motionKind, uint64_t assetHandle,
						NativeUtf8View motionName, uint64_t entryId, int32_t restart, float blendSeconds) noexcept -> int32_t
					{
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							if (!std::isfinite(blendSeconds) || blendSeconds < 0.0f) return Code(ScriptStatus::InvalidArgument);
							Entity e = Resolve(h);
							if (!e || !e.HasComponent<AnimatorComponent>()) return Code(ScriptStatus::NotFound);
							std::string name;
							if (!ReadUtf8(motionName, name)) return Code(ScriptStatus::InvalidArgument);
							auto& anim = e.GetComponent<AnimatorComponent>();
							if (anim.BindingKind == AnimatorTargetKind::Sprite)
							{
								if (blendSeconds > 0.0f) return Code(ScriptStatus::InvalidArgument);
								AnimatorMotionRef motion;
								motion.Kind = static_cast<AnimatorMotionKind>(motionKind);
								motion.Asset = AssetHandle(assetHandle);
								motion.Name = name;
								motion.EntryId = entryId;
								auto query = [&](const AnimatorMotionRef& mref) -> AnimatorMotionMetrics {
									AnimatorMotionMetrics m;
									for (size_t i = 0; i < anim.EmbeddedClips.size(); ++i) {
										if (anim.EmbeddedClips[i].Name == mref.Name || (mref.EntryId != 0 && anim.EmbeddedClips[i].EntryId == mref.EntryId)) {
											m.Playable = SpriteAnimatorRuntime::IsPlayable(anim.EmbeddedClips[i]);
											m.DurationSeconds = SpriteAnimatorRuntime::ClipDuration(anim.EmbeddedClips[i]);
											m.DefaultLoop = anim.EmbeddedClips[i].Loop;
											m.ResolvedIndex = static_cast<uint32_t>(i);
											return m;
										}
									}
									return m;
								};
								const bool ok = AnimatorCore::PlayMotion(anim.Runtime.Graph, motion, restart != 0, anim.LoopOverride, query);
								if (ok) ScriptEngine::Get().NotifyImmediateMutation();
								return ok ? Code(ScriptStatus::Success) : Code(ScriptStatus::NotFound);
							}
							anim.Runtime.DirectSkeletalOverrideActive = true;
							anim.Runtime.DirectSkeletalClip = AssetHandle(assetHandle);
							anim.Runtime.DirectSkeletalClipName = std::move(name);
							anim.BlendDuration = blendSeconds;
							anim.Runtime.Graph.Playing = true;
							anim.Runtime.Graph.Paused = false;
							anim.Runtime.Graph.Stopped = false;
							if (restart != 0) ++anim.Runtime.Restart;
							++anim.Runtime.PoseRevision;
							ScriptEngine::Get().NotifyImmediateMutation();
							return Code(ScriptStatus::Success);
						});
					};
					api.AnimatorControl = +[](EntityHandleV1 h, int32_t action) noexcept -> int32_t
					{
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							Entity e = Resolve(h);
							if (!e || !e.HasComponent<AnimatorComponent>()) return Code(ScriptStatus::NotFound);
							auto& anim = e.GetComponent<AnimatorComponent>();
							if ((action==2 || action==3) && anim.Runtime.Montage)
							{
								auto& m=*anim.Runtime.Montage;
								m.Stop(m.Instance,MontagePlayer::Reason::Stopped,0);
								m.FadeLeft=0; m.Tail={};
							}
							if (action == 0) AnimatorCore::Pause(anim.Runtime.Graph);
							else if (action == 1) AnimatorCore::Resume(anim.Runtime.Graph);
							else if (action == 2) AnimatorCore::Stop(anim.Runtime.Graph);
							else if (action == 3) {
								if (anim.BindingKind == AnimatorTargetKind::Skeletal && anim.Runtime.DirectSkeletalOverrideActive) {
									anim.Runtime.Graph.Playing = true; anim.Runtime.Graph.Paused = false; anim.Runtime.Graph.Stopped = false;
									++anim.Runtime.Restart;
								} else {
									AnimatorCore::Restart(anim.Runtime.Graph, anim.DefaultMotion, anim.LoopOverride, nullptr);
								}
							}
							else return Code(ScriptStatus::InvalidArgument);
							++anim.Runtime.PoseRevision;
							ScriptEngine::Get().NotifyImmediateMutation();
							return Code(ScriptStatus::Success);
						});
					};
					api.AnimatorSetBool = +[](EntityHandleV1 h, NativeUtf8View name, int32_t value) noexcept -> int32_t {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							Entity e = Resolve(h); std::string n;
							if (!e || !e.HasComponent<AnimatorComponent>()) return Code(ScriptStatus::NotFound);
							if (!ReadUtf8(name, n) || n.empty()) return Code(ScriptStatus::InvalidArgument);
							return AnimatorCore::SetBool(e.GetComponent<AnimatorComponent>().Runtime.Graph, n, value != 0)
								? Code(ScriptStatus::Success) : Code(ScriptStatus::InvalidArgument);
						});
					};
					api.AnimatorSetInt = +[](EntityHandleV1 h, NativeUtf8View name, int32_t value) noexcept -> int32_t {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							Entity e = Resolve(h); std::string n;
							if (!e || !e.HasComponent<AnimatorComponent>()) return Code(ScriptStatus::NotFound);
							if (!ReadUtf8(name, n) || n.empty()) return Code(ScriptStatus::InvalidArgument);
							return AnimatorCore::SetInt(e.GetComponent<AnimatorComponent>().Runtime.Graph, n, value)
								? Code(ScriptStatus::Success) : Code(ScriptStatus::InvalidArgument);
						});
					};
					api.AnimatorSetFloat = +[](EntityHandleV1 h, NativeUtf8View name, float value) noexcept -> int32_t {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							Entity e = Resolve(h); std::string n;
							if (!e || !e.HasComponent<AnimatorComponent>()) return Code(ScriptStatus::NotFound);
							if (!ReadUtf8(name, n) || n.empty() || !std::isfinite(value)) return Code(ScriptStatus::InvalidArgument);
							auto& rt = e.GetComponent<AnimatorComponent>().Runtime;
							if (!AnimatorCore::SetFloat(rt.Graph,n,value)) return Code(ScriptStatus::InvalidArgument);
							++rt.PoseRevision;
							return Code(ScriptStatus::Success);
						});
					};
					api.AnimatorSetTrigger = +[](EntityHandleV1 h, NativeUtf8View name) noexcept -> int32_t {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							Entity e = Resolve(h); std::string n;
							if (!e || !e.HasComponent<AnimatorComponent>()) return Code(ScriptStatus::NotFound);
							if (!ReadUtf8(name, n) || n.empty()) return Code(ScriptStatus::InvalidArgument);
							return AnimatorCore::SetTrigger(e.GetComponent<AnimatorComponent>().Runtime.Graph, n)
								? Code(ScriptStatus::Success) : Code(ScriptStatus::InvalidArgument);
						});
					};
					api.AnimatorResetTrigger = +[](EntityHandleV1 h, NativeUtf8View name) noexcept -> int32_t {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							Entity e = Resolve(h); std::string n;
							if (!e || !e.HasComponent<AnimatorComponent>()) return Code(ScriptStatus::NotFound);
							if (!ReadUtf8(name, n) || n.empty()) return Code(ScriptStatus::InvalidArgument);
							return AnimatorCore::ResetTrigger(e.GetComponent<AnimatorComponent>().Runtime.Graph, n)
								? Code(ScriptStatus::Success) : Code(ScriptStatus::InvalidArgument);
						});
					};
					api.AnimatorGetCurrentState = +[](EntityHandleV1 h, uint8_t* buffer, uint32_t capacity, uint32_t* required) noexcept -> int32_t {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							Entity e = Resolve(h);
							if (!e || !e.HasComponent<AnimatorComponent>()) return Code(ScriptStatus::NotFound);
							return WriteUtf8(std::string(AnimatorCore::CurrentStateName(
								e.GetComponent<AnimatorComponent>().Runtime.Graph)), buffer, capacity, required);
						});
					};
					api.AnimatorGetPlaybackInfo = +[](EntityHandleV1 h, int32_t* clipIndex, uint64_t* epoch,
						double* cumulativeSeconds, double* loopTime, double* duration, float* frameRate, float* normalizedProgress) noexcept -> int32_t {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							Entity e = Resolve(h);
							if (!e || !e.HasComponent<AnimatorComponent>()) return Code(ScriptStatus::NotFound);
							const auto& anim = e.GetComponent<AnimatorComponent>();
							const auto& g = anim.Runtime.Graph;
							if (clipIndex) *clipIndex = anim.BindingKind == AnimatorTargetKind::Skeletal ? anim.Runtime.Current : static_cast<int32_t>(g.ActiveResolvedIndex);
							if (epoch) *epoch = anim.BindingKind == AnimatorTargetKind::Skeletal ? anim.Runtime.AppliedRestart : g.Clock.RestartEpoch;
							if (cumulativeSeconds) *cumulativeSeconds = g.Clock.CumulativeSeconds;
							if (loopTime) *loopTime = g.Clock.LoopTime;
							if (duration) *duration = g.ActiveDuration;
							if (frameRate) {
								*frameRate = 0.0f;
								if (anim.BindingKind == AnimatorTargetKind::Skeletal && anim.Runtime.CurrentRig
									&& anim.Runtime.Current >= 0 && size_t(anim.Runtime.Current) < anim.Runtime.CurrentRig->Clips.size())
									*frameRate = anim.Runtime.CurrentRig->Clips[anim.Runtime.Current].FrameRate;
							}
							if (normalizedProgress) *normalizedProgress = static_cast<float>(AnimatorCore::NormalizedProgress(g));
							return Code(ScriptStatus::Success);
						});
					};
					api.AnimatorSetClipOverride = +[](EntityHandleV1 h, uint64_t stateId, NativeUtf8View stateName,
						int32_t motionKind, uint64_t assetHandle, NativeUtf8View motionName, uint64_t entryId, int32_t clear) noexcept -> int32_t {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							Entity e = Resolve(h);
							if (!e || !e.HasComponent<AnimatorComponent>()) return Code(ScriptStatus::NotFound);
							std::string sName, mName;
							if (!ReadUtf8(stateName, sName) || !ReadUtf8(motionName, mName)) return Code(ScriptStatus::InvalidArgument);
							auto& g = e.GetComponent<AnimatorComponent>().Runtime.Graph;
							if (clear != 0)
								return AnimatorCore::ClearClipOverride(g, stateId, sName) ? Code(ScriptStatus::Success) : Code(ScriptStatus::NotFound);
							AnimatorMotionRef ref;
							ref.Kind = static_cast<AnimatorMotionKind>(motionKind);
							ref.Asset = AssetHandle(assetHandle);
							ref.Name = std::move(mName);
							ref.EntryId = entryId;
							return AnimatorCore::SetClipOverride(g, stateId, sName, ref) ? Code(ScriptStatus::Success) : Code(ScriptStatus::InvalidArgument);
						});
					};
					api.AnimatorSetLayer = +[](EntityHandleV1 h, uint64_t clipHandle, NativeUtf8View clipName,
						NativeUtf8View maskRootBone, float weight, float speed, int32_t loop) noexcept -> int32_t {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							Entity e = Resolve(h);
							if (!e || !e.HasComponent<AnimatorComponent>()) return Code(ScriptStatus::NotFound);
							auto& anim = e.GetComponent<AnimatorComponent>();
							if (anim.BindingKind != AnimatorTargetKind::Skeletal) return Code(ScriptStatus::InvalidState);
							std::string nameText, maskText;
							if (!ReadUtf8(clipName, nameText) || !ReadUtf8(maskRootBone, maskText)
								|| !std::isfinite(weight) || !std::isfinite(speed)) return Code(ScriptStatus::InvalidArgument);
							auto& ov = anim.Runtime.Overlay;
							const bool changed = uint64_t(ov.Clip) != clipHandle || ov.ClipName != nameText;
							ov.Clip = AssetHandle(clipHandle); ov.ClipName = std::move(nameText);
							ov.MaskRootBone = std::move(maskText); ov.Weight = std::clamp(weight, 0.0f, 1.0f);
							ov.Speed = std::clamp(speed, 0.0f, 100.0f); ov.Loop = loop != 0;
							if (changed) ov.Time = 0.0f;
							++anim.Runtime.PoseRevision;
							return Code(ScriptStatus::Success);
						});
					};
					api.AnimatorSetBoneOverride = +[](EntityHandleV1 h, NativeUtf8View boneName,
						NativeVector4 rotQuat, float weight, int32_t additive, int32_t clearAll) noexcept -> int32_t {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							Entity e = Resolve(h);
							if (!e || !e.HasComponent<AnimatorComponent>()) return Code(ScriptStatus::NotFound);
							auto& anim = e.GetComponent<AnimatorComponent>();
							if (anim.BindingKind != AnimatorTargetKind::Skeletal) return Code(ScriptStatus::InvalidState);
							auto& list = anim.Runtime.BoneOverrides;
							if (clearAll != 0) { list.clear(); ++anim.Runtime.PoseRevision; return Code(ScriptStatus::Success); }
							std::string nameText;
							if (!ReadUtf8(boneName, nameText) || nameText.empty() || !std::isfinite(weight)) return Code(ScriptStatus::InvalidArgument);
							glm::quat q(rotQuat.W, rotQuat.X, rotQuat.Y, rotQuat.Z);
							const float lenSq = glm::dot(q, q);
							q = (!std::isfinite(lenSq) || lenSq < 1e-6f) ? glm::quat(1, 0, 0, 0) : glm::normalize(q);
							for (auto& item : list) {
								if (item.BoneName == nameText) {
									item.Rotation = q; item.Weight = std::clamp(weight, 0.0f, 1.0f); item.Additive = additive != 0;
									++anim.Runtime.PoseRevision; return Code(ScriptStatus::Success);
								}
							}
							list.push_back({ std::move(nameText), q, std::clamp(weight, 0.0f, 1.0f), additive != 0 });
							++anim.Runtime.PoseRevision;
							return Code(ScriptStatus::Success);
						});
					};
					api.ParticleControl = +[](EntityHandleV1 h, int32_t action, int32_t count,
						int32_t* outLiveCount, uint32_t* outFlags, float* outPlaybackTime) noexcept -> int32_t {
						return Guard([&]() {
							if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
							auto scene = ResolveScene(h); Entity e = Resolve(h);
							if (!scene || !e || !e.HasComponent<ParticleSystemComponent>()) return Code(ScriptStatus::NotFound);
							auto& ps = e.GetComponent<ParticleSystemComponent>();
							switch (action)
							{
								case 0: ParticleCore::Play(ps.Runtime.Simulation, ps.Config); ScriptEngine::Get().NotifyImmediateMutation(); break;
								case 1: ParticleCore::Resume(ps.Runtime.Simulation); break;
								case 2: ParticleCore::Pause(ps.Runtime.Simulation); break;
								case 3: ParticleCore::StopEmitting(ps.Runtime.Simulation); break;
								case 4: ParticleCore::StopAndClear(ps.Runtime.Simulation); break;
								case 5: ParticleCore::Restart(ps.Runtime.Simulation, ps.Config); ScriptEngine::Get().NotifyImmediateMutation(); break;
								case 6: {
									if (count < 0) return Code(ScriptStatus::InvalidArgument);
									const bool ws = ps.Config.SimulationSpace == ParticleSimulationSpace::World;
									const glm::mat4 world = ws && e.HasComponent<Transform>() ? scene->GetRuntimeRenderTransform(e.GetUUID()) : glm::mat4(1.0f);
									ParticleCore::Emit(ps.Runtime.Simulation, ps.Config, count, ws ? &world : nullptr);
									break;
								}
								case 7: break;
								default: return Code(ScriptStatus::InvalidArgument);
							}
							if (outLiveCount) *outLiveCount = static_cast<int32_t>(ps.Runtime.Simulation.LiveCount());
							if (outFlags) {
								uint32_t f = 0;
								if (ps.Runtime.Simulation.IsPlaying()) f |= 1u;
								if (ps.Runtime.Simulation.IsEmitting()) f |= 2u;
								if (ps.Runtime.Simulation.IsAlive()) f |= 4u;
								if (ps.Runtime.Simulation.IsPaused()) f |= 8u;
								if (ps.Runtime.Simulation.RestartRequired) f |= 16u;
								*outFlags = f;
							}
							if (outPlaybackTime) *outPlaybackTime = static_cast<float>(ps.Runtime.Simulation.PlaybackTime);
							return Code(ScriptStatus::Success);
						});
					};
					*required = sizeof(api);
					if (minimumVersion > api.Version)
						return Code(ScriptStatus::VersionMismatch);
					if (!output || capacity < sizeof(api))
						return Code(ScriptStatus::BufferTooSmall);
					std::memcpy(output, &api, sizeof(api));
					return Code(ScriptStatus::Success);
				}
				*required = 0;
				return Code(ScriptStatus::NotFound);
			});
		}

		}

	}

	using namespace detail;

	int32_t ApplyGameplayComponentPropertyNow(EntityHandleV1 entity,
		NativeComponentType componentType, uint32_t propertyId,
		NativePropertyValueV1 value) noexcept
	{
		ImmediateComponentPropertyScope immediate;
		return GameplaySetComponentPropertyCallback(entity,
			static_cast<int32_t>(componentType), propertyId, value);
	}

	int32_t ApplyRegisteredComponentPropertyNow(EntityHandleV1 entity,
		uint64_t componentTypeId, uint64_t propertyId,
		NativePropertyValueV1 value) noexcept
	{
		ImmediateComponentPropertyScope immediate;
		return ComponentSetPropertyCallback(entity, componentTypeId,
			propertyId, value);
	}

	int32_t ApplyRegisteredComponentStringPropertyNow(EntityHandleV1 entity,
		uint64_t componentTypeId, uint64_t propertyId,
		NativeUtf8View value) noexcept
	{
		ImmediateComponentPropertyScope immediate;
		return ComponentStringSetPropertyCallback(entity, componentTypeId,
			propertyId, value);
	}

	NativeApiV1 BuildNativeApiV1()
	{
		NativeApiV1 api;
		api.Log = &LogCallback;
		api.EmitDiagnostic = &EmitDiagnosticCallback;
		api.IsMainThread = &IsMainThreadCallback;
		api.EntityIsAlive = &EntityIsAliveCallback;
		api.EntityGetName = &EntityGetNameCallback;
		api.EntitySetName = &EntitySetNameCallback;
		api.EntityGetTag = &EntityGetTagCallback;
		api.EntitySetTag = &EntitySetTagCallback;
		api.EntityGetLayer = &EntityGetLayerCallback;
		api.EntitySetLayer = &EntitySetLayerCallback;
		api.DestroyEntityDeferred = &DestroyEntityDeferredCallback;
		api.HasComponent = &HasComponentCallback;
		api.AddComponentDeferred = &AddComponentDeferredCallback;
		api.RemoveComponentDeferred = &RemoveComponentDeferredCallback;
		api.TransformGetPosition = &TransformGetPositionCallback;
		api.TransformSetPosition = &TransformSetPositionCallback;
		api.TransformGetRotationEuler = &TransformGetRotationCallback;
		api.TransformSetRotationEuler = &TransformSetRotationCallback;
		api.TransformGetScale = &TransformGetScaleCallback;
		api.TransformSetScale = &TransformSetScaleCallback;
		api.TransformGetWorldMatrix = &TransformGetWorldMatrixCallback;
		api.InputIsKeyHeld = &InputIsKeyHeldCallback;
		api.InputWasKeyPressed = &InputWasKeyPressedCallback;
		api.InputWasKeyReleased = &InputWasKeyReleasedCallback;
		api.InputGetMousePosition = &InputGetMousePositionCallback;
		api.InputGetMouseDelta = &InputGetMouseDeltaCallback;
		api.InputGetModifiers = &InputGetModifiersCallback;
		api.RigidbodyGetLinearVelocity = &RigidbodyGetVelocityCallback;
		api.RigidbodySetLinearVelocity = &RigidbodySetVelocityCallback;
		api.RigidbodyApplyForce = &RigidbodyApplyForceCallback;
		api.RigidbodyApplyLinearImpulse = &RigidbodyApplyImpulseCallback;
		api.PhysicsRaycast = &PhysicsRaycastCallback;
		api.PhysicsQueryAabb = &PhysicsQueryAabbCallback;
		api.AssetIsValid = &AssetIsValidCallback;
		api.AssetGetType = &AssetGetTypeCallback;
		api.BehaviourGetEnabled = &BehaviourGetEnabledCallback;
		api.BehaviourSetEnabledDeferred = &BehaviourSetEnabledCallback;
		api.BehaviourRemoveDeferred = &BehaviourRemoveCallback;
		api.SceneGetActiveHandle = &SceneGetActiveHandleCallback;
		api.SceneGetActiveBuildIndex = &SceneGetActiveBuildIndexCallback;
		api.SceneRequestLoadHandle = &SceneRequestLoadHandleCallback;
		api.SceneRequestLoadIndex = &SceneRequestLoadIndexCallback;
		api.SceneRequestReload = &SceneRequestReloadCallback;
		api.PrefabInstantiateDeferred = &PrefabInstantiateDeferredCallback;
		return api;
	}

	NativeApiV2 BuildNativeApiV2()
	{
		NativeApiV2 api;
		api.V1 = BuildNativeApiV1();
		api.V1.Size = sizeof(NativeApiV2);
		api.QueryCapability = &QueryCapabilityCallback;
		return api;
	}

}
