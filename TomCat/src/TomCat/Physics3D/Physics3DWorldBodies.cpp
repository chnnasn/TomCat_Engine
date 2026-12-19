#include "tcpch.h"
#include "TomCat/Asset/AssetJobSystem.h"
#include "TomCat/Physics3D/Physics3DWorldInternal.h"

namespace TomCat {

	namespace {
        JPH::RefConst<JPH::Shape> CookStaticMesh(const MeshArtifact& mesh)
        {
            TC_PROFILE_SCOPE("Prepare static triangle collision");
            JPH::VertexList vertices;
            vertices.reserve(mesh.GetVertexCount());
            for(uint32_t i=0;i<mesh.GetVertexCount();++i) {
                MeshArtifactVertex v;
                if(!mesh.DecodeVertex(i,v)) return {};
                vertices.push_back(JPH::Float3(v.Position[0],v.Position[1],v.Position[2]));
            }
            JPH::IndexedTriangleList triangles;
            triangles.reserve(mesh.GetIndexCount()/3);
            for(uint32_t i=0;i+2<mesh.GetIndexCount();i+=3) {
                uint32_t a,b,c;
                if(!mesh.DecodeIndex(i,a) || !mesh.DecodeIndex(i+1,b) || !mesh.DecodeIndex(i+2,c)
                    || a>=vertices.size() || b>=vertices.size() || c>=vertices.size()) return {};
                triangles.push_back(JPH::IndexedTriangle(a,b,c));
            }
            if(triangles.empty()) return {};
            JPH::MeshShapeSettings settings(vertices,triangles);
            auto result=settings.Create();
            if(!result.IsValid()) return {};
            return result.Get();
        }
    }

    void Physics3DWorld::CancelPreparation() { m_Impl->Preparing.reset(); }

    Physics3DWorld::Preparation Physics3DWorld::PrepareStaticMeshes(Scene& staged)
    {
        using namespace std::chrono_literals;
        auto& pending=m_Impl->Preparing;
        auto& cache=m_Impl->BaseMeshShapeCache;
        auto& assets=AssetManager::Get();
        try {
            if(pending) {
                auto& p=*pending;
                if(assets.GetAssetImportRevision(AssetHandle(p.Key.Handle))!=p.Key.Revision) {
                    pending.reset();
                    return Preparation::Waiting;
                }
                if(p.Decoding.valid()) {
                    if(p.Decoding.wait_for(0s)!=std::future_status::ready) return Preparation::Waiting;
                    auto result=p.Decoding.get();
                    if(!result.Succeeded()) {
                        TC_Core_Warn("Cannot prepare collider {}: {}",p.Key.Handle,result.Error);
                        pending.reset();
                        return Preparation::Failed;
                    }
                    p.Mesh=std::make_shared<MeshArtifact>(std::move(result.Asset));
                }
                if(p.Mesh) {
                    auto task=std::make_shared<std::packaged_task<JPH::RefConst<JPH::Shape>()>>(
                        [mesh=p.Mesh] {return CookStaticMesh(*mesh);});
                    const auto bytes=uint64_t(p.Mesh->GetVertexCount())*sizeof(Vertex)+uint64_t(p.Mesh->GetIndexCount())*4;
                    if(!AssetJobSystem::Get().TrySchedule(bytes,[task]{(*task)();})) return Preparation::Waiting;
                    p.Cooking=task->get_future();
                    p.Mesh.reset();
                }
                if(p.Cooking.wait_for(0s)!=std::future_status::ready) return Preparation::Waiting;
                auto shape=p.Cooking.get();
                if(!shape) { pending.reset(); return Preparation::Failed; }
                cache.emplace(p.Key,shape);
                pending.reset();
            }
            auto& reg=staged.m_Registry;
            std::unordered_set<uint64_t> incoming;
            for(auto entity:reg.view<MeshCollider3D>()) {
                const auto& collider=reg.get<MeshCollider3D>(entity);
                if(!collider.Enabled || collider.Convex || reg.any_of<Rigidbody3D>(entity)) continue;
                auto source=ReadMeshColliderSource(collider,reg.try_get<MeshComponent>(entity));
                if(!source.Handle) continue;
                incoming.insert(source.Handle);
            }
            for(auto raw:reg.view<Terrain,TerrainCollider>()) {
                const auto data=uint64_t(reg.get<Terrain>(raw).Data);
                if(data && reg.get<TerrainCollider>(raw).Enabled) incoming.insert(data);
            }
            for(auto id:incoming) {
                const AssetHandle handle(id);
                BaseMeshShapeKey key{id,0,assets.GetAssetImportRevision(handle),false,0};
                if(cache.contains(key)) continue;
                auto decoding=assets.TryQueueMesh(handle);
                if(decoding.valid()) {
                    pending.emplace();
                    pending->Key=key;
                    pending->Decoding=std::move(decoding);
                }
                return Preparation::Waiting;
            }
            // Drop old terrain cache entries between regions. Active bodies keep their own
            // shape refs. Preserve all bases needed by the scene about to be inserted.
            if(cache.size()>128) {
                auto cold=[&](const auto& entry) {
                    return entry.first.Handle && !entry.first.Convex && !incoming.contains(entry.first.Handle);
                };
                std::erase_if(m_Impl->ScaledMeshShapeCache,cold);
                std::erase_if(cache,cold);
            }
            return Preparation::Ready;
        } catch(const std::exception& ex) {
            TC_Core_Error("Static mesh preparation failed: {}",ex.what());
            pending.reset();
            return Preparation::Failed;
        }
    }

    void Physics3DWorld::Impl::RegisterNonStaticBody(uint64_t uuid, BodyRecord& rec)
	{
		if (rec.MotionType == Rigidbody3D::BodyType::Static)
		{
			rec.NonStaticIndex = ~size_t(0);
			return;
		}
		if (rec.NonStaticIndex < NonStaticBodyUUIDs.size() && NonStaticBodyUUIDs[rec.NonStaticIndex] == uuid)
			return;
		rec.NonStaticIndex = NonStaticBodyUUIDs.size();
		NonStaticBodyUUIDs.push_back(uuid);
	}

	void Physics3DWorld::Impl::UnregisterNonStaticBody(uint64_t uuid, BodyRecord& rec)
	{
		if (rec.NonStaticIndex >= NonStaticBodyUUIDs.size() || NonStaticBodyUUIDs[rec.NonStaticIndex] != uuid)
		{
			rec.NonStaticIndex = ~size_t(0);
			return;
		}
		const size_t idx = rec.NonStaticIndex;
		const uint64_t backUUID = NonStaticBodyUUIDs.back();
		NonStaticBodyUUIDs[idx] = backUUID;
		NonStaticBodyUUIDs.pop_back();
		if (idx < NonStaticBodyUUIDs.size())
		{
			if (auto it = Bodies.find(backUUID); it != Bodies.end())
				it->second.NonStaticIndex = idx;
		}
		rec.NonStaticIndex = ~size_t(0);
	}

	void Physics3DWorld::Impl::SetFollowingStatic(uint64_t uuid, bool following)
	{
		if (following)
		{
			if (FollowingStaticSet.insert(uuid).second)
				FollowingStaticBodies.emplace_back(uuid);
		}
		else if (FollowingStaticSet.erase(uuid) > 0)
		{
			FollowingStaticBodies.erase(
				std::remove(FollowingStaticBodies.begin(), FollowingStaticBodies.end(), UUID(uuid)),
				FollowingStaticBodies.end());
		}
	}

	void Physics3DWorld::Impl::SetOwnerChildren(uint64_t ownerUUID, const std::vector<uint64_t>& children)
	{
		if (auto oldIt = OwnerToChildren.find(ownerUUID); oldIt != OwnerToChildren.end())
		{
			for (uint64_t childUUID : oldIt->second)
			{
				if (auto cIt = ChildToOwnerBody.find(childUUID); cIt != ChildToOwnerBody.end() && cIt->second == ownerUUID)
					ChildToOwnerBody.erase(cIt);
			}
			OwnerToChildren.erase(oldIt);
		}
		if (!children.empty())
		{
			OwnerToChildren[ownerUUID] = children;
			for (uint64_t childUUID : children)
				ChildToOwnerBody[childUUID] = ownerUUID;
		}
	}

