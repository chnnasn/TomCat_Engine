#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace TomCat {

	// Fixed-layout 32-byte POD sample for zero-copy map marker batches (v1.3 Ch.04 & Ch.06).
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

	struct RuntimeProducerRange
	{
		uint64_t ProducerId;
		size_t Offset;
		size_t Count;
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
		// Native-only metadata pinned alongside this exact publication.
		std::shared_ptr<const std::vector<RuntimeProducerRange>> Ranges;
	};

	// Safe contiguous read-only batch channel using immutable published snapshots:
	//  - Active leases pin their own std::shared_ptr<const std::vector<T>>, so
	//    ResetSession(), BeginRetire(), Publish(), and SetProducerBatch() never
	//    dangle existing readers AND never leak stale session data into a new session.
	//  - Multiple producers (e.g., multiple rooms or splines) publish into independent
	//    keyed slots and merge deterministically in ascending producerId order.
	template<typename T>
	class RuntimeBatchChannel final
	{
	public:
		static constexpr uint32_t kLayoutVersion = 1;

		RuntimeBatchChannel()
			: m_CurrentSnapshot(std::make_shared<const std::vector<T>>())
		{
		}

		void ResetSession(uint64_t sessionId)
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			m_Retiring = false;
			m_SessionId = sessionId;
			++m_PublishGeneration;
			m_DataVersion = 0;
			m_ProducerSlots.clear();
			m_Ranges.reset();
			// Immediately swap to a fresh empty snapshot so new readers never observe
			// stale data from the previous session, while lingering old leases stay safe.
			m_CurrentSnapshot = std::make_shared<const std::vector<T>>();
		}

		// Begins retirement before unload/stop: rejects new leases and clears current
		// snapshot immediately while lingering leases stay memory-safe until release.
		void BeginRetire()
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			m_Retiring = true;
			m_ProducerSlots.clear();
			m_Ranges.reset();
			m_CurrentSnapshot = std::make_shared<const std::vector<T>>();
			++m_PublishGeneration;
		}

		// Publishes a single contiguous batch, replacing any per-producer slots.
		uint64_t Publish(std::vector<T> batch)
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			if (m_Retiring)
				return 0;
			m_ProducerSlots.clear();
			m_Ranges.reset();
			m_CurrentSnapshot = std::make_shared<const std::vector<T>>(std::move(batch));
			++m_DataVersion;
			return ++m_PublishGeneration;
		}

		// Empty slices remove their producer. One lock and one merge for the whole tick.
		void UpdateProducers(std::map<uint64_t, std::vector<T>> updates)
		{
			if (updates.empty()) return;
			std::lock_guard<std::mutex> lock(m_Mutex);
			if (m_Retiring) return;
			for (auto& [id, batch] : updates)
			{
				if (batch.empty()) m_ProducerSlots.erase(id);
				else m_ProducerSlots[id] = std::move(batch);
			}
			RebuildMergedSnapshotLocked();
		}

		// Updates one producer's slice and deterministically merges all producer slices
		// into the contiguous read-only snapshot so multiple rooms/splines never overwrite each other.
		void SetProducerBatch(uint64_t producerId, std::vector<T> batch)
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			if (m_Retiring)
				return;
			if (batch.empty())
				m_ProducerSlots.erase(producerId);
			else
				m_ProducerSlots[producerId] = std::move(batch);
			RebuildMergedSnapshotLocked();
		}

		void RemoveProducer(uint64_t producerId)
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			if (m_ProducerSlots.erase(producerId) > 0)
				RebuildMergedSnapshotLocked();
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
			std::shared_ptr<const std::vector<T>> snap = m_CurrentSnapshot;
			m_ActiveLeases[token] = ActiveLeaseRecord{ m_PublishGeneration, snap };
			outLease.Data = (!snap || snap->empty()) ? nullptr : reinterpret_cast<const uint8_t*>(snap->data());
			outLease.Count = snap ? static_cast<uint32_t>(snap->size()) : 0u;
			outLease.Stride = sizeof(T);
			outLease.LayoutVersion = kLayoutVersion;
			outLease.DataVersion = m_DataVersion;
			outLease.SessionId = m_SessionId;
			outLease.PublishGeneration = m_PublishGeneration;
			outLease.LeaseToken = token;
			outLease.Ranges = m_Ranges;
			return true;
		}

		// Releases a previously acquired lease exactly once. Rejects duplicate/invalid tokens.
		bool ReleaseRead(uint64_t leaseToken)
		{
			std::shared_ptr<const std::vector<T>> releasedSnap;
			{
				std::lock_guard<std::mutex> lock(m_Mutex);
				auto it = m_ActiveLeases.find(leaseToken);
				if (it == m_ActiveLeases.end())
					return false;
				releasedSnap = std::move(it->second.Snapshot);
				m_ActiveLeases.erase(it);
			}
			// Release shared_ptr outside lock.
			releasedSnap.reset();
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
			return m_CurrentSnapshot ? m_CurrentSnapshot->size() : 0;
		}

		[[nodiscard]] size_t GetReservedCapacityBytes() const
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			return m_CurrentSnapshot ? (m_CurrentSnapshot->capacity() * sizeof(T)) : 0;
		}

		[[nodiscard]] uint32_t GetDataVersion() const
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			return m_DataVersion;
		}

		[[nodiscard]] uint64_t GetSessionId() const
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			return m_SessionId;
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
		struct ActiveLeaseRecord
		{
			uint64_t PublishGeneration = 0;
			std::shared_ptr<const std::vector<T>> Snapshot;
		};

		void RebuildMergedSnapshotLocked()
		{
			size_t total = 0;
			for (const auto& [id, vec] : m_ProducerSlots)
				total += vec.size();
			auto merged = std::make_shared<std::vector<T>>();
			merged->reserve(total);
			auto ranges = std::make_shared<std::vector<RuntimeProducerRange>>();
			ranges->reserve(m_ProducerSlots.size());
			for (const auto& [id, vec] : m_ProducerSlots)
			{
				ranges->push_back({ id, merged->size(), vec.size() });
				merged->insert(merged->end(), vec.begin(), vec.end());
			}
			m_Ranges = std::move(ranges);
			m_CurrentSnapshot = std::move(merged);
			++m_DataVersion;
			++m_PublishGeneration;
		}

		mutable std::mutex m_Mutex;
		std::shared_ptr<const std::vector<T>> m_CurrentSnapshot;
		std::map<uint64_t, std::vector<T>> m_ProducerSlots;
		std::shared_ptr<const std::vector<RuntimeProducerRange>> m_Ranges;
		std::unordered_map<uint64_t, ActiveLeaseRecord> m_ActiveLeases;
		uint64_t m_SessionId = 1;
		uint64_t m_PublishGeneration = 1;
		uint64_t m_NextLeaseToken = 0;
		uint32_t m_DataVersion = 0;
		bool m_Retiring = false;
	};

	// Bounded gameplay command queue with explicit overflow error, generation validation
	// prior to deduplication, and (SessionId, TargetInstanceId, TargetGeneration) keying.
	class RuntimeCommandQueue final
	{
	public:
		using TargetAlivePredicate = std::function<bool(uint64_t targetInstanceId, uint32_t targetGeneration)>;

		explicit RuntimeCommandQueue(size_t maxCapacity = 256) : m_MaxCapacity(maxCapacity) {}

		void SetSession(uint64_t sessionId);
		[[nodiscard]] bool Enqueue(const RuntimeBatchCommand& cmd);
		std::vector<RuntimeBatchCommand> DrainValidated(const TargetAlivePredicate& isTargetAlive);
		std::vector<RuntimeBatchCommand> DrainDeduplicated();
		void Clear();
		[[nodiscard]] size_t Size() const;
		[[nodiscard]] size_t Capacity() const { return m_MaxCapacity; }

	private:
		struct SequenceKey
		{
			uint64_t SessionId = 0;
			uint64_t TargetInstanceId = 0;
			uint32_t TargetGeneration = 0;
			bool operator==(const SequenceKey&) const = default;
		};

		struct SequenceKeyHash
		{
			size_t operator()(const SequenceKey& k) const noexcept
			{
				size_t h = std::hash<uint64_t>{}(k.SessionId);
				h ^= std::hash<uint64_t>{}(k.TargetInstanceId) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
				h ^= std::hash<uint32_t>{}(k.TargetGeneration) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
				return h;
			}
		};

		mutable std::mutex m_Mutex;
		uint64_t m_SessionId = 1;
		size_t m_MaxCapacity = 256;
		std::deque<RuntimeBatchCommand> m_Queue;
		std::unordered_map<SequenceKey, uint32_t, SequenceKeyHash> m_LastConsumedSequenceByKey;
	};

	// Process-level hub owning the v1.3 fixed-layout batch channels and command queue.
	class RuntimeBatchService final
	{
	public:
		static RuntimeBatchService& Get();

		void BeginSession(uint64_t sessionId);
		void RetireSession();
		[[nodiscard]] uint64_t GetCurrentSessionId() const { return m_MapMarkers.GetSessionId(); }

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
