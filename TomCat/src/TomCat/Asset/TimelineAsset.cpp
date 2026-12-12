#include "tcpch.h"
#include "TimelineAsset.h"
#include <yaml-cpp/yaml.h>
#include <set>
#include <algorithm>

namespace TomCat {
	float TimelineAsset::Clip::Value(int64_t local, float fallback) const
	{
		if (Keys.empty()) return fallback;
		auto it = std::lower_bound(Keys.begin(),Keys.end(),local,[](const Key& k,int64_t v){return k.Tick < v;});
		if (it == Keys.end()) return Keys.back().Value;
		if (it == Keys.begin()) return it->Value;
		const Key& before = it[-1];
		return std::lerp(before.Value,it->Value,float(local-before.Tick)/float(it->Tick-before.Tick));
	}

	TimelineAsset::Track::Range TimelineAsset::Track::At(int64_t tick) const
	{
		Range result;
		if (Muted) return result;
		auto it = std::upper_bound(Clips.begin(),Clips.end(),tick,[](int64_t t,const Clip& c){return t < c.Start;});
		if (it == Clips.begin() || tick >= it[-1].End()) return result;
		const auto& c = *--it;
		result.A = &c;
		if (it != Clips.begin() && tick < it[-1].End())
		{
			result.A = &it[-1];
			result.B = &c;
			float u = float(tick-c.Start)/float(it[-1].End()-c.Start);
			result.Mix = Type == Kind::Brain ? u*u*(3-2*u) : u;
		}
		else if (Type == Kind::Animator)
		{
			if (c.FadeIn && (it == Clips.begin() || it[-1].End() <= c.Start))
				result.Weight = std::min(result.Weight,float(tick-c.Start)/float(c.FadeIn));
			if (c.FadeOut && (it+1 == Clips.end() || it[1].Start >= c.End()))
				result.Weight = std::min(result.Weight,float(c.End()-tick)/float(c.FadeOut));
		}
		return result;
	}

	bool TimelineAsset::Validate(std::string& error) const
	{
		auto fail = [&](std::string why){ error = std::move(why); return false; };
		error.clear();
		if (DurationTicks <= 0 || DurationTicks > Ticks*86400*365 ||
			(DisplayRate != 24 && DisplayRate != 25 && DisplayRate != 30 && DisplayRate != 50 && DisplayRate != 60))
			return fail("Invalid Timeline duration or display rate");
		std::map<uint64_t,Kind> slots;
		std::set<uint64_t> outputs, tracks, clips, markers;
		for (const auto& s : Slots)
			if (!s.Id || s.Name.empty() || s.Type < Kind::Brain || s.Type > Kind::Animator || !slots.emplace(s.Id,s.Type).second)
				return fail("Invalid or duplicate slot");
		auto typed = [&](uint64_t id,Kind kind){ return slots.contains(id) && slots.at(id) == kind; };
		for (const auto& t : Tracks)
		{
			if (!t.Id || t.Name.empty() || !tracks.insert(t.Id).second) return fail("Invalid track ID or name");
			if (t.Type == Kind::Signal)
			{
				if (t.SlotId || !t.Clips.empty()) return fail("Signals must target the Director");
				for (const auto& m : t.Markers)
					if (!m.Id || !markers.insert(m.Id).second || m.Tick < 0 || m.Tick >= DurationTicks || m.Key.empty())
						return fail("Invalid signal in " + t.Name);
				continue;
			}
			if ((t.Type != Kind::Brain && t.Type != Kind::Animator) || !typed(t.SlotId,t.Type) ||
				!t.Markers.empty() || (!t.Muted && !outputs.insert(t.SlotId).second))
				return fail("Invalid or duplicate track output in " + t.Name);
			for (size_t i=0; i<t.Clips.size(); ++i)
			{
				const auto& c = t.Clips[i];
				if (!c.Id || !clips.insert(c.Id).second || c.Start < 0 || c.Duration <= 0 ||
					c.Start > DurationTicks-c.Duration || (i && (c.Start <= t.Clips[i-1].Start || c.End() <= t.Clips[i-1].End()))
					|| (i >= 2 && c.Start < t.Clips[i-2].End()))
					return fail("Invalid clip bounds, order or overlap in " + t.Name);
				if (t.Type == Kind::Brain)
				{
					if (!typed(c.CameraSlot,Kind::Camera) || uint64_t(c.Source) || c.TreeId || !c.Keys.empty())
						return fail("Missing or invalid camera slot in " + t.Name);
					continue;
				}
				if (c.CameraSlot || !uint64_t(c.Source) || c.SourceIn < 0 || c.FadeIn < 0 || c.FadeOut < 0 ||
					c.FadeIn > c.Duration || c.FadeOut > c.Duration || !std::isfinite(c.Rate) || c.Rate <= 0 || (!c.TreeId && c.ParameterId) ||
					(!c.Keys.empty() && (!c.TreeId || !c.ParameterId))) return fail("Invalid animation source or fade in " + t.Name);
				int64_t previous = -1;
				for (auto k : c.Keys)
				{
					if (k.Tick <= previous || k.Tick > c.Duration || !std::isfinite(k.Value)) return fail("Invalid key in " + t.Name);
					previous = k.Tick;
				}
			}
		}
		return true;
	}

