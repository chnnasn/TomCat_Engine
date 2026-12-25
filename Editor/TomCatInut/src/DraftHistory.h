#pragma once
#include <optional>
#include <vector>
#include <cstdint>

namespace TomCat
{
	template<class T> class DraftHistory
	{
		struct Snapshot { T Data; uint64_t Id; };
		std::vector<Snapshot> m_Undo, m_Redo;
		std::optional<Snapshot> m_Current;
		uint64_t m_Next = 0, m_Saved = 0;
		uint32_t m_Gesture = 0;
	public:
		void Begin(const T& data, bool dirty)
		{
			if (!m_Current) m_Current = Snapshot{data,0};
			if (!dirty) { m_Saved=m_Current->Id; m_Gesture=0; }
		}
		void End(const T& data, bool edited, uint32_t gesture)
		{
			if (!edited) { if (gesture!=m_Gesture) m_Gesture=0; return; }
			if (!gesture || gesture!=m_Gesture)
			{
				if (m_Undo.size()>=32) m_Undo.erase(m_Undo.begin());
				m_Undo.push_back(std::move(*m_Current));
			}
			m_Current=Snapshot{data,++m_Next};
			m_Redo.clear();
			m_Gesture=gesture;
		}
		bool CanStep(bool redo) const { return !(redo ? m_Redo : m_Undo).empty(); }
		void Step(bool redo, T& data, bool& dirty)
		{
			auto& from=redo ? m_Redo : m_Undo;
			if (from.empty()) return;
			(redo ? m_Undo : m_Redo).push_back(std::move(*m_Current));
			m_Current=std::move(from.back());
			from.pop_back();
			data=m_Current->Data;
			dirty=m_Current->Id!=m_Saved;
			m_Gesture=0;
		}
	};
}
