#include "tcpch.h"
#include "RuntimeBatchBuffer.h"

namespace TomCat {

	bool RuntimeCommandQueue::Enqueue(const RuntimeBatchCommand& cmd)
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		if (m_Queue.size() >= m_MaxCapacity)
			return false;
		m_Queue.push_back(cmd);
		return true;
	}

	std::vector<RuntimeBatchCommand> RuntimeCommandQueue::DrainDeduplicated()
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		std::vector<RuntimeBatchCommand> out;
		out.reserve(m_Queue.size());
		while (!m_Queue.empty())
		{
			const RuntimeBatchCommand cmd = m_Queue.front();
			m_Queue.pop_front();
			if (cmd.SequenceId != 0 && cmd.TargetInstanceId != 0)
			{
				auto it = m_LastConsumedSequenceByTarget.find(cmd.TargetInstanceId);
				if (it != m_LastConsumedSequenceByTarget.end() && cmd.SequenceId <= it->second)
					continue;
				m_LastConsumedSequenceByTarget[cmd.TargetInstanceId] = cmd.SequenceId;
			}
			out.push_back(cmd);
		}
		return out;
	}

	void RuntimeCommandQueue::Clear()
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		m_Queue.clear();
		m_LastConsumedSequenceByTarget.clear();
	}

	size_t RuntimeCommandQueue::Size() const
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		return m_Queue.size();
	}

	RuntimeBatchService& RuntimeBatchService::Get()
	{
		static RuntimeBatchService instance;
		return instance;
	}

	void RuntimeBatchService::BeginSession(uint64_t sessionId)
	{
		const uint64_t effective = sessionId != 0 ? sessionId : 1ULL;
		m_MapMarkers.ResetSession(effective);
		m_SplineSamples.ResetSession(effective);
		m_Commands.Clear();
	}

	void RuntimeBatchService::RetireSession()
	{
		m_MapMarkers.BeginRetire();
		m_SplineSamples.BeginRetire();
		m_Commands.Clear();
	}

	bool RuntimeBatchService::AcquireRead(
		RuntimeBatchChannelId id,
		uint32_t expectedStride,
		uint32_t expectedLayoutVersion,
		RuntimeBatchReadLease& outLease)
	{
		switch (id)
		{
			case RuntimeBatchChannelId::MapMarkers:
				return m_MapMarkers.AcquireRead(expectedStride, expectedLayoutVersion, outLease);
			case RuntimeBatchChannelId::SplineSamples:
				return m_SplineSamples.AcquireRead(expectedStride, expectedLayoutVersion, outLease);
		}
		return false;
	}

	bool RuntimeBatchService::ReleaseRead(RuntimeBatchChannelId id, uint64_t leaseToken)
	{
		switch (id)
		{
			case RuntimeBatchChannelId::MapMarkers:
				return m_MapMarkers.ReleaseRead(leaseToken);
			case RuntimeBatchChannelId::SplineSamples:
				return m_SplineSamples.ReleaseRead(leaseToken);
		}
		return false;
	}

}