	MeshShapeCacheKey Physics3DWorld::Impl::ResolveMeshKey(Entity entity, const MeshCollider3D& collider,
		const glm::vec3& worldScale, bool forceConvex) const
	{
		const auto source = ReadMeshColliderSource(collider,
			entity.HasComponent<MeshComponent>() ? &entity.ReadComponent<MeshComponent>() : nullptr);
		const glm::vec3 absScale = glm::max(glm::abs(worldScale), glm::vec3(1.0e-4f));
		const bool useConvex = collider.Convex || forceConvex;
		const uint64_t assetRev = source.Handle != 0
			? AssetManager::Get().GetAssetImportRevision(AssetHandle(source.Handle)) : 0ULL;
		const int32_t densityMilli = useConvex
			? static_cast<int32_t>(std::round(std::max(0.001f, collider.Density) * 1000.0f)) : 0;
		return MeshShapeCacheKey{
			source.Handle, source.Primitive, assetRev, useConvex, densityMilli,
			static_cast<int32_t>(std::round(absScale.x * 1000.0f)),
			static_cast<int32_t>(std::round(absScale.y * 1000.0f)),
			static_cast<int32_t>(std::round(absScale.z * 1000.0f))
		};
	}

	void Physics3DWorld::Impl::EvictMeshShapesForHandle(uint64_t handle)
	{
		std::erase_if(BaseMeshShapeCache, [handle](const auto& kv) { return kv.first.Handle == handle; });
		std::erase_if(ScaledMeshShapeCache, [handle](const auto& kv) { return kv.first.Handle == handle; });
	}

	JPH::RefConst<JPH::Shape> Physics3DWorld::Impl::BuildMeshShapeFromKey(const MeshShapeCacheKey& key,
		const glm::vec3& worldScale, float density)
	{
		if (auto it = ScaledMeshShapeCache.find(key); it != ScaledMeshShapeCache.end())
		{
			++Stats.MeshShapeCacheHits;
			return it->second;
		}

		const BaseMeshShapeKey baseKey{ key.Handle, key.Primitive, key.Revision, key.Convex, key.DensityMilli };
		JPH::RefConst<JPH::Shape> baseShape;
		if (auto it = BaseMeshShapeCache.find(baseKey); it != BaseMeshShapeCache.end())
		{
			++Stats.MeshShapeCacheHits;
			baseShape = it->second;
		}
		else
		{
			++Stats.MeshShapeCacheMisses;
			auto& assets = AssetManager::Get();
			std::vector<Vertex> vertices;
			std::vector<uint32_t> indices;
			if (key.Handle != 0)
			{
				auto loaded = assets.LoadMesh(AssetHandle(key.Handle));
				if (loaded.Succeeded())
				{
					vertices.resize(loaded.Asset.GetVertexCount());
					indices.resize(loaded.Asset.GetIndexCount());
					for (uint32_t i = 0; i < vertices.size(); ++i)
					{
						MeshArtifactVertex v;
						if (!loaded.Asset.DecodeVertex(i, v)) { vertices.clear(); break; }
						vertices[i].Position = { v.Position[0], v.Position[1], v.Position[2] };
					}
					for (uint32_t i = 0; i < indices.size(); ++i)
						if (!loaded.Asset.DecodeIndex(i, indices[i])) { indices.clear(); break; }
				}
			}
			else if (key.Primitive > 0)
			{
				Mesh::GeneratePrimitive(static_cast<MeshPrimitive>(key.Primitive), vertices, indices);
			}

			if (vertices.empty() || indices.size() < 3)
				return {};

			if (key.Convex)
			{
				JPH::Array<JPH::Vec3> points;
				points.reserve(vertices.size());
				for (const auto& v : vertices)
					points.push_back(JPH::Vec3(v.Position.x, v.Position.y, v.Position.z));
				JPH::ConvexHullShapeSettings hullSettings(points);
				hullSettings.mDensity = std::max(0.001f, density);
				auto res = hullSettings.Create();
				if (res.IsValid())
				{
					baseShape = res.Get();
				}
				else
				{
					glm::vec3 lo(1e30f), hi(-1e30f);
					for (const auto& v : vertices)
					{
						lo = glm::min(lo, v.Position);
						hi = glm::max(hi, v.Position);
					}
					const glm::vec3 half = glm::max((hi - lo) * 0.5f, glm::vec3(0.01f));
					baseShape = new JPH::BoxShape(ToJolt(half));
				}
			}
			else
			{
				JPH::VertexList jVerts;
				jVerts.reserve(vertices.size());
				for (const auto& v : vertices)
					jVerts.push_back(JPH::Float3(v.Position.x, v.Position.y, v.Position.z));
				JPH::IndexedTriangleList jTris;
				jTris.reserve(indices.size() / 3);
				for (size_t i = 0; i + 2 < indices.size(); i += 3)
				{
					if (indices[i] < vertices.size() && indices[i + 1] < vertices.size() && indices[i + 2] < vertices.size())
						jTris.push_back(JPH::IndexedTriangle(indices[i], indices[i + 1], indices[i + 2]));
				}
				if (jTris.empty())
					return {};
				JPH::MeshShapeSettings meshSettings(jVerts, jTris);
				auto res = meshSettings.Create();
				if (res.IsValid())
					baseShape = res.Get();
			}

			if (baseShape)
				BaseMeshShapeCache.emplace(baseKey, baseShape);
		}

		if (!baseShape)
			return {};

		const glm::vec3 absScale = glm::max(glm::abs(worldScale), glm::vec3(1.0e-4f));
		JPH::RefConst<JPH::Shape> shape = baseShape;
		if (glm::any(glm::greaterThan(glm::abs(absScale - glm::vec3(1.0f)), glm::vec3(1.0e-4f))))
		{
			JPH::ScaledShapeSettings scaledSettings(baseShape.GetPtr(), ToJolt(absScale));
			auto res = scaledSettings.Create();
			if (res.IsValid())
				shape = res.Get();
		}

		if (shape)
		{
			// Every distinct world scale (0.001 steps) adds an entry, so an animated
			// mesh-collider scale would grow the cache forever. Bodies hold their
			// own references; once full, drop shapes only the cache still owns.
			constexpr size_t kMaxScaledMeshShapes = 1024;
			if (ScaledMeshShapeCache.size() >= kMaxScaledMeshShapes)
			{
				std::erase_if(ScaledMeshShapeCache, [](const auto& kv)
				{
					return !kv.second || kv.second->GetRefCount() <= 1;
				});
				if (ScaledMeshShapeCache.size() >= kMaxScaledMeshShapes)
					ScaledMeshShapeCache.clear();
			}
			ScaledMeshShapeCache.emplace(key, shape);
		}
		return shape;
	}

