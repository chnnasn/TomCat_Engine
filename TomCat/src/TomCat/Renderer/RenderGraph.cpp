#include "tcpch.h"
#include "TomCat/Renderer/RenderGraph.h"
#include "TomCat/Renderer/RenderCommand.h"
#include "TomCat/Core/Log.h"

#include <algorithm>
#include <chrono>
#include <queue>
#include <unordered_set>

namespace TomCat {

	uint64_t RGResourceDesc::EstimatedBytes() const
	{
		uint64_t bpp = 4;
		switch (Format)
		{
			case FramebufferTextureFormat::RGBA16F: bpp = 8; break;
			case FramebufferTextureFormat::RG16F: bpp = 4; break;
			case FramebufferTextureFormat::RGBA8: bpp = 4; break;
			case FramebufferTextureFormat::RED_INTEGER: bpp = 4; break;
			case FramebufferTextureFormat::DEPTH24STENCIL8: bpp = 4; break;
			default: bpp = 4; break;
		}
		return static_cast<uint64_t>(Width) * static_cast<uint64_t>(Height) * bpp * std::max<uint32_t>(1, Samples);
	}

	Ref<Framebuffer> RGPassContext::GetFramebuffer(RGResourceHandle handle) const
	{
		if (!m_Graph || !handle.IsValid() || handle.Index >= m_Graph->m_Resources.size())
			return nullptr;
		if (!HasDeclaredAccess(handle))
			return nullptr;
		return m_Graph->m_Resources[handle.Index].ResolvedTarget;
	}

	bool RGPassContext::HasDeclaredAccess(RGResourceHandle handle) const
	{
		if (!m_Graph || m_PassIndex >= m_Graph->m_Passes.size())
			return false;
		const auto& pass = m_Graph->m_Passes[m_PassIndex];
		for (const auto& access : pass.Accesses)
			if (access.Handle.Index == handle.Index)
				return true;
		return false;
	}

	RGResourceHandle RGPassBuilder::Read(RGResourceHandle handle, RGUsage usage)
	{
		if (!m_Graph) return {};
		// Preserve invalid accesses for Compile() diagnostics instead of silently dropping a dependency.
		m_Graph->m_Passes[m_PassIndex].Accesses.push_back({ handle, usage, RGLoadOp::Load, false });
		return handle;
	}

	RGResourceHandle RGPassBuilder::Write(RGResourceHandle handle, RGUsage usage, RGLoadOp loadOp)
	{
		if (!m_Graph) return {};
		if (!handle.IsValid() || handle.Index >= m_Graph->m_Resources.size()) {
			m_Graph->m_Passes[m_PassIndex].Accesses.push_back({ handle, usage, loadOp, true });
			return {};
		}
		auto& res = m_Graph->m_Resources[handle.Index];
		res.CurrentVersion++;
		RGResourceHandle next{ handle.Index, res.CurrentVersion };
		m_Graph->m_Passes[m_PassIndex].Accesses.push_back({ next, usage, loadOp, true });
		return next;
	}

	void RGPassBuilder::SetSideEffect(bool sideEffect)
	{
		if (m_Graph)
			m_Graph->m_Passes[m_PassIndex].SideEffect = sideEffect;
	}

	void RGPassBuilder::SetQueue(RGQueue queue)
	{
		if (m_Graph)
			m_Graph->m_Passes[m_PassIndex].Queue = queue;
	}

	void RGPassBuilder::SetExecute(std::function<void(const RGPassContext&)> callback)
	{
		if (m_Graph)
			m_Graph->m_Passes[m_PassIndex].Execute = std::move(callback);
	}

