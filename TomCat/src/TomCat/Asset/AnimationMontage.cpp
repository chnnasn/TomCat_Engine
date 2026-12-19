#include "tcpch.h"
#include "AnimationMontage.h"
#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <cmath>
#include <set>
#include <tuple>

namespace TomCat {
	int64_t MontageProgram::Length(size_t i) const
	{
		const auto& s = Asset.Sections;
		return (i+1 < s.size() ? s[i+1].Start : Ends.back()) - s[i].Start;
	}

	bool MontageProgram::Compile(const AnimationMontage& a, std::string& error)
	{
		using M = AnimationMontage;
		auto fail = [&](std::string reason) { error = std::move(reason); return false; };
		auto label = [](const std::string& s) {
			return s.size() <= 128 && s.find_first_not_of(" \t\r\n") != std::string::npos &&
				s.find_first_of("\r\n\0",0,3) == std::string::npos;
		};
		if (!label(a.SlotKey) || a.BlendIn < 0 || a.BlendOut < 0 || a.BlendIn > M::Limit || a.BlendOut > M::Limit)
			return fail("Invalid slot key or fade duration");
		if (a.Segments.empty() || a.Segments.size()>1024 || a.Sections.empty() || a.Sections.size()>1024 || a.Notifies.size()>4096)
			return fail("Expected 1-1024 clips and sections, at most 4096 notifications");
		MontageProgram p;
		p.Asset = a;
		std::set<uint64_t> ids;
		int64_t cursor = 0;
		for (const auto& s : a.Segments)
		{
			if (!s.Id || !ids.insert(s.Id).second || !uint64_t(s.Clip) || s.In<0 || s.Out<=s.In || s.Out>M::Limit ||
				!(s.Rate>=0.001 && s.Rate<=100))
				return fail("Invalid segment ID, clip, range or rate at "+std::to_string(s.Id));
			auto duration = std::llround(double(s.Out-s.In)/s.Rate);
			if (duration<=0 || duration>M::Limit-cursor) return fail("Invalid montage duration");
			p.Ends.push_back(cursor+=duration);
		}
		std::set<std::string> names;
		for (size_t i=0; i<a.Sections.size(); ++i)
		{
			const auto& s = a.Sections[i];
			if (!s.Id || !p.ById.emplace(s.Id,i).second || !label(s.Name) || !names.insert(s.Name).second ||
				(!i && s.Start!=0) || (i && s.Start<=a.Sections[i-1].Start) || s.Start>=cursor)
				return fail("Invalid or duplicate section "+s.Name);
		}
		if (!p.ById.contains(a.Entry)) return fail("Missing entry section");
		for (const auto& s : a.Sections)
			if (s.Next && !p.ById.contains(s.Next)) return fail("Missing next section for "+s.Name);
		p.Marks.resize(a.Sections.size());
		ids.clear();
		for (size_t i=0; i<a.Notifies.size(); ++i)
		{
			const auto& n=a.Notifies[i];
			auto it=p.ById.find(n.SectionId);
			if (!n.Id || !ids.insert(n.Id).second || !label(n.Key) || it==p.ById.end() ||
				n.Offset<0 || n.Duration<0 || n.Offset>=p.Length(it->second) || n.Duration>p.Length(it->second)-n.Offset)
				return fail("Invalid notification or range outside section: "+n.Key);
			auto& list=p.Marks[it->second];
			list.push_back({n.Offset,n.Duration ? Kind::Begin : Kind::Point,i});
			if (n.Duration) list.push_back({n.Offset+n.Duration,Kind::End,i});
		}
		for (auto& list : p.Marks)
			std::sort(list.begin(),list.end(),[&](auto& x,auto& y){
				return std::tie(x.Time,x.Type,a.Notifies[x.Index].Id)<std::tie(y.Time,y.Type,a.Notifies[y.Index].Id);
			});
		*this=std::move(p);
		error.clear();
		return true;
	}