	JPH::RefConst<JPH::Shape> Physics3DWorld::Impl::InstantiateColliderDesc(const ColliderDesc& desc)
	{
		switch (desc.ShapeKind)
		{
		case ColliderDesc::Kind::Box:
		{
			const glm::vec3 half = desc.VecParam;
			JPH::BoxShapeSettings s(ToJolt(half), std::min(0.05f, std::min({ half.x, half.y, half.z }) * 0.25f));
			s.mDensity = std::max(0.001f, desc.Density);
			auto res = s.Create();
			return res.IsValid() ? res.Get() : JPH::RefConst<JPH::Shape>{};
		}
		case ColliderDesc::Kind::Sphere:
		{
			JPH::SphereShapeSettings s(desc.FloatA);
			s.mDensity = std::max(0.001f, desc.Density);
			auto res = s.Create();
			return res.IsValid() ? res.Get() : JPH::RefConst<JPH::Shape>{};
		}
		case ColliderDesc::Kind::Capsule:
			return MakeCapsuleShape(desc.FloatA, desc.FloatB, desc.IntParam);
		case ColliderDesc::Kind::Mesh:
			return BuildMeshShapeFromKey(desc.MeshKey, desc.VecParam, desc.Density);
		case ColliderDesc::Kind::ColliderAssetMesh:
		{
			const glm::vec3 absScale = glm::max(glm::abs(desc.VecParam), glm::vec3(1.0e-4f));
			const auto& s = desc.AssetShape;
			JPH::RefConst<JPH::Shape> baseShape;
			if (s.Kind == MeshColliderShapeKind::ConvexHull)
			{
				JPH::Array<JPH::Vec3> points;
				if (!s.HullPoints.empty())
				{
					points.reserve(s.HullPoints.size());
					for (const auto& pt : s.HullPoints)
						points.push_back(ToJolt(pt));
				}
				else if (static_cast<uint64_t>(desc.ColliderSourceMesh) != 0)
				{
					auto loaded = AssetManager::Get().LoadMesh(desc.ColliderSourceMesh);
					if (loaded.Succeeded())
					{
						std::vector<glm::vec3> verts;
						std::vector<uint32_t> inds;
						std::string extractErr;
						if (MeshColliderAsset::ExtractShapeMeshGeometry(loaded.Asset, s, verts, inds, extractErr))
						{
							std::unordered_set<uint32_t> used;
							used.reserve(inds.size());
							for (uint32_t idx : inds)
							{
								if (idx < verts.size() && used.insert(idx).second)
									points.push_back(ToJolt(verts[idx]));
							}
						}
					}
				}
				if (points.size() < 4)
					return {};
				JPH::ConvexHullShapeSettings hullSettings(points);
				hullSettings.mDensity = std::max(0.001f, desc.Density);
				auto res = hullSettings.Create();
				if (res.IsValid())
					baseShape = res.Get();
			}
			else if (s.Kind == MeshColliderShapeKind::TriangleMesh)
			{
				if (static_cast<uint64_t>(desc.ColliderSourceMesh) == 0)
					return {};
				auto loaded = AssetManager::Get().LoadMesh(desc.ColliderSourceMesh);
				if (!loaded.Succeeded())
					return {};
				std::vector<glm::vec3> verts;
				std::vector<uint32_t> inds;
				std::string extractErr;
				if (!MeshColliderAsset::ExtractShapeMeshGeometry(loaded.Asset, s, verts, inds, extractErr))
					return {};
				JPH::VertexList jVerts;
				jVerts.reserve(verts.size());
				for (const auto& v : verts)
					jVerts.push_back(JPH::Float3(v.x, v.y, v.z));
				JPH::IndexedTriangleList jTris;
				jTris.reserve(inds.size() / 3);
				for (size_t i = 0; i + 2 < inds.size(); i += 3)
					jTris.push_back(JPH::IndexedTriangle(inds[i], inds[i + 1], inds[i + 2]));
				if (jTris.empty())
					return {};
				JPH::MeshShapeSettings meshSettings(jVerts, jTris);
				auto res = meshSettings.Create();
				if (res.IsValid())
					baseShape = res.Get();
			}
			if (!baseShape)
				return {};
			if (glm::any(glm::greaterThan(glm::abs(absScale - glm::vec3(1.0f)), glm::vec3(1.0e-4f))))
			{
				JPH::ScaledShapeSettings scaledSettings(baseShape.GetPtr(), ToJolt(absScale));
				auto res = scaledSettings.Create();
				if (res.IsValid())
					return res.Get();
			}
			return baseShape;
		}
		}
		return {};
	}