	Ref<Framebuffer> RGTransientPool::Acquire(const RGResourceDesc& desc, bool allowGpuCreate)
	{
		for (auto& entry : m_Entries)
		{
			if (!entry.InUse && entry.Desc.PoolCompatible(desc))
			{
				if (allowGpuCreate && !entry.Target && desc.Width > 0 && desc.Height > 0)
				{
					FramebufferSpecification spec;
					spec.Width = desc.Width;
					spec.Height = desc.Height;
					spec.Samples = std::max<uint32_t>(1, desc.Samples);
					spec.Attachments = { desc.Format };
					entry.Target = Framebuffer::Create(spec);
				}
				entry.InUse = true;
				entry.LastUsedFrame = m_FrameIndex;
				return entry.Target;
			}
		}
		Entry entry;
		entry.Desc = desc;
		entry.InUse = true;
		entry.LastUsedFrame = m_FrameIndex;
		if (allowGpuCreate && desc.Width > 0 && desc.Height > 0)
		{
			FramebufferSpecification spec;
			spec.Width = desc.Width;
			spec.Height = desc.Height;
			spec.Samples = std::max<uint32_t>(1, desc.Samples);
			spec.Attachments = { desc.Format };
			entry.Target = Framebuffer::Create(spec);
		}
		m_Entries.push_back(entry);
		return m_Entries.back().Target;
	}

	void RGTransientPool::ResetFrame()
	{
		++m_FrameIndex;
		// Release retired GPU targets only after FramesInFlightRetire frames have completed.
		m_Retired.erase(
			std::remove_if(m_Retired.begin(), m_Retired.end(), [this](const RetiredEntry& r) {
				return m_FrameIndex >= r.RetireFrame + FramesInFlightRetire;
			}),
			m_Retired.end());
		for (auto& entry : m_Entries)
			entry.InUse = false;
		// Evict stale resolution/format targets unused for > 60 frames into deferred retirement queue.
		if (m_FrameIndex > 60)
		{
			auto it = std::remove_if(m_Entries.begin(), m_Entries.end(), [this](Entry& e) {
				if (!e.InUse && (m_FrameIndex - e.LastUsedFrame) > 60)
				{
					if (e.Target) m_Retired.push_back({ std::move(e.Target), m_FrameIndex });
					return true;
				}
				return false;
			});
			m_Entries.erase(it, m_Entries.end());
		}
	}

	void RGTransientPool::Clear()
	{
		m_Entries.clear();
		m_Retired.clear();
		m_FrameIndex = 0;
	}

	uint32_t RGTransientPool::GetLiveGpuFramebufferCount() const
	{
		uint32_t count = 0;
		for (const auto& e : m_Entries)
			if (e.Target) ++count;
		return count;
	}

	void RenderGraph::Reset()
	{
		m_Resources.clear();
		m_Passes.clear();
		m_ExecutionOrder.clear();
		m_Report = {};
		m_Compiled = false;
	}

	RGResourceHandle RenderGraph::ImportTexture(const std::string& name, const Ref<Framebuffer>& external,
		const RGResourceDesc& desc)
	{
		ResourceNode node;
		node.Name = name;
		node.Desc = desc;
		if (node.Desc.DebugName.empty())
			node.Desc.DebugName = name;
		if (external && (node.Desc.Width == 0 || node.Desc.Height == 0))
		{
			node.Desc.Width = external->GetSpecification().Width;
			node.Desc.Height = external->GetSpecification().Height;
		}
		node.Imported = true;
		node.ExternalTarget = external;
		node.ResolvedTarget = external;
		node.CurrentVersion = 1; // Imported resources start initialized.
		const uint32_t idx = static_cast<uint32_t>(m_Resources.size());
		m_Resources.push_back(std::move(node));
		return { idx, 1 };
	}

	RGResourceHandle RenderGraph::CreateTransient(const std::string& name, const RGResourceDesc& desc)
	{
		ResourceNode node;
		node.Name = name;
		node.Desc = desc;
		if (node.Desc.DebugName.empty())
			node.Desc.DebugName = name;
		node.Imported = false;
		node.CurrentVersion = 0; // Uninitialized until written.
		const uint32_t idx = static_cast<uint32_t>(m_Resources.size());
		m_Resources.push_back(std::move(node));
		return { idx, 0 };
	}

	void RenderGraph::AddPass(const std::string& name, const std::function<void(RGPassBuilder&)>& setup)
	{
		const uint32_t passIndex = static_cast<uint32_t>(m_Passes.size());
		PassNode node;
		node.Name = name;
		m_Passes.push_back(std::move(node));
		RGPassBuilder builder;
		builder.m_Graph = this;
		builder.m_PassIndex = passIndex;
		if (setup)
			setup(builder);
		m_Compiled = false;
	}

