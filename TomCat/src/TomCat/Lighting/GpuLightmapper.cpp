#include "tcpch.h"
#include "TomCat/Lighting/GpuLightmapper.h"
#include "TomCat/Renderer/RendererAPI.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Components.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <functional>
#include <numeric>

namespace TomCat {

	namespace {
		uint64_t MixHash(uint64_t h, uint64_t v)
		{
			h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
			return h;
		}

		const char* kGpuLightmapComputeGlsl = R"GLSL(#version 450 core
layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

struct BvhNode {
	vec4 bMinLeft;
	vec4 bMaxCount;
};
struct BakeTri {
	vec4 p0;
	vec4 e1;
	vec4 e2;
	vec4 n0;
	vec4 n1;
	vec4 n2;
	vec4 geoMetallic;
	vec4 albedoPad;
	vec4 emissionPad;
};
struct BakeLight {
	vec4 posType;
	vec4 dirRange;
	vec4 colInt;
	vec4 coneShadow;
};
struct BakeTexel {
	vec4 posSeedLo;
	vec4 normalSeedHi;
	vec4 geoValid;
};

layout(std430, binding = 0) readonly buffer BvhNodesBuf { BvhNode u_Nodes[]; };
layout(std430, binding = 1) readonly buffer BakeTrisBuf { BakeTri u_Tris[]; };
layout(std430, binding = 2) readonly buffer BakeLightsBuf { BakeLight u_Lights[]; };
layout(std430, binding = 3) readonly buffer BakeTexelsBuf { BakeTexel u_Texels[]; };
layout(std430, binding = 4) writeonly buffer BakeOutBuf { vec4 u_OutRadiance[]; };
layout(std430, binding = 5) readonly buffer BakeCfgBuf {
	uvec4 u_Counts;
	uvec4 u_Params;
	vec4 u_SkyColInt;
	vec4 u_GndColAmb;
	vec4 u_IndirectPad;
};

const float PI = 3.14159265359;
const float INV_PI = 0.31830988618;
const float TWO_PI = 6.28318530718;

uint pcgNext(inout uint state) {
	state = state * 747796405u + 2891336453u;
	uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
	return (word >> 22u) ^ word;
}
float randFloat(inout uint state) {
	return float(pcgNext(state) >> 8u) * (1.0 / 16777216.0);
}

vec3 sampleCosineHemisphere(vec3 n, float u1, float u2) {
	float r = sqrt(max(0.0, u1));
	float phi = TWO_PI * u2;
	float x = r * cos(phi);
	float y = r * sin(phi);
	float z = sqrt(max(0.0, 1.0 - u1));
	vec3 up = abs(n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
	vec3 t = normalize(cross(up, n));
	vec3 b = cross(n, t);
	return normalize(t * x + b * y + n * z);
}

vec3 evalSky(vec3 dir) {
	float t = clamp(dir.y * 0.5 + 0.5, 0.0, 1.0);
	vec3 grad = mix(u_GndColAmb.rgb, u_SkyColInt.rgb, smoothstep(0.0, 1.0, t));
	return grad * max(0.0, u_SkyColInt.a) * max(0.0, u_GndColAmb.a);
}

bool intersectAabb(vec3 bMin, vec3 bMax, vec3 o, vec3 invD, float tMin, float tMax) {
	vec3 t0 = (bMin - o) * invD;
	vec3 t1 = (bMax - o) * invD;
	vec3 lo = min(t0, t1);
	vec3 hi = max(t0, t1);
	float enter = max(tMin, max(lo.x, max(lo.y, lo.z)));
	float exitT = min(tMax, min(hi.x, min(hi.y, hi.z)));
	return enter <= exitT;
}

bool intersectTri(BakeTri tri, vec3 o, vec3 d, float tMin, float tMax, out float outT, out float outU, out float outV) {
	vec3 p = cross(d, tri.e2.xyz);
	float det = dot(tri.e1.xyz, p);
	if (abs(det) < 1e-10) return false;
	float invDet = 1.0 / det;
	vec3 s = o - tri.p0.xyz;
	float u = dot(s, p) * invDet;
	if (u < 0.0 || u > 1.0) return false;
	vec3 q = cross(s, tri.e1.xyz);
	float v = dot(d, q) * invDet;
	if (v < 0.0 || u + v > 1.0) return false;
	float t = dot(tri.e2.xyz, q) * invDet;
	if (t < tMin || t >= tMax) return false;
	outT = t; outU = u; outV = v;
	return true;
}

bool bvhAnyHit(vec3 o, vec3 d, float tMin, float tMax) {
	if (u_Counts.x == 0u) return false;
	vec3 invD = vec3(
		abs(d.x) > 1e-12 ? 1.0 / d.x : 1e12,
		abs(d.y) > 1e-12 ? 1.0 / d.y : 1e12,
		abs(d.z) > 1e-12 ? 1.0 / d.z : 1e12);
	uint stack[64];
	int sp = 0;
	stack[sp++] = 0u;
	while (sp > 0) {
		BvhNode node = u_Nodes[stack[--sp]];
		if (!intersectAabb(node.bMinLeft.xyz, node.bMaxCount.xyz, o, invD, tMin, tMax))
			continue;
		uint leftFirst = floatBitsToUint(node.bMinLeft.w);
		uint triCount = floatBitsToUint(node.bMaxCount.w);
		if (triCount > 0u) {
			for (uint i = 0u; i < triCount; ++i) {
				float t, u, v;
				if (intersectTri(u_Tris[leftFirst + i], o, d, tMin, tMax, t, u, v))
					return true;
			}
		} else if (sp + 2 <= 64) {
			stack[sp++] = leftFirst;
			stack[sp++] = leftFirst + 1u;
		}
	}
	return false;
}

bool bvhIntersect(vec3 o, vec3 d, float tMin, float tMax, out float hitDist, out uint hitTri, out vec3 hitNormal) {
	hitDist = tMax;
	hitTri = 0xFFFFFFFFu;
	hitNormal = vec3(0.0, 1.0, 0.0);
	if (u_Counts.x == 0u) return false;
	vec3 invD = vec3(
		abs(d.x) > 1e-12 ? 1.0 / d.x : 1e12,
		abs(d.y) > 1e-12 ? 1.0 / d.y : 1e12,
		abs(d.z) > 1e-12 ? 1.0 / d.z : 1e12);
	uint stack[64];
	int sp = 0;
	stack[sp++] = 0u;
	while (sp > 0) {
		BvhNode node = u_Nodes[stack[--sp]];
		if (!intersectAabb(node.bMinLeft.xyz, node.bMaxCount.xyz, o, invD, tMin, hitDist))
			continue;
		uint leftFirst = floatBitsToUint(node.bMinLeft.w);
		uint triCount = floatBitsToUint(node.bMaxCount.w);
		if (triCount > 0u) {
			for (uint i = 0u; i < triCount; ++i) {
				uint ti = leftFirst + i;
				BakeTri tri = u_Tris[ti];
				float t, u, v;
				if (intersectTri(tri, o, d, tMin, hitDist, t, u, v)) {
					hitDist = t;
					hitTri = ti;
					vec3 n = (1.0 - u - v) * tri.n0.xyz + u * tri.n1.xyz + v * tri.n2.xyz;
					float n2 = dot(n, n);
					n = n2 > 1e-10 ? n * inversesqrt(n2) : tri.geoMetallic.xyz;
					if (dot(n, d) > 0.0) n = -n;
					hitNormal = n;
				}
			}
		} else if (sp + 2 <= 64) {
			stack[sp++] = leftFirst;
			stack[sp++] = leftFirst + 1u;
		}
	}
	return hitTri != 0xFFFFFFFFu;
}

vec3 evalDirectOutgoing(vec3 pos, vec3 normal, vec3 albedo, float metallic) {
	vec3 diffBrdf = albedo * ((1.0 - clamp(metallic, 0.0, 1.0)) * INV_PI);
	vec3 total = vec3(0.0);
	vec3 rayOrigin = pos + normal * 1e-3;
	for (uint i = 0u; i < u_Counts.z; ++i) {
		BakeLight lt = u_Lights[i];
		if (lt.colInt.a <= 0.0) continue;
		vec3 l = vec3(0.0);
		float atten = 1.0;
		float maxDist = 1e6;
		if (lt.posType.w < 0.5) {
			l = -lt.dirRange.xyz;
		} else {
			vec3 delta = lt.posType.xyz - pos;
			float d2 = dot(delta, delta);
			float r2 = lt.dirRange.w * lt.dirRange.w;
			if (d2 >= r2 || d2 <= 1e-8) continue;
			float dist = sqrt(d2);
			l = delta / dist;
			maxDist = dist - 2e-3;
			float x = d2 / r2;
			float fade = 1.0 - x * x;
			atten = (fade * fade) / max(d2, 0.01);
			if (lt.posType.w > 1.5) {
				float sc = dot(-l, lt.dirRange.xyz);
				if (sc <= lt.coneShadow.y) continue;
				atten *= smoothstep(lt.coneShadow.y, lt.coneShadow.x, sc);
			}
		}
		float nl = dot(normal, l);
		if (nl <= 0.0) continue;
		if (lt.coneShadow.z > 0.5 && maxDist > 1e-3 && bvhAnyHit(rayOrigin, l, 1e-3, maxDist))
			continue;
		total += diffBrdf * lt.colInt.rgb * (lt.colInt.a * atten * nl);
	}
	return total;
}

vec3 traceIndirect(vec3 startOrigin, vec3 startDir, uint maxBounces, inout uint rng) {
	vec3 radiance = vec3(0.0);
	vec3 throughput = vec3(1.0);
	vec3 origin = startOrigin;
	vec3 dir = startDir;
	for (uint bounce = 0u; bounce < maxBounces; ++bounce) {
		float hitDist;
		uint hitTri;
		vec3 hitNormal;
		if (!bvhIntersect(origin, dir, 1e-3, 1e5, hitDist, hitTri, hitNormal)) {
			radiance += throughput * evalSky(dir);
			break;
		}
		BakeTri tri = u_Tris[hitTri];
		vec3 hitPos = origin + dir * hitDist;
		radiance += throughput * tri.emissionPad.rgb;
		radiance += throughput * evalDirectOutgoing(hitPos, hitNormal, tri.albedoPad.rgb, tri.geoMetallic.w);
		if (bounce + 1u >= maxBounces)
			break;
		vec3 bounceAlbedo = tri.albedoPad.rgb * (1.0 - clamp(tri.geoMetallic.w, 0.0, 1.0));
		if (max(bounceAlbedo.r, max(bounceAlbedo.g, bounceAlbedo.b)) <= 1e-4)
			break;
		throughput *= bounceAlbedo;
		origin = hitPos + hitNormal * 1e-3;
		dir = sampleCosineHemisphere(hitNormal, randFloat(rng), randFloat(rng));
	}
	return radiance;
}

void main() {
	uint localIdx = gl_GlobalInvocationID.x;
	if (localIdx >= u_Params.w) return;
	uint gid = u_Params.z + localIdx;
	if (gid >= u_Counts.w) return;
	BakeTexel tx = u_Texels[gid];
	if (tx.geoValid.w < 0.5) {
		u_OutRadiance[gid] = vec4(0.0);
		return;
	}
	uint samples = max(1u, u_Params.x);
	uint bounces = clamp(u_Params.y, 1u, 4u);
	vec3 origin = tx.posSeedLo.xyz + tx.geoValid.xyz * 1.5e-3;
	vec3 normal = normalize(tx.normalSeedHi.xyz);
	uint baseSeed = floatBitsToUint(tx.posSeedLo.w) ^ (floatBitsToUint(tx.normalSeedHi.w) * 1664525u + 1013904223u);
	vec3 accum = vec3(0.0);
	for (uint s = 0u; s < samples; ++s) {
		uint rng = baseSeed ^ (s * 747796405u + 2891336453u);
		vec3 dir = sampleCosineHemisphere(normal, randFloat(rng), randFloat(rng));
		accum += traceIndirect(origin, dir, bounces, rng);
	}
	vec3 avg = (accum / float(samples)) * max(0.0, u_IndirectPad.x);
	u_OutRadiance[gid] = vec4(max(avg, vec3(0.0)), 1.0);
}
)GLSL";