	bool TimelineAsset::VisitAssetReferences(const AuthoringAssetReferenceVisitor& visit) const
	{
		for (auto& t : Tracks)
			for (auto& c : t.Clips)
				if (uint64_t(c.Source) && !visit({c.Source, c.TreeId ? AssetType::AnimatorController : AssetType::SkeletalClip,
					AuthoringAssetReferenceKind::AnimatorStateMotion,t.Name + ".Clip[" + std::to_string(c.Id) + "]"})) return false;
		return true;
	}

	bool TimelineAsset::Encode(std::string& text, std::string& error) const
	{
		if (!Validate(error)) return false;
		YAML::Node root, n = root["TomCatTimeline"];
		n["Version"]=1;
		n["DurationTicks"]=DurationTicks;
		n["DisplayRate"]=DisplayRate;
		n["Slots"]=YAML::Node(YAML::NodeType::Sequence);
		n["Tracks"]=YAML::Node(YAML::NodeType::Sequence);
		for (auto& slot : Slots)
		{
			YAML::Node s;
			s["Id"]=slot.Id; s["Name"]=slot.Name; s["Kind"]=int(slot.Type);
			n["Slots"].push_back(s);
		}
		for (auto& track : Tracks)
		{
			YAML::Node t;
			t["Id"]=track.Id; t["Name"]=track.Name; t["Kind"]=int(track.Type);
			t["SlotId"]=track.SlotId; t["Muted"]=track.Muted;
			for (auto& clip : track.Clips)
			{
				YAML::Node c;
				c["Id"]=clip.Id; c["StartTick"]=clip.Start; c["DurationTicks"]=clip.Duration;
				if (track.Type == Kind::Brain) c["CameraSlot"]=clip.CameraSlot;
				else
				{
					c["Source"]=uint64_t(clip.Source); c["TreeId"]=clip.TreeId; c["ParameterId"]=clip.ParameterId;
					c["SourceIn"]=clip.SourceIn; c["Rate"]=clip.Rate; c["Loop"]=clip.Loop;
					c["FadeIn"]=clip.FadeIn; c["FadeOut"]=clip.FadeOut;
					for (auto key : clip.Keys)
					{
						YAML::Node k;
						k["Tick"]=key.Tick; k["Value"]=key.Value;
						c["Keys"].push_back(k);
					}
				}
				t["Clips"].push_back(c);
			}
			for (const auto& marker : track.Markers)
			{
				YAML::Node m;
				m["Id"]=marker.Id; m["Tick"]=marker.Tick; m["SignalKey"]=marker.Key;
				t["Markers"].push_back(m);
			}
			n["Tracks"].push_back(t);
		}
		text = YAML::Dump(root);
		return true;
	}

	namespace {
		void CheckTimelineKeys(const YAML::Node& map, std::initializer_list<std::string_view> keys)
		{
			if (!map.IsMap()) throw std::runtime_error("Expected Timeline mapping");
			std::set<std::string> seen;
			for (auto pair : map)
			{
				const std::string key=pair.first.as<std::string>();
				if (std::find(keys.begin(),keys.end(),key)==keys.end() || !seen.insert(key).second)
					throw std::runtime_error("Unknown or duplicate Timeline field: "+key);
				bool array=key=="Slots" || key=="Tracks" || key=="Markers" || key=="Clips" || key=="Keys";
				if (array ? !pair.second.IsSequence() : !pair.second.IsScalar())
					throw std::runtime_error("Invalid Timeline field: "+key);
			}
		}

