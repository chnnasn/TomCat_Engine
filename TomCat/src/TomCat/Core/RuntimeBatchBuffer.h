#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace TomCat {

	// Fixed-layout 32-byte POD sample for zero-copy map marker batches (v1.2 Ch.02 & Ch.05).
	struct alignas(4) MapMarkerSample
	{
		float LocalX = 0.0f;
		float LocalY = 0.0f;
		float Rotation = 0.0f;
		float Size = 16.0f;
		uint32_t IconId = 0;
		uint32_t ColorRGBA = 0xFFFFFFFFu;
		uint32_t LookupSlot = 0;
		uint32_t Flags = 0;
	};
	static_assert(sizeof(MapMarkerSample) == 32, "MapMarkerSample must be 32 bytes.");

	// Fixed-layout 32-byte POD sample for zero-copy Spline arc-length lookup batches.
	struct alignas(4) SplineSamplePoint
	{
		float Distance = 0.0f;
		float PosX = 0.0f;
		float PosY = 0.0f;
		float PosZ = 0.0f;
		float TanX = 0.0f;
		float TanY = 0.0f;
		float TanZ = 1.0f;
		float Roll = 0.0f;
	};
	static_assert(sizeof(SplineSamplePoint) == 32, "SplineSamplePoint must be 32 bytes.");

	// Fixed-layout 32-byte command submitted from UI/C# to authoritative gameplay systems.
	struct alignas(8) RuntimeBatchCommand
	{
		uint32_t CommandType = 0;
		uint32_t TargetGeneration = 0;
		uint32_t SequenceId = 0;
		uint32_t Flags = 0;
		uint64_t TargetInstanceId = 0;
		float Param0 = 0.0f;
		float Param1 = 0.0f;
	};
	static_assert(sizeof(RuntimeBatchCommand) == 32, "RuntimeBatchCommand must be 32 bytes.");

	enum class RuntimeBatchChannelId : uint32_t
	{
		MapMarkers = 1,
		SplineSamples = 2
	};

	struct RuntimeBatchReadLease
	{
		const uint8_t* Data = nullptr;
		uint32_t Count = 0;
		uint32_t Stride = 0;
		uint32_t LayoutVersion = 1;
		uint32_t DataVersion = 0;
		uint64_t SessionId = 0;
		uint64_t PublishGeneration = 0;
		uint64_t LeaseToken = 0;
	};

	// Safe contiguous read-only batch channel with deferred structural updates while readers
	// are active (no dangling pointers during re-entrant callbacks, unload, or script reload).
	template<typename T>
	class RuntimeBatchChannel final
	{
	public:
		static constexpr uint32_t kLayoutVersion = 1;

		void ResetSession(uint64_t sessionId)
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			m_Retiring = false;
			m_SessionId = sessionId;
			++m_PublishGeneration;
			m_DataVersion = 0;
			m_PendingClear = false;
			m_HasPending = false;
			if (m_ActiveLeases.empty())
			{
				m_Active.clear();
				m_Pending.clear();
			}
			else
			{
				m_PendingClear = true;
			}
		}

		// Begins retirement before unload/stop: rejects new leases, clears once last reader exits.
		void BeginRetire()
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			m_Retiring = true;
			if (m_ActiveLeases.empty())
			{
				m_Active.clear();
				m_Pending.clear();
				m_HasPending = false;
				m_PendingClear = false;
				++m_PublishGeneration;
			}
			else
			{
				m_PendingClear = true;
			}
		}

		// Publishes a new contiguous batch. If readers currently hold a lease, stages the
		// replacement and swaps atomically when the final reader releases (safe point).
		void Publish(std::vector<T> batch)
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			if (m_Retiring)
				return;
			if (m_ActiveLeases.empty())
			{
				m_Active = std::move(batch);
				m_HasPending = false;
				m_PendingClear = false;
				++m_DataVersion;
				++m_PublishGeneration;
			}
			else
			{
				m_Pending = std::move(batch);
				m_HasPending = true;
				m_PendingClear = false;
			}
		}

		bool AcquireRead(uint32_t expectedStride, uint32_t expectedLayoutVersion, RuntimeBatchReadLease& outLease)
		{
			outLease = {};
			if (expectedStride != sizeof(T) || expectedLayoutVersion != kLayoutVersion)
				return false;
			std::lock_guard<std::mutex> lock(m_Mutex);
			if (m_Retiring || m_SessionId == 0)
				return false;
			const uint64_t token = ++m_NextLeaseToken;
			m_ActiveLeases[token] = m_PublishGeneration;
			outLease.Data = m_Active.empty() ? nullptr : reinterpret_cast<const uint8_t*>(m_Active.data());
			outLease.Count = static_cast<uint32_t>(m_Active.size());
			outLease.Stride = sizeof(T);
			outLease.LayoutVersion = kLayoutVersion;
			outLease.DataVersion = m_DataVersion;
			outLease.SessionId = m_SessionId;
			outLease.PublishGeneration = m_PublishGeneration;
			outLease.LeaseToken = token;
			return true;
		}

		// Releases a previously acquired lease exactly once. Rejects duplicate/invalid tokens.
		bool ReleaseRead(uint64_t leaseToken)
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			auto it = m_ActiveLeases.find(leaseToken);
			if (it == m_ActiveLeases.end())
				return false;
			m_ActiveLeases.erase(it);
			if (m_ActiveLeases.empty())
			{
				if (m_PendingClear)
				{
					m_Active.clear();
					m_Pending.clear();
					m_PendingClear = false;
					m_HasPending = false;
					++m_PublishGeneration;
				}
				else if (m_HasPending)
				{
					m_Active = std::move(m_Pending);
					m_Pending.clear();
					m_HasPending = false;
					++m_DataVersion;
					++m_PublishGeneration;
				}
			}
			return true;
		}

		[[nodiscard]] size_t GetActiveReaderCount() const
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			return m_ActiveLeases.size();
		}

		[[nodiscard]] size_t GetActiveCount() const
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			return m_Active.size();
		}

		[[nodiscard]] size_t GetReservedCapacityBytes() const
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			return m_Active.capacity() * sizeof(T);
		}

		[[nodiscard]] uint32_t GetDataVersion() const
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			return m_DataVersion;
		}

		[[nodiscard]] bool IsRetiring() const
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			return m_Retiring;
		}

		// RAII read view for native C++ consumers.
		class ScopedRead final
		{
		public:
			ScopedRead(RuntimeBatchChannel<T>& channel) : m_Channel(&channel)
			{
				m_Valid = m_Channel->AcquireRead(sizeof(T), kLayoutVersion, m_Lease);
			}
			~ScopedRead()
			{
				if (m_Valid && m_Channel)
					(void)m_Channel->ReleaseRead(m_Lease.LeaseToken);
			}
			ScopedRead(const ScopedRead&) = delete;
			ScopedRead& operator=(const ScopedRead&) = delete;

			[[nodiscard]] bool Valid() const { return m_Valid; }
			[[nodiscard]] std::span<const T> Span() const
			{
				if (!m_Valid || m_Lease.Count == 0 || !m_Lease.Data)
					return {};
				return { reinterpret_cast<const T*>(m_Lease.Data), m_Lease.Count };
			}
			[[nodiscard]] const RuntimeBatchReadLease& Lease() const { return m_Lease; }

		private:
			RuntimeBatchChannel<T>* m_Channel = nullptr;
			RuntimeBatchReadLease m_Lease{};
			bool m_Valid = false;
		};

	private:
		mutable std::mutex m_Mutex;
		std::vector<T> m_Active;
		std::vector<T> m_Pending;
		std::unordered_map<uint64_t, uint64_t> m_ActiveLeases;
		uint64_t m_SessionId = 1;
		uint64_t m_PublishGeneration = 1;
		uint64_t m_NextLeaseToken = 0;
		uint32_t m_DataVersion = 0;
		bool m_HasPending = false;
		bool m_PendingClear = false;
		bool m_Retiring = false;
	};

	// Bounded gameplay command queue with explicit overflow error and per-instance sequence deduplication.
	class RuntimeCommandQueue final
	{
	public:
		explicit RuntimeCommandQueue(size_t maxCapacity = 256) : m_MaxCapacity(maxCapacity) {}

		[[nodiscard]] bool Enqueue(const RuntimeBatchCommand& cmd);
		std::vector<RuntimeBatchCommand> DrainDeduplicated();
		void Clear();
		[[nodiscard]] size_t Size() const;
		[[nodiscard]] size_t Capacity() const { return m_MaxCapacity; }

	private:
		mutable std::mutex m_Mutex;
		size_t m_MaxCapacity = 256;
		std::deque<RuntimeBatchCommand> m_Queue;
		std::unordered_map<uint64_t, uint32_t> m_LastConsumedSequenceByTarget;
	};

	// Process-level hub owning the v1.2 fixed-layout batch channels and command queue.
	class RuntimeBatchService final
	{
	public:
		static RuntimeBatchService& Get();

		void BeginSession(uint64_t sessionId);
		void RetireSession();

		RuntimeBatchChannel<MapMarkerSample>& MapMarkers() { return m_MapMarkers; }
		RuntimeBatchChannel<SplineSamplePoint>& SplineSamples() { return m_SplineSamples; }
		RuntimeCommandQueue& Commands() { return m_Commands; }

		bool AcquireRead(RuntimeBatchChannelId id, uint32_t expectedStride, uint32_t expectedLayoutVersion, RuntimeBatchReadLease& outLease);
		bool ReleaseRead(RuntimeBatchChannelId id, uint64_t leaseToken);

	private:
		RuntimeBatchChannel<MapMarkerSample> m_MapMarkers;
		RuntimeBatchChannel<SplineSamplePoint> m_SplineSamples;
		RuntimeCommandQueue m_Commands{ 256 };
	};

}