		struct GpuPackedChart
		{
			uint32_t InstanceIndex = 0;
			uint32_t Page = 0;
			uint32_t X = 0, Y = 0, W = 0, H = 0;
		};

		void PackChartsForGpu(const BakeSceneSnapshot& snapshot, const LightmapBakeSettings& settings,
			std::vector<GpuPackedChart>& outCharts, uint32_t& outPageCount)
		{
			outCharts.clear();
			outPageCount = 0;
			const uint32_t atlasRes = std::clamp(settings.AtlasResolution, 32u, 4096u);
			const uint32_t pad = std::min(settings.ChartPadding, atlasRes / 8u);
			const uint32_t maxChartSide = atlasRes > pad * 2 ? atlasRes - pad * 2 : atlasRes;
			const uint32_t minChartSide = std::clamp(settings.MinChartSize, 4u, maxChartSide);

			struct Req { uint32_t InstIdx; uint32_t Side; };
			std::vector<Req> reqs;
			for (uint32_t i = 0; i < snapshot.Instances.size(); ++i)
			{
				const auto& inst = snapshot.Instances[i];
				if (!inst.ReceiveLightmap || inst.Indices.empty()) continue;
				const float approxSide = std::sqrt(std::max(inst.SurfaceArea, 0.01f)) * std::max(0.25f, settings.TexelsPerUnit);
				const uint32_t side = std::clamp(static_cast<uint32_t>(std::ceil(approxSide)), minChartSide, maxChartSide);
				reqs.push_back({ i, side });
			}
			if (reqs.empty()) return;
			std::sort(reqs.begin(), reqs.end(), [&](const Req& a, const Req& b) {
				if (a.Side != b.Side) return a.Side > b.Side;
				const auto& ia = snapshot.Instances[a.InstIdx];
				const auto& ib = snapshot.Instances[b.InstIdx];
				if (uint64_t(ia.EntityID) != uint64_t(ib.EntityID))
					return uint64_t(ia.EntityID) < uint64_t(ib.EntityID);
				return ia.SubmeshIndex < ib.SubmeshIndex;
			});
			uint32_t page = 0, curX = pad, curY = pad, rowH = 0;
			for (const auto& r : reqs)
			{
				if (curX + r.Side + pad > atlasRes) { curX = pad; curY += rowH + pad; rowH = 0; }
				if (curY + r.Side + pad > atlasRes) { ++page; curX = pad; curY = pad; rowH = 0; }
				outCharts.push_back({ r.InstIdx, page, curX, curY, r.Side, r.Side });
				curX += r.Side + pad;
				rowH = std::max(rowH, r.Side);
			}
			outPageCount = page + 1;
		}