	std::pair<size_t,double> MontageProgram::Sample(int64_t tick) const
	{
		tick=std::clamp<int64_t>(tick,0,Ends.back()-1);
		auto i=size_t(std::upper_bound(Ends.begin(),Ends.end(),tick)-Ends.begin());
		const auto& s=Asset.Segments[i];
		return {i,std::min(double(s.Out),s.In+(tick-(i ? Ends[i-1] : 0))*s.Rate)/AnimationMontage::Ticks};
	}

	bool AnimationMontage::Validate(std::string& error) const { return MontageProgram{}.Compile(*this,error); }

	bool AnimationMontage::VisitAssetReferences(const AuthoringAssetReferenceVisitor& visit) const
	{
		for (const auto& s:Segments)
			if (!visit({s.Clip,AssetType::SkeletalClip,AuthoringAssetReferenceKind::AnimatorStateMotion,
				"Segments["+std::to_string(s.Id)+"].Clip"})) return false;
		return true;
	}

	bool AnimationMontage::Encode(std::string& text,std::string& error) const
	{
		if (!Validate(error)) return false;
		YAML::Node root, a=root["TomCatAnimationMontage"];
		a["Version"]=1; a["SlotKey"]=SlotKey; a["Entry"]=Entry;
		a["BlendIn"]=BlendIn; a["BlendOut"]=BlendOut;
		for (auto& s:Segments)
		{
			YAML::Node x;
			x["Id"]=s.Id; x["Clip"]=uint64_t(s.Clip); x["In"]=s.In; x["Out"]=s.Out; x["Rate"]=s.Rate;
			a["Segments"].push_back(x);
		}
		for (auto& s:Sections)
		{
			YAML::Node x;
			x["Id"]=s.Id; x["Name"]=s.Name; x["Start"]=s.Start; x["Next"]=s.Next;
			a["Sections"].push_back(x);
		}
		a["Notifies"]=YAML::Node(YAML::NodeType::Sequence);
		for (auto& n:Notifies)
		{
			YAML::Node x;
			x["Id"]=n.Id; x["Section"]=n.SectionId; x["Key"]=n.Key;
			x["Offset"]=n.Offset; x["Duration"]=n.Duration;
			a["Notifies"].push_back(x);
		}
		text=YAML::Dump(root);
		return true;
	}

	bool AnimationMontage::Decode(std::string_view text, AnimationMontage& out,std::string& error)
	{
		try
		{
			if (text.size()>8*1024*1024) { error="Montage too large"; return false; }
			auto root=YAML::Load(std::string(text));
			auto a=root["TomCatAnimationMontage"];
			if (root.size()!=1 || !a.IsMap() || a.size()!=8 || a["Version"].as<int>()!=1 ||
				!a["Segments"].IsSequence() || !a["Sections"].IsSequence() || !a["Notifies"].IsSequence() ||
				a["Segments"].size()>1024 || a["Sections"].size()>1024 || a["Notifies"].size()>4096)
			{ error="Invalid montage v1 document"; return false; }
			AnimationMontage m;
			m.SlotKey=a["SlotKey"].as<std::string>(); m.Entry=a["Entry"].as<uint64_t>();
			m.BlendIn=a["BlendIn"].as<int64_t>(); m.BlendOut=a["BlendOut"].as<int64_t>();
			for (auto x:a["Segments"])
				m.Segments.push_back({x["Id"].as<uint64_t>(),AssetHandle(x["Clip"].as<uint64_t>()),
					x["In"].as<int64_t>(),x["Out"].as<int64_t>(),x["Rate"].as<double>()});
			for (auto x:a["Sections"])
				m.Sections.push_back({x["Id"].as<uint64_t>(),x["Name"].as<std::string>(),
					x["Start"].as<int64_t>(),x["Next"].as<uint64_t>()});
			for (auto x:a["Notifies"])
				m.Notifies.push_back({x["Id"].as<uint64_t>(),x["Section"].as<uint64_t>(),x["Key"].as<std::string>(),
					x["Offset"].as<int64_t>(),x["Duration"].as<int64_t>()});
			if (!m.Validate(error)) return false;
			out=std::move(m);
			return true;
		}
		catch (const std::exception& ex) { error=ex.what(); return false; }
	}
}
