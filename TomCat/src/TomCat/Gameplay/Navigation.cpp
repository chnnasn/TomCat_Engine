#include "tcpch.h"
#include "Navigation.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Components.h"
#include <Recast.h>
#include <DetourNavMeshBuilder.h>
#include <DetourNavMeshQuery.h>
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <cmath>

namespace TomCat {

struct NavigationMesh::Data { dtNavMesh Mesh; };

void NavigationGeometry::AddBox(const glm::mat4& transform, glm::vec3 center, glm::vec3 halfSize)
{
	const int base = int(Vertices.size()/3);
	for (int i = 0; i < 8; ++i)
	{
		glm::vec3 sign(i & 1 ? 1 : -1, i & 2 ? 1 : -1, i & 4 ? 1 : -1);
		glm::vec4 p = transform * glm::vec4(center + sign * halfSize, 1);
		Vertices.insert(Vertices.end(), {p.x,p.y,p.z});
	}
	for (int i : {2,6,7, 2,7,3, 0,1,5, 0,5,4, 0,4,6, 0,6,2, 1,3,7, 1,7,5,
		0,2,3, 0,3,1, 4,5,7, 4,7,6}) Indices.push_back(base+i);
}

NavigationGeometry NavigationGeometry::FromScene(Scene& scene)
{
	NavigationGeometry geo;
	auto boxes = scene.GetRegistry().view<ID,Transform,BoxCollider3D>();
	std::vector<entt::entity> ids(boxes.begin(), boxes.end());
	std::sort(ids.begin(), ids.end(), [&](auto a, auto b) {
		return uint64_t(boxes.get<ID>(a).id) < uint64_t(boxes.get<ID>(b).id);
	});
	for (auto id : ids)
	{
		Entity e(id, &scene);
		const auto& box = boxes.get<BoxCollider3D>(id);
		if (!box.Enabled || box.IsTrigger || !scene.IsActiveInHierarchy(e)) continue;
		if (e.HasComponent<Rigidbody3D>() && e.ReadComponent<Rigidbody3D>().Type == Rigidbody3D::BodyType::Dynamic) continue;
		geo.AddBox(boxes.get<Transform>(id).GetTransform(), box.Offset, box.Size);
	}
	return geo;
}

bool NavigationMesh::Bake(const NavigationGeometry& geo, const AgentProfile& p, std::optional<glm::vec4> window)
{
	const auto& verts = geo.Vertices;
	const auto& tris = geo.Indices;
	if (verts.empty() || tris.empty() || verts.size()%3 || tris.size()%3 ||
		verts.size()>3000000 || tris.size()>6000000 ||
		!(p.Cell>=.01f && p.Cell<=5 && p.CellHeight>=.01f && p.CellHeight<=2 &&
			p.Height>=3*p.CellHeight && p.Height<=20 && p.Radius>=0 && p.Radius<=5 &&
			p.Climb>=0 && p.Climb<=p.Height && p.Slope>=0 && p.Slope<90)) return false;
	for (float v : verts) if (!std::isfinite(v) || std::abs(v)>1e6f) return false;
	for (int i : tris) if (i<0 || size_t(i)>=verts.size()/3) return false;

	rcContext ctx(false);
	const int height = int(std::ceil(p.Height/p.CellHeight));
	const int radius = int(std::ceil(p.Radius/p.Cell));
	const int climb = int(std::floor(p.Climb/p.CellHeight));
	float lo[3], hi[3];
	rcCalcBounds(verts.data(), int(verts.size()/3), lo, hi);
	if (window)
	{
		auto b=*window;
		if (!std::isfinite(b.x+b.y+b.z+b.w)) return false;
		lo[0]=std::max(lo[0],b.x); lo[2]=std::max(lo[2],b.y);
		hi[0]=std::min(hi[0],b.z); hi[2]=std::min(hi[2],b.w);
		if (lo[0]>=hi[0] || lo[2]>=hi[2]) return false;
	}
	hi[1] += p.Height;
	lo[1] -= p.CellHeight;
	int w, h;
	rcCalcGridSize(lo, hi, p.Cell, &w, &h);
	if (w<=0 || h<=0 || w>4096 || h>4096 || int64_t(w)*h>4000000 ||
		(hi[1]-lo[1])/p.CellHeight>RC_SPAN_MAX_HEIGHT || radius>255) return false;
	rcHeightfield field;
	if (!rcCreateHeightfield(&ctx, field, w, h, lo, hi, p.Cell, p.CellHeight)) return false;
	std::vector<unsigned char> areas(tris.size()/3, RC_NULL_AREA);
	rcMarkWalkableTriangles(&ctx, p.Slope, verts.data(), int(verts.size()/3), tris.data(), int(areas.size()), areas.data());
	if (!rcRasterizeTriangles(&ctx, verts.data(), int(verts.size()/3), tris.data(), areas.data(), int(areas.size()), field, climb)) return false;
	rcFilterLowHangingWalkableObstacles(&ctx, climb, field);
	rcFilterLedgeSpans(&ctx, height, climb, field);
	rcFilterWalkableLowHeightSpans(&ctx, height, field);
	rcCompactHeightfield compact;
	rcContourSet contours;
	rcPolyMesh polys;
	rcPolyMeshDetail detail;
	if (!rcBuildCompactHeightfield(&ctx, height, climb, field, compact) || !compact.spanCount ||
		!rcErodeWalkableArea(&ctx, radius, compact) ||
		!rcBuildRegionsMonotone(&ctx, compact, 0, 4, 16) ||
		!rcBuildContours(&ctx, compact, 1.1f, 40, contours) ||
		!rcBuildPolyMesh(&ctx, contours, DT_VERTS_PER_POLYGON, polys) || !polys.npolys ||
		!rcBuildPolyMeshDetail(&ctx, polys, compact, 6*p.Cell, p.CellHeight, detail)) return false;
	std::fill_n(polys.flags, polys.npolys, 1);
	dtNavMeshCreateParams params{};
	params.verts = polys.verts;
	params.vertCount = polys.nverts;
	params.polys = polys.polys;
	params.polyAreas = polys.areas;
	params.polyFlags = polys.flags;
	params.polyCount = polys.npolys;
	params.nvp = polys.nvp;
	params.detailMeshes = detail.meshes;
	params.detailVerts = detail.verts;
	params.detailVertsCount = detail.nverts;
	params.detailTris = detail.tris;
	params.detailTriCount = detail.ntris;
	params.cs = p.Cell;
	params.ch = p.CellHeight;
	params.walkableHeight = p.Height;
	params.walkableRadius = p.Radius;
	params.walkableClimb = p.Climb;
	params.buildBvTree = true;
	rcVcopy(params.bmin, polys.bmin);
	rcVcopy(params.bmax, polys.bmax);
	auto next = std::make_shared<Data>();
	unsigned char* bytes = nullptr;
	int size = 0;
	if (!dtCreateNavMeshData(&params, &bytes, &size)) return false;
	if (dtStatusFailed(next->Mesh.init(bytes, size, DT_TILE_FREE_DATA))) { dtFree(bytes); return false; }
	m_Data = std::move(next);
	++m_Revision;
	return true;
}

NavigationPath NavigationMesh::Find(glm::vec3 from, glm::vec3 to, uint64_t revision) const
{
	NavigationPath result{m_Revision};
	if (revision && revision != m_Revision) { result.Status=PathStatus::Stale; return result; }
	if (!m_Data) return result;
	dtNavMeshQuery query;
	if (dtStatusFailed(query.init(&m_Data->Mesh, 4096))) return result;
	dtQueryFilter filter;
	float extent[3]={.85f,2.f,.85f}, a[3], b[3];
	dtPolyRef start=0, end=0, path[512];
	if (dtStatusFailed(query.findNearestPoly(glm::value_ptr(from),extent,&filter,&start,a)) || !start ||
		dtStatusFailed(query.findNearestPoly(glm::value_ptr(to),extent,&filter,&end,b)) || !end) return result;
	int count=0;
	if (dtStatusFailed(query.findPath(start,end,a,b,&filter,path,&count,512)) || !count) return result;
	bool partial=path[count-1]!=end;
	if (partial)
	{
		float clamped[3];
		if (dtStatusFailed(query.closestPointOnPoly(path[count-1],b,clamped,nullptr))) return result;
		rcVcopy(b, clamped);
	}
	float corners[512*3];
	int length=0;
	auto status=query.findStraightPath(a,b,path,count,corners,nullptr,nullptr,&length,512);
	if (dtStatusFailed(status) || !length) return result;
	result.Status = partial || dtStatusDetail(status, DT_BUFFER_TOO_SMALL) ? PathStatus::Partial : PathStatus::Complete;
	for (int i=0; i<length; ++i) result.Corners.emplace_back(glm::make_vec3(corners+3*i));
	return result;
}
}