		struct GpuRasterSample
		{
			glm::vec3 Position{ 0.0f };
			glm::vec3 Normal{ 0.0f, 1.0f, 0.0f };
			glm::vec3 GeoNormal{ 0.0f, 1.0f, 0.0f };
			bool Valid = false;
		};

		void RasterizeChartForGpu(const BakeInstance& inst, uint32_t rectW, uint32_t rectH,
			std::vector<GpuRasterSample>& outGrid)
		{
			outGrid.assign(static_cast<size_t>(rectW) * rectH, {});
			constexpr std::array<glm::vec2, 5> kOffsets = {
				glm::vec2(0.5f, 0.5f), glm::vec2(0.25f, 0.25f), glm::vec2(0.75f, 0.25f),
				glm::vec2(0.25f, 0.75f), glm::vec2(0.75f, 0.75f)
			};
			for (size_t i = 0; i + 2 < inst.Indices.size(); i += 3)
			{
				const auto& v0 = inst.Vertices[inst.Indices[i]];
				const auto& v1 = inst.Vertices[inst.Indices[i + 1]];
				const auto& v2 = inst.Vertices[inst.Indices[i + 2]];
				const glm::vec2 uv0 = v0.UV2 * glm::vec2(float(rectW), float(rectH));
				const glm::vec2 uv1 = v1.UV2 * glm::vec2(float(rectW), float(rectH));
				const glm::vec2 uv2 = v2.UV2 * glm::vec2(float(rectW), float(rectH));
				const float area2 = (uv1.x - uv0.x) * (uv2.y - uv0.y) - (uv2.x - uv0.x) * (uv1.y - uv0.y);
				if (!std::isfinite(area2) || std::abs(area2) < 1e-8f) continue;
				const float invArea2 = 1.0f / area2;
				const glm::vec3 geoCross = glm::cross(v1.Position - v0.Position, v2.Position - v0.Position);
				const float geoLen = glm::length(geoCross);
				const glm::vec3 geoNormal = geoLen > 1e-7f ? geoCross / geoLen : v0.Normal;
				const int minX = std::clamp(int(std::floor(std::min({ uv0.x, uv1.x, uv2.x }))), 0, int(rectW) - 1);
				const int maxX = std::clamp(int(std::ceil(std::max({ uv0.x, uv1.x, uv2.x }))), 0, int(rectW) - 1);
				const int minY = std::clamp(int(std::floor(std::min({ uv0.y, uv1.y, uv2.y }))), 0, int(rectH) - 1);
				const int maxY = std::clamp(int(std::ceil(std::max({ uv0.y, uv1.y, uv2.y }))), 0, int(rectH) - 1);
				for (int y = minY; y <= maxY; ++y)
				{
					for (int x = minX; x <= maxX; ++x)
					{
						auto& cell = outGrid[static_cast<size_t>(y) * rectW + static_cast<size_t>(x)];
						if (cell.Valid) continue;
						for (const auto& off : kOffsets)
						{
							const float px = float(x) + off.x, py = float(y) + off.y;
							const float w0 = ((uv1.x - px) * (uv2.y - py) - (uv2.x - px) * (uv1.y - py)) * invArea2;
							const float w1 = ((uv2.x - px) * (uv0.y - py) - (uv0.x - px) * (uv2.y - py)) * invArea2;
							const float w2 = 1.0f - w0 - w1;
							if (w0 >= -1e-4f && w1 >= -1e-4f && w2 >= -1e-4f)
							{
								const float cw0 = std::max(0.0f, w0), cw1 = std::max(0.0f, w1), cw2 = std::max(0.0f, w2);
								const float sum = std::max(1e-6f, cw0 + cw1 + cw2);
								const float bw0 = cw0 / sum, bw1 = cw1 / sum, bw2 = cw2 / sum;
								cell.Position = bw0 * v0.Position + bw1 * v1.Position + bw2 * v2.Position;
								const glm::vec3 n = bw0 * v0.Normal + bw1 * v1.Normal + bw2 * v2.Normal;
								const float nLen = glm::length(n);
								cell.Normal = nLen > 1e-6f ? n / nLen : geoNormal;
								cell.GeoNormal = geoNormal;
								cell.Valid = true;
								break;
							}
						}
					}
				}
			}
		}

