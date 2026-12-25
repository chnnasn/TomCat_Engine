#include "tcpch.h"
#include "RuntimeBatchBuffer.h"

namespace TomCat {

	void RuntimeCommandQueue::SetSession(uint64_t sessionId)
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		m_SessionId = sessionId != 0 ? sessionId : 1ULL;
		m_Queue.clear();
		m_LastConsumedSequenceByKey.clear();
	}

	bool RuntimeCommandQueue::Enqueue(const RuntimeBatchCommand& cmd)
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		if (m_Queue.size() >= m_MaxCapacity)
			return false;
		m_Queue.push_back(cmd);
		return true;
	}

	std::vector<RuntimeBatchCommand> RuntimeCommandQueue::DrainValidated(const TargetAlivePredicate& isTargetAlive)
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		std::vector<RuntimeBatchCommand> out;
		out.reserve(m_Queue.size());
		while (!m_Queue.empty())
		{
			const RuntimeBatchCommand cmd = m_Queue.front();
			m_Queue.pop_front();

			// Step 1: Reject commands targeting dead or stale-generation instances
			// BEFORE consulting or updating sequence watermarks.
			if (isTargetAlive && cmd.TargetInstanceId != 0)
			{
				if (!isTargetAlive(cmd.TargetInstanceId, cmd.TargetGeneration))
					continue;
			}

			// Step 2: Deduplicate strictly per (SessionId, TargetInstanceId, TargetGeneration)
			// so reloading a slot at generation+1 starts with a clean sequence space.
			if (cmd.SequenceId != 0 && cmd.TargetInstanceId != 0)
			{
				const SequenceKey key{ m_SessionId, cmd.TargetInstanceId, cmd.TargetGeneration };
				auto it = m_LastConsumedSequenceByKey.find(key);
				if (it != m_LastConsumedSequenceByKey.end() && cmd.SequenceId <= it->second)
					continue;
				m_LastConsumedSequenceByKey[key] = cmd.SequenceId;
			}

			out.push_back(cmd);
		}
		return out;
	}

	std::vector<RuntimeBatchCommand> RuntimeCommandQueue::DrainDeduplicated()
	{
		return DrainValidated(nullptr);
	}

	void RuntimeCommandQueue::Clear()
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		m_Queue.clear();
		m_LastConsumedSequenceByKey.clear();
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
		m_Commands.SetSession(effective);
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