	void Physics3DWorld::Impl::CollectEntityColliderDescs(Scene& scene, Entity owner, Entity current,
		const glm::vec3& ownerPos, const glm::quat& ownerInvRot, bool forceConvex,
		std::vector<ColliderDesc>& out, uint64_t& hash, std::vector<uint64_t>* outChildren)
	{
		if (!current || !scene.IsActiveInHierarchy(current))
			return;
		if (current != owner && ((current.HasComponent<Rigidbody3D>() && current.ReadComponent<Rigidbody3D>().Enabled)
			|| (current.HasComponent<CharacterController3D>() && current.ReadComponent<CharacterController3D>().Enabled)))
			return;
		if (current != owner && outChildren)
			outChildren->push_back(uint64_t(current.GetUUID()));

		const auto& t = current.ReadComponent<Transform>();
		const glm::vec3 worldPos = t._Translation;
		const glm::quat worldRot = glm::normalize(glm::quat(t._Rotation));
		const glm::vec3 worldScale = glm::max(glm::abs(t._Scale), glm::vec3(1.0e-4f));

		glm::vec3 relPos(0.0f);
		glm::quat relRot(1.0f, 0.0f, 0.0f, 0.0f);
		if (current != owner)
		{
			relPos = ownerInvRot * (worldPos - ownerPos);
			relRot = glm::normalize(ownerInvRot * worldRot);
			if (relRot.w < 0.0f)
				relRot = -relRot;
		}

		const uint8_t entityLayer = ResolveEntityLayer(current);
		auto hashCommon = [&](ColliderDesc& desc) {
			desc.EntityLayer = entityLayer;
			const uint16_t matrixMask = Settings.LayerCollisionMasks[entityLayer];
			hash = HashQuantizedVec3(hash, desc.LocalPos);
			hash = HashQuantized(hash, desc.LocalRot.x); hash = HashQuantized(hash, desc.LocalRot.y);
			hash = HashQuantized(hash, desc.LocalRot.z); hash = HashQuantized(hash, desc.LocalRot.w);
			hash = HashCombine(hash, desc.IsTrigger ? 1ULL : 0ULL);
			hash = HashCombine(hash, (uint64_t(desc.Layer) << 16) | uint64_t(desc.Mask));
			hash = HashCombine(hash, (uint64_t(desc.EntityLayer) << 16) | uint64_t(matrixMask));
			hash = HashFloat(hash, desc.Density);
			hash = HashFloat(hash, desc.Friction);
			hash = HashFloat(hash, desc.Restitution);
		};

		if (current.HasComponent<BoxCollider3D>())
		{
			const auto& c = current.ReadComponent<BoxCollider3D>();
			if (c.Enabled)
			{
				ColliderDesc d;
				d.ShapeKind = ColliderDesc::Kind::Box;
				d.VecParam = glm::max(glm::abs(c.Size) * worldScale, glm::vec3(0.01f));
				d.LocalPos = relPos + relRot * (c.Offset * worldScale);
				d.LocalRot = relRot;
				d.IsTrigger = c.IsTrigger;
				d.Layer = c.CollisionLayer ? c.CollisionLayer : uint16_t(0x0001);
				d.Mask = c.CollisionMask;
				d.Density = c.Density;
				d.Friction = c.Friction;
				d.Restitution = c.Restitution;
				hash = HashCombine(hash, 101ULL);
				hash = HashQuantizedVec3(hash, d.VecParam);
				hashCommon(d);
				out.push_back(d);
			}
		}

		if (current.HasComponent<SphereCollider3D>())
		{
			const auto& c = current.ReadComponent<SphereCollider3D>();
			if (c.Enabled)
			{
				const float maxAxis = std::max({ worldScale.x, worldScale.y, worldScale.z });
				ColliderDesc d;
				d.ShapeKind = ColliderDesc::Kind::Sphere;
				d.FloatA = std::max(0.01f, std::abs(c.Radius) * maxAxis);
				d.LocalPos = relPos + relRot * (c.Offset * worldScale);
				d.LocalRot = relRot;
				d.IsTrigger = c.IsTrigger;
				d.Layer = c.CollisionLayer ? c.CollisionLayer : uint16_t(0x0001);
				d.Mask = c.CollisionMask;
				d.Density = c.Density;
				d.Friction = c.Friction;
				d.Restitution = c.Restitution;
				hash = HashCombine(hash, 102ULL);
				hash = HashQuantized(hash, d.FloatA);
				hashCommon(d);
				out.push_back(d);
			}
		}

		if (current.HasComponent<CapsuleCollider3D>())
		{
			const auto& c = current.ReadComponent<CapsuleCollider3D>();
			if (c.Enabled)
			{
				const int32_t dir = std::clamp(c.Direction, 0, 2);
				const float heightScale = dir == 0 ? worldScale.x : (dir == 2 ? worldScale.z : worldScale.y);
				const float radScale = dir == 0 ? std::max(worldScale.y, worldScale.z)
					: (dir == 2 ? std::max(worldScale.x, worldScale.y) : std::max(worldScale.x, worldScale.z));
				ColliderDesc d;
				d.ShapeKind = ColliderDesc::Kind::Capsule;
				d.FloatA = std::max(0.01f, std::abs(c.Radius) * radScale);
				d.FloatB = std::max(2.0f * d.FloatA, std::abs(c.Height) * heightScale);
				d.IntParam = dir;
				d.LocalPos = relPos + relRot * (c.Offset * worldScale);
				d.LocalRot = relRot;
				d.IsTrigger = c.IsTrigger;
				d.Layer = c.CollisionLayer ? c.CollisionLayer : uint16_t(0x0001);
				d.Mask = c.CollisionMask;
				d.Density = c.Density;
				d.Friction = c.Friction;
				d.Restitution = c.Restitution;
				hash = HashCombine(hash, 103ULL);
				hash = HashQuantized(hash, d.FloatA);
				hash = HashQuantized(hash, d.FloatB);
				hash = HashCombine(hash, static_cast<uint64_t>(dir));
				hashCommon(d);
				out.push_back(d);
			}
		}

        auto collectTriangles=[&](const MeshCollider3D& c) {
			if (c.Enabled)
			{
				const MeshShapeCacheKey key = ResolveMeshKey(current, c, worldScale, forceConvex);
				if (key.Handle != 0 || key.Primitive > 0)
				{
					ColliderDesc d;
					d.ShapeKind = ColliderDesc::Kind::Mesh;
					d.VecParam = worldScale;
					d.MeshKey = key;
					d.LocalPos = relPos;
					d.LocalRot = relRot;
					d.IsTrigger = c.IsTrigger;
					d.Layer = c.CollisionLayer ? c.CollisionLayer : uint16_t(0x0001);
					d.Mask = c.CollisionMask;
					d.Density = c.Density;
					d.Friction = c.Friction;
					d.Restitution = c.Restitution;
					hash = HashCombine(hash, 104ULL);
					hash = HashCombine(hash, key.Handle);
					hash = HashCombine(hash, static_cast<uint64_t>(key.Primitive));
					hash = HashCombine(hash, key.Revision);
					hash = HashCombine(hash, key.Convex ? 1ULL : 0ULL);
					hash = HashCombine(hash, static_cast<uint64_t>(static_cast<uint32_t>(key.DensityMilli)));
					hash = HashCombine(hash, static_cast<uint64_t>(static_cast<uint32_t>(key.ScaleX)));
					hash = HashCombine(hash, static_cast<uint64_t>(static_cast<uint32_t>(key.ScaleY)));
					hash = HashCombine(hash, static_cast<uint64_t>(static_cast<uint32_t>(key.ScaleZ)));
					hashCommon(d);
					out.push_back(d);
				}
			}
        };
        if (current.HasComponent<MeshCollider3D>())
        {
            const auto& mc = current.ReadComponent<MeshCollider3D>();
            if (mc.Enabled)
            {
                if (static_cast<uint64_t>(mc.CollisionAsset) != 0)
                {
                    // Reusable .tccollider asset overrides MeshHandle/Convex.
                    // Never silently fall back to MeshHandle if the assigned CollisionAsset is missing or invalid.
                    MeshColliderAsset colAsset;
                    std::string loadError;
                    auto& assets = AssetManager::Get();
                    if (!assets.LoadMeshColliderAsset(mc.CollisionAsset, colAsset, loadError))
                    {
                        TC_Core_Warn("MeshCollider3D on entity {} failed to load CollisionAsset {}: {} (no silent fallback to source mesh)",
                            static_cast<uint64_t>(current.GetUUID()), static_cast<uint64_t>(mc.CollisionAsset), loadError);
                    }
                    else if (forceConvex && colAsset.ContainsTriangleMesh())
                    {
                        TC_Core_Warn("MeshCollider3D on dynamic entity {} binds TriangleMesh CollisionAsset {}; dynamic bodies require convex or primitive/compound shapes.",
                            static_cast<uint64_t>(current.GetUUID()), static_cast<uint64_t>(mc.CollisionAsset));
                    }
                    else
                    {
                        const uint64_t assetRev = assets.GetAssetImportRevision(mc.CollisionAsset);
                        const uint64_t meshRev = static_cast<uint64_t>(colAsset.SourceMesh) != 0
                            ? assets.GetAssetImportRevision(colAsset.SourceMesh) : 0ULL;
                        hash = HashCombine(hash, 105ULL);
                        hash = HashCombine(hash, static_cast<uint64_t>(mc.CollisionAsset));
                        hash = HashCombine(hash, assetRev);
                        hash = HashCombine(hash, meshRev);
                        hash = HashCombine(hash, colAsset.ComputeGeometryHash());
                        hash = HashQuantizedVec3(hash, worldScale);

                        const float maxAxis = std::max({ worldScale.x, worldScale.y, worldScale.z });
                        const float radXZ = std::max(worldScale.x, worldScale.z);
                        for (const auto& s : colAsset.Shapes)
                        {
                            ColliderDesc d;
                            d.LocalPos = relPos + relRot * (s.Center * worldScale);
                            d.LocalRot = glm::normalize(relRot * glm::normalize(s.Rotation));
                            if (d.LocalRot.w < 0.0f) d.LocalRot = -d.LocalRot;
                            d.IsTrigger = mc.IsTrigger;
                            d.Layer = mc.CollisionLayer ? mc.CollisionLayer : uint16_t(0x0001);
                            d.Mask = mc.CollisionMask;
                            d.Density = mc.Density;
                            d.Friction = mc.Friction;
                            d.Restitution = mc.Restitution;

                            if (s.Kind == MeshColliderShapeKind::Box)
                            {
                                d.ShapeKind = ColliderDesc::Kind::Box;
                                d.VecParam = glm::max(glm::abs(s.HalfExtents) * worldScale, glm::vec3(0.01f));
                                hash = HashCombine(hash, 201ULL);
                                hash = HashQuantizedVec3(hash, d.VecParam);
                            }
                            else if (s.Kind == MeshColliderShapeKind::Sphere)
                            {
                                d.ShapeKind = ColliderDesc::Kind::Sphere;
                                d.FloatA = std::max(0.01f, std::abs(s.Radius) * maxAxis);
                                hash = HashCombine(hash, 202ULL);
                                hash = HashQuantized(hash, d.FloatA);
                            }
                            else if (s.Kind == MeshColliderShapeKind::Capsule)
                            {
                                d.ShapeKind = ColliderDesc::Kind::Capsule;
                                d.FloatA = std::max(0.01f, std::abs(s.Radius) * radXZ);
                                d.FloatB = std::max(2.0f * d.FloatA, s.GetCapsuleTotalHeight() * worldScale.y);
                                d.IntParam = 1;
                                hash = HashCombine(hash, 203ULL);
                                hash = HashQuantized(hash, d.FloatA);
                                hash = HashQuantized(hash, d.FloatB);
                            }
                            else
                            {
                                d.ShapeKind = ColliderDesc::Kind::ColliderAssetMesh;
                                d.VecParam = worldScale;
                                d.ColliderAssetHandle = mc.CollisionAsset;
                                d.ColliderSourceMesh = colAsset.SourceMesh;
                                d.AssetShape = s;
                                hash = HashCombine(hash, 204ULL);
                                hash = HashCombine(hash, s.ShapeId);
                                hash = HashCombine(hash, static_cast<uint64_t>(s.Kind));
                            }
                            hashCommon(d);
                            out.push_back(std::move(d));
                        }
                    }
                }
                else
                {
                    collectTriangles(mc);
                }
            }
        }
        // A convex hull would fill depressions. Only use exact triangles on static terrain.
        if(!forceConvex && current.HasComponent<TerrainCollider>() && current.HasComponent<Terrain>()) {
            const auto& terrain=current.ReadComponent<Terrain>();
            const auto& c=current.ReadComponent<TerrainCollider>();
            if(c.Enabled && uint64_t(terrain.Data)) {
                MeshCollider3D shape;
                shape.MeshHandle=terrain.Data;
                shape.IsTrigger=c.IsTrigger;
                shape.CollisionLayer=c.CollisionLayer;
                shape.CollisionMask=c.CollisionMask;
                shape.Friction=c.Friction;
                shape.Restitution=c.Restitution;
                collectTriangles(shape);
            }
        }

		// Unity compound rule: child entities without their own Rigidbody3D/CharacterController3D
		// contribute their colliders to the parent Rigidbody3D.
		if (owner.HasComponent<Rigidbody3D>() && owner.ReadComponent<Rigidbody3D>().Enabled)
		{
			for (UUID childUUID : scene.GetChildrenUUIDsRef(current))
			{
				Entity child = scene.FindEntityByUUID(childUUID);
				if (child)
					CollectEntityColliderDescs(scene, owner, child, ownerPos, ownerInvRot, forceConvex, out, hash, outChildren);
			}
		}
	}