		void FilterChartGpu(std::vector<glm::vec4>& rectColors, const std::vector<GpuRasterSample>& grid, uint32_t w, uint32_t h)
		{
			std::vector<glm::vec4> filtered = rectColors;
			for (uint32_t y = 0; y < h; ++y)
			{
				for (uint32_t x = 0; x < w; ++x)
				{
					const size_t idx = static_cast<size_t>(y) * w + x;
					if (!grid[idx].Valid) continue;
					const glm::vec3 centerN = grid[idx].Normal;
					glm::vec3 sum = glm::vec3(rectColors[idx]) * 4.0f;
					float wSum = 4.0f;
					for (int dy = -1; dy <= 1; ++dy)
					{
						const int ny = int(y) + dy;
						if (ny < 0 || ny >= int(h)) continue;
						for (int dx = -1; dx <= 1; ++dx)
						{
							if (dx == 0 && dy == 0) continue;
							const int nx = int(x) + dx;
							if (nx < 0 || nx >= int(w)) continue;
							const size_t nIdx = static_cast<size_t>(ny) * w + static_cast<size_t>(nx);
							if (!grid[nIdx].Valid) continue;
							const float nDot = glm::dot(centerN, grid[nIdx].Normal);
							if (nDot < 0.7f) continue;
							const float spatial = (dx == 0 || dy == 0) ? 2.0f : 1.0f;
							const float wt = spatial * nDot;
							sum += glm::vec3(rectColors[nIdx]) * wt;
							wSum += wt;
						}
					}
					filtered[idx] = glm::vec4(sum / wSum, 1.0f);
				}
			}
			rectColors.swap(filtered);
		}

		void DilatePageGpu(LightmapAtlasPage& page, uint32_t iterations)
		{
			std::vector<glm::vec4> scratch(page.Texels.size(), glm::vec4(0.0f));
			for (uint32_t it = 0; it < iterations; ++it)
			{
				bool changed = false;
				for (uint32_t y = 0; y < page.Height; ++y)
				{
					for (uint32_t x = 0; x < page.Width; ++x)
					{
						const size_t idx = static_cast<size_t>(y) * page.Width + x;
						if (page.Texels[idx].a > 0.5f) { scratch[idx] = page.Texels[idx]; continue; }
						glm::vec3 sum(0.0f); float count = 0.0f;
						for (int dy = -1; dy <= 1; ++dy)
						{
							const int ny = int(y) + dy;
							if (ny < 0 || ny >= int(page.Height)) continue;
							for (int dx = -1; dx <= 1; ++dx)
							{
								if (dx == 0 && dy == 0) continue;
								const int nx = int(x) + dx;
								if (nx < 0 || nx >= int(page.Width)) continue;
								const auto& nb = page.Texels[static_cast<size_t>(ny) * page.Width + static_cast<size_t>(nx)];
								if (nb.a > 0.5f) { sum += glm::vec3(nb); count += 1.0f; }
							}
						}
						if (count > 0.0f) { scratch[idx] = glm::vec4(sum / count, 1.0f); changed = true; }
					}
				}
				page.Texels.swap(scratch);
				if (!changed) break;
			}
		}

		void BuildMipChainGpu(LightmapAtlasPage& page)
		{
			page.MipChain.clear();
			uint32_t w = page.Width, h = page.Height;
			const std::vector<glm::vec4>* prev = &page.Texels;
			while (w > 1 || h > 1)
			{
				const uint32_t nw = std::max(1u, w / 2u), nh = std::max(1u, h / 2u);
				std::vector<glm::vec4> mip(static_cast<size_t>(nw) * nh, glm::vec4(0.0f));
				for (uint32_t y = 0; y < nh; ++y)
				{
					for (uint32_t x = 0; x < nw; ++x)
					{
						glm::vec3 vSum(0.0f), aSum(0.0f); float vCnt = 0.0f, aCnt = 0.0f;
						for (uint32_t dy = 0; dy < 2; ++dy)
						{
							const uint32_t sy = std::min(h - 1, y * 2 + dy);
							for (uint32_t dx = 0; dx < 2; ++dx)
							{
								const uint32_t sx = std::min(w - 1, x * 2 + dx);
								const auto& src = (*prev)[static_cast<size_t>(sy) * w + sx];
								aSum += glm::vec3(src); aCnt += 1.0f;
								if (src.a > 0.5f) { vSum += glm::vec3(src); vCnt += 1.0f; }
							}
						}
						mip[static_cast<size_t>(y) * nw + x] = vCnt > 0.0f
							? glm::vec4(vSum / vCnt, 1.0f)
							: glm::vec4(aSum / std::max(1.0f, aCnt), 0.0f);
					}
				}
				page.MipChain.push_back(std::move(mip));
				prev = &page.MipChain.back();
				w = nw; h = nh;
			}
		}

