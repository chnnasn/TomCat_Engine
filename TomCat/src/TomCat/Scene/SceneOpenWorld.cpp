#include "tcpch.h"
#include "SceneOpenWorld.h"
#include "OpenWorldToolchain.h"

#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Lighting/LightmapBaker.h"
#include "TomCat/Math/MeshTangents.h"
#include "TomCat/Physics3D/Physics3DWorld.h"
#include "TomCat/Renderer/Frustum.h"
#include "TomCat/Renderer/MaterialCache.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/TerrainSurfaceData.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <meshoptimizer.h>
#include <sstream>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace TomCat {

	namespace {

		struct Rng32
		{
			uint64_t State = 1;
			explicit Rng32(uint64_t seed) : State(seed ? seed : 0x9e3779b97f4a7c15ULL) {}
			uint32_t NextU32()
			{
				uint64_t z = (State += 0x9e3779b97f4a7c15ULL);
				z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
				z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
				return static_cast<uint32_t>((z ^ (z >> 31)) & 0xffffffffULL);
			}
			float NextFloat()
			{
				return static_cast<float>(NextU32() >> 8) * (1.0f / 16777216.0f);
			}
		};

		void CollectDescendants(Scene& scene, Entity root, std::vector<Entity>& out)
		{
			for (UUID childID : scene.GetChildrenUUIDs(root)) {
				Entity child = scene.FindEntityByUUID(childID);
				if (!child) continue;
				out.push_back(child);
				CollectDescendants(scene, child, out);
			}
		}

		bool SampleTerrainBilinear(const TerrainSurfaceData& terrain, float localX, float localZ,
			float& outHeight, glm::vec3& outNormal)
		{
			if (localX < 0.0f || localZ < 0.0f || localX > TerrainSurfaceData::Width || localZ > TerrainSurfaceData::Width)
				return false;
			const float gx = localX / TerrainSurfaceData::Spacing;
			const float gz = localZ / TerrainSurfaceData::Spacing;
			const int x0 = std::clamp(int(std::floor(gx)), 0, TerrainSurfaceData::Cells - 1);
			const int z0 = std::clamp(int(std::floor(gz)), 0, TerrainSurfaceData::Cells - 1);
			const float fx = glm::clamp(gx - float(x0), 0.0f, 1.0f);
			const float fz = glm::clamp(gz - float(z0), 0.0f, 1.0f);
			const float h00 = terrain.Height(x0, z0);
			const float h10 = terrain.Height(x0 + 1, z0);
			const float h01 = terrain.Height(x0, z0 + 1);
			const float h11 = terrain.Height(x0 + 1, z0 + 1);
			const float hx0 = glm::mix(h00, h10, fx);
			const float hx1 = glm::mix(h01, h11, fx);
			outHeight = glm::mix(hx0, hx1, fz);
			const float dhdx = (glm::mix(h10 - h00, h11 - h01, fz)) / TerrainSurfaceData::Spacing;
			const float dhdz = (glm::mix(h01 - h00, h11 - h10, fx)) / TerrainSurfaceData::Spacing;
			outNormal = glm::normalize(glm::vec3(-dhdx, 1.0f, -dhdz));
			return true;
		}

	} // namespace

	void FoliageComponent::SyncEncodedFromInstances()
	{
		std::ostringstream oss;
		oss.imbue(std::locale::classic());
		oss << std::setprecision(6);
		oss << "TCF1;" << Instances.size() << ';';
		for (const auto& inst : Instances) {
			oss << inst.Position.x << ',' << inst.Position.y << ',' << inst.Position.z << ','
				<< inst.Yaw << ',' << inst.Scale << ',' << inst.Phase << ';';
		}
		EncodedInstances = oss.str();
		InstancesDirtyFromEncoded = false;
	}

	void FoliageComponent::EnsureInstancesDecoded()
	{
		if (!InstancesDirtyFromEncoded)
			return;
		InstancesDirtyFromEncoded = false;
		Instances.clear();
		if (EncodedInstances.size() < 5 || !EncodedInstances.starts_with("TCF1;"))
			return;
		std::istringstream iss(EncodedInstances.substr(5));
		iss.imbue(std::locale::classic());
		size_t count = 0;
		char sep = 0;
		if (!(iss >> count >> sep) || sep != ';' || count > 500000)
			return;
		Instances.reserve(count);
		for (size_t i = 0; i < count; ++i) {
			FoliageInstance inst;
			char c1 = 0, c2 = 0, c3 = 0, c4 = 0, c5 = 0, end = 0;
			if (!(iss >> inst.Position.x >> c1 >> inst.Position.y >> c2 >> inst.Position.z >> c3
				>> inst.Yaw >> c4 >> inst.Scale >> c5 >> inst.Phase >> end))
				break;
			if (!std::isfinite(inst.Position.x) || !std::isfinite(inst.Position.y) || !std::isfinite(inst.Position.z)
				|| !std::isfinite(inst.Yaw) || !std::isfinite(inst.Scale) || !std::isfinite(inst.Phase))
				continue;
			inst.Scale = std::max(0.01f, inst.Scale);
			Instances.push_back(inst);
		}
	}

	uint32_t OpenWorldSystems::ScatterFoliageOnTerrain(
		FoliageComponent& foliage,
		const TerrainSurfaceData& terrain,
		const glm::mat4& terrainWorld,
		const glm::vec2& areaMin,
		const glm::vec2& areaMax)
	{
		foliage.Instances.clear();
		foliage.InstancesDirtyFromEncoded = false;
		const glm::vec2 lo = glm::clamp(glm::min(areaMin, areaMax), glm::vec2(0.0f), glm::vec2(TerrainSurfaceData::Width));
		const glm::vec2 hi = glm::clamp(glm::max(areaMin, areaMax), glm::vec2(0.0f), glm::vec2(TerrainSurfaceData::Width));
		const float width = hi.x - lo.x;
		const float depth = hi.y - lo.y;
		if (width <= 1e-4f || depth <= 1e-4f || foliage.Density <= 0.0f) {
			foliage.SyncEncodedFromInstances();
			return 0;
		}
		const uint32_t attempts = std::min<uint32_t>(200000u, static_cast<uint32_t>(std::ceil(width * depth * foliage.Density)));
		Rng32 rng(static_cast<uint64_t>(foliage.ScatterSeed) ^ 0x6c8e9cf570932bd5ULL);
		const float minCosSlope = std::cos(glm::radians(glm::clamp(foliage.MaxSlopeDegrees, 0.0f, 90.0f)));
		const float maxCosSlope = std::cos(glm::radians(glm::clamp(foliage.MinSlopeDegrees, 0.0f, 90.0f)));
		const float minScale = std::max(0.01f, std::min(foliage.MinScale, foliage.MaxScale));
		const float maxScale = std::max(minScale, std::max(foliage.MinScale, foliage.MaxScale));
		const glm::mat3 normalMat = glm::mat3(terrainWorld);

		foliage.Instances.reserve(attempts);
		for (uint32_t i = 0; i < attempts; ++i) {
			const float lx = lo.x + rng.NextFloat() * width;
			const float lz = lo.y + rng.NextFloat() * depth;
			const float yaw = rng.NextFloat() * glm::two_pi<float>();
			const float scale = glm::mix(minScale, maxScale, rng.NextFloat());
			const float phase = rng.NextFloat() * glm::two_pi<float>();
			float ly = 0.0f;
			glm::vec3 localNormal(0.0f, 1.0f, 0.0f);
			if (!SampleTerrainBilinear(terrain, lx, lz, ly, localNormal))
				continue;
			const glm::vec3 worldPos = glm::vec3(terrainWorld * glm::vec4(lx, ly, lz, 1.0f));
			if (worldPos.y < foliage.MinHeight || worldPos.y > foliage.MaxHeight)
				continue;
			const glm::vec3 worldNormal = glm::normalize(normalMat * localNormal);
			const float cosSlope = glm::clamp(worldNormal.y, -1.0f, 1.0f);
			if (cosSlope < minCosSlope || cosSlope > maxCosSlope)
				continue;
			foliage.Instances.push_back({ worldPos, yaw, scale, phase });
		}
		foliage.SyncEncodedFromInstances();
		return static_cast<uint32_t>(foliage.Instances.size());
	}

	uint32_t OpenWorldSystems::ScatterFoliageOnPlane(
		FoliageComponent& foliage,
		const glm::vec3& center,
		const glm::vec2& halfExtents,
		float surfaceY)
	{
		foliage.Instances.clear();
		foliage.InstancesDirtyFromEncoded = false;
		const float area = std::max(0.0f, halfExtents.x * 2.0f) * std::max(0.0f, halfExtents.y * 2.0f);
		if (area <= 1e-4f || foliage.Density <= 0.0f) {
			foliage.SyncEncodedFromInstances();
			return 0;
		}
		const uint32_t count = std::min<uint32_t>(200000u, static_cast<uint32_t>(std::ceil(area * foliage.Density)));
		Rng32 rng(static_cast<uint64_t>(foliage.ScatterSeed) ^ 0x3f2a19d7b5e4c801ULL);
		const float minScale = std::max(0.01f, std::min(foliage.MinScale, foliage.MaxScale));
		const float maxScale = std::max(minScale, std::max(foliage.MinScale, foliage.MaxScale));
		foliage.Instances.reserve(count);
		for (uint32_t i = 0; i < count; ++i) {
			const float x = center.x + (rng.NextFloat() * 2.0f - 1.0f) * halfExtents.x;
			const float z = center.z + (rng.NextFloat() * 2.0f - 1.0f) * halfExtents.y;
			const float yaw = rng.NextFloat() * glm::two_pi<float>();
			const float scale = glm::mix(minScale, maxScale, rng.NextFloat());
			const float phase = rng.NextFloat() * glm::two_pi<float>();
			if (surfaceY < foliage.MinHeight || surfaceY > foliage.MaxHeight)
				continue;
			foliage.Instances.push_back({ glm::vec3(x, surfaceY, z), yaw, scale, phase });
		}
		foliage.SyncEncodedFromInstances();
		return static_cast<uint32_t>(foliage.Instances.size());
	}

	uint32_t OpenWorldSystems::PaintFoliageBrush(
		FoliageComponent& foliage,
		const glm::vec3& brushCenter,
		float radius,
		uint32_t count,
		const SurfaceSampler& sampler)
	{
		foliage.EnsureInstancesDecoded();
		if (radius <= 1e-4f || count == 0) return 0;
		Rng32 rng(static_cast<uint64_t>(foliage.ScatterSeed) ^ (static_cast<uint64_t>(foliage.Instances.size()) * 2654435761ULL));
		const float minCosSlope = std::cos(glm::radians(glm::clamp(foliage.MaxSlopeDegrees, 0.0f, 90.0f)));
		const float maxCosSlope = std::cos(glm::radians(glm::clamp(foliage.MinSlopeDegrees, 0.0f, 90.0f)));
		const float minScale = std::max(0.01f, std::min(foliage.MinScale, foliage.MaxScale));
		const float maxScale = std::max(minScale, std::max(foliage.MinScale, foliage.MaxScale));
		uint32_t added = 0;
		for (uint32_t i = 0; i < count; ++i) {
			const float r = radius * std::sqrt(rng.NextFloat());
			const float a = rng.NextFloat() * glm::two_pi<float>();
			const float wx = brushCenter.x + r * std::cos(a);
			const float wz = brushCenter.z + r * std::sin(a);
			float wy = brushCenter.y;
			glm::vec3 normal(0.0f, 1.0f, 0.0f);
			if (sampler && !sampler(wx, wz, wy, normal))
				continue;
			if (wy < foliage.MinHeight || wy > foliage.MaxHeight)
				continue;
			const float cosSlope = glm::clamp(glm::normalize(normal).y, -1.0f, 1.0f);
			if (cosSlope < minCosSlope || cosSlope > maxCosSlope)
				continue;
			const float yaw = rng.NextFloat() * glm::two_pi<float>();
			const float scale = glm::mix(minScale, maxScale, rng.NextFloat());
			const float phase = rng.NextFloat() * glm::two_pi<float>();
			foliage.Instances.push_back({ glm::vec3(wx, wy, wz), yaw, scale, phase });
			++added;
		}
		if (added > 0)
			foliage.SyncEncodedFromInstances();
		return added;
	}

	uint32_t OpenWorldSystems::EraseFoliageBrush(
		FoliageComponent& foliage,
		const glm::vec3& brushCenter,
		float radius)
	{
		foliage.EnsureInstancesDecoded();
		if (radius <= 1e-4f || foliage.Instances.empty()) return 0;
		const float r2 = radius * radius;
		const size_t before = foliage.Instances.size();
		foliage.Instances.erase(
			std::remove_if(foliage.Instances.begin(), foliage.Instances.end(), [&](const FoliageInstance& inst) {
				const float dx = inst.Position.x - brushCenter.x;
				const float dz = inst.Position.z - brushCenter.z;
				return (dx * dx + dz * dz) <= r2;
			}),
			foliage.Instances.end());
		const uint32_t removed = static_cast<uint32_t>(before - foliage.Instances.size());
		if (removed > 0)
			foliage.SyncEncodedFromInstances();
		return removed;
	}

	Ref<Mesh> OpenWorldSystems::BuildDistantProxyMesh(Scene& scene, Entity rootEntity, uint32_t maxTriangles)
	{
		if (!rootEntity) return nullptr;
		const glm::mat4 rootWorld = scene.GetRuntimeRenderTransform(rootEntity.GetUUID());
		const glm::mat4 invRoot = glm::inverse(rootWorld);

		std::vector<Entity> targets;
		CollectDescendants(scene, rootEntity, targets);
		if (rootEntity.HasComponent<MeshComponent>())
			targets.push_back(rootEntity);

		std::vector<Vertex> mergedVerts;
		std::vector<uint32_t> mergedIndices;
		glm::vec3 bMin(1e30f), bMax(-1e30f);
		bool hasBounds = false;

		for (Entity e : targets) {
			if (!e.HasComponent<MeshComponent>()) continue;
			auto& mc = e.GetComponent<MeshComponent>();
			if (!mc.Enabled) continue;
			if (!mc.MeshAsset && !mc.Model && mc.PrimitiveType > 0)
				mc.MeshAsset = Mesh::GetSharedPrimitive(static_cast<MeshPrimitive>(mc.PrimitiveType));
			const glm::mat4 rel = invRoot * scene.GetRuntimeRenderTransform(e.GetUUID());
			const glm::mat3 normMat = glm::mat3(glm::transpose(glm::inverse(rel)));

			auto appendMesh = [&](const Mesh& m) {
				const auto& verts = m.GetVertices();
				const auto& inds = m.GetTriangleIndices();
				if (!verts || verts->empty() || inds.size() < 3) return;
				const uint32_t base = static_cast<uint32_t>(mergedVerts.size());
				mergedVerts.reserve(mergedVerts.size() + verts->size());
				for (const auto& v : *verts) {
					Vertex out = v;
					out.Position = glm::vec3(rel * glm::vec4(v.Position, 1.0f));
					const glm::vec3 n = normMat * v.Normal;
					out.Normal = glm::dot(n, n) > 1e-8f ? glm::normalize(n) : glm::vec3(0.0f, 1.0f, 0.0f);
					bMin = glm::min(bMin, out.Position);
					bMax = glm::max(bMax, out.Position);
					hasBounds = true;
					mergedVerts.push_back(out);
				}
				mergedIndices.reserve(mergedIndices.size() + inds.size());
				for (uint32_t idx : inds)
					mergedIndices.push_back(base + idx);
			};

			if (mc.Model) {
				for (const auto& part : mc.Model->GetSubmeshes())
					if (part.Mesh) appendMesh(*part.Mesh);
			} else if (mc.MeshAsset) {
				appendMesh(*mc.MeshAsset);
			}
		}

		if (!hasBounds || mergedIndices.size() < 3)
			return nullptr;

		// Simplify merged geometry down to `maxTriangles` using meshoptimizer; if the merged mesh
		// consists of many tiny disjoint pieces that simplify poorly, emit a tight bounding box proxy.
		const size_t targetIndexCount = std::max<size_t>(12u, size_t(maxTriangles) * 3u);
		if (mergedIndices.size() > targetIndexCount) {
			std::vector<uint32_t> simplified(mergedIndices.size());
			const size_t reduced = meshopt_simplify(
				simplified.data(), mergedIndices.data(), mergedIndices.size(),
				&mergedVerts[0].Position.x, mergedVerts.size(), sizeof(Vertex),
				targetIndexCount, 0.15f);
			if (reduced >= 12 && reduced <= targetIndexCount * 2) {
				simplified.resize(reduced);
				mergedIndices.swap(simplified);
			} else {
				// Tight bounding-box shell fallback (12 triangles, 1 draw call).
				std::vector<Vertex> boxVerts;
				std::vector<uint32_t> boxInds;
				Mesh::GeneratePrimitive(MeshPrimitive::Cube, boxVerts, boxInds);
				const glm::vec3 center = (bMin + bMax) * 0.5f;
				const glm::vec3 size = glm::max(bMax - bMin, glm::vec3(0.05f));
				for (auto& v : boxVerts)
					v.Position = center + v.Position * size;
				mergedVerts.swap(boxVerts);
				mergedIndices.swap(boxInds);
			}
		}

		GenerateMeshTangents(mergedVerts, mergedIndices);
		auto proxy = Mesh::Create(mergedVerts, mergedIndices);
		if (rootEntity.HasComponent<DistantProxy>())
			rootEntity.GetComponent<DistantProxy>().RuntimeProxyMesh = proxy;
		return proxy;
	}

	void OpenWorldSystems::EvaluateAndSubmitDistantProxies(
		Scene& scene,
		bool editor,
		const glm::vec3& cameraPos,
		std::unordered_set<ekit::Entity>& outSuppressed)
	{
		outSuppressed.clear();
		auto& registry = scene.GetRegistry();
		auto view = registry.view<ID, Transform, DistantProxy>();
		if (view.begin() == view.end())
			return;

		auto& assets = AssetManager::Get();
		const uint64_t importRev = assets.GetImportRevision();

		for (auto raw : view) {
			Entity entity(raw, &scene);
			auto& dp = view.get<DistantProxy>(raw);
			const bool wasProxy = dp.ActiveInLastFrame;
			const bool linked = uint64_t(dp.SourceScene) != 0;
			dp.ActiveInLastFrame = false;
			if (!dp.Enabled) continue;
			if (!(editor ? scene.IsVisibleInEditorScene(entity) : scene.IsActiveInHierarchy(entity)))
				continue;

			const glm::mat4 world = scene.GetRuntimeRenderTransform(entity.GetUUID());
			const glm::vec3 worldPos = glm::vec3(world[3]);
			const float dist = glm::length(cameraPos - worldPos);
			if (!linked && dist < dp.ProxyStartDistance)
				continue;

			// Resolve proxy geometry lazily from asset handle or build on demand.
			if (uint64_t(dp.ProxyMeshHandle) != 0
				&& (dp.ResolvedProxyMesh != dp.ProxyMeshHandle || dp.ProxyImportRevision != importRev
					|| (!dp.RuntimeProxyMesh && !dp.RuntimeProxyModel)))
			{
				if (!dp.ProxyLease || dp.ResolvedProxyMesh != dp.ProxyMeshHandle)
					dp.ProxyLease = assets.RetainRenderAsset(dp.ProxyMeshHandle);
				// Retain the last drawable version while a same-handle reimport is in flight.
				// A different handle must never inherit the old proxy.
				if (dp.ResolvedProxyMesh != dp.ProxyMeshHandle)
				{
					dp.RuntimeProxyMesh.reset();
					dp.RuntimeProxyModel.reset();
					dp.ResolvedProxyMesh = dp.ProxyMeshHandle;
				}
				Ref<Mesh> mesh;
				Ref<Model> model;
				assets.ResolveSharedMeshResource(dp.ProxyMeshHandle, mesh, model, true);
				if (mesh || model)
				{
					dp.RuntimeProxyMesh = std::move(mesh);
					dp.RuntimeProxyModel = std::move(model);
					dp.ProxyImportRevision = importRev;
				}
			}
			if (linked)
			{
				bool ready = !dp.RuntimeSources.empty();
				for (UUID id : dp.RuntimeSources)
				{
					auto e = scene.FindEntityByUUID(id);
					if (!e || !e.HasComponent<MeshComponent>()) { ready = false; break; }
					const auto& mc = e.ReadComponent<MeshComponent>();
					if (!mc.MeshAsset && !mc.Model && (mc.PrimitiveType <= 0 || uint64_t(mc.MeshHandle)))
					{ ready = false; break; }
				}
				const bool drawable = uint64_t(dp.ProxyMeshHandle) && (dp.RuntimeProxyMesh || dp.RuntimeProxyModel);
				const float threshold = dp.ProxyStartDistance + (wasProxy ? -1.f : 1.f) * dp.FadeRange;
				const auto swap = BatchHlodBuilder::EvaluateSwap(dist >= threshold, drawable, ready);
				if (std::getenv("TC_WORLD_CSV") && (!dp.Observed || wasProxy != swap.DrawProxy || dp.DetailWasReady != ready))
					TC_Core_Info("HLOD cell={0} proxy={1} detail={2}",uint64_t(dp.SourceScene),int(swap.DrawProxy),int(ready));
				dp.Observed = true;
				dp.DetailWasReady = ready;
				if (!swap.DrawProxy) continue;
				for (UUID id : dp.RuntimeSources)
					if (auto e = scene.FindEntityByUUID(id)) outSuppressed.insert(static_cast<ekit::Entity>(e));
			}
			else if (!dp.RuntimeProxyMesh && !dp.RuntimeProxyModel && !uint64_t(dp.ProxyMeshHandle))
				BuildDistantProxyMesh(scene, entity);
			if (!dp.RuntimeProxyMesh && !dp.RuntimeProxyModel)
				continue;

			dp.ActiveInLastFrame = true;
			if (dp.HideChildrenWhenProxied) {
				std::vector<Entity> descendants;
				CollectDescendants(scene, entity, descendants);
				for (Entity child : descendants)
					outSuppressed.insert(static_cast<ekit::Entity>(child));
			}

			Renderer3D::Surface surface;
			surface.CastShadows = true;
			surface.ReceiveShadows = true;
			surface.Roughness = 0.8f;
			static MaterialCache s_ProxyMaterialCache;
			if (uint64_t(dp.ProxyMaterialHandle) != 0)
				surface.Material = s_ProxyMaterialCache.Resolve(dp.ProxyMaterialHandle, true);
			SH9 sh; float shWeight = 0.0f;
			if (LightmapBaker::EvaluateLightProbesAt(scene, worldPos, sh, shWeight)) {
				surface.ProbeSH = sh.Coeffs;
				surface.ProbeWeight = shWeight;
			}
			Renderer3D::SetSurface(surface);
			if (dp.RuntimeProxyModel)
				Renderer3D::DrawModel(dp.RuntimeProxyModel, world, registry.GetPickingID(raw), dp.ProxyColor);
			else
				Renderer3D::DrawMesh(dp.RuntimeProxyMesh, world, nullptr, dp.ProxyColor, false, registry.GetPickingID(raw));
		}
		Renderer3D::SetSurface({});
	}

	void OpenWorldSystems::SubmitFoliage(
		Scene& scene,
		bool editor,
		const glm::vec3& cameraPos,
		float windTimeSeconds)
	{
		auto& registry = scene.GetRegistry();
		auto view = registry.view<ID, Transform, FoliageComponent>();
		if (view.begin() == view.end())
			return;

		const Frustum frustum(Renderer3D::GetViewProjection());
		auto& assets = AssetManager::Get();
		const uint64_t importRev = assets.GetImportRevision();

		for (auto raw : view) {
			Entity entity(raw, &scene);
			auto& fc = view.get<FoliageComponent>(raw);
			fc.VisibleInLastFrame = 0;
			if (!fc.Enabled) continue;
			if (!(editor ? scene.IsVisibleInEditorScene(entity) : scene.IsActiveInHierarchy(entity)))
				continue;

			fc.EnsureInstancesDecoded();
			if (fc.Instances.empty()) continue;

			// Resolve mesh or primitive.
			if (uint64_t(fc.MeshHandle) != 0) {
				if (fc.ResolvedMeshHandle != fc.MeshHandle || fc.ImportRevision != importRev) {
					fc.MeshAsset.reset();
					fc.ModelAsset.reset();
					assets.ResolveSharedMeshResource(fc.MeshHandle, fc.MeshAsset, fc.ModelAsset, true);
					fc.ResolvedMeshHandle = fc.MeshHandle;
					fc.ResolvedPrimitive = -1;
					fc.ImportRevision = importRev;
				}
			} else if (fc.PrimitiveType > 0 && (fc.ResolvedPrimitive != fc.PrimitiveType || !fc.MeshAsset)) {
				fc.ModelAsset.reset();
				fc.MeshAsset = Mesh::GetSharedPrimitive(static_cast<MeshPrimitive>(fc.PrimitiveType));
				fc.ResolvedPrimitive = fc.PrimitiveType;
				fc.ResolvedMeshHandle = AssetHandle(0);
			}
			if (!fc.MeshAsset && !fc.ModelAsset)
				continue;

			if (uint64_t(fc.AlbedoHandle) != 0)
				fc.AlbedoTexture = assets.RenderTexture(fc.AlbedoHandle);
			else
				fc.AlbedoTexture.reset();

			static MaterialCache s_FoliageMaterialCache;
			Ref<PBRMaterial3D> material = uint64_t(fc.MaterialHandle) != 0
				? s_FoliageMaterialCache.Resolve(fc.MaterialHandle, true) : nullptr;

			const float cullDist = std::max(1.0f, fc.CullDistance);
			const float cullDistSq = cullDist * cullDist;
			const float fadeStart = glm::clamp(fc.FadeStart, 0.0f, cullDist);
			const float fadeSpan = std::max(1e-3f, cullDist - fadeStart);
			const glm::vec3 windDir = glm::length(fc.WindDirection) > 1e-5f
				? glm::normalize(fc.WindDirection) : glm::vec3(1.0f, 0.0f, 0.0f);

			Renderer3D::Surface surface;
			surface.CastShadows = fc.CastShadows;
			surface.ReceiveShadows = fc.ReceiveShadows;
			surface.DoubleSided = true;
			surface.Roughness = 0.75f;
			surface.Material = material;
			surface.WindParams = { std::max(0.0f, fc.WindStrength), std::max(0.0f, fc.WindSpeed), windTimeSeconds, 0.0f };
			surface.WindDirection = windDir;
			Renderer3D::SetSurface(surface);

			glm::vec3 meshMin(-0.5f), meshMax(0.5f);
			if (fc.MeshAsset) (void)fc.MeshAsset->GetBounds(meshMin, meshMax);
			const float baseRadius = std::max(0.5f, 0.5f * glm::length(meshMax - meshMin));

			const glm::mat4 parentWorld = scene.GetRuntimeRenderTransform(entity.GetUUID());
			for (const auto& inst : fc.Instances) {
				const glm::vec3 worldPos = glm::vec3(parentWorld * glm::vec4(inst.Position, 1.0f));
				const glm::vec3 delta = worldPos - cameraPos;
				const float d2 = glm::dot(delta, delta);
				if (d2 > cullDistSq)
					continue;
				const float radius = baseRadius * inst.Scale;
				if (!frustum.Intersects(RenderBounds{ worldPos, glm::vec3(radius), true }))
					continue;

				float scaleFactor = inst.Scale;
				if (d2 > fadeStart * fadeStart && fadeStart < cullDist) {
					const float dist = std::sqrt(d2);
					const float fade = 1.0f - glm::clamp((dist - fadeStart) / fadeSpan, 0.0f, 1.0f);
					scaleFactor *= std::max(0.05f, fade);
				}

				const float c = std::cos(inst.Yaw);
				const float s = std::sin(inst.Yaw);
				glm::mat4 localM(1.0f);
				localM[0] = glm::vec4(c * scaleFactor, 0.0f, -s * scaleFactor, 0.0f);
				localM[1] = glm::vec4(0.0f, scaleFactor, 0.0f, 0.0f);
				localM[2] = glm::vec4(s * scaleFactor, 0.0f, c * scaleFactor, 0.0f);
				localM[3] = glm::vec4(inst.Position, 1.0f);
				const glm::mat4 instWorld = parentWorld * localM;

				if (fc.ModelAsset)
					Renderer3D::DrawModel(fc.ModelAsset, instWorld, registry.GetPickingID(raw), fc.Color, fc.AlbedoTexture);
				else
					Renderer3D::DrawMesh(fc.MeshAsset, instWorld, fc.AlbedoTexture, fc.Color, fc.AlbedoTexture != nullptr, registry.GetPickingID(raw));
				++fc.VisibleInLastFrame;
			}
		}
		Renderer3D::SetSurface({});
	}

	void Scene::ShiftOrigin(const glm::vec3& delta)
	{
		if (!std::isfinite(delta.x) || !std::isfinite(delta.y) || !std::isfinite(delta.z))
			return;
		if (glm::dot(delta, delta) <= 1e-12f)
			return;

		// Preserve 3D rigidbody velocities before shifting world positions.
		struct SavedVelocity { UUID Id; glm::vec3 Lin; glm::vec3 Ang; };
		std::vector<SavedVelocity> velocities;
		if (m_Physics3DWorld) {
			auto rbView = m_Registry.view<ID, Rigidbody3D>();
			for (auto e : rbView) {
				const UUID id = rbView.get<ID>(e).id;
				glm::vec3 lin(0.0f), ang(0.0f);
				if (m_Physics3DWorld->GetLinearVelocity(id, lin) && m_Physics3DWorld->GetAngularVelocity(id, ang))
					velocities.push_back({ id, lin, ang });
			}
		}

		// Shift all root entities (SetLocalTransform automatically propagates world transforms to descendants).
		for (UUID uuid : m_EntityOrder) {
			if (m_ParentMap.find(uuid) != m_ParentMap.end())
				continue;
			Entity root = FindEntityByUUID(uuid);
			if (!root || !root.HasComponent<Transform>()) continue;
			const auto t = root.ReadComponent<Transform>();
			SetLocalTransform(root, t._LocalTranslation - delta, t._LocalRotation, t._LocalScale);
		}

		m_WorldOriginOffset += glm::dvec3(delta);
		m_Render3DFullResyncRequired = true;
		m_Physics3DFullResyncRequired = true;
		m_Physics3DSyncRequired = true;

		if (m_Physics3DWorld) {
			// Resync Jolt bodies & teleport CharacterControllers to their shifted positions.
			m_Physics3DWorld->SyncScene(*this, true);
			auto ccView = m_Registry.view<ID, Transform, CharacterController3D>();
			for (auto e : ccView) {
				const UUID id = ccView.get<ID>(e).id;
				const auto& tc = ccView.get<Transform>(e);
				m_Physics3DWorld->TeleportCharacter(*this, id, tc._Translation);
			}
			for (const auto& v : velocities) {
				m_Physics3DWorld->SetLinearVelocity(v.Id, v.Lin);
				m_Physics3DWorld->SetAngularVelocity(v.Id, v.Ang);
			}
		}
	}

}
