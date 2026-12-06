#include "tcpch.h"
#include "TomCat/Renderer/Model.h"
#include "ScriptGlue.h"
#include "ScriptGlueInternal.h"

#include "ScriptEngine.h"
#include "ScriptDiagnosticSink.h"
#include "TomCat/Audio/AudioEngine.h"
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

		namespace {

		AudioSource* ResolveAudioSource(EntityHandleV1 handle, Entity* resolved = nullptr)
		{
			Entity entity = Resolve(handle);
			if (resolved)
				*resolved = entity;
			return entity && entity.HasComponent<AudioSource>()
				? &entity.GetComponent<AudioSource>() : nullptr;
		}

		AudioListener* ResolveAudioListener(EntityHandleV1 handle,
			Entity* resolved = nullptr)
		{
			Entity entity = Resolve(handle);
			if (resolved)
				*resolved = entity;
			return entity && entity.HasComponent<AudioListener>()
				? &entity.GetComponent<AudioListener>() : nullptr;
		}

		bool IsBool(int32_t value) { return value == 0 || value == 1; }

		bool IsAudioAssetHandle(uint64_t rawHandle)
		{
			if (rawHandle == 0)
				return true;
			AssetManager& assets = AssetManager::Get();
			if (const AssetMetadata* metadata = assets.GetRegistry().GetMetadata(
				AssetHandle(rawHandle)))
				return !metadata->IsMissing && metadata->Type == AssetType::Audio;
			if (!assets.IsCookedPackageMounted())
				return false;
			AssetType type = AssetType::None;
			std::vector<uint8_t> bytes;
			return assets.ReadAssetBytes(AssetHandle(rawHandle), bytes, &type)
				&& type == AssetType::Audio;
		}

		int32_t AudioHardwareAvailableCallback() noexcept
		{
			return Guard([]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				return AudioEngine::Get().Initialize()
					&& AudioEngine::Get().IsHardwareAvailable() ? 1 : 0;
			});
		}

		int32_t AudioBackendNameCallback(uint8_t* buffer, uint32_t capacity,
			uint32_t* required) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!AudioEngine::Get().Initialize())
					return Code(ScriptStatus::Unavailable);
				return WriteUtf8(AudioEngine::Get().GetBackendName(), buffer,
					capacity, required);
			});
		}

		int32_t AudioHasSourceCallback(EntityHandleV1 handle) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				Entity entity = Resolve(handle);
				return entity ? (entity.HasComponent<AudioSource>() ? 1 : 0)
					: Code(ScriptStatus::NotFound);
			});
		}

		int32_t AudioAddSourceCallback(EntityHandleV1 handle) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				Entity entity = Resolve(handle);
				if (!entity) return Code(ScriptStatus::NotFound);
				if (!entity.HasComponent<AudioSource>())
				{
					entity.AddComponent<AudioSource>();
					ScriptEngine::Get().NotifyImmediateMutation();
				}
				return Code(ScriptStatus::Success);
			});
		}

		int32_t AudioRemoveSourceCallback(EntityHandleV1 handle) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				Entity entity;
				if (!ResolveAudioSource(handle, &entity)) return Code(ScriptStatus::NotFound);
				AudioSceneRuntime::DestroySource(entity);
				entity.RemoveComponent<AudioSource>();
				ScriptEngine::Get().NotifyImmediateMutation();
				return Code(ScriptStatus::Success);
			});
		}

		int32_t AudioGetClipCallback(EntityHandleV1 handle, uint64_t* value) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				AudioSource* source = ResolveAudioSource(handle);
				if (!source) return Code(ScriptStatus::NotFound);
				if (!value) return Code(ScriptStatus::InvalidArgument);
				*value = static_cast<uint64_t>(source->Clip);
				return Code(ScriptStatus::Success);
			});
		}

		int32_t AudioSetClipCallback(EntityHandleV1 handle, uint64_t value) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				Entity entity;
				AudioSource* source = ResolveAudioSource(handle, &entity);
				if (!source) return Code(ScriptStatus::NotFound);
				if (!IsAudioAssetHandle(value)) return Code(ScriptStatus::InvalidArgument);
				if (source->Clip != AssetHandle(value))
				{
					AudioSceneRuntime::DestroySource(entity);
					source->Clip = AssetHandle(value);
					ScriptEngine::Get().NotifyImmediateMutation();
				}
				return Code(ScriptStatus::Success);
			});
		}

		int32_t AudioGetEnabledCallback(EntityHandleV1 handle) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); AudioSource* s=ResolveAudioSource(handle); return s ? (s->Enabled?1:0) : Code(ScriptStatus::NotFound); }); }
		int32_t AudioSetEnabledCallback(EntityHandleV1 handle, int32_t value) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); Entity e; AudioSource* s=ResolveAudioSource(handle,&e); if(!s)return Code(ScriptStatus::NotFound); if(!IsBool(value))return Code(ScriptStatus::InvalidArgument); s->Enabled=value!=0; ScriptEngine::Get().NotifyImmediateMutation(); if(!s->Enabled)AudioSceneRuntime::DestroySource(e); return 0; }); }
		int32_t AudioGetPlayOnStartCallback(EntityHandleV1 handle) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); AudioSource* s=ResolveAudioSource(handle); return s ? (s->PlayOnStart?1:0) : Code(ScriptStatus::NotFound); }); }
		int32_t AudioSetPlayOnStartCallback(EntityHandleV1 handle, int32_t value) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); AudioSource* s=ResolveAudioSource(handle); if(!s)return Code(ScriptStatus::NotFound); if(!IsBool(value))return Code(ScriptStatus::InvalidArgument); s->PlayOnStart=value!=0; ScriptEngine::Get().NotifyImmediateMutation(); return 0; }); }
		int32_t AudioGetLoopCallback(EntityHandleV1 handle) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); AudioSource* s=ResolveAudioSource(handle); return s ? (s->Loop?1:0) : Code(ScriptStatus::NotFound); }); }
		int32_t AudioSetLoopCallback(EntityHandleV1 handle, int32_t value) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); Entity e; AudioSource* s=ResolveAudioSource(handle,&e); if(!s)return Code(ScriptStatus::NotFound); if(!IsBool(value))return Code(ScriptStatus::InvalidArgument); s->Loop=value!=0; ScriptEngine::Get().NotifyImmediateMutation(); return s->RuntimeVoice==0||AudioSceneRuntime::ApplySettings(e)?0:Code(ScriptStatus::InvalidState); }); }
		int32_t AudioGetVolumeCallback(EntityHandleV1 handle, float* value) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); AudioSource* s=ResolveAudioSource(handle); if(!s)return Code(ScriptStatus::NotFound); if(!value)return Code(ScriptStatus::InvalidArgument); *value=s->Volume; return 0; }); }
		int32_t AudioSetVolumeCallback(EntityHandleV1 handle, float value) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); Entity e; AudioSource* s=ResolveAudioSource(handle,&e); if(!s)return Code(ScriptStatus::NotFound); if(!std::isfinite(value)||value<0.0f||value>4.0f)return Code(ScriptStatus::InvalidArgument); s->Volume=value; ScriptEngine::Get().NotifyImmediateMutation(); return s->RuntimeVoice==0||AudioSceneRuntime::ApplySettings(e)?0:Code(ScriptStatus::InvalidState); }); }
		int32_t AudioGetPitchCallback(EntityHandleV1 handle, float* value) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); AudioSource* s=ResolveAudioSource(handle); if(!s)return Code(ScriptStatus::NotFound); if(!value)return Code(ScriptStatus::InvalidArgument); *value=s->Pitch; return 0; }); }
		int32_t AudioSetPitchCallback(EntityHandleV1 handle, float value) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); Entity e; AudioSource* s=ResolveAudioSource(handle,&e); if(!s)return Code(ScriptStatus::NotFound); if(!std::isfinite(value)||value<MinimumAudioPitch||value>MaximumAudioPitch)return Code(ScriptStatus::InvalidArgument); s->Pitch=value; ScriptEngine::Get().NotifyImmediateMutation(); return s->RuntimeVoice==0||AudioSceneRuntime::ApplySettings(e)?0:Code(ScriptStatus::InvalidState); }); }
		int32_t AudioGetMixerGroupCallback(EntityHandleV1 handle, int32_t* value) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); AudioSource* s=ResolveAudioSource(handle); if(!s)return Code(ScriptStatus::NotFound); if(!value)return Code(ScriptStatus::InvalidArgument); *value=s->MixerGroup; return 0; }); }
		int32_t AudioSetMixerGroupCallback(EntityHandleV1 handle, int32_t value) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); Entity e; AudioSource* s=ResolveAudioSource(handle,&e); if(!s)return Code(ScriptStatus::NotFound); if(value<0||value>2)return Code(ScriptStatus::InvalidArgument); s->MixerGroup=static_cast<uint8_t>(value); ScriptEngine::Get().NotifyImmediateMutation(); return s->RuntimeVoice==0||AudioSceneRuntime::ApplySettings(e)?0:Code(ScriptStatus::InvalidState); }); }

		int32_t AudioPlayCallback(EntityHandleV1 handle) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); Entity e=Resolve(handle); return !e?Code(ScriptStatus::NotFound):(AudioSceneRuntime::Play(e)?0:Code(ScriptStatus::InvalidState)); }); }
		int32_t AudioPauseCallback(EntityHandleV1 handle) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); Entity e=Resolve(handle); return !e?Code(ScriptStatus::NotFound):(AudioSceneRuntime::Pause(e)?0:Code(ScriptStatus::InvalidState)); }); }
		int32_t AudioStopCallback(EntityHandleV1 handle) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); Entity e=Resolve(handle); return !e?Code(ScriptStatus::NotFound):(AudioSceneRuntime::Stop(e)?0:Code(ScriptStatus::InvalidState)); }); }
		int32_t AudioGetStateCallback(EntityHandleV1 handle, int32_t* value) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); Entity e=Resolve(handle); if(!e)return Code(ScriptStatus::NotFound); if(!value)return Code(ScriptStatus::InvalidArgument); *value=static_cast<int32_t>(AudioSceneRuntime::GetState(e)); return 0; }); }

		int32_t AudioHasListenerCallback(EntityHandleV1 handle) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); Entity e=Resolve(handle); return e?(e.HasComponent<AudioListener>()?1:0):Code(ScriptStatus::NotFound); }); }
		int32_t AudioAddListenerCallback(EntityHandleV1 handle) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); Entity e=Resolve(handle); if(!e)return Code(ScriptStatus::NotFound); if(!e.HasComponent<AudioListener>()){e.AddComponent<AudioListener>();ScriptEngine::Get().NotifyImmediateMutation();} return 0; }); }
		int32_t AudioRemoveListenerCallback(EntityHandleV1 handle) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); Entity e=Resolve(handle); if(!e||!e.HasComponent<AudioListener>())return Code(ScriptStatus::NotFound); e.RemoveComponent<AudioListener>(); ScriptEngine::Get().NotifyImmediateMutation(); return 0; }); }
		int32_t AudioGetListenerEnabledCallback(EntityHandleV1 handle) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); AudioListener* l=ResolveAudioListener(handle); return l?(l->Enabled?1:0):Code(ScriptStatus::NotFound); }); }
		int32_t AudioSetListenerEnabledCallback(EntityHandleV1 handle, int32_t value) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); AudioListener* l=ResolveAudioListener(handle); if(!l)return Code(ScriptStatus::NotFound); if(!IsBool(value))return Code(ScriptStatus::InvalidArgument); l->Enabled=value!=0; ScriptEngine::Get().NotifyImmediateMutation(); return 0; }); }
		int32_t AudioGetListenerPrimaryCallback(EntityHandleV1 handle) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); AudioListener* l=ResolveAudioListener(handle); return l?(l->Primary?1:0):Code(ScriptStatus::NotFound); }); }
		int32_t AudioSetListenerPrimaryCallback(EntityHandleV1 handle, int32_t value) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); AudioListener* l=ResolveAudioListener(handle); if(!l)return Code(ScriptStatus::NotFound); if(!IsBool(value))return Code(ScriptStatus::InvalidArgument); l->Primary=value!=0; ScriptEngine::Get().NotifyImmediateMutation(); return 0; }); }

		int32_t AudioGetMixerVolumeCallback(int32_t group, float* value) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); if(!value||group<0||group>2)return Code(ScriptStatus::InvalidArgument); *value=AudioEngine::Get().GetMixerVolume(static_cast<AudioMixerGroup>(group)); return 0; }); }
		int32_t AudioSetMixerVolumeCallback(int32_t group, float value) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); return AudioEngine::Get().SetMixerVolume(static_cast<AudioMixerGroup>(group),value)?0:Code(ScriptStatus::InvalidArgument); }); }

		}

        NativeAudioBusApiV1 BuildAudioBusApiV1() {
            NativeAudioBusApiV1 api;
            api.Configure=+[](NativeUtf8View value) noexcept -> int32_t {return Guard([&] {
                if(!RequireMainThread())return Code(ScriptStatus::WrongThread);
                std::string document,error;if(value.Length>65536 || !ReadUtf8(value,document))return Code(ScriptStatus::InvalidArgument);
                if(!AudioEngine::Get().ConfigureBusGraph(document,error)) {TC_Core_Warn("Audio graph rejected: {0}",error);return Code(ScriptStatus::InvalidArgument);}return 0;
            });};
            api.SetBus=+[](uint32_t id,float volume,int32_t muted,int32_t solo) noexcept -> int32_t {return Guard([&] {
                if(!RequireMainThread())return Code(ScriptStatus::WrongThread);
                return IsBool(muted) && IsBool(solo) && AudioEngine::Get().SetBus(id,volume,muted!=0,solo!=0) ? 0 : Code(ScriptStatus::InvalidArgument);
            });};
            return api;
        }
        NativeAudioMixerApiV1 BuildAudioMixerApiV1() {
            NativeAudioMixerApiV1 api;
            api.SetMuted = +[](int32_t group, int32_t value) noexcept -> int32_t { return Guard([&] {
                if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                return (value == 0 || value == 1) && AudioEngine::Get().SetMixerMuted(static_cast<AudioMixerGroup>(group), value != 0) ? 0 : Code(ScriptStatus::InvalidArgument); }); };
            api.SetSolo = +[](int32_t group, int32_t value) noexcept -> int32_t { return Guard([&] {
                if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                return (value == 0 || value == 1) && AudioEngine::Get().SetMixerSolo(static_cast<AudioMixerGroup>(group), value != 0) ? 0 : Code(ScriptStatus::InvalidArgument); }); };
            api.ApplySnapshot = +[](const float* volumes, uint32_t muted, uint32_t solo, double seconds) noexcept -> int32_t { return Guard([&] {
                if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                if (!volumes || muted > 7 || solo > 7) return Code(ScriptStatus::InvalidArgument);
                AudioMixerSnapshot snapshot;
                for (uint32_t i=0;i<3;++i) { snapshot.Volumes[i]=volumes[i]; snapshot.Muted[i]=(muted&(1u<<i))!=0; snapshot.Solo[i]=(solo&(1u<<i))!=0; }
                return AudioEngine::Get().ApplyMixerSnapshot(snapshot,seconds) ? 0 : Code(ScriptStatus::InvalidArgument); }); };
            api.SetDucking = +[](int32_t trigger, int32_t target, float gain, double attack, double release) noexcept -> int32_t { return Guard([&] {
                if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
                return AudioEngine::Get().SetDucking(static_cast<AudioMixerGroup>(trigger),static_cast<AudioMixerGroup>(target),gain,attack,release) ? 0 : Code(ScriptStatus::InvalidArgument); }); };
            api.ClearDucking = +[]() noexcept -> int32_t { return Guard([&] { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); AudioEngine::Get().ClearDucking(); return 0; }); };
            return api;
        }

		NativeAudioApiV1 BuildAudioApiV1()
		{
			NativeAudioApiV1 api;
			api.IsHardwareAvailable=&AudioHardwareAvailableCallback; api.GetBackendName=&AudioBackendNameCallback;
			api.HasSource=&AudioHasSourceCallback; api.AddSource=&AudioAddSourceCallback; api.RemoveSource=&AudioRemoveSourceCallback;
			api.GetClip=&AudioGetClipCallback; api.SetClip=&AudioSetClipCallback; api.GetEnabled=&AudioGetEnabledCallback; api.SetEnabled=&AudioSetEnabledCallback;
			api.GetPlayOnStart=&AudioGetPlayOnStartCallback; api.SetPlayOnStart=&AudioSetPlayOnStartCallback; api.GetLoop=&AudioGetLoopCallback; api.SetLoop=&AudioSetLoopCallback;
			api.GetVolume=&AudioGetVolumeCallback; api.SetVolume=&AudioSetVolumeCallback; api.GetPitch=&AudioGetPitchCallback; api.SetPitch=&AudioSetPitchCallback;
			api.GetMixerGroup=&AudioGetMixerGroupCallback; api.SetMixerGroup=&AudioSetMixerGroupCallback; api.Play=&AudioPlayCallback; api.Pause=&AudioPauseCallback; api.Stop=&AudioStopCallback; api.GetPlaybackState=&AudioGetStateCallback;
			api.HasListener=&AudioHasListenerCallback; api.AddListener=&AudioAddListenerCallback; api.RemoveListener=&AudioRemoveListenerCallback;
			api.GetListenerEnabled=&AudioGetListenerEnabledCallback; api.SetListenerEnabled=&AudioSetListenerEnabledCallback; api.GetListenerPrimary=&AudioGetListenerPrimaryCallback; api.SetListenerPrimary=&AudioSetListenerPrimaryCallback;
			api.GetMixerVolume=&AudioGetMixerVolumeCallback; api.SetMixerVolume=&AudioSetMixerVolumeCallback;
			return api;
		}

		namespace {

		int32_t AudioGetStreamingCallback(EntityHandleV1 handle) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); AudioSource* s=ResolveAudioSource(handle); return s?(s->Streaming?1:0):Code(ScriptStatus::NotFound); }); }
		int32_t AudioSetStreamingCallback(EntityHandleV1 handle, int32_t value) noexcept
		{ return Guard([&]() { if(!RequireMainThread())return Code(ScriptStatus::WrongThread); Entity e; AudioSource* s=ResolveAudioSource(handle,&e); if(!s)return Code(ScriptStatus::NotFound); if(!IsBool(value))return Code(ScriptStatus::InvalidArgument); const bool next=value!=0; if(s->Streaming!=next){AudioSceneRuntime::DestroySource(e);s->Streaming=next;ScriptEngine::Get().NotifyImmediateMutation();} return 0; }); }
		int32_t AudioGetSpatialBlendCallback(EntityHandleV1 handle, float* value) noexcept
		{ return Guard([&]() { if(!RequireMainThread())return Code(ScriptStatus::WrongThread); AudioSource* s=ResolveAudioSource(handle); if(!s)return Code(ScriptStatus::NotFound); if(!value)return Code(ScriptStatus::InvalidArgument); *value=s->SpatialBlend; return 0; }); }
		int32_t AudioSetSpatialBlendCallback(EntityHandleV1 handle, float value) noexcept
		{ return Guard([&]() { if(!RequireMainThread())return Code(ScriptStatus::WrongThread); AudioSource* s=ResolveAudioSource(handle); if(!s)return Code(ScriptStatus::NotFound); if(!std::isfinite(value)||value<0.0f||value>1.0f)return Code(ScriptStatus::InvalidArgument); s->SpatialBlend=value; ScriptEngine::Get().NotifyImmediateMutation(); return 0; }); }
		int32_t AudioGetMinDistanceCallback(EntityHandleV1 handle, float* value) noexcept
		{ return Guard([&]() { if(!RequireMainThread())return Code(ScriptStatus::WrongThread); AudioSource* s=ResolveAudioSource(handle); if(!s)return Code(ScriptStatus::NotFound); if(!value)return Code(ScriptStatus::InvalidArgument); *value=s->MinDistance; return 0; }); }
		int32_t AudioSetMinDistanceCallback(EntityHandleV1 handle, float value) noexcept
		{ return Guard([&]() { if(!RequireMainThread())return Code(ScriptStatus::WrongThread); AudioSource* s=ResolveAudioSource(handle); if(!s)return Code(ScriptStatus::NotFound); if(!std::isfinite(value)||value<0.0f||value>=s->MaxDistance)return Code(ScriptStatus::InvalidArgument); s->MinDistance=value; ScriptEngine::Get().NotifyImmediateMutation(); return 0; }); }
		int32_t AudioGetMaxDistanceCallback(EntityHandleV1 handle, float* value) noexcept
		{ return Guard([&]() { if(!RequireMainThread())return Code(ScriptStatus::WrongThread); AudioSource* s=ResolveAudioSource(handle); if(!s)return Code(ScriptStatus::NotFound); if(!value)return Code(ScriptStatus::InvalidArgument); *value=s->MaxDistance; return 0; }); }
		int32_t AudioSetMaxDistanceCallback(EntityHandleV1 handle, float value) noexcept
		{ return Guard([&]() { if(!RequireMainThread())return Code(ScriptStatus::WrongThread); AudioSource* s=ResolveAudioSource(handle); if(!s)return Code(ScriptStatus::NotFound); if(!std::isfinite(value)||value<=s->MinDistance)return Code(ScriptStatus::InvalidArgument); s->MaxDistance=value; ScriptEngine::Get().NotifyImmediateMutation(); return 0; }); }

		}

		NativeAudioSpatialApiV1 BuildAudioSpatialApiV1()
		{
			NativeAudioSpatialApiV1 api;
			api.GetStreaming = &AudioGetStreamingCallback;
			api.SetStreaming = &AudioSetStreamingCallback;
			api.GetSpatialBlend = &AudioGetSpatialBlendCallback;
			api.SetSpatialBlend = &AudioSetSpatialBlendCallback;
			api.GetMinDistance = &AudioGetMinDistanceCallback;
			api.SetMinDistance = &AudioSetMinDistanceCallback;
			api.GetMaxDistance = &AudioGetMaxDistanceCallback;
			api.SetMaxDistance = &AudioSetMaxDistanceCallback;
			return api;
		}

		namespace {

		int32_t AudioPlayOneShotCallback(EntityHandleV1 handle, uint64_t clipHandle, float volumeScale) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				Entity entity = Resolve(handle);
				if (!entity) return Code(ScriptStatus::NotFound);
				if (!IsAudioAssetHandle(clipHandle)) return Code(ScriptStatus::InvalidArgument);
				if (!std::isfinite(volumeScale) || volumeScale < 0.0f || volumeScale > 1.0f)
					return Code(ScriptStatus::InvalidArgument);
				std::string error;
				if (!AudioSceneRuntime::PlayOneShot(entity, AssetHandle(clipHandle), volumeScale, &error))
				{
					TC_Core_Warn("PlayOneShot failed: {0}", error);
					return Code(ScriptStatus::InvalidState);
				}
				return 0;
			});
		}

		}

		NativeAudioOneShotApiV1 BuildAudioOneShotApiV1()
		{
			NativeAudioOneShotApiV1 api;
			api.PlayOneShot = &AudioPlayOneShotCallback;
			return api;
		}

		namespace {

		bool IsRuntimeUITextType(uint64_t typeId)
		{
			return typeId == ComponentIds::TextRenderer
				|| typeId == ComponentIds::UIText;
		}

		std::string* ResolveRuntimeUIText(Entity entity, uint64_t typeId)
		{
			if (!entity || !IsRuntimeUITextType(typeId))
				return nullptr;
			if (typeId == ComponentIds::TextRenderer)
				return entity.HasComponent<TextRenderer>()
					? &entity.GetComponent<TextRenderer>().Text : nullptr;
			return entity.HasComponent<UIText>()
				? &entity.GetComponent<UIText>().Text : nullptr;
		}

		int32_t RuntimeUIGetTextCallback(EntityHandleV1 handle, uint64_t typeId,
			uint8_t* buffer, uint32_t capacity, uint32_t* required) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!IsRuntimeUITextType(typeId))
					return Code(ScriptStatus::InvalidArgument);
				std::string* text = ResolveRuntimeUIText(Resolve(handle), typeId);
				return text ? WriteUtf8(*text, buffer, capacity, required)
					: Code(ScriptStatus::NotFound);
			});
		}

		int32_t RuntimeUISetTextCallback(EntityHandleV1 handle, uint64_t typeId,
			NativeUtf8View value) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!IsRuntimeUITextType(typeId) || value.Length > 65536)
					return Code(ScriptStatus::InvalidArgument);
				std::string decoded;
				if (!ReadUtf8(value, decoded)) return Code(ScriptStatus::InvalidArgument);
				std::string* text = ResolveRuntimeUIText(Resolve(handle), typeId);
				if (!text) return Code(ScriptStatus::NotFound);
				*text = std::move(decoded);
				return Code(ScriptStatus::Success);
			});
		}

		int32_t RuntimeUIWasButtonClickedCallback(EntityHandleV1 handle) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				Entity entity = Resolve(handle);
				if (!entity || !entity.HasComponent<UIButton>())
					return Code(ScriptStatus::NotFound);
				return RuntimeUISystem::WasButtonClicked(entity) ? 1 : 0;
			});
		}

		int32_t RuntimeUIGetButtonClickSerialCallback(EntityHandleV1 handle,
			uint64_t* value) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!value) return Code(ScriptStatus::InvalidArgument);
				Entity entity = Resolve(handle);
				if (!entity || !entity.HasComponent<UIButton>())
					return Code(ScriptStatus::NotFound);
				*value = RuntimeUISystem::GetButtonClickSerial(entity);
				return Code(ScriptStatus::Success);
			});
		}

		int32_t RuntimeUIFocusButtonCallback(EntityHandleV1 handle) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				Scene* scene = ResolveScene(handle);
				Entity entity = Resolve(handle);
				if (!scene || !entity || !entity.HasComponent<UIButton>())
					return Code(ScriptStatus::NotFound);
				return RuntimeUISystem::FocusButton(*scene, entity)
					? Code(ScriptStatus::Success) : Code(ScriptStatus::InvalidState);
			});
		}

		int32_t RuntimeUIGetRectCallback(EntityHandleV1 handle,
			NativeVector4* value) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!value) return Code(ScriptStatus::InvalidArgument);
				Entity entity = Resolve(handle);
				if (!entity || !entity.HasComponent<RectTransform>())
					return Code(ScriptStatus::NotFound);
				const glm::vec4& rectangle = entity.GetComponent<RectTransform>().RuntimeRect;
				*value = { rectangle.x, rectangle.y, rectangle.z, rectangle.w };
				return Code(ScriptStatus::Success);
			});
		}

		int32_t RuntimeUIIsGameplayInputCapturedCallback() noexcept
		{
			return Guard([]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				return RuntimeUISystem::IsGameplayInputCaptured() ? 1 : 0;
			});
		}

		}

		NativeMouseInjectionApiV1 BuildMouseInjectionApiV1()
		{
			NativeMouseInjectionApiV1 api;
			api.InjectButton = +[](uint32_t button, int32_t pressed) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					if (!IsBool(pressed)) return Code(ScriptStatus::InvalidArgument);
					return Input::InjectMouseButton(button, pressed != 0)
						? Code(ScriptStatus::Success) : Code(ScriptStatus::InvalidArgument);
				});
			};
			api.InjectButtonTap = +[](uint32_t button, uint32_t holdFrames) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					return Input::InjectMouseButtonTap(button, holdFrames)
						? Code(ScriptStatus::Success) : Code(ScriptStatus::InvalidArgument);
				});
			};
			api.InjectPosition = +[](NativeVector2 position) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					return Input::InjectMousePosition(position.X, position.Y)
						? Code(ScriptStatus::Success) : Code(ScriptStatus::InvalidArgument);
				});
			};
			api.ReleaseInjected = +[]() noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					Input::ReleaseInjectedMouse();
					return Code(ScriptStatus::Success);
				});
			};
			return api;
		}

		namespace {

		ParticleSystem2D* ResolveParticleSystem(EntityHandleV1 handle)
		{
			Entity entity = Resolve(handle);
			return entity && entity.HasComponent<ParticleSystem2D>()
				? &entity.GetComponent<ParticleSystem2D>() : nullptr;
		}

		}

		NativeRuntimeServicesApiV1 BuildRuntimeServicesApiV1()
		{
			NativeRuntimeServicesApiV1 api;
			api.GetViewportSize = +[](EntityHandleV1 context, uint32_t* width,
				uint32_t* height) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					if (!width || !height) return Code(ScriptStatus::InvalidArgument);
					Scene* scene = ResolveScene(context);
					if (!scene) return Code(ScriptStatus::NotFound);
					*width = scene->GetViewportWidth();
					*height = scene->GetViewportHeight();
					return Code(ScriptStatus::Success);
				});
			};
			api.ScreenToWorld = +[](EntityHandleV1 camera, NativeVector2 screen,
				NativeVector3* world) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					if (!world) return Code(ScriptStatus::InvalidArgument);
					Entity entity = Resolve(camera);
					Scene* scene = ResolveScene(camera);
					if (!entity || !scene || !entity.HasComponent<C_Camera>())
						return Code(ScriptStatus::NotFound);
					glm::vec3 result(0.0f);
					if (!scene->ScreenToWorld(entity, ToGlm(screen), result))
						return Code(ScriptStatus::InvalidState);
					*world = ToNative(result);
					return Code(ScriptStatus::Success);
				});
			};
			api.WorldToScreen = +[](EntityHandleV1 camera, NativeVector3 world,
				NativeVector2* screen) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					if (!screen) return Code(ScriptStatus::InvalidArgument);
					Entity entity = Resolve(camera);
					Scene* scene = ResolveScene(camera);
					if (!entity || !scene || !entity.HasComponent<C_Camera>())
						return Code(ScriptStatus::NotFound);
					glm::vec2 result(0.0f);
					if (!scene->WorldToScreen(entity, ToGlm(world), result))
						return Code(ScriptStatus::InvalidState);
					*screen = ToNative(result);
					return Code(ScriptStatus::Success);
				});
			};
			api.ParticlePlay = +[](EntityHandleV1 entity, int32_t restart) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					if (!IsBool(restart)) return Code(ScriptStatus::InvalidArgument);
					ParticleSystem2D* system = ResolveParticleSystem(entity);
					if (!system) return Code(ScriptStatus::NotFound);
					ParticleSystem2DRuntime::Play(*system, restart != 0);
					return Code(ScriptStatus::Success);
				});
			};
			api.ParticleStop = +[](EntityHandleV1 entity, int32_t clear) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					if (!IsBool(clear)) return Code(ScriptStatus::InvalidArgument);
					ParticleSystem2D* system = ResolveParticleSystem(entity);
					if (!system) return Code(ScriptStatus::NotFound);
					ParticleSystem2DRuntime::Stop(*system, clear != 0);
					return Code(ScriptStatus::Success);
				});
			};
			api.ParticleGetState = +[](EntityHandleV1 entity, int32_t* playing,
				uint32_t* aliveCount) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					if (!playing || !aliveCount) return Code(ScriptStatus::InvalidArgument);
					ParticleSystem2D* system = ResolveParticleSystem(entity);
					if (!system) return Code(ScriptStatus::NotFound);
					*playing = system->RuntimePlaying ? 1 : 0;
					*aliveCount = static_cast<uint32_t>(std::min<size_t>(
						system->RuntimeParticles.size(),
						std::numeric_limits<uint32_t>::max()));
					return Code(ScriptStatus::Success);
				});
			};
			api.GetTimeScale = +[](float* scale) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					if (!scale) return Code(ScriptStatus::InvalidArgument);
					*scale = Scene::GetRuntimeTimeScale();
					return Code(ScriptStatus::Success);
				});
			};
			api.SetTimeScale = +[](float scale) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					if (!std::isfinite(scale) || scale < 0.0f || scale > 100.0f)
						return Code(ScriptStatus::InvalidArgument);
					Scene::SetRuntimeTimeScale(scale);
					return Code(ScriptStatus::Success);
				});
			};
			api.MaterialSetParameter = +[](uint64_t material, NativeUtf8View nameView,
				uint32_t type, NativeVector4 value) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					std::string name;
					if (material == 0 || !ReadUtf8(nameView, name) || name.empty()
						|| type < static_cast<uint32_t>(MaterialParameterType::Bool)
						|| type > static_cast<uint32_t>(MaterialParameterType::Float4))
						return Code(ScriptStatus::InvalidArgument);
					const auto parameterType = static_cast<MaterialParameterType>(type);
					std::array<uint32_t, 4> raw{};
					if (parameterType == MaterialParameterType::Bool)
						raw[0] = value.X != 0.0f ? 1u : 0u;
					else if (parameterType == MaterialParameterType::Int)
					{
						if (!std::isfinite(value.X)) return Code(ScriptStatus::InvalidArgument);
						raw[0] = std::bit_cast<uint32_t>(static_cast<int32_t>(value.X));
					}
					else
					{
						const float components[4] = { value.X, value.Y, value.Z, value.W };
						for (size_t index = 0; index < 4; ++index)
						{
							if (!std::isfinite(components[index]))
								return Code(ScriptStatus::InvalidArgument);
							raw[index] = std::bit_cast<uint32_t>(components[index]);
						}
					}
					std::string error;
					if (!AssetManager::Get().SetMaterialParameterOverride(AssetHandle(material),
						name, parameterType, raw, error))
					{
						TC_Core_Warn("Material parameter override rejected: {0}", error);
						return Code(ScriptStatus::InvalidArgument);
					}
					return Code(ScriptStatus::Success);
				});
			};
			api.MaterialSetTexture = +[](uint64_t material, NativeUtf8View nameView,
				uint64_t texture) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					std::string name;
					if (material == 0 || !ReadUtf8(nameView, name) || name.empty())
						return Code(ScriptStatus::InvalidArgument);
					std::string error;
					if (!AssetManager::Get().SetMaterialTextureOverride(AssetHandle(material),
						name, AssetHandle(texture), error))
					{
						TC_Core_Warn("Material texture override rejected: {0}", error);
						return Code(ScriptStatus::InvalidArgument);
					}
					return Code(ScriptStatus::Success);
				});
			};
			api.MaterialClearOverrides = +[]() noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					AssetManager::Get().ClearMaterialOverrides();
					return Code(ScriptStatus::Success);
				});
			};
			api.ScreenToRectLocal = +[](EntityHandleV1 rect, NativeVector2 screen,
				NativeVector2* local) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					if (!local || !std::isfinite(screen.X) || !std::isfinite(screen.Y))
						return Code(ScriptStatus::InvalidArgument);
					Entity entity = Resolve(rect);
					Scene* scene = ResolveScene(rect);
					if (!entity || !scene || !entity.HasComponent<RectTransform>())
						return Code(ScriptStatus::NotFound);
					const RectTransform& transform = entity.GetComponent<RectTransform>();
					const glm::vec4 bounds = transform.RuntimeRect;
					// A zero rect has not been laid out yet (inactive, or before
					// the first UI update).
					if (bounds.z <= 0.0f && bounds.w <= 0.0f)
						return Code(ScriptStatus::InvalidState);
					const float scale = std::isfinite(transform.RuntimeScale)
						&& transform.RuntimeScale > 0.0f ? transform.RuntimeScale : 1.0f;
					const glm::vec2 point = scene->ScreenToRuntimeUILayout(ToGlm(screen));
					const glm::vec2 pivot = glm::vec2(bounds.x, bounds.y)
						+ glm::vec2(bounds.z, bounds.w) * transform.Pivot;
					const glm::vec2 result = (point - pivot) / scale;
					if (!std::isfinite(result.x) || !std::isfinite(result.y))
						return Code(ScriptStatus::InvalidState);
					*local = ToNative(result);
					return Code(ScriptStatus::Success);
				});
			};
			return api;
		}

		NativeRuntimeUIApiV1 BuildRuntimeUIApiV1()
		{
			NativeRuntimeUIApiV1 api;
			api.GetText = &RuntimeUIGetTextCallback;
			api.SetText = &RuntimeUISetTextCallback;
			api.WasButtonClicked = &RuntimeUIWasButtonClickedCallback;
			api.GetButtonClickSerial = &RuntimeUIGetButtonClickSerialCallback;
			api.FocusButton = &RuntimeUIFocusButtonCallback;
			api.GetRect = &RuntimeUIGetRectCallback;
			api.IsGameplayInputCaptured = &RuntimeUIIsGameplayInputCapturedCallback;
			return api;
		}

	}

}