		void BuildGpuSceneBvhBuffers(const BakeSceneSnapshot& snapshot,
			std::vector<GpuBvhNodeStd430>& outNodes,
			std::vector<GpuBakeTriStd430>& outTris)
		{
			outNodes.clear();
			outTris.clear();
			struct BuildTri
			{
				GpuBakeTriStd430 Gpu{};
				glm::vec3 BoundsMin{ 0.0f }, BoundsMax{ 0.0f }, Centroid{ 0.0f };
			};
			std::vector<BuildTri> src;
			for (const auto& inst : snapshot.Instances)
			{
				if (!inst.ContributeGI) continue;
				for (size_t i = 0; i + 2 < inst.Indices.size(); i += 3)
				{
					const uint32_t i0 = inst.Indices[i], i1 = inst.Indices[i + 1], i2 = inst.Indices[i + 2];
					if (i0 >= inst.Vertices.size() || i1 >= inst.Vertices.size() || i2 >= inst.Vertices.size()) continue;
					const auto& v0 = inst.Vertices[i0];
					const auto& v1 = inst.Vertices[i1];
					const auto& v2 = inst.Vertices[i2];
					const glm::vec3 e1 = v1.Position - v0.Position;
					const glm::vec3 e2 = v2.Position - v0.Position;
					const glm::vec3 c = glm::cross(e1, e2);
					const float len2 = glm::dot(c, c);
					if (!std::isfinite(len2) || len2 <= 1e-14f) continue;
					BuildTri bt;
					bt.Gpu.P0 = glm::vec4(v0.Position, 0.0f);
					bt.Gpu.E1 = glm::vec4(e1, 0.0f);
					bt.Gpu.E2 = glm::vec4(e2, 0.0f);
					bt.Gpu.N0 = glm::vec4(v0.Normal, 0.0f);
					bt.Gpu.N1 = glm::vec4(v1.Normal, 0.0f);
					bt.Gpu.N2 = glm::vec4(v2.Normal, 0.0f);
					bt.Gpu.GeoNormalMetallic = glm::vec4(c / std::sqrt(len2), inst.Metallic);
					bt.Gpu.AlbedoPad = glm::vec4(inst.Albedo, 0.0f);
					bt.Gpu.EmissionPad = glm::vec4(inst.Emission, 0.0f);
					bt.BoundsMin = glm::min(v0.Position, glm::min(v1.Position, v2.Position));
					bt.BoundsMax = glm::max(v0.Position, glm::max(v1.Position, v2.Position));
					bt.Centroid = (v0.Position + v1.Position + v2.Position) * (1.0f / 3.0f);
					src.push_back(bt);
				}
			}
			if (src.empty()) return;
			std::vector<uint32_t> order(src.size());
			std::iota(order.begin(), order.end(), 0u);
			outNodes.reserve(src.size() * 2);
			outNodes.push_back({});
			std::function<void(uint32_t, uint32_t, uint32_t)> buildNode = [&](uint32_t nodeIdx, uint32_t first, uint32_t count) {
				glm::vec3 bMin(1e30f), bMax(-1e30f), cMin(1e30f), cMax(-1e30f);
				for (uint32_t i = 0; i < count; ++i)
				{
					const auto& t = src[order[first + i]];
					bMin = glm::min(bMin, t.BoundsMin); bMax = glm::max(bMax, t.BoundsMax);
					cMin = glm::min(cMin, t.Centroid);  cMax = glm::max(cMax, t.Centroid);
				}
				auto writeLeaf = [&]() {
					outNodes[nodeIdx].BoundsMinLeftFirst = glm::vec4(bMin, std::bit_cast<float>(first));
					outNodes[nodeIdx].BoundsMaxTriCount = glm::vec4(bMax, std::bit_cast<float>(count));
				};
				if (count <= 4) { writeLeaf(); return; }
				const glm::vec3 ext = cMax - cMin;
				int axis = (ext.y > ext.x && ext.y >= ext.z) ? 1 : ((ext.z > ext.x && ext.z > ext.y) ? 2 : 0);
				if (ext[axis] <= 1e-6f) { writeLeaf(); return; }
				const uint32_t mid = first + count / 2;
				std::nth_element(order.begin() + first, order.begin() + mid, order.begin() + first + count,
					[&](uint32_t a, uint32_t b) { return src[a].Centroid[axis] < src[b].Centroid[axis]; });
				const uint32_t leftIdx = static_cast<uint32_t>(outNodes.size());
				outNodes.push_back({});
				outNodes.push_back({});
				outNodes[nodeIdx].BoundsMinLeftFirst = glm::vec4(bMin, std::bit_cast<float>(leftIdx));
				outNodes[nodeIdx].BoundsMaxTriCount = glm::vec4(bMax, std::bit_cast<float>(0u));
				buildNode(leftIdx, first, mid - first);
				buildNode(leftIdx + 1, mid, first + count - mid);
			};
			buildNode(0, 0, static_cast<uint32_t>(src.size()));
			outTris.reserve(src.size());
			for (uint32_t idx : order) outTris.push_back(src[idx].Gpu);
		}
	}

	const char* GetGpuLightmapComputeShaderSource()
	{
		return kGpuLightmapComputeGlsl;
	}

	FlattenedBvh GpuLightmapper::BuildFlattenedBvh(const BakeSceneSnapshot& snapshot)
	{
		FlattenedBvh bvh;
		struct TriBounds { glm::vec3 Min, Max, Centroid; uint32_t Index; };
		std::vector<TriBounds> tris;
		uint32_t triIdx = 0;
		uint64_t key = 14695981039346656037ULL;

		for (const auto& inst : snapshot.Instances)
		{
			key = MixHash(key, inst.GeometryHash);
			for (size_t i = 0; i + 2 < inst.Indices.size(); i += 3)
			{
				const uint32_t i0 = inst.Indices[i];
				const uint32_t i1 = inst.Indices[i + 1];
				const uint32_t i2 = inst.Indices[i + 2];
				if (i0 >= inst.Vertices.size() || i1 >= inst.Vertices.size() || i2 >= inst.Vertices.size())
					continue;
				const glm::vec3 p0 = inst.Vertices[i0].Position;
				const glm::vec3 p1 = inst.Vertices[i1].Position;
				const glm::vec3 p2 = inst.Vertices[i2].Position;
				const glm::vec3 mn = glm::min(p0, glm::min(p1, p2));
				const glm::vec3 mx = glm::max(p0, glm::max(p1, p2));
				tris.push_back({ mn, mx, (p0 + p1 + p2) * (1.0f / 3.0f), triIdx++ });
			}
		}
		bvh.GeometryCacheKey = key;
		if (tris.empty())
			return bvh;

		bvh.Nodes.reserve(tris.size() * 2);
		std::function<uint32_t(size_t, size_t)> buildNode = [&](size_t begin, size_t end) -> uint32_t {
			const uint32_t nodeIdx = static_cast<uint32_t>(bvh.Nodes.size());
			bvh.Nodes.push_back({});
			glm::vec3 mn(1e30f), mx(-1e30f);
			for (size_t i = begin; i < end; ++i)
			{
				mn = glm::min(mn, tris[i].Min);
				mx = glm::max(mx, tris[i].Max);
			}
			const size_t count = end - begin;
			if (count <= 4)
			{
				bvh.Nodes[nodeIdx].BoundsMin = mn;
				bvh.Nodes[nodeIdx].BoundsMax = mx;
				bvh.Nodes[nodeIdx].LeftFirst = static_cast<uint32_t>(bvh.TriangleIndices.size());
				bvh.Nodes[nodeIdx].TriCount = static_cast<uint32_t>(count);
				for (size_t i = begin; i < end; ++i)
					bvh.TriangleIndices.push_back(tris[i].Index);
				return nodeIdx;
			}
			const glm::vec3 ext = mx - mn;
			const int axis = (ext.x >= ext.y && ext.x >= ext.z) ? 0 : (ext.y >= ext.z ? 1 : 2);
			const size_t mid = begin + count / 2;
			std::nth_element(tris.begin() + begin, tris.begin() + mid, tris.begin() + end,
				[axis](const TriBounds& a, const TriBounds& b) { return a.Centroid[axis] < b.Centroid[axis]; });
			const uint32_t leftIdx = buildNode(begin, mid);
			(void)buildNode(mid, end);
			bvh.Nodes[nodeIdx].BoundsMin = mn;
			bvh.Nodes[nodeIdx].BoundsMax = mx;
			bvh.Nodes[nodeIdx].LeftFirst = leftIdx;
			bvh.Nodes[nodeIdx].TriCount = 0;
			return nodeIdx;
		};
		(void)buildNode(0, tris.size());
		return bvh;
	}