		template<typename T>
		T OptionalValue(const YAML::Node& node,const char* key,T fallback)
		{
			return node[key] ? node[key].as<T>() : fallback;
		}
	}

	bool TimelineAsset::Decode(std::string_view text, TimelineAsset& asset, std::string& error)
	{
		try
		{
			if (text.size() > 16*1024*1024) throw std::runtime_error("Timeline exceeds 16 MiB");
			const auto doc=YAML::Load(std::string(text));
			if (!doc.IsMap() || doc.size()!=1) throw std::runtime_error("Expected TomCatTimeline document");
			const auto n = doc["TomCatTimeline"];
			CheckTimelineKeys(n,{"Version","DurationTicks","DisplayRate","Slots","Tracks"});
			if (n["Version"].as<int>() != 1) throw std::runtime_error("Unsupported Timeline version");
			TimelineAsset draft;
			draft.DurationTicks=n["DurationTicks"].as<int64_t>();
			draft.DisplayRate=n["DisplayRate"].as<int>();
			if (!n["Slots"].IsSequence() || !n["Tracks"].IsSequence()) throw std::runtime_error("Expected Slots and Tracks");
			for (const auto& s : n["Slots"])
			{
				CheckTimelineKeys(s,{"Id","Name","Kind"});
				draft.Slots.push_back({s["Id"].as<uint64_t>(),s["Name"].as<std::string>(),Kind(s["Kind"].as<int>())});
			}
			for (const auto& t : n["Tracks"])
			{
				CheckTimelineKeys(t,{"Id","Name","Kind","SlotId","Muted","Clips","Markers"});
				auto& track=draft.Tracks.emplace_back();
				track.Id=t["Id"].as<uint64_t>(); track.Name=t["Name"].as<std::string>();
				track.Type=Kind(t["Kind"].as<int>()); track.SlotId=OptionalValue<uint64_t>(t,"SlotId",0);
				track.Muted=OptionalValue<bool>(t,"Muted",false);
				for (const auto& c : t["Clips"])
				{
					if (track.Type==Kind::Brain) CheckTimelineKeys(c,{"Id","StartTick","DurationTicks","CameraSlot"});
					else CheckTimelineKeys(c,{"Id","StartTick","DurationTicks","Source","TreeId","ParameterId","SourceIn","Rate","Loop","FadeIn","FadeOut","Keys"});
					auto& clip=track.Clips.emplace_back();
					clip.Id=c["Id"].as<uint64_t>(); clip.Start=c["StartTick"].as<int64_t>();
					clip.Duration=c["DurationTicks"].as<int64_t>(); clip.CameraSlot=OptionalValue<uint64_t>(c,"CameraSlot",0);
					clip.Source=AssetHandle(OptionalValue<uint64_t>(c,"Source",0)); clip.TreeId=OptionalValue<uint64_t>(c,"TreeId",0);
					clip.ParameterId=OptionalValue<uint64_t>(c,"ParameterId",0); clip.SourceIn=OptionalValue<int64_t>(c,"SourceIn",0);
					clip.Rate=OptionalValue<float>(c,"Rate",1); clip.Loop=OptionalValue<bool>(c,"Loop",true);
					clip.FadeIn=OptionalValue<int64_t>(c,"FadeIn",0); clip.FadeOut=OptionalValue<int64_t>(c,"FadeOut",0);
					for (const auto& k : c["Keys"])
					{
						CheckTimelineKeys(k,{"Tick","Value"});
						clip.Keys.push_back({k["Tick"].as<int64_t>(),k["Value"].as<float>()});
					}
				}
				for (const auto& m : t["Markers"])
				{
					CheckTimelineKeys(m,{"Id","Tick","SignalKey"});
					track.Markers.push_back({m["Id"].as<uint64_t>(),m["Tick"].as<int64_t>(),m["SignalKey"].as<std::string>()});
				}
			}
			if (!draft.Validate(error)) return false;
			asset=std::move(draft);
			return true;
		}
		catch (const std::exception& ex) { error=ex.what(); return false; }
	}
}
