#pragma once

#include "TomCat/Core/Base.h"
#include "TomCat/Renderer/Framebuffer.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace TomCat {

	struct RGResourceHandle
	{
		uint32_t Index = UINT32_MAX;
		uint32_t Version = 0;

		bool IsValid() const { return Index != UINT32_MAX; }
		bool operator==(const RGResourceHandle&) const = default;
	};

	enum class RGUsage : uint8_t
	{
		None = 0,
		SampledRead,
		ColorWrite,
		DepthRead,
		DepthWrite,
		StorageRead,
		StorageWrite,
		Present,
		TransferRead
	};

	enum class RGLoadOp : uint8_t
	{
		DontCare = 0,
		Load,
		Clear
	};

	enum class RGQueue : uint8_t
	{
		Graphics = 0,
		Compute
	};

	struct RGResourceDesc
	{
		uint32_t Width = 0;
		uint32_t Height = 0;
		FramebufferTextureFormat Format = FramebufferTextureFormat::RGBA16F;
		uint32_t Samples = 1;
		bool IsHistory = false;
		std::string DebugName;
		uint32_t MipLevels = 1;
		uint32_t ArrayLayers = 1;
		bool IsReadback = false;
		bool IsSwapchain = false;
		uint64_t HistoryKey = 0;

		uint64_t EstimatedBytes() const;
		bool CanAlias() const
		{
			return !IsHistory && !IsReadback && !IsSwapchain;
		}
		bool PoolCompatible(const RGResourceDesc& other) const
		{
			return CanAlias() && other.CanAlias()
				&& Width == other.Width
				&& Height == other.Height
				&& Format == other.Format
				&& Samples == other.Samples
				&& MipLevels == other.MipLevels
				&& ArrayLayers == other.ArrayLayers;
		}
	};

	struct RGBarrier
	{
		uint32_t PassIndex = 0;
		uint32_t ResourceIndex = 0;
		std::string ResourceName;
		RGUsage FromUsage = RGUsage::None;
		RGUsage ToUsage = RGUsage::None;
		uint32_t BaseMip = 0;
		uint32_t MipCount = 1;
		uint32_t BaseLayer = 0;
		uint32_t LayerCount = 1;
		bool IsDepth = false;
		bool Executed = false;
	};

	struct RGPassReport
	{
		std::string Name;
		RGQueue Queue = RGQueue::Graphics;
		bool Culled = false;
		std::string CulledReason;
		double CpuMs = 0.0;
	};

	struct RGResourceLifetimeReport
	{
		std::string Name;
		bool Imported = false;
		bool IsHistory = false;
		int32_t FirstWritePass = -1;
		int32_t LastReadPass = -1;
		int32_t PhysicalSlot = -1;
		uint64_t EstimatedBytes = 0;
	};

	struct RGCompileReport
	{
		bool Valid = false;
		std::string Error;
		uint32_t TotalPasses = 0;
		uint32_t ExecutedPasses = 0;
		uint32_t CulledPasses = 0;
		uint32_t VirtualTransients = 0;
		uint32_t PhysicalAllocations = 0;
		uint64_t PeakTransientBytes = 0;
		uint32_t BarrierCount = 0;
		uint32_t ExecutedBarrierCount = 0;
		uint32_t SkippedRedundantBarriers = 0;
		bool UsedGpuPool = false;
		uint32_t RealGpuFramebuffers = 0;
		std::vector<RGPassReport> Passes;
		std::vector<RGResourceLifetimeReport> Resources;
		std::vector<RGBarrier> Barriers;
	};

	class RenderGraph;

	// Execution context handed to each pass callback; strictly restricts resource access
	// to handles declared during the pass's Declare step.
	class RGPassContext
	{
	public:
		Ref<Framebuffer> GetFramebuffer(RGResourceHandle handle) const;
		bool HasDeclaredAccess(RGResourceHandle handle) const;

	private:
		friend class RenderGraph;
		const RenderGraph* m_Graph = nullptr;
		uint32_t m_PassIndex = 0;
	};

	class RGPassBuilder
	{
	public:
		RGResourceHandle Read(RGResourceHandle handle, RGUsage usage = RGUsage::SampledRead);
		RGResourceHandle Write(RGResourceHandle handle, RGUsage usage = RGUsage::ColorWrite, RGLoadOp loadOp = RGLoadOp::DontCare);
		void SetSideEffect(bool sideEffect = true);
		void SetQueue(RGQueue queue);
		void SetExecute(std::function<void(const RGPassContext&)> callback);

	private:
		friend class RenderGraph;
		RenderGraph* m_Graph = nullptr;
		uint32_t m_PassIndex = 0;
	};

	// Persistent cross-frame pool for transient RenderGraph targets.
	class RGTransientPool
	{
	public:
		Ref<Framebuffer> Acquire(const RGResourceDesc& desc, bool allowGpuCreate = true);
		void ResetFrame();
		void Clear();
		uint32_t GetAllocatedPhysicalCount() const { return static_cast<uint32_t>(m_Entries.size()); }
		uint32_t GetLiveGpuFramebufferCount() const;

	private:
		// Persistent pool entry deferred-retirement count (keeps retired targets alive until GPU frames finish).
		static constexpr uint64_t FramesInFlightRetire = 3;
		struct RetiredEntry
		{
			Ref<Framebuffer> Target;
			uint64_t RetireFrame = 0;
		};
		struct Entry
		{
			RGResourceDesc Desc;
			Ref<Framebuffer> Target;
			bool InUse = false;
			uint64_t LastUsedFrame = 0;
		};
		std::vector<Entry> m_Entries;
		std::vector<RetiredEntry> m_Retired;
		uint64_t m_FrameIndex = 0;
	};

	class RenderGraph
	{
	public:
		RenderGraph() = default;

		void Reset();
		RGResourceHandle ImportTexture(const std::string& name, const Ref<Framebuffer>& external,
			const RGResourceDesc& desc = {});
		RGResourceHandle CreateTransient(const std::string& name, const RGResourceDesc& desc);

		void AddPass(const std::string& name, const std::function<void(RGPassBuilder&)>& setup);

		// Validates DAG (uninitialized read, cycle, same-pass read+write aliasing), culls dead passes,
		// computes resource lifetimes, aliases non-overlapping transients, and emits barriers.
		bool Compile(std::string* outError = nullptr);

		// Executes compiled live passes and emits compiled barriers via RenderCommand when allowGpuAlloc is true.
		// Pass allowGpuAlloc=false for pure headless/CPU verification.
		bool Execute(RGTransientPool* pool = nullptr, bool allowGpuAlloc = true, bool emitBarriers = true);

		// Invalidates all history resources (e.g. camera switch, resize, MSAA change, floating origin shift).
		void InvalidateHistory();

		const RGCompileReport& GetReport() const { return m_Report; }

	private:
		friend class RGPassBuilder;
		friend class RGPassContext;

		struct ResourceNode
		{
			std::string Name;
			RGResourceDesc Desc;
			bool Imported = false;
			Ref<Framebuffer> ExternalTarget;
			Ref<Framebuffer> ResolvedTarget;
			uint32_t CurrentVersion = 0;
			int32_t WriterPass = -1;
			int32_t FirstWritePass = -1;
			int32_t LastReadPass = -1;
			int32_t PhysicalSlot = -1;
			RGUsage LastUsage = RGUsage::None;
		};

		struct PassAccess
		{
			RGResourceHandle Handle;
			RGUsage Usage = RGUsage::None;
			RGLoadOp LoadOp = RGLoadOp::DontCare;
			bool IsWrite = false;
		};

		struct PassNode
		{
			std::string Name;
			RGQueue Queue = RGQueue::Graphics;
			bool SideEffect = false;
			bool Live = false;
			std::string CulledReason;
			std::vector<PassAccess> Accesses;
			std::function<void(const RGPassContext&)> Execute;
		};

		std::vector<ResourceNode> m_Resources;
		std::vector<PassNode> m_Passes;
		std::vector<uint32_t> m_ExecutionOrder;
		RGCompileReport m_Report;
		bool m_Compiled = false;
	};

} // namespace TomCat