	uint64_t GpuLightmapper::ComputeBakeCacheKey(
		const BakeSceneSnapshot& snapshot,
		const LightmapBakeSettings& settings,
		uint32_t algorithmVersion)
	{
		uint64_t h = 14695981039346656037ULL;
		h = MixHash(h, algorithmVersion);
		h = MixHash(h, settings.AtlasResolution);
		h = MixHash(h, settings.SamplesPerTexel);
		h = MixHash(h, settings.Bounces);
		h = MixHash(h, settings.Seed);
		h = MixHash(h, snapshot.Sky.Hash);
		h = MixHash(h, snapshot.DirectionalLightsHash);
		for (const auto& inst : snapshot.Instances)
		{
			h = MixHash(h, inst.GeometryHash);
			h = MixHash(h, inst.MaterialHash);
		}
		for (const auto& light : snapshot.Lights)
			h = MixHash(h, light.Hash);
		return h;
	}

	LightmapBakeResult GpuLightmapper::Bake(
		const BakeSceneSnapshot& snapshot,
		const LightmapBakeSettings& settings,
		const GpuLightmapperConfig& gpuConfig,
		GpuBakeDiagnostics* outDiagnostics,
		LightmapBaker::ProgressCallback progress,
		const std::atomic<bool>* cancelFlag)
	{
		const auto t0 = std::chrono::steady_clock::now();
		GpuBakeDiagnostics diag;
		diag.CacheKey = ComputeBakeCacheKey(snapshot, settings, 1);

		const FlattenedBvh bvh = BuildFlattenedBvh(snapshot);
		diag.BvhNodeCount = static_cast<uint32_t>(bvh.Nodes.size());
		const uint32_t safeTile = std::max<uint32_t>(16, gpuConfig.TileSize);
		const uint32_t tilesPerAxis = (std::max<uint32_t>(1, settings.AtlasResolution) + safeTile - 1) / safeTile;
		diag.TotalTiles = tilesPerAxis * tilesPerAxis;

		// Check VRAM budget and active GPU Compute backend (OpenGL 4.5 / Vulkan Compute).
		const uint64_t estimatedBvhBytes = static_cast<uint64_t>(bvh.Nodes.size()) * sizeof(GpuBvhNodeStd430)
			+ static_cast<uint64_t>(bvh.TriangleIndices.size()) * sizeof(GpuBakeTriStd430);
		const uint64_t estimatedAtlasBytes = static_cast<uint64_t>(settings.AtlasResolution) * settings.AtlasResolution * 16ULL * 2ULL;
		const uint64_t budgetBytes = static_cast<uint64_t>(gpuConfig.MaxVramBudgetMB) * 1024ULL * 1024ULL;
		const bool fitsVram = gpuConfig.MaxVramBudgetMB > 0 && (estimatedBvhBytes + estimatedAtlasBytes) <= budgetBytes;

		LightmapBakeResult res;
		bool gpuDispatched = false;
		std::string gpuReason;

		if (!fitsVram)
		{
			diag.UsedGpuCompute = false;
			diag.FellBackToCpu = true;
			diag.BackendReason = "VRAM budget exceeded; fell back to CPU lightmapper.";
		}
		else
		{
			// Build flat GPU BVH, triangle, light, and UV2 texel buffers and dispatch real GPU Compute Shader.
			std::vector<GpuBvhNodeStd430> gpuNodes;
			std::vector<GpuBakeTriStd430> gpuTris;
			BuildGpuSceneBvhBuffers(snapshot, gpuNodes, gpuTris);

			std::vector<GpuBakeLightStd430> gpuLights;
			gpuLights.reserve(snapshot.Lights.size());
			for (const auto& l : snapshot.Lights)
			{
				GpuBakeLightStd430 gl{};
				gl.PositionType = glm::vec4(l.Position, static_cast<float>(l.Type));
				gl.DirectionRange = glm::vec4(l.Direction, l.Range);
				gl.ColorIntensity = glm::vec4(l.Color, l.Intensity);
				gl.ConeShadow = glm::vec4(l.InnerCos, l.OuterCos, l.CastShadows ? 1.0f : 0.0f, 0.0f);
				gpuLights.push_back(gl);
			}

			std::vector<GpuPackedChart> charts;
			uint32_t pageCount = 0;
			PackChartsForGpu(snapshot, settings, charts, pageCount);

			struct ChartTexelSpan
			{
				std::vector<GpuRasterSample> Grid;
				uint32_t TexelStart = 0;
				uint32_t TexelCount = 0;
			};
			std::vector<ChartTexelSpan> spans(charts.size());
			std::vector<GpuBakeTexelStd430> gpuTexels;
			for (size_t ci = 0; ci < charts.size(); ++ci)
			{
				const auto& ch = charts[ci];
				const auto& inst = snapshot.Instances[ch.InstanceIndex];
				RasterizeChartForGpu(inst, ch.W, ch.H, spans[ci].Grid);
				spans[ci].TexelStart = static_cast<uint32_t>(gpuTexels.size());
				spans[ci].TexelCount = ch.W * ch.H;
				gpuTexels.reserve(gpuTexels.size() + static_cast<size_t>(ch.W) * ch.H);
				for (uint32_t y = 0; y < ch.H; ++y)
				{
					for (uint32_t x = 0; x < ch.W; ++x)
					{
						const auto& pt = spans[ci].Grid[static_cast<size_t>(y) * ch.W + x];
						uint64_t seed = MixHash(settings.Seed, uint64_t(inst.EntityID));
						seed = MixHash(seed, (uint64_t(inst.SubmeshIndex) << 32) | (uint64_t(y) << 16) | x);
						GpuBakeTexelStd430 tx{};
						tx.PosSeedLo = glm::vec4(pt.Position, std::bit_cast<float>(static_cast<uint32_t>(seed & 0xffffffffULL)));
						tx.NormalSeedHi = glm::vec4(pt.Normal, std::bit_cast<float>(static_cast<uint32_t>((seed >> 32) & 0xffffffffULL)));
						tx.GeoNormalValid = glm::vec4(pt.GeoNormal, pt.Valid ? 1.0f : 0.0f);
						gpuTexels.push_back(tx);
					}
				}
			}

			GpuLightmapComputeJob job;
			job.Nodes = &gpuNodes;
			job.Triangles = &gpuTris;
			job.Lights = &gpuLights;
			job.Texels = &gpuTexels;
			job.TileBatchTexels = std::max<uint32_t>(256u, safeTile * safeTile);
			job.CancelFlag = cancelFlag;
			job.Config.Counts = glm::uvec4(
				static_cast<uint32_t>(gpuNodes.size()),
				static_cast<uint32_t>(gpuTris.size()),
				static_cast<uint32_t>(gpuLights.size()),
				static_cast<uint32_t>(gpuTexels.size()));
			job.Config.Params = glm::uvec4(
				std::max(1u, settings.SamplesPerTexel),
				std::clamp(settings.Bounces, 1u, 4u),
				0u, 0u);
			job.Config.SkyColorIntensity = glm::vec4(snapshot.Sky.SkyColor, snapshot.Sky.Intensity);
			job.Config.GroundColorAmbient = glm::vec4(snapshot.Sky.GroundColor, snapshot.Sky.AmbientIntensity);
			job.Config.IndirectPad = glm::vec4(std::max(0.0f, settings.IndirectIntensity), 0.0f, 0.0f, 0.0f);

			std::vector<glm::vec4> gpuRadiance;
			if (!gpuTexels.empty())
			{
#ifdef TC_PLATFORM_WEB
				gpuReason = "GPU Compute shaders are not supported on WebGL2; fell back to CPU.";
#else
				const auto api = RendererAPI::GetAPI();
				if (api == RendererAPI::API::OpenGL)
					gpuDispatched = DispatchOpenGLLightmapCompute(job, gpuRadiance, &gpuReason);
				else if (api == RendererAPI::API::Vulkan)
					gpuDispatched = DispatchVulkanLightmapCompute(job, gpuRadiance, &gpuReason);
				else
					gpuReason = "No active OpenGL/Vulkan compute backend; fell back to CPU.";
#endif
			}
			else
			{
				gpuReason = "No lightmap-receiving texels to dispatch on GPU.";
			}

			if (gpuDispatched && gpuRadiance.size() == gpuTexels.size())
			{
				diag.UsedGpuCompute = true;
				diag.FellBackToCpu = false;
				diag.BackendReason = gpuReason.empty() ? "GPU Compute Shader (BVH tile-batched)" : gpuReason;

				const uint32_t atlasRes = std::clamp(settings.AtlasResolution, 32u, 4096u);
				res.Settings = settings;
				res.SkyHash = snapshot.Sky.Hash;
				res.DirectionalLightsHash = snapshot.DirectionalLightsHash;
				for (const auto& l : snapshot.Lights)
					if (l.Type != 0) res.CachedLocalLights.push_back(l);
				res.Pages.resize(pageCount);
				for (auto& page : res.Pages)
				{
					page.Width = atlasRes;
					page.Height = atlasRes;
					page.Texels.assign(static_cast<size_t>(atlasRes) * atlasRes, glm::vec4(0.0f));
				}
				res.TotalInstances = static_cast<uint32_t>(charts.size());
				res.RebakedInstances = res.TotalInstances;
				res.Instances.reserve(charts.size());

				for (size_t ci = 0; ci < charts.size(); ++ci)
				{
					const auto& ch = charts[ci];
					const auto& inst = snapshot.Instances[ch.InstanceIndex];
					BakedInstanceMapping mapping;
					mapping.EntityID = inst.EntityID;
					mapping.SubmeshIndex = inst.SubmeshIndex;
					mapping.LightmapIndex = static_cast<int32_t>(ch.Page);
					mapping.ScaleOffset = {
						float(ch.W) / float(atlasRes),
						float(ch.H) / float(atlasRes),
						float(ch.X) / float(atlasRes),
						float(ch.Y) / float(atlasRes)
					};
					mapping.BoundsMin = inst.BoundsMin;
					mapping.BoundsMax = inst.BoundsMax;
					mapping.GeometryHash = inst.GeometryHash;
					mapping.MaterialHash = inst.MaterialHash;
					mapping.RectX = ch.X; mapping.RectY = ch.Y;
					mapping.RectW = ch.W; mapping.RectH = ch.H;
					res.Instances.push_back(mapping);

					std::vector<glm::vec4> rectColors(
						gpuRadiance.begin() + spans[ci].TexelStart,
						gpuRadiance.begin() + spans[ci].TexelStart + spans[ci].TexelCount);
					if (settings.FilterAtlas)
						FilterChartGpu(rectColors, spans[ci].Grid, ch.W, ch.H);

					auto& dstPage = res.Pages[ch.Page];
					for (uint32_t y = 0; y < ch.H; ++y)
					{
						for (uint32_t x = 0; x < ch.W; ++x)
						{
							dstPage.Texels[static_cast<size_t>(ch.Y + y) * atlasRes + static_cast<size_t>(ch.X + x)] =
								rectColors[static_cast<size_t>(y) * ch.W + x];
						}
					}
				}
				for (auto& page : res.Pages)
				{
					DilatePageGpu(page, std::max(1u, settings.ChartPadding));
					if (settings.GenerateMipmaps)
						BuildMipChainGpu(page);
				}
				res.Succeeded = true;
			}
			else
			{
				diag.UsedGpuCompute = false;
				diag.FellBackToCpu = true;
				diag.BackendReason = gpuReason.empty()
					? "GPU compute unavailable; fell back to CPU lightmapper."
					: gpuReason;
			}
		}

		if (!gpuDispatched)
		{
			if (!gpuConfig.AllowCpuFallback)
			{
				res.Succeeded = false;
				res.Error = diag.BackendReason;
			}
			else
			{
				res = LightmapBaker::Bake(snapshot, settings, progress, cancelFlag);
			}
		}

		// Sanitize any non-finite texels so GPU/CPU outputs never emit NaN/Inf.
		for (auto& page : res.Pages)
		{
			for (auto& texel : page.Texels)
			{
				if (!std::isfinite(texel.r) || !std::isfinite(texel.g) || !std::isfinite(texel.b) || !std::isfinite(texel.a))
				{
					texel = glm::vec4(0.0f, 0.0f, 0.0f, 0.0f);
					diag.NanTexelsFixed++;
				}
			}
		}

		const auto t1 = std::chrono::steady_clock::now();
		diag.TotalMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
		if (outDiagnostics) *outDiagnostics = diag;
		return res;
	}