	bool RenderGraph::Compile(std::string* outError)
	{
		m_Compiled = false;
		m_ExecutionOrder.clear();
		m_Report = {};
		m_Report.TotalPasses = static_cast<uint32_t>(m_Passes.size());

		auto fail = [&](const std::string& msg) -> bool
		{
			m_Report.Valid = false;
			m_Report.Error = msg;
			if (outError) *outError = msg;
			return false;
		};

		const size_t passCount = m_Passes.size();
		std::vector<std::vector<uint32_t>> adj(passCount);
		std::vector<uint32_t> indegree(passCount, 0);

		// Map (resourceIndex, version) -> writerPassIndex.
		struct VerKey
		{
			uint32_t Res = 0;
			uint32_t Ver = 0;
			bool operator==(const VerKey&) const = default;
		};
		struct VerKeyHash
		{
			size_t operator()(const VerKey& k) const
			{
				return (static_cast<size_t>(k.Res) << 16) ^ static_cast<size_t>(k.Ver);
			}
		};
		std::unordered_map<VerKey, uint32_t, VerKeyHash> versionProducer;
		std::vector<bool> everWritten(m_Resources.size(), false);
		for (size_t ri = 0; ri < m_Resources.size(); ++ri)
			if (m_Resources[ri].Imported)
				everWritten[ri] = true;

		// Validate same-pass read+write aliasing and collect writers.
		for (uint32_t pi = 0; pi < passCount; ++pi)
		{
			const auto& pass = m_Passes[pi];
			std::unordered_set<uint32_t> readsInPass;
			std::unordered_set<uint32_t> writesInPass;
			for (const auto& acc : pass.Accesses)
			{
				if (!acc.Handle.IsValid() || acc.Handle.Index >= m_Resources.size())
					return fail("Pass '" + pass.Name + "' references invalid resource handle.");
				if (acc.IsWrite)
				{
					if (readsInPass.count(acc.Handle.Index))
						return fail("Pass '" + pass.Name + "' reads and writes resource '" + m_Resources[acc.Handle.Index].Name + "' simultaneously.");
					if (acc.LoadOp == RGLoadOp::Load && acc.Handle.Version==1 && !m_Resources[acc.Handle.Index].Imported)
						return fail("Pass '" + pass.Name + "' loads uninitialized transient contents.");
					if (!writesInPass.insert(acc.Handle.Index).second)
						return fail("Pass '" + pass.Name + "' writes the same attachment twice.");
					versionProducer[{ acc.Handle.Index, acc.Handle.Version }] = pi;
					everWritten[acc.Handle.Index] = true;
				}
				else
				{
					if (writesInPass.count(acc.Handle.Index))
						return fail("Pass '" + pass.Name + "' reads and writes resource '" + m_Resources[acc.Handle.Index].Name + "' simultaneously.");
					if (acc.Handle.Version > m_Resources[acc.Handle.Index].CurrentVersion
						|| (m_Resources[acc.Handle.Index].Imported && !acc.Handle.Version))
						return fail("Pass '" + pass.Name + "' reads invalid resource version.");
					readsInPass.insert(acc.Handle.Index);
				}
			}
		}

		// Build dependency edges and detect uninitialized reads.
		std::vector<std::unordered_set<uint32_t>> edgeSet(passCount);
		for (uint32_t pi = 0; pi < passCount; ++pi)
		{
			const auto& pass = m_Passes[pi];
			for (const auto& acc : pass.Accesses)
			{
				if (!acc.IsWrite)
				{
					if (!m_Resources[acc.Handle.Index].Imported && acc.Handle.Version == 0)
						return fail("Pass '" + pass.Name + "' reads uninitialized transient resource '" + m_Resources[acc.Handle.Index].Name + "'.");
					// All versions of one attachment share physical storage. A delayed
					// reader of version N must finish before version N+1 overwrites it.
					auto next = versionProducer.find({ acc.Handle.Index, acc.Handle.Version+1 });
					if (next!=versionProducer.end() && edgeSet[pi].insert(next->second).second) {
						adj[pi].push_back(next->second);
						++indegree[next->second];
					}
					auto it = versionProducer.find({ acc.Handle.Index, acc.Handle.Version });
					if (it != versionProducer.end())
					{
						if (it->second == pi)
							return fail("Pass '" + pass.Name + "' has cyclic self-dependency on '" + m_Resources[acc.Handle.Index].Name + "'.");
						if (edgeSet[it->second].insert(pi).second)
						{
							adj[it->second].push_back(pi);
							indegree[pi]++;
						}
					}
					else if (!m_Resources[acc.Handle.Index].Imported)
					{
						return fail("Pass '" + pass.Name + "' reads missing resource version for '" + m_Resources[acc.Handle.Index].Name + "'.");
					}
				}
				else if (acc.Handle.Version > 1)
				{
					// Write-after-write ordering on previous version.
					auto prevIt = versionProducer.find({ acc.Handle.Index, acc.Handle.Version - 1 });
					if (prevIt != versionProducer.end() && prevIt->second != pi)
					{
						if (edgeSet[prevIt->second].insert(pi).second)
						{
							adj[prevIt->second].push_back(pi);
							indegree[pi]++;
						}
					}
				}
			}
		}

		// Kahn topological sort to detect cycles.
		std::queue<uint32_t> ready;
		for (uint32_t pi = 0; pi < passCount; ++pi)
			if (indegree[pi] == 0)
				ready.push(pi);

		std::vector<uint32_t> topo;
		topo.reserve(passCount);
		while (!ready.empty())
		{
			uint32_t u = ready.front();
			ready.pop();
			topo.push_back(u);
			for (uint32_t v : adj[u])
			{
				if (--indegree[v] == 0)
					ready.push(v);
			}
		}
		if (topo.size() != passCount)
			return fail("RenderGraph contains a cyclic dependency between passes.");

		// Backward liveness propagation from imported outputs and side-effect passes.
		std::vector<bool> live(passCount, false);
		std::queue<uint32_t> work;
		for (uint32_t pi = 0; pi < passCount; ++pi)
		{
			bool root = m_Passes[pi].SideEffect;
			if (!root)
			{
				for (const auto& acc : m_Passes[pi].Accesses)
				{
					if (acc.IsWrite && (m_Resources[acc.Handle.Index].Imported || m_Resources[acc.Handle.Index].Desc.IsHistory))
					{
						root = true;
						break;
					}
				}
			}
			if (root)
			{
				live[pi] = true;
				work.push(pi);
			}
		}
		while (!work.empty())
		{
			uint32_t pi = work.front();
			work.pop();
			for (const auto& acc : m_Passes[pi].Accesses)
			{
				if (!acc.IsWrite)
				{
					auto it = versionProducer.find({ acc.Handle.Index, acc.Handle.Version });
					if (it != versionProducer.end() && !live[it->second])
					{
						live[it->second] = true;
						work.push(it->second);
					}
				}
				else if (acc.Handle.Version > 1)
				{
					auto it = versionProducer.find({ acc.Handle.Index, acc.Handle.Version - 1 });
					if (it != versionProducer.end() && !live[it->second])
					{
						live[it->second] = true;
						work.push(it->second);
					}
				}
			}
		}

		for (uint32_t pi : topo)
		{
			m_Passes[pi].Live = live[pi];
			if (live[pi])
				m_ExecutionOrder.push_back(pi);
			else
				m_Passes[pi].CulledReason = "Output never consumed by imported target or side-effect pass";
		}

		// Compute resource lifetimes over execution order indices.
		for (auto& res : m_Resources)
		{
			res.FirstWritePass = -1;
			res.LastReadPass = -1;
			res.PhysicalSlot = -1;
			res.LastUsage = RGUsage::None;
		}
		for (int32_t orderIdx = 0; orderIdx < static_cast<int32_t>(m_ExecutionOrder.size()); ++orderIdx)
		{
			const auto& pass = m_Passes[m_ExecutionOrder[static_cast<size_t>(orderIdx)]];
			for (const auto& acc : pass.Accesses)
			{
				auto& res = m_Resources[acc.Handle.Index];
				if (acc.IsWrite)
				{
					if (res.FirstWritePass < 0) res.FirstWritePass = orderIdx;
					res.LastReadPass = std::max(res.LastReadPass, orderIdx);
				}
				else
				{
					if (res.FirstWritePass < 0) res.FirstWritePass = orderIdx;
					res.LastReadPass = std::max(res.LastReadPass, orderIdx);
				}
				// Synthesize barrier when usage transitions across passes (skipping pure read->read no-ops).
				const auto isReadOnly = [](RGUsage u) {
					return u == RGUsage::SampledRead || u == RGUsage::DepthRead || u == RGUsage::StorageRead || u == RGUsage::Present || u == RGUsage::TransferRead;
				};
				if (res.LastUsage != RGUsage::None && res.LastUsage != acc.Usage)
				{
					if (isReadOnly(res.LastUsage) && isReadOnly(acc.Usage))
					{
						++m_Report.SkippedRedundantBarriers;
					}
					else
					{
						const bool isDepth = (res.Desc.Format == FramebufferTextureFormat::DEPTH24STENCIL8
							|| res.Desc.Format == FramebufferTextureFormat::DEPTH32F
							|| acc.Usage == RGUsage::DepthRead || acc.Usage == RGUsage::DepthWrite);
						RGBarrier barrier;
						barrier.PassIndex = static_cast<uint32_t>(orderIdx);
						barrier.ResourceIndex = acc.Handle.Index;
						barrier.ResourceName = res.Name;
						barrier.FromUsage = res.LastUsage;
						barrier.ToUsage = acc.Usage;
						barrier.BaseMip = 0;
						barrier.MipCount = std::max<uint32_t>(1, res.Desc.MipLevels);
						barrier.BaseLayer = 0;
						barrier.LayerCount = std::max<uint32_t>(1, res.Desc.ArrayLayers);
						barrier.IsDepth = isDepth;
						barrier.Executed = false;
						m_Report.Barriers.push_back(std::move(barrier));
					}
				}
				res.LastUsage = acc.Usage;
			}
		}

		// Alias non-overlapping transient resources with compatible specs into physical slots.
		struct PhysicalSlotInfo
		{
			RGResourceDesc Desc;
			std::vector<std::pair<int32_t, int32_t>> Intervals;
		};
		std::vector<PhysicalSlotInfo> physicalSlots;
		uint32_t virtualTransients = 0;

		for (auto& res : m_Resources)
		{
			if (res.Imported || res.FirstWritePass < 0)
				continue;
			virtualTransients++;
			int32_t assigned = -1;
			if (res.Desc.CanAlias())
			{
				for (int32_t si = 0; si < static_cast<int32_t>(physicalSlots.size()); ++si)
				{
					if (!physicalSlots[static_cast<size_t>(si)].Desc.PoolCompatible(res.Desc))
						continue;
					bool overlaps = false;
					for (const auto& iv : physicalSlots[static_cast<size_t>(si)].Intervals)
					{
						// Lifetime interval [first, last] overlaps if intervals intersect.
						// Exclusive handoff allowed when previous LastReadPass < next FirstWritePass.
						if (!(res.LastReadPass < iv.first || res.FirstWritePass > iv.second))
						{
							overlaps = true;
							break;
						}
					}
					if (!overlaps)
					{
						assigned = si;
						physicalSlots[static_cast<size_t>(si)].Intervals.push_back({ res.FirstWritePass, res.LastReadPass });
						break;
					}
				}
			}
			if (assigned < 0)
			{
				assigned = static_cast<int32_t>(physicalSlots.size());
				physicalSlots.push_back({ res.Desc, { { res.FirstWritePass, res.LastReadPass } } });
			}
			res.PhysicalSlot = assigned;
		}

		// Compute peak transient bytes.
		uint64_t peakBytes = 0;
		for (const auto& slot : physicalSlots)
			peakBytes += slot.Desc.EstimatedBytes();

		m_Report.Valid = true;
		m_Report.ExecutedPasses = static_cast<uint32_t>(m_ExecutionOrder.size());
		m_Report.CulledPasses = m_Report.TotalPasses - m_Report.ExecutedPasses;
		m_Report.VirtualTransients = virtualTransients;
		m_Report.PhysicalAllocations = static_cast<uint32_t>(physicalSlots.size());
		m_Report.PeakTransientBytes = peakBytes;
		m_Report.BarrierCount = static_cast<uint32_t>(m_Report.Barriers.size());

		for (const auto& pass : m_Passes)
		{
			m_Report.Passes.push_back({ pass.Name, pass.Queue, !pass.Live, pass.CulledReason, 0.0 });
		}
		for (const auto& res : m_Resources)
		{
			m_Report.Resources.push_back({ res.Name, res.Imported, res.Desc.IsHistory,
				res.FirstWritePass, res.LastReadPass, res.PhysicalSlot, res.Desc.EstimatedBytes() });
		}

		m_Compiled = true;
		return true;
	}