	Physics3DWorld::Impl::BuiltShapeGroup Physics3DWorld::Impl::BuildShapeGroup(const std::vector<CollectedShape>& shapes)
	{
		BuiltShapeGroup group;
		if (shapes.empty())
			return group;

		JPH::RefConst<JPH::CompoundShape> compoundShape;
		if (shapes.size() == 1)
		{
			if (glm::length(shapes[0].LocalPos) < 1.0e-5f && std::abs(shapes[0].LocalRot.w) > 0.99999f)
			{
				group.Shape = shapes[0].Shape;
			}
			else
			{
				JPH::RotatedTranslatedShapeSettings rt(ToJolt(shapes[0].LocalPos), ToJoltQuat(shapes[0].LocalRot), shapes[0].Shape);
				auto res = rt.Create();
				group.Shape = res.IsValid() ? res.Get() : shapes[0].Shape;
			}
		}
		else
		{
			JPH::StaticCompoundShapeSettings compound;
			for (const auto& s : shapes)
				compound.AddShape(ToJolt(s.LocalPos), ToJoltQuat(s.LocalRot), s.Shape);
			auto res = compound.Create(*TempAllocator);
			if (res.IsValid())
			{
				group.Shape = res.Get();
				if (group.Shape && group.Shape->GetType() == JPH::EShapeType::Compound)
					compoundShape = static_cast<const JPH::CompoundShape*>(group.Shape.GetPtr());
			}
			else
			{
				group.Shape = shapes[0].Shape;
			}
		}

		group.AllTriggers = true;
		group.HasAnySolid = false;
		group.MergedLayer = 0;
		group.MergedMask = 0;
		group.PrimaryEntityLayer = shapes[0].EntityLayer;
		group.MergedEntityLayerMask = 0;
		group.MergedQueryLayer = 0;
		group.Friction = std::max(0.0f, shapes[0].Friction);
		group.Restitution = std::clamp(shapes[0].Restitution, 0.0f, 1.0f);
		std::shared_ptr<CompoundMeta> compoundMeta;
		if (compoundShape)
		{
			compoundMeta = std::make_shared<CompoundMeta>();
			compoundMeta->Compound = compoundShape;
			compoundMeta->SubShapes.reserve(shapes.size());
		}
		for (const auto& s : shapes)
		{
			const uint16_t layer = s.Layer ? s.Layer : uint16_t(0x0001);
			const uint8_t entLayer = s.EntityLayer < 16 ? s.EntityLayer : uint8_t(0);
			const uint16_t queryLayer = ResolveQueryLayerBit(entLayer, layer);
			if (compoundMeta)
			{
				compoundMeta->SubShapes.push_back({ layer, s.Mask, s.IsTrigger, std::max(0.0f, s.Friction),
					std::clamp(s.Restitution, 0.0f, 1.0f), entLayer, queryLayer });
			}
			group.AllTriggers &= s.IsTrigger;
			group.HasAnySolid |= !s.IsTrigger;
			group.MergedLayer |= layer;
			group.MergedMask |= s.Mask;
			group.MergedEntityLayerMask |= static_cast<uint16_t>(uint16_t(1u) << entLayer);
			group.MergedQueryLayer |= queryLayer;
		}
		if (group.MergedLayer == 0)
			group.MergedLayer = 0x0001;
		if (group.MergedEntityLayerMask == 0)
			group.MergedEntityLayerMask = 0x0001;
		if (group.MergedQueryLayer == 0)
			group.MergedQueryLayer = 0x0001;
		group.CompoundData = std::move(compoundMeta);
		return group;
	}

	Entity Physics3DWorld::Impl::NearestPhysicsAncestor(Scene& scene, Entity entity, bool includeStatic) const
	{
		for (Entity p = scene.GetParent(entity); p; p = scene.GetParent(p))
		{
			if (p.HasComponent<CharacterController3D>() && p.ReadComponent<CharacterController3D>().Enabled)
				return p;
			if (p.HasComponent<Rigidbody3D>())
			{
				const auto& rb = p.ReadComponent<Rigidbody3D>();
				if (rb.Enabled && (includeStatic || rb.Type != Rigidbody3D::BodyType::Static))
					return p;
			}
		}
		return {};
	}

	void Physics3DWorld::Impl::SyncStaticPose(BodyRecord& body, const Transform& t, uint64_t poseHash)
	{
		if (body.PoseHash == poseHash)
			return;
		const glm::quat rotation = glm::normalize(glm::quat(t._Rotation));
		auto& bi = PhysicsSystem->GetBodyInterface();
		bi.SetPositionAndRotation(body.BodyID, ToJoltR(t._Translation), ToJoltQuat(rotation), JPH::EActivation::DontActivate);
		if (!body.SensorBodyID.IsInvalid())
			bi.SetPositionAndRotation(body.SensorBodyID, ToJoltR(t._Translation), ToJoltQuat(rotation), JPH::EActivation::DontActivate);
		body.PoseHash = poseHash;
		body.PrevPos = body.CurrPos = t._Translation;
		body.PrevRot = body.CurrRot = rotation;
	}

	void Physics3DWorld::Impl::DestroyBody(uint64_t uuid, BodyRecord& rec, Scene& scene)
	{
		auto& bi = PhysicsSystem->GetBodyInterface();
		UnregisterNonStaticBody(uuid, rec);
		SetFollowingStatic(uuid, false);
		SetOwnerChildren(uuid, {});
		if (!rec.BodyID.IsInvalid())
		{
			const uint32_t raw = rec.BodyID.GetIndexAndSequenceNumber();
			bi.RemoveBody(rec.BodyID);
			bi.DestroyBody(rec.BodyID);
			BodyMetaMap.Erase(raw);
			rec.BodyID = JPH::BodyID();
			++Stats.BodiesDestroyed;
		}
		if (!rec.SensorBodyID.IsInvalid())
		{
			const uint32_t raw = rec.SensorBodyID.GetIndexAndSequenceNumber();
			bi.RemoveBody(rec.SensorBodyID);
			bi.DestroyBody(rec.SensorBodyID);
			BodyMetaMap.Erase(raw);
			rec.SensorBodyID = JPH::BodyID();
		}
		if (Entity e = scene.FindEntityByUUID(UUID(uuid)); e && e.HasComponent<Rigidbody3D>())
			scene.m_Registry.get<Rigidbody3D>(entt::entity(e)).RuntimeBodyID = 0xFFFFFFFFu;
	}