	double GpuLightmapper::ComputeNormalizedRmse(
		const LightmapBakeResult& referenceCpu,
		const LightmapBakeResult& candidate,
		uint32_t* outValidTexels,
		uint32_t* outNanCount)
	{
		double sumSqErr = 0.0;
		double sumSqRef = 0.0;
		uint32_t validCount = 0;
		uint32_t nanCount = 0;

		const size_t pages = std::min(referenceCpu.Pages.size(), candidate.Pages.size());
		for (size_t p = 0; p < pages; ++p)
		{
			const auto& a = referenceCpu.Pages[p].Texels;
			const auto& b = candidate.Pages[p].Texels;
			const size_t n = std::min(a.size(), b.size());
			for (size_t i = 0; i < n; ++i)
			{
				if (!std::isfinite(b[i].r) || !std::isfinite(b[i].g) || !std::isfinite(b[i].b))
				{
					nanCount++;
					continue;
				}
				if (a[i].a < 0.5f)
					continue;
				validCount++;
				for (int c = 0; c < 3; ++c)
				{
					const double diff = static_cast<double>(b[i][c]) - static_cast<double>(a[i][c]);
					sumSqErr += diff * diff;
					sumSqRef += static_cast<double>(a[i][c]) * static_cast<double>(a[i][c]);
				}
			}
		}
		if (outValidTexels) *outValidTexels = validCount;
		if (outNanCount) *outNanCount = nanCount;
		if (validCount == 0)
			return 0.0;
		const double rmse = std::sqrt(sumSqErr / (static_cast<double>(validCount) * 3.0));
		const double refRms = std::sqrt(sumSqRef / (static_cast<double>(validCount) * 3.0));
		return refRms > 1e-6 ? (rmse / refRms) : rmse;
	}