	bool RenderGraph::Execute(RGTransientPool* pool, bool allowGpuAlloc, bool emitBarriers)
	{
		if (!m_Compiled && !Compile())
			return false;

		RGTransientPool localPool;
		RGTransientPool& activePool = pool ? *pool : localPool;
		activePool.ResetFrame();

		// Allocate physical targets per physical slot (aliased transients share the same Ref<Framebuffer>).
		std::unordered_map<int32_t, Ref<Framebuffer>> slotTargets;
		uint32_t realFbos = 0;
		for (auto& res : m_Resources)
		{
			if (res.Imported)
			{
				res.ResolvedTarget = res.ExternalTarget;
				continue;
			}
			if (res.PhysicalSlot >= 0)
			{
				auto it = slotTargets.find(res.PhysicalSlot);
				if (it == slotTargets.end())
				{
					Ref<Framebuffer> fb = activePool.Acquire(res.Desc, allowGpuAlloc);
					if (fb) ++realFbos;
					slotTargets[res.PhysicalSlot] = fb;
					res.ResolvedTarget = fb;
				}
				else
				{
					res.ResolvedTarget = it->second;
				}
			}
		}
		m_Report.UsedGpuPool = (pool != nullptr) && allowGpuAlloc;
		m_Report.RealGpuFramebuffers = realFbos;

		m_Report.ExecutedBarrierCount = 0;
		size_t barrierCursor = 0;
		for (size_t orderIdx = 0; orderIdx < m_ExecutionOrder.size(); ++orderIdx)
		{
			while (barrierCursor < m_Report.Barriers.size() && m_Report.Barriers[barrierCursor].PassIndex < orderIdx)
				++barrierCursor;
			while (barrierCursor < m_Report.Barriers.size() && m_Report.Barriers[barrierCursor].PassIndex == orderIdx)
			{
				auto& b = m_Report.Barriers[barrierCursor++];
				if (emitBarriers && allowGpuAlloc)
				{
					RenderCommand::EmitResourceBarrier(static_cast<uint8_t>(b.FromUsage),
						static_cast<uint8_t>(b.ToUsage), b.IsDepth);
					b.Executed = true;
					++m_Report.ExecutedBarrierCount;
				}
			}
			const uint32_t passIndex = m_ExecutionOrder[orderIdx];
			auto& pass = m_Passes[passIndex];
			if (!pass.Execute)
				continue;
			RGPassContext ctx;
			ctx.m_Graph = this;
			ctx.m_PassIndex = passIndex;
			const auto t0 = std::chrono::steady_clock::now();
			pass.Execute(ctx);
			const auto t1 = std::chrono::steady_clock::now();
			if (passIndex < m_Report.Passes.size())
				m_Report.Passes[passIndex].CpuMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
		}
		return true;
	}

	void RenderGraph::InvalidateHistory()
	{
		for (auto& res : m_Resources)
		{
			if (res.Desc.IsHistory)
			{
				res.ExternalTarget.reset();
				res.ResolvedTarget.reset();
			}
		}
	}

} // namespace TomCat