	void Physics3DWorld::Impl::FlushPendingBodyBatch(PendingBodyBatch& batch)
	{
		auto& bi = PhysicsSystem->GetBodyInterface();
		auto flushList = [&](std::vector<JPH::BodyID>& ids, JPH::EActivation activation) {
			if (ids.empty())
				return;
			if (ids.size() == 1)
			{
				bi.AddBody(ids[0], activation);
			}
			else
			{
				auto state = bi.AddBodiesPrepare(ids.data(), static_cast<int>(ids.size()));
				bi.AddBodiesFinalize(ids.data(), static_cast<int>(ids.size()), state, activation);
			}
			ids.clear();
		};
		flushList(batch.DontActivateIDs, JPH::EActivation::DontActivate);
		flushList(batch.ActivateIDs, JPH::EActivation::Activate);
		for (const auto& v : batch.Velocities)
		{
			bi.SetLinearVelocity(v.ID, v.Lin);
			bi.SetAngularVelocity(v.ID, v.Ang);
		}
		batch.Velocities.clear();
		for (uint64_t uuid : batch.KinematicDriveUUIDs)
		{
			if (auto it = Bodies.find(uuid); it != Bodies.end() && it->second.HasKinematicTarget())
				DriveKinematicTarget(it->second, DefaultFixedTimestep);
		}
		batch.KinematicDriveUUIDs.clear();
	}

	JPH::BodyID Physics3DWorld::Impl::CreateBodyDeferredOrImmediate(const JPH::BodyCreationSettings& settings,
		JPH::EActivation activation, PendingBodyBatch& batch)
	{
		auto& bi = PhysicsSystem->GetBodyInterface();
		if (batch.BatchMode)
		{
			JPH::Body* b = bi.CreateBody(settings);
			if (!b)
			{
				++Stats.BodyCreateFailures;
				ReportBodyCreateFailure("deferred batch");
				return JPH::BodyID();
			}
			const JPH::BodyID id = b->GetID();
			if (activation == JPH::EActivation::Activate)
				batch.ActivateIDs.push_back(id);
			else
				batch.DontActivateIDs.push_back(id);
			++batch.AddedCount;
			return id;
		}
		JPH::BodyID id = bi.CreateAndAddBody(settings, activation);
		if (id.IsInvalid())
		{
			++Stats.BodyCreateFailures;
			ReportBodyCreateFailure("immediate create");
			return id;
		}
		++batch.AddedCount;
		return id;
	}

	void Physics3DWorld::Impl::ReportBodyCreateFailure(const char* path)
	{
		const uint64_t failures = Stats.BodyCreateFailures;
		if (failures != 1 && failures % 100 != 0)
			return;
		TC_Core_Warn("Physics3D could not create a body ({0} failures so far, {1} path);"
			" the world holds at most {2} bodies, so raise the Physics3D MaxBodies"
			" project setting to fit the scene",
			failures, path, Capacity.MaxBodies);
	}