	// ---- AsyncLightmapBakeJob ----

	AsyncLightmapBakeJob::~AsyncLightmapBakeJob()
	{
		RequestCancel();
		if (m_Future.valid())
			m_Future.wait();
	}

	bool AsyncLightmapBakeJob::Start(
		Scene& scene,
		uint64_t sceneVersion,
		const LightmapBakeSettings& settings,
		bool useGpu,
		bool incremental,
		const LightmapBakeResult* previousResult)
	{
		if (m_Running.load())
			return false;
		m_CancelRequested.store(false);
		m_Progress.store(0.0f);
		{
			std::lock_guard lock(m_StageMutex);
			m_Stage = "Capturing scene snapshot";
		}
		BakeSceneSnapshot snap = LightmapBaker::CaptureSnapshot(scene);
		m_CapturedSceneVersion = sceneVersion;
		LightmapBakeResult prevCopy;
		const bool hasPrev = incremental && previousResult && previousResult->Succeeded;
		if (hasPrev) prevCopy = *previousResult;

		m_Running.store(true);
		m_Future = std::async(std::launch::async, [this, snap = std::move(snap), settings, useGpu, hasPrev, prevCopy = std::move(prevCopy)]() mutable {
			auto cb = [this](float p, const char* st) -> bool {
				m_Progress.store(p);
				{
					std::lock_guard lock(m_StageMutex);
					m_Stage = st ? st : "";
				}
				return !m_CancelRequested.load();
			};
			LightmapBakeResult res;
			if (useGpu)
			{
				GpuLightmapperConfig cfg;
				res = GpuLightmapper::Bake(snap, settings, cfg, &m_LastDiag, cb, &m_CancelRequested);
			}
			else if (hasPrev)
			{
				res = LightmapBaker::BakeIncremental(snap, prevCopy, settings, cb, &m_CancelRequested);
			}
			else
			{
				res = LightmapBaker::Bake(snap, settings, cb, &m_CancelRequested);
			}
			m_Progress.store(1.0f);
			m_Running.store(false);
			return res;
		});
		return true;
	}

	void AsyncLightmapBakeJob::RequestCancel()
	{
		m_CancelRequested.store(true);
	}

	std::string AsyncLightmapBakeJob::GetStage() const
	{
		std::lock_guard lock(m_StageMutex);
		return m_Stage;
	}

	bool AsyncLightmapBakeJob::PollCompleted(uint64_t currentSceneVersion, LightmapBakeResult& outResult,
		bool& outVersionMatched, GpuBakeDiagnostics* outGpuDiag)
	{
		if (!m_Future.valid())
			return false;
		if (m_Future.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
			return false;
		outResult = m_Future.get();
		outVersionMatched = (currentSceneVersion == m_CapturedSceneVersion);
		if (outGpuDiag) *outGpuDiag = m_LastDiag;
		return true;
	}

	// ---- LightmapDeliveryBundle ----

	std::filesystem::path LightmapDeliveryBundle::GetDefaultBundlePath(const std::filesystem::path& scenePath)
	{
		std::filesystem::path p = scenePath;
		p.replace_extension(".tclm");
		return p;
	}

	bool LightmapDeliveryBundle::RestoreForScene(Scene& scene, const std::filesystem::path& bundlePath,
		std::string* outError, bool uploadGpuTextures)
	{
		LightmapBakeResult loaded;
		std::string err;
		if (!LightmapBaker::LoadLightmapBundle(bundlePath, loaded, err))
		{
			if (outError) *outError = err;
			return false;
		}
		if (!loaded.Succeeded)
		{
			if (outError) *outError = "Loaded lightmap bundle is marked unsuccessful.";
			return false;
		}
		if (uploadGpuTextures)
		{
			LightmapBaker::ApplyBakeResultToScene(scene, loaded);
		}
		else
		{
			for (const auto& inst : loaded.Instances)
			{
				if (inst.SubmeshIndex != 0) continue;
				Entity entity = scene.FindEntityByUUID(inst.EntityID);
				if (!entity) continue;
				if (entity.HasComponent<MeshComponent>())
				{
					auto& mc = entity.GetComponent<MeshComponent>();
					mc.ReceiveLightmap = true;
					mc.LightmapIndex = inst.LightmapIndex;
					mc.LightmapScaleOffset = inst.ScaleOffset;
				}
				else if (entity.HasComponent<Terrain>())
				{
					auto& tc = entity.GetComponent<Terrain>();
					tc.ReceiveLightmap = true;
					tc.LightmapIndex = inst.LightmapIndex;
					tc.LightmapScaleOffset = inst.ScaleOffset;
				}
			}
		}
		return true;
	}

} // namespace TomCat