	// Reconcile a single entity's explicit Rigidbody3D or implicit static body.
	// Returns true if the entity's Jolt BodyID was created, rebuilt, or destroyed.
	bool Physics3DWorld::Impl::ReconcileBodyEntity(Scene& scene, entt::entity raw, PendingBodyBatch& batch,
		std::vector<ColliderDesc>& descs, std::vector<CollectedShape>& solidShapes,
		std::vector<CollectedShape>& triggerShapes, std::vector<uint64_t>& childScratch,
		std::unordered_set<uint64_t>* outDesired)
	{
		auto& registry = scene.m_Registry;
		if (!registry.valid(raw) || !registry.all_of<ID, Transform>(raw))
			return false;

		auto& bi = PhysicsSystem->GetBodyInterface();
		Entity entity(raw, &scene);
		const uint64_t uuid = uint64_t(registry.get<ID>(raw).id);
		const bool activeInHierarchy = scene.IsActiveInHierarchy(entity);
		auto* rb = registry.try_get<Rigidbody3D>(raw);
		const auto* cc = registry.try_get<CharacterController3D>(raw);
		const bool ccEnabled = cc && cc->Enabled;
		const bool explicitActive = rb && rb->Enabled && activeInHierarchy && !ccEnabled;

		auto instantiateDescs = [&](const std::vector<ColliderDesc>& list) {
			solidShapes.clear();
			triggerShapes.clear();
			for (const auto& d : list)
			{
				auto shape = InstantiateColliderDesc(d);
				if (!shape)
					continue;
				CollectedShape cs{ shape, d.LocalPos, d.LocalRot, d.IsTrigger, d.Layer, d.Mask, d.EntityLayer, d.Friction, d.Restitution, d.Density };
				if (d.IsTrigger) triggerShapes.push_back(std::move(cs));
				else solidShapes.push_back(std::move(cs));
			}
		};

		auto removeExistingIfAny = [&]() -> bool {
			auto existing = Bodies.find(uuid);
			if (existing == Bodies.end())
				return false;
			DestroyBody(uuid, existing->second, scene);
			Bodies.erase(existing);
			RemoveEntityContactsOnDestroy(uuid);
			return true;
		};

		if (explicitActive)
		{
			const auto& t = registry.get<Transform>(raw);
			const glm::vec3 worldPos = t._Translation;
			const glm::quat worldRot = glm::normalize(glm::quat(t._Rotation));
			if (!IsFinite(worldPos))
			{
				rb->RuntimeBodyID = 0xFFFFFFFFu;
				return removeExistingIfAny();
			}

			const bool isFollowingStatic = (rb->Type == Rigidbody3D::BodyType::Static && NearestPhysicsAncestor(scene, entity, false));
			SetFollowingStatic(uuid, isFollowingStatic);

			const bool forceConvex = (rb->Type == Rigidbody3D::BodyType::Dynamic);
			const JPH::EAllowedDOFs allowedDOFs = BuildAllowedDOFs(*rb);
			descs.clear();
			childScratch.clear();
			uint64_t defHash = 0x123456789abcdef0ULL;
			defHash = HashCombine(defHash, static_cast<uint64_t>(rb->Type));
			defHash = HashFloat(defHash, rb->Mass);
			defHash = HashFloat(defHash, rb->LinearDamping);
			defHash = HashFloat(defHash, rb->AngularDamping);
			defHash = HashFloat(defHash, rb->GravityScale);
			defHash = HashCombine(defHash, static_cast<uint64_t>(rb->CollisionDetection));
			defHash = HashCombine(defHash, static_cast<uint64_t>(allowedDOFs));
			defHash = HashCombine(defHash, rb->AllowSleep ? 1ULL : 0ULL);

			CollectEntityColliderDescs(scene, entity, entity, worldPos, glm::inverse(worldRot), forceConvex, descs, defHash, &childScratch);
			SetOwnerChildren(uuid, childScratch);
			if (descs.empty())
				defHash = HashCombine(defHash, 999ULL);

			if (outDesired) outDesired->insert(uuid);
			const uint64_t poseHash = HashVec3(HashVec3(0, worldPos), t._Rotation);

			auto existing = Bodies.find(uuid);
			if (existing != Bodies.end() && existing->second.DefinitionHash == defHash && !existing->second.BodyID.IsInvalid())
			{
				rb->RuntimeBodyID = existing->second.BodyID.GetIndexAndSequenceNumber();
				if (existing->second.PoseHash != poseHash)
				{
					const JPH::EActivation act = (rb->Type == Rigidbody3D::BodyType::Static || existing->second.AllDOFsFrozen)
						? JPH::EActivation::DontActivate : JPH::EActivation::Activate;
					bi.SetPositionAndRotation(existing->second.BodyID, ToJoltR(worldPos), ToJoltQuat(worldRot), act);
					if (!existing->second.SensorBodyID.IsInvalid())
						bi.SetPositionAndRotation(existing->second.SensorBodyID, ToJoltR(worldPos), ToJoltQuat(worldRot),
							rb->Type == Rigidbody3D::BodyType::Static ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
					existing->second.PoseHash = poseHash;
					existing->second.PrevPos = existing->second.CurrPos = worldPos;
					existing->second.PrevRot = existing->second.CurrRot = worldRot;
				}
				return false;
			}

			const bool wasRebuild = (existing != Bodies.end() && !existing->second.BodyID.IsInvalid());
			KinematicMotion previousMotion;
			JPH::Vec3 prevLinVel = JPH::Vec3::sZero();
			JPH::Vec3 prevAngVel = JPH::Vec3::sZero();
			if (wasRebuild)
			{
				if (existing->second.MotionType == Rigidbody3D::BodyType::Kinematic)
				{
					previousMotion = existing->second.Kinematic;
					prevLinVel = ToJolt(previousMotion.LinearAfterTarget);
					prevAngVel = ToJolt(previousMotion.AngularAfterTarget);
				}
				else if (!existing->second.AllDOFsFrozen)
				{
					prevLinVel = bi.GetLinearVelocity(existing->second.BodyID);
					prevAngVel = bi.GetAngularVelocity(existing->second.BodyID);
				}
				DestroyBody(uuid, existing->second, scene);
				Bodies.erase(existing);
				SetOwnerChildren(uuid, childScratch);
				SetFollowingStatic(uuid, isFollowingStatic);
			}

			instantiateDescs(descs);
			bool isEmptyPlaceholder = false;
			if (solidShapes.empty() && triggerShapes.empty())
			{
				solidShapes.push_back({ new JPH::EmptyShape(), glm::vec3(0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f),
					false, 0x0001, 0xFFFF, ResolveEntityLayer(entity), 0.5f, 0.0f, 1.0f });
				isEmptyPlaceholder = true;
			}

			const bool hasMixed = !solidShapes.empty() && !triggerShapes.empty();
			const BuiltShapeGroup primaryGroup = !solidShapes.empty()
				? BuildShapeGroup(solidShapes) : BuildShapeGroup(triggerShapes);
			if (!primaryGroup.Shape)
				return wasRebuild;

			const bool allFrozen = (rb->Type == Rigidbody3D::BodyType::Dynamic && allowedDOFs == JPH::EAllowedDOFs::None);
			const JPH::EMotionType motion = allFrozen
				? JPH::EMotionType::Kinematic
				: (rb->Type == Rigidbody3D::BodyType::Dynamic ? JPH::EMotionType::Dynamic
					: (rb->Type == Rigidbody3D::BodyType::Kinematic ? JPH::EMotionType::Kinematic : JPH::EMotionType::Static));
			const JPH::ObjectLayer objLayer = (motion == JPH::EMotionType::Static)
				? ObjectLayers::NON_MOVING : ObjectLayers::MOVING;

			JPH::BodyCreationSettings settings(primaryGroup.Shape, ToJoltR(worldPos), ToJoltQuat(worldRot), motion, objLayer);
			settings.mIsSensor = primaryGroup.AllTriggers;
			settings.mFriction = std::max(0.0f, primaryGroup.Friction);
			settings.mRestitution = std::clamp(primaryGroup.Restitution, 0.0f, 1.0f);
			settings.mLinearDamping = std::max(0.0f, rb->LinearDamping);
			settings.mAngularDamping = std::max(0.0f, rb->AngularDamping);
			settings.mGravityFactor = rb->GravityScale;
			settings.mAllowSleeping = rb->AllowSleep;
			settings.mAllowedDOFs = allFrozen ? JPH::EAllowedDOFs::All : allowedDOFs;
			settings.mMotionQuality = rb->CollisionDetection == Rigidbody3D::CollisionDetectionMode::Continuous
				? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete;
			if (motion == JPH::EMotionType::Kinematic || primaryGroup.AllTriggers)
				settings.mCollideKinematicVsNonDynamic = true;
			if (motion == JPH::EMotionType::Dynamic)
			{
				const float mass = rb->Mass > 0.0f ? rb->Mass : 1.0f;
				if (isEmptyPlaceholder)
				{
					settings.mOverrideMassProperties = JPH::EOverrideMassProperties::MassAndInertiaProvided;
					settings.mMassPropertiesOverride.mMass = mass;
					settings.mMassPropertiesOverride.mInertia = JPH::Mat44::sScale(mass);
				}
				else if (rb->Mass > 0.0f)
				{
					settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
					settings.mMassPropertiesOverride.mMass = rb->Mass;
				}
			}
			settings.mUserData = uuid;

			const JPH::EActivation act = (motion == JPH::EMotionType::Static || allFrozen)
				? JPH::EActivation::DontActivate : JPH::EActivation::Activate;
			JPH::BodyID bodyID = CreateBodyDeferredOrImmediate(settings, act, batch);
			if (bodyID.IsInvalid())
				return wasRebuild;

			++Stats.BodiesCreated;
			if (wasRebuild) ++Stats.BodiesRebuilt;

			if (motion != JPH::EMotionType::Static && !allFrozen
				&& (prevLinVel.LengthSq() > 0.0f || prevAngVel.LengthSq() > 0.0f))
			{
				if (batch.BatchMode)
					batch.Velocities.push_back({ bodyID, prevLinVel, prevAngVel });
				else
				{
					bi.SetLinearVelocity(bodyID, prevLinVel);
					bi.SetAngularVelocity(bodyID, prevAngVel);
				}
			}

			const uint32_t rawID = bodyID.GetIndexAndSequenceNumber();
			rb->RuntimeBodyID = rawID;
			BodyMetaMap.Insert(rawID, BodyMeta{
				rawID, uuid, primaryGroup.MergedLayer, primaryGroup.MergedMask,
				primaryGroup.AllTriggers, primaryGroup.HasAnySolid, false,
				primaryGroup.Friction, primaryGroup.Restitution,
				primaryGroup.CompoundData, 0,
				primaryGroup.PrimaryEntityLayer, primaryGroup.MergedEntityLayerMask, primaryGroup.MergedQueryLayer
			});

			JPH::BodyID sensorBodyID;
			if (hasMixed)
			{
				const BuiltShapeGroup sensorGroup = BuildShapeGroup(triggerShapes);
				if (sensorGroup.Shape)
				{
					const JPH::EMotionType sensorMotion = (rb->Type == Rigidbody3D::BodyType::Static)
						? JPH::EMotionType::Static : JPH::EMotionType::Kinematic;
					const JPH::ObjectLayer sensorObjLayer = (sensorMotion == JPH::EMotionType::Static)
						? ObjectLayers::NON_MOVING : ObjectLayers::MOVING;
					JPH::BodyCreationSettings sSettings(sensorGroup.Shape, ToJoltR(worldPos), ToJoltQuat(worldRot),
						sensorMotion, sensorObjLayer);
					sSettings.mIsSensor = true;
					sSettings.mCollideKinematicVsNonDynamic = true;
					sSettings.mAllowSleeping = rb->AllowSleep;
					sSettings.mUserData = uuid;
					sensorBodyID = CreateBodyDeferredOrImmediate(sSettings,
						sensorMotion == JPH::EMotionType::Static ? JPH::EActivation::DontActivate : JPH::EActivation::Activate, batch);
					if (!sensorBodyID.IsInvalid())
					{
						const uint32_t sensorRaw = sensorBodyID.GetIndexAndSequenceNumber();
						BodyMetaMap.Insert(sensorRaw, BodyMeta{
							sensorRaw, uuid, sensorGroup.MergedLayer, sensorGroup.MergedMask,
							true, false, false,
							sensorGroup.Friction, sensorGroup.Restitution,
							sensorGroup.CompoundData, 0,
							sensorGroup.PrimaryEntityLayer, sensorGroup.MergedEntityLayerMask, sensorGroup.MergedQueryLayer
						});
					}
				}
			}

			auto& body = Bodies[uuid];
			body = {
				bodyID, sensorBodyID, defHash, poseHash, rb->Type, true, primaryGroup.AllTriggers, allFrozen,
				primaryGroup.MergedLayer, primaryGroup.MergedMask,
				worldPos, worldRot, worldPos, worldRot
			};
			body.RawEntity = raw;
			body.RigidbodyHash = ComputeRigidbodyConfigHash(*rb);
			RegisterNonStaticBody(uuid, body);
			if (rb->Type == Rigidbody3D::BodyType::Kinematic)
			{
				previousMotion.LinearAfterTarget = ToGlm(prevLinVel);
				previousMotion.AngularAfterTarget = ToGlm(prevAngVel);
				body.Kinematic = previousMotion;
				if (body.HasKinematicTarget())
				{
					if (batch.BatchMode) batch.KinematicDriveUUIDs.push_back(uuid);
					else DriveKinematicTarget(body, DefaultFixedTimestep);
				}
			}
			return true;
		}

		// Not an active explicit Rigidbody3D.
		if (rb)
			rb->RuntimeBodyID = 0xFFFFFFFFu;

		const bool hasAnyCollider = registry.any_of<BoxCollider3D, SphereCollider3D, CapsuleCollider3D, MeshCollider3D, TerrainCollider>(raw);
		if (!activeInHierarchy || ccEnabled || !hasAnyCollider)
			return removeExistingIfAny();

		// Implicit static body (colliders without an owning rigidbody or local controller)
		Entity ancestor = NearestPhysicsAncestor(scene, entity);
		if (ancestor && !(ancestor.HasComponent<CharacterController3D>() && ancestor.ReadComponent<CharacterController3D>().Enabled))
			return removeExistingIfAny();

		const auto& t = registry.get<Transform>(raw);
		const glm::vec3 worldPos = t._Translation;
		const glm::quat worldRot = glm::normalize(glm::quat(t._Rotation));
		if (!IsFinite(worldPos))
			return removeExistingIfAny();

		descs.clear();
		uint64_t defHash = 0xfedcba9876543210ULL;
		CollectEntityColliderDescs(scene, entity, entity, worldPos, glm::inverse(worldRot), false, descs, defHash);
		if (descs.empty())
			return removeExistingIfAny();

		const uint64_t controllerOwner = ancestor ? uint64_t(ancestor.GetUUID()) : 0;
		defHash = HashCombine(defHash, controllerOwner);
		SetFollowingStatic(uuid, static_cast<bool>(ancestor));
		if (outDesired) outDesired->insert(uuid);
		const uint64_t poseHash = HashVec3(HashVec3(0, worldPos), t._Rotation);
		auto existing = Bodies.find(uuid);
		if (existing != Bodies.end() && existing->second.DefinitionHash == defHash && !existing->second.BodyID.IsInvalid())
		{
			SyncStaticPose(existing->second, t, poseHash);
			return false;
		}
		const bool wasRebuild = (existing != Bodies.end());
		if (wasRebuild)
		{
			DestroyBody(uuid, existing->second, scene);
			Bodies.erase(existing);
			SetFollowingStatic(uuid, static_cast<bool>(ancestor));
		}

		instantiateDescs(descs);
		if (solidShapes.empty() && triggerShapes.empty())
			return wasRebuild;

		const bool hasMixed = !solidShapes.empty() && !triggerShapes.empty();
		const BuiltShapeGroup primaryGroup = !solidShapes.empty()
			? BuildShapeGroup(solidShapes) : BuildShapeGroup(triggerShapes);
		if (!primaryGroup.Shape)
			return wasRebuild;

		JPH::BodyCreationSettings settings(primaryGroup.Shape, ToJoltR(worldPos), ToJoltQuat(worldRot),
			JPH::EMotionType::Static, ObjectLayers::NON_MOVING);
		settings.mIsSensor = primaryGroup.AllTriggers;
		settings.mFriction = std::max(0.0f, primaryGroup.Friction);
		settings.mRestitution = std::clamp(primaryGroup.Restitution, 0.0f, 1.0f);
		settings.mUserData = uuid;

		JPH::BodyID bodyID = CreateBodyDeferredOrImmediate(settings, JPH::EActivation::DontActivate, batch);
		if (bodyID.IsInvalid())
			return wasRebuild;

		++Stats.BodiesCreated;
		if (wasRebuild) ++Stats.BodiesRebuilt;

		const uint32_t rawID = bodyID.GetIndexAndSequenceNumber();
		BodyMetaMap.Insert(rawID, BodyMeta{
			rawID, uuid, primaryGroup.MergedLayer, primaryGroup.MergedMask,
			primaryGroup.AllTriggers, primaryGroup.HasAnySolid, false,
			primaryGroup.Friction, primaryGroup.Restitution,
			primaryGroup.CompoundData, controllerOwner,
			primaryGroup.PrimaryEntityLayer, primaryGroup.MergedEntityLayerMask, primaryGroup.MergedQueryLayer
		});

		JPH::BodyID sensorBodyID;
		if (hasMixed)
		{
			const BuiltShapeGroup sensorGroup = BuildShapeGroup(triggerShapes);
			if (sensorGroup.Shape)
			{
				JPH::BodyCreationSettings sSettings(sensorGroup.Shape, ToJoltR(worldPos), ToJoltQuat(worldRot),
					JPH::EMotionType::Static, ObjectLayers::NON_MOVING);
				sSettings.mIsSensor = true;
				sSettings.mUserData = uuid;
				sensorBodyID = CreateBodyDeferredOrImmediate(sSettings, JPH::EActivation::DontActivate, batch);
				if (!sensorBodyID.IsInvalid())
				{
					const uint32_t sensorRaw = sensorBodyID.GetIndexAndSequenceNumber();
					BodyMetaMap.Insert(sensorRaw, BodyMeta{
						sensorRaw, uuid, sensorGroup.MergedLayer, sensorGroup.MergedMask,
						true, false, false,
						sensorGroup.Friction, sensorGroup.Restitution,
						sensorGroup.CompoundData, controllerOwner,
						sensorGroup.PrimaryEntityLayer, sensorGroup.MergedEntityLayerMask, sensorGroup.MergedQueryLayer
					});
				}
			}
		}

		Bodies[uuid] = {
			bodyID, sensorBodyID, defHash, poseHash, Rigidbody3D::BodyType::Static, false, primaryGroup.AllTriggers, false,
			primaryGroup.MergedLayer, primaryGroup.MergedMask,
			worldPos, worldRot, worldPos, worldRot
		};
		return true;
	}

	void Physics3DWorld::Impl::SyncBodies(Scene& scene, PendingBodyBatch& batch)
	{
		auto& registry = scene.m_Registry;
		std::unordered_set<uint64_t> desired;
		std::vector<ColliderDesc> descs;
		std::vector<CollectedShape> solidShapes;
		std::vector<CollectedShape> triggerShapes;
		std::vector<uint64_t> childScratch;

		FollowingStaticBodies.clear();
		FollowingStaticSet.clear();
		ChildToOwnerBody.clear();
		OwnerToChildren.clear();

		for (entt::entity raw : registry.view<ID, Transform, Rigidbody3D>())
		{
			++Stats.ScannedEntities;
			ReconcileBodyEntity(scene, raw, batch, descs, solidShapes, triggerShapes, childScratch, &desired);
		}

		auto scanImplicit = [&](auto tagView) {
			for (entt::entity raw : tagView)
			{
				const uint64_t uuid = uint64_t(registry.get<ID>(raw).id);
				if (desired.contains(uuid))
					continue;
				++Stats.ScannedEntities;
				ReconcileBodyEntity(scene, raw, batch, descs, solidShapes, triggerShapes, childScratch, &desired);
			}
		};
		scanImplicit(registry.view<ID, Transform, BoxCollider3D>());
		scanImplicit(registry.view<ID, Transform, SphereCollider3D>());
		scanImplicit(registry.view<ID, Transform, CapsuleCollider3D>());
		scanImplicit(registry.view<ID, Transform, MeshCollider3D>());
        scanImplicit(registry.view<ID, Transform, TerrainCollider>());

		for (auto it = Bodies.begin(); it != Bodies.end();)
		{
			if (!desired.contains(it->first))
			{
				const uint64_t removedUUID = it->first;
				DestroyBody(removedUUID, it->second, scene);
				it = Bodies.erase(it);
				RemoveEntityContactsOnDestroy(removedUUID);
			}
			else
			{
				++it;
			}
		}
	}

}
