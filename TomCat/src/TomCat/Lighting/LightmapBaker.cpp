#include "tcpch.h"
#include "LightmapBaker.h"

#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Asset/MeshArtifact.h"
#include "TomCat/Renderer/MaterialCache.h"
#include "TomCat/Renderer/Mesh.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/TerrainSurfaceData.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <fstream>
#include <limits>
#include <numeric>
#include <thread>
#include <unordered_map>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_inverse.hpp>

namespace TomCat {

	namespace {

		constexpr float kPi = 3.14159265358979323846f;
		constexpr float kInvPi = 1.0f / kPi;
		constexpr float kTwoPi = 2.0f * kPi;
		constexpr std::array<uint8_t, 4> kBundleMagic = { 'T', 'C', 'L', 'M' };
		constexpr uint32_t kBundleVersion = 1;

		// Real Spherical Harmonics basis constants (L0, L1, L2)
		constexpr float kSH0 = 0.2820947918f; // 0.5 * sqrt(1/pi)
		constexpr float kSH1 = 0.4886025119f; // sqrt(3/(4*pi))
		constexpr float kSH2_0 = 1.0925484306f; // 0.5 * sqrt(15/pi)
		constexpr float kSH2_1 = 0.3153915653f; // 0.25 * sqrt(5/pi)
		constexpr float kSH2_2 = 0.5462742153f; // 0.25 * sqrt(15/pi)

		std::array<float, 9> EvalSHBasis(const glm::vec3& d)
		{
			return {
				kSH0,
				kSH1 * d.y,
				kSH1 * d.z,
				kSH1 * d.x,
				kSH2_0 * d.x * d.y,
				kSH2_0 * d.y * d.z,
				kSH2_1 * (3.0f * d.z * d.z - 1.0f),
				kSH2_0 * d.x * d.z,
				kSH2_2 * (d.x * d.x - d.y * d.y)
			};
		}

		// Deterministic hash & PRNG (SplitMix64 + PCG-style mix)
		uint64_t HashMix(uint64_t h, uint64_t v)
		{
			h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
			return h;
		}

		uint64_t HashFloat(uint64_t h, float v)
		{
			const float normalized = (v == 0.0f) ? 0.0f : v;
			return HashMix(h, static_cast<uint64_t>(std::bit_cast<uint32_t>(normalized)));
		}

		uint64_t HashVec3(uint64_t h, const glm::vec3& v)
		{
			h = HashFloat(h, v.x);
			h = HashFloat(h, v.y);
			return HashFloat(h, v.z);
		}

		struct DeterministicRng
		{
			uint64_t State = 0;
			explicit DeterministicRng(uint64_t seed) : State(seed ? seed : 0x853c49e6748fea9bULL) {}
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

		glm::vec3 SampleCosineHemisphere(const glm::vec3& normal, float u1, float u2)
		{
			const float r = std::sqrt(std::max(0.0f, u1));
			const float phi = kTwoPi * u2;
			const float x = r * std::cos(phi);
			const float y = r * std::sin(phi);
			const float z = std::sqrt(std::max(0.0f, 1.0f - u1));
			const glm::vec3 up = std::abs(normal.y) < 0.999f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
			const glm::vec3 tangent = glm::normalize(glm::cross(up, normal));
			const glm::vec3 bitangent = glm::cross(normal, tangent);
			return glm::normalize(tangent * x + bitangent * y + normal * z);
		}

		glm::vec3 SampleUniformSphere(float u1, float u2)
		{
			const float z = 1.0f - 2.0f * u1;
			const float r = std::sqrt(std::max(0.0f, 1.0f - z * z));
			const float phi = kTwoPi * u2;
			return { r * std::cos(phi), z, r * std::sin(phi) };
		}

		glm::vec3 EvaluateSky(const BakeSky& sky, const glm::vec3& dir)
		{
			const float t = glm::clamp(dir.y * 0.5f + 0.5f, 0.0f, 1.0f);
			const glm::vec3 grad = glm::mix(sky.GroundColor, sky.SkyColor, glm::smoothstep(0.0f, 1.0f, t));
			return grad * std::max(0.0f, sky.Intensity) * std::max(0.0f, sky.AmbientIntensity);
		}

		struct BVHTriangle
		{
			glm::vec3 P0, E1, E2;
			glm::vec3 N0, N1, N2;
			glm::vec3 GeoNormal;
			glm::vec3 Centroid;
			glm::vec3 BoundsMin, BoundsMax;
			uint32_t InstanceIndex = 0;
			bool DoubleSided = false;
		};

		struct BVHNode
		{
			glm::vec3 BoundsMin{ 0.0f };
			glm::vec3 BoundsMax{ 0.0f };
			uint32_t LeftFirst = 0;
			uint32_t Count = 0;
		};

		struct RayHit
		{
			float Distance = std::numeric_limits<float>::max();
			uint32_t TriIndex = UINT32_MAX;
			float U = 0.0f, V = 0.0f;
			glm::vec3 Normal{ 0.0f, 1.0f, 0.0f };
		};

		class StaticBVH
		{
		public:
			void Build(const BakeSceneSnapshot& snapshot)
			{
				m_Triangles.clear();
				m_Indices.clear();
				m_Nodes.clear();
				for (uint32_t instIdx = 0; instIdx < snapshot.Instances.size(); ++instIdx) {
					const auto& inst = snapshot.Instances[instIdx];
					if (!inst.ContributeGI) continue;
					for (size_t i = 0; i + 2 < inst.Indices.size(); i += 3) {
						const uint32_t i0 = inst.Indices[i];
						const uint32_t i1 = inst.Indices[i + 1];
						const uint32_t i2 = inst.Indices[i + 2];
						if (i0 >= inst.Vertices.size() || i1 >= inst.Vertices.size() || i2 >= inst.Vertices.size())
							continue;
						const auto& v0 = inst.Vertices[i0];
						const auto& v1 = inst.Vertices[i1];
						const auto& v2 = inst.Vertices[i2];
						const glm::vec3 e1 = v1.Position - v0.Position;
						const glm::vec3 e2 = v2.Position - v0.Position;
						const glm::vec3 crossP = glm::cross(e1, e2);
						const float len2 = glm::dot(crossP, crossP);
						if (!std::isfinite(len2) || len2 <= 1e-14f)
							continue;
						BVHTriangle tri;
						tri.P0 = v0.Position;
						tri.E1 = e1;
						tri.E2 = e2;
						tri.N0 = v0.Normal;
						tri.N1 = v1.Normal;
						tri.N2 = v2.Normal;
						tri.GeoNormal = crossP / std::sqrt(len2);
						tri.Centroid = (v0.Position + v1.Position + v2.Position) * (1.0f / 3.0f);
						tri.BoundsMin = glm::min(v0.Position, glm::min(v1.Position, v2.Position));
						tri.BoundsMax = glm::max(v0.Position, glm::max(v1.Position, v2.Position));
						tri.InstanceIndex = instIdx;
						tri.DoubleSided = inst.DoubleSided;
						m_Triangles.push_back(tri);
					}
				}
				if (m_Triangles.empty()) return;
				m_Indices.resize(m_Triangles.size());
				std::iota(m_Indices.begin(), m_Indices.end(), 0u);
				m_Nodes.reserve(m_Triangles.size() * 2);
				m_Nodes.push_back({});
				BuildNode(0, 0, static_cast<uint32_t>(m_Triangles.size()));
			}

			bool Intersect(const glm::vec3& origin, const glm::vec3& dir, float tMin, float tMax, RayHit& hit) const
			{
				if (m_Nodes.empty()) return false;
				const glm::vec3 invDir{
					std::abs(dir.x) > 1e-12f ? 1.0f / dir.x : 1e12f,
					std::abs(dir.y) > 1e-12f ? 1.0f / dir.y : 1e12f,
					std::abs(dir.z) > 1e-12f ? 1.0f / dir.z : 1e12f
				};
				hit.Distance = tMax;
				hit.TriIndex = UINT32_MAX;
				uint32_t stack[64];
				int sp = 0;
				stack[sp++] = 0;
				while (sp > 0) {
					const BVHNode& node = m_Nodes[stack[--sp]];
					if (!IntersectAABB(node.BoundsMin, node.BoundsMax, origin, invDir, tMin, hit.Distance))
						continue;
					if (node.Count > 0) {
						for (uint32_t i = 0; i < node.Count; ++i) {
							const uint32_t triIdx = m_Indices[node.LeftFirst + i];
							const auto& tri = m_Triangles[triIdx];
							float t = 0.0f, u = 0.0f, v = 0.0f;
							if (IntersectTri(tri, origin, dir, tMin, hit.Distance, t, u, v)) {
								hit.Distance = t;
								hit.TriIndex = triIdx;
								hit.U = u;
								hit.V = v;
								glm::vec3 n = (1.0f - u - v) * tri.N0 + u * tri.N1 + v * tri.N2;
								const float n2 = glm::dot(n, n);
								n = n2 > 1e-10f ? n / std::sqrt(n2) : tri.GeoNormal;
								if (glm::dot(n, dir) > 0.0f) n = -n;
								hit.Normal = n;
							}
						}
					} else {
						if (sp + 2 <= 64) {
							stack[sp++] = node.LeftFirst;
							stack[sp++] = node.LeftFirst + 1;
						}
					}
				}
				return hit.TriIndex != UINT32_MAX;
			}

			bool AnyHit(const glm::vec3& origin, const glm::vec3& dir, float tMin, float tMax) const
			{
				if (m_Nodes.empty()) return false;
				const glm::vec3 invDir{
					std::abs(dir.x) > 1e-12f ? 1.0f / dir.x : 1e12f,
					std::abs(dir.y) > 1e-12f ? 1.0f / dir.y : 1e12f,
					std::abs(dir.z) > 1e-12f ? 1.0f / dir.z : 1e12f
				};
				uint32_t stack[64];
				int sp = 0;
				stack[sp++] = 0;
				while (sp > 0) {
					const BVHNode& node = m_Nodes[stack[--sp]];
					if (!IntersectAABB(node.BoundsMin, node.BoundsMax, origin, invDir, tMin, tMax))
						continue;
					if (node.Count > 0) {
						for (uint32_t i = 0; i < node.Count; ++i) {
							const auto& tri = m_Triangles[m_Indices[node.LeftFirst + i]];
							float t = 0.0f, u = 0.0f, v = 0.0f;
							if (IntersectTri(tri, origin, dir, tMin, tMax, t, u, v))
								return true;
						}
					} else if (sp + 2 <= 64) {
						stack[sp++] = node.LeftFirst;
						stack[sp++] = node.LeftFirst + 1;
					}
				}
				return false;
			}

			const BVHTriangle& GetTriangle(uint32_t index) const { return m_Triangles[index]; }

		private:
			static bool IntersectAABB(const glm::vec3& bMin, const glm::vec3& bMax,
				const glm::vec3& origin, const glm::vec3& invDir, float tMin, float tMax)
			{
				const glm::vec3 t0 = (bMin - origin) * invDir;
				const glm::vec3 t1 = (bMax - origin) * invDir;
				const glm::vec3 lo = glm::min(t0, t1);
				const glm::vec3 hi = glm::max(t0, t1);
				const float enter = std::max(tMin, std::max(lo.x, std::max(lo.y, lo.z)));
				const float exit = std::min(tMax, std::min(hi.x, std::min(hi.y, hi.z)));
				return enter <= exit;
			}

			static bool IntersectTri(const BVHTriangle& tri, const glm::vec3& origin, const glm::vec3& dir,
				float tMin, float tMax, float& outT, float& outU, float& outV)
			{
				const glm::vec3 p = glm::cross(dir, tri.E2);
				const float det = glm::dot(tri.E1, p);
				if (std::abs(det) < 1e-10f) return false;
				const float invDet = 1.0f / det;
				const glm::vec3 s = origin - tri.P0;
				const float u = glm::dot(s, p) * invDet;
				if (u < 0.0f || u > 1.0f) return false;
				const glm::vec3 q = glm::cross(s, tri.E1);
				const float v = glm::dot(dir, q) * invDet;
				if (v < 0.0f || u + v > 1.0f) return false;
				const float t = glm::dot(tri.E2, q) * invDet;
				if (t < tMin || t >= tMax) return false;
				outT = t; outU = u; outV = v;
				return true;
			}

			void BuildNode(uint32_t nodeIdx, uint32_t first, uint32_t count)
			{
				glm::vec3 bMin(1e30f), bMax(-1e30f);
				glm::vec3 cMin(1e30f), cMax(-1e30f);
				for (uint32_t i = 0; i < count; ++i) {
					const auto& tri = m_Triangles[m_Indices[first + i]];
					bMin = glm::min(bMin, tri.BoundsMin);
					bMax = glm::max(bMax, tri.BoundsMax);
					cMin = glm::min(cMin, tri.Centroid);
					cMax = glm::max(cMax, tri.Centroid);
				}
				m_Nodes[nodeIdx].BoundsMin = bMin;
				m_Nodes[nodeIdx].BoundsMax = bMax;
				if (count <= 4) {
					m_Nodes[nodeIdx].LeftFirst = first;
					m_Nodes[nodeIdx].Count = count;
					return;
				}
				const glm::vec3 extent = cMax - cMin;
				int axis = 0;
				if (extent.y > extent.x && extent.y >= extent.z) axis = 1;
				else if (extent.z > extent.x && extent.z > extent.y) axis = 2;
				if (extent[axis] <= 1e-6f) {
					m_Nodes[nodeIdx].LeftFirst = first;
					m_Nodes[nodeIdx].Count = count;
					return;
				}
				const uint32_t mid = first + count / 2;
				std::nth_element(m_Indices.begin() + first, m_Indices.begin() + mid, m_Indices.begin() + first + count,
					[&](uint32_t a, uint32_t b) { return m_Triangles[a].Centroid[axis] < m_Triangles[b].Centroid[axis]; });
				const uint32_t leftIdx = static_cast<uint32_t>(m_Nodes.size());
				m_Nodes.push_back({});
				m_Nodes.push_back({});
				m_Nodes[nodeIdx].LeftFirst = leftIdx;
				m_Nodes[nodeIdx].Count = 0;
				BuildNode(leftIdx, first, mid - first);
				BuildNode(leftIdx + 1, mid, first + count - mid);
			}

			std::vector<BVHTriangle> m_Triangles;
			std::vector<uint32_t> m_Indices;
			std::vector<BVHNode> m_Nodes;
		};

		// Evaluate direct diffuse outgoing radiance at a hit surface (L_o = (albedo/PI) * (1-metal) * sum(L_i * nl * vis)).
		glm::vec3 EvaluateDirectOutgoingRadiance(
			const BakeSceneSnapshot& snapshot,
			const StaticBVH& bvh,
			const glm::vec3& pos,
			const glm::vec3& normal,
			const glm::vec3& albedo,
			float metallic)
		{
			const glm::vec3 diffuseBRDF = albedo * ((1.0f - glm::clamp(metallic, 0.0f, 1.0f)) * kInvPi);
			glm::vec3 total(0.0f);
			const glm::vec3 rayOrigin = pos + normal * 1e-3f;
			for (const auto& light : snapshot.Lights) {
				if (light.Intensity <= 0.0f) continue;
				glm::vec3 l(0.0f);
				float atten = 1.0f;
				float maxDist = 1e6f;
				if (light.Type == 0) {
					l = -light.Direction;
				} else {
					const glm::vec3 delta = light.Position - pos;
					const float d2 = glm::dot(delta, delta);
					const float r2 = light.Range * light.Range;
					if (d2 >= r2 || d2 <= 1e-8f) continue;
					const float dist = std::sqrt(d2);
					l = delta / dist;
					maxDist = dist - 2e-3f;
					const float x = d2 / r2;
					const float fade = 1.0f - x * x;
					atten = (fade * fade) / std::max(d2, 0.01f);
					if (light.Type == 2) {
						const float sc = glm::dot(-l, light.Direction);
						if (sc <= light.OuterCos) continue;
						atten *= glm::smoothstep(light.OuterCos, light.InnerCos, sc);
					}
				}
				const float nl = glm::dot(normal, l);
				if (nl <= 0.0f) continue;
				if (light.CastShadows && maxDist > 1e-3f && bvh.AnyHit(rayOrigin, l, 1e-3f, maxDist))
					continue;
				total += diffuseBRDF * light.Color * (light.Intensity * atten * nl);
			}
			return total;
		}

		glm::vec3 TraceIndirectRay(
			const BakeSceneSnapshot& snapshot,
			const StaticBVH& bvh,
			const glm::vec3& startOrigin,
			const glm::vec3& startDir,
			uint32_t maxBounces,
			DeterministicRng& rng)
		{
			glm::vec3 radiance(0.0f);
			glm::vec3 throughput(1.0f);
			glm::vec3 origin = startOrigin;
			glm::vec3 dir = startDir;

			for (uint32_t bounce = 0; bounce < maxBounces; ++bounce) {
				RayHit hit;
				if (!bvh.Intersect(origin, dir, 1e-3f, 1e5f, hit)) {
					radiance += throughput * EvaluateSky(snapshot.Sky, dir);
					break;
				}
				const auto& tri = bvh.GetTriangle(hit.TriIndex);
				const auto& inst = snapshot.Instances[tri.InstanceIndex];
				const glm::vec3 hitPos = origin + dir * hit.Distance;
				radiance += throughput * inst.Emission;
				radiance += throughput * EvaluateDirectOutgoingRadiance(
					snapshot, bvh, hitPos, hit.Normal, inst.Albedo, inst.Metallic);
				if (bounce + 1 >= maxBounces)
					break;
				const glm::vec3 bounceAlbedo = inst.Albedo * (1.0f - glm::clamp(inst.Metallic, 0.0f, 1.0f));
				if (std::max({ bounceAlbedo.r, bounceAlbedo.g, bounceAlbedo.b }) <= 1e-4f)
					break;
				throughput *= bounceAlbedo;
				origin = hitPos + hit.Normal * 1e-3f;
				dir = SampleCosineHemisphere(hit.Normal, rng.NextFloat(), rng.NextFloat());
			}
			return radiance;
		}

		struct PackedChart
		{
			uint32_t InstanceIndex = 0;
			uint32_t Page = 0;
			uint32_t X = 0, Y = 0, W = 0, H = 0;
		};

		bool PackAtlasCharts(
			const BakeSceneSnapshot& snapshot,
			const LightmapBakeSettings& settings,
			std::vector<PackedChart>& outCharts,
			uint32_t& outPageCount)
		{
			outCharts.clear();
			outPageCount = 0;
			const uint32_t atlasRes = std::clamp(settings.AtlasResolution, 32u, 4096u);
			const uint32_t pad = std::min(settings.ChartPadding, atlasRes / 8u);
			const uint32_t maxChartSide = atlasRes > pad * 2 ? atlasRes - pad * 2 : atlasRes;
			const uint32_t minChartSide = std::clamp(settings.MinChartSize, 4u, maxChartSide);

			struct Request { uint32_t InstIdx; uint32_t Side; };
			std::vector<Request> requests;
			for (uint32_t i = 0; i < snapshot.Instances.size(); ++i) {
				const auto& inst = snapshot.Instances[i];
				if (!inst.ReceiveLightmap || inst.Indices.empty()) continue;
				const float approxSide = std::sqrt(std::max(inst.SurfaceArea, 0.01f)) * std::max(0.25f, settings.TexelsPerUnit);
				const uint32_t side = std::clamp(static_cast<uint32_t>(std::ceil(approxSide)), minChartSide, maxChartSide);
				requests.push_back({ i, side });
			}
			if (requests.empty()) return true;

			// Deterministic sort by size descending, then entity/submesh identity.
			std::sort(requests.begin(), requests.end(), [&](const Request& a, const Request& b) {
				if (a.Side != b.Side) return a.Side > b.Side;
				const auto& ia = snapshot.Instances[a.InstIdx];
				const auto& ib = snapshot.Instances[b.InstIdx];
				if (uint64_t(ia.EntityID) != uint64_t(ib.EntityID))
					return uint64_t(ia.EntityID) < uint64_t(ib.EntityID);
				return ia.SubmeshIndex < ib.SubmeshIndex;
			});

			uint32_t page = 0;
			uint32_t curX = pad, curY = pad, rowH = 0;
			for (const auto& req : requests) {
				if (curX + req.Side + pad > atlasRes) {
					curX = pad;
					curY += rowH + pad;
					rowH = 0;
				}
				if (curY + req.Side + pad > atlasRes) {
					++page;
					curX = pad;
					curY = pad;
					rowH = 0;
				}
				outCharts.push_back({ req.InstIdx, page, curX, curY, req.Side, req.Side });
				curX += req.Side + pad;
				rowH = std::max(rowH, req.Side);
			}
			outPageCount = page + 1;
			return true;
		}

		struct TexelSamplePoint
		{
			glm::vec3 Position{ 0.0f };
			glm::vec3 Normal{ 0.0f, 1.0f, 0.0f };
			glm::vec3 GeoNormal{ 0.0f, 1.0f, 0.0f };
			bool Valid = false;
		};

		void RasterizeInstanceTexels(
			const BakeInstance& inst,
			uint32_t rectW,
			uint32_t rectH,
			std::vector<TexelSamplePoint>& outGrid)
		{
			outGrid.assign(size_t(rectW) * rectH, {});
			constexpr std::array<glm::vec2, 5> kOffsets = {
				glm::vec2(0.5f, 0.5f),
				glm::vec2(0.25f, 0.25f),
				glm::vec2(0.75f, 0.25f),
				glm::vec2(0.25f, 0.75f),
				glm::vec2(0.75f, 0.75f)
			};

			for (size_t i = 0; i + 2 < inst.Indices.size(); i += 3) {
				const auto& v0 = inst.Vertices[inst.Indices[i]];
				const auto& v1 = inst.Vertices[inst.Indices[i + 1]];
				const auto& v2 = inst.Vertices[inst.Indices[i + 2]];
				const glm::vec2 uv0 = v0.UV2 * glm::vec2(float(rectW), float(rectH));
				const glm::vec2 uv1 = v1.UV2 * glm::vec2(float(rectW), float(rectH));
				const glm::vec2 uv2 = v2.UV2 * glm::vec2(float(rectW), float(rectH));

				const float area2 = (uv1.x - uv0.x) * (uv2.y - uv0.y) - (uv2.x - uv0.x) * (uv1.y - uv0.y);
				if (!std::isfinite(area2) || std::abs(area2) < 1e-8f)
					continue;
				const float invArea2 = 1.0f / area2;

				const glm::vec3 geoCross = glm::cross(v1.Position - v0.Position, v2.Position - v0.Position);
				const float geoLen = glm::length(geoCross);
				const glm::vec3 geoNormal = geoLen > 1e-7f ? geoCross / geoLen : v0.Normal;

				const int minX = std::clamp(int(std::floor(std::min({ uv0.x, uv1.x, uv2.x }))), 0, int(rectW) - 1);
				const int maxX = std::clamp(int(std::ceil(std::max({ uv0.x, uv1.x, uv2.x }))), 0, int(rectW) - 1);
				const int minY = std::clamp(int(std::floor(std::min({ uv0.y, uv1.y, uv2.y }))), 0, int(rectH) - 1);
				const int maxY = std::clamp(int(std::ceil(std::max({ uv0.y, uv1.y, uv2.y }))), 0, int(rectH) - 1);

				for (int y = minY; y <= maxY; ++y) {
					for (int x = minX; x <= maxX; ++x) {
						auto& cell = outGrid[size_t(y) * rectW + size_t(x)];
						if (cell.Valid) continue;
						for (const auto& off : kOffsets) {
							const float px = float(x) + off.x;
							const float py = float(y) + off.y;
							const float w0 = ((uv1.x - px) * (uv2.y - py) - (uv2.x - px) * (uv1.y - py)) * invArea2;
							const float w1 = ((uv2.x - px) * (uv0.y - py) - (uv0.x - px) * (uv2.y - py)) * invArea2;
							const float w2 = 1.0f - w0 - w1;
							if (w0 >= -1e-4f && w1 >= -1e-4f && w2 >= -1e-4f) {
								const float cw0 = std::max(0.0f, w0);
								const float cw1 = std::max(0.0f, w1);
								const float cw2 = std::max(0.0f, w2);
								const float sum = std::max(1e-6f, cw0 + cw1 + cw2);
								const float bw0 = cw0 / sum, bw1 = cw1 / sum, bw2 = cw2 / sum;
								cell.Position = bw0 * v0.Position + bw1 * v1.Position + bw2 * v2.Position;
								glm::vec3 n = bw0 * v0.Normal + bw1 * v1.Normal + bw2 * v2.Normal;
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

		// Chart-aware bilateral filter strictly inside one instance's rect.
		void FilterChartRect(
			std::vector<glm::vec4>& rectColors,
			const std::vector<TexelSamplePoint>& grid,
			uint32_t w,
			uint32_t h)
		{
			std::vector<glm::vec4> filtered = rectColors;
			for (uint32_t y = 0; y < h; ++y) {
				for (uint32_t x = 0; x < w; ++x) {
					const size_t idx = size_t(y) * w + x;
					if (!grid[idx].Valid) continue;
					const glm::vec3 n0 = grid[idx].Normal;
					glm::vec3 sum(0.0f);
					float weightSum = 0.0f;
					for (int dy = -1; dy <= 1; ++dy) {
						const int ny = int(y) + dy;
						if (ny < 0 || ny >= int(h)) continue;
						for (int dx = -1; dx <= 1; ++dx) {
							const int nx = int(x) + dx;
							if (nx < 0 || nx >= int(w)) continue;
							const size_t nIdx = size_t(ny) * w + size_t(nx);
							if (!grid[nIdx].Valid) continue;
							const float nDot = glm::dot(n0, grid[nIdx].Normal);
							if (nDot < 0.7f) continue;
							const float spatial = (dx == 0 && dy == 0) ? 1.0f : ((dx == 0 || dy == 0) ? 0.5f : 0.25f);
							const float wt = spatial * nDot * nDot;
							sum += glm::vec3(rectColors[nIdx]) * wt;
							weightSum += wt;
						}
					}
					if (weightSum > 1e-5f)
						filtered[idx] = glm::vec4(sum / weightSum, 1.0f);
				}
			}
			rectColors.swap(filtered);
		}

		// Edge dilation into gutter padding around valid chart texels.
		void DilatePage(LightmapAtlasPage& page, uint32_t iterations)
		{
			if (page.Width == 0 || page.Height == 0) return;
			std::vector<glm::vec4> scratch = page.Texels;
			for (uint32_t iter = 0; iter < iterations; ++iter) {
				bool changed = false;
				for (uint32_t y = 0; y < page.Height; ++y) {
					for (uint32_t x = 0; x < page.Width; ++x) {
						const size_t idx = size_t(y) * page.Width + x;
						if (page.Texels[idx].a > 0.5f) {
							scratch[idx] = page.Texels[idx];
							continue;
						}
						glm::vec3 sum(0.0f);
						float count = 0.0f;
						for (int dy = -1; dy <= 1; ++dy) {
							const int ny = int(y) + dy;
							if (ny < 0 || ny >= int(page.Height)) continue;
							for (int dx = -1; dx <= 1; ++dx) {
								if (dx == 0 && dy == 0) continue;
								const int nx = int(x) + dx;
								if (nx < 0 || nx >= int(page.Width)) continue;
								const auto& nb = page.Texels[size_t(ny) * page.Width + size_t(nx)];
								if (nb.a > 0.5f) {
									sum += glm::vec3(nb);
									count += 1.0f;
								}
							}
						}
						if (count > 0.0f) {
							scratch[idx] = glm::vec4(sum / count, 1.0f);
							changed = true;
						}
					}
				}
				page.Texels.swap(scratch);
				if (!changed) break;
			}
		}

		void BuildPageMipChain(LightmapAtlasPage& page)
		{
			page.MipChain.clear();
			uint32_t w = page.Width, h = page.Height;
			const std::vector<glm::vec4>* prev = &page.Texels;
			while (w > 1 || h > 1) {
				const uint32_t nw = std::max(1u, w / 2u);
				const uint32_t nh = std::max(1u, h / 2u);
				std::vector<glm::vec4> mip(size_t(nw) * nh, glm::vec4(0.0f));
				for (uint32_t y = 0; y < nh; ++y) {
					for (uint32_t x = 0; x < nw; ++x) {
						glm::vec3 validSum(0.0f);
						float validCount = 0.0f;
						glm::vec3 allSum(0.0f);
						float allCount = 0.0f;
						for (uint32_t dy = 0; dy < 2; ++dy) {
							const uint32_t sy = std::min(h - 1, y * 2 + dy);
							for (uint32_t dx = 0; dx < 2; ++dx) {
								const uint32_t sx = std::min(w - 1, x * 2 + dx);
								const auto& src = (*prev)[size_t(sy) * w + sx];
								allSum += glm::vec3(src);
								allCount += 1.0f;
								if (src.a > 0.5f) {
									validSum += glm::vec3(src);
									validCount += 1.0f;
								}
							}
						}
						if (validCount > 0.0f)
							mip[size_t(y) * nw + x] = glm::vec4(validSum / validCount, 1.0f);
						else
							mip[size_t(y) * nw + x] = glm::vec4(allSum / std::max(1.0f, allCount), 0.0f);
					}
				}
				page.MipChain.push_back(std::move(mip));
				prev = &page.MipChain.back();
				w = nw; h = nh;
			}
		}

		bool AABBIntersects(const glm::vec3& aMin, const glm::vec3& aMax,
			const glm::vec3& bMin, const glm::vec3& bMax)
		{
			return aMin.x <= bMax.x && aMax.x >= bMin.x
				&& aMin.y <= bMax.y && aMax.y >= bMin.y
				&& aMin.z <= bMax.z && aMax.z >= bMin.z;
		}

		struct InstanceKey
		{
			uint64_t Entity = 0;
			uint32_t Submesh = 0;
			bool operator==(const InstanceKey&) const = default;
		};

		struct InstanceKeyHash
		{
			size_t operator()(const InstanceKey& k) const noexcept
			{
				return static_cast<size_t>(HashMix(k.Entity, k.Submesh));
			}
		};

		void AppendU32(std::vector<uint8_t>& out, uint32_t v)
		{
			for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
		}
		void AppendU64(std::vector<uint8_t>& out, uint64_t v)
		{
			for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
		}
		void AppendFloat(std::vector<uint8_t>& out, float v)
		{
			AppendU32(out, std::bit_cast<uint32_t>(v));
		}
		bool ReadU32(std::span<const uint8_t> bytes, size_t& cursor, uint32_t& out)
		{
			if (cursor > bytes.size() || bytes.size() - cursor < 4) return false;
			out = 0;
			for (int i = 0; i < 4; ++i) out |= static_cast<uint32_t>(bytes[cursor + i]) << (8 * i);
			cursor += 4;
			return true;
		}
		bool ReadU64(std::span<const uint8_t> bytes, size_t& cursor, uint64_t& out)
		{
			if (cursor > bytes.size() || bytes.size() - cursor < 8) return false;
			out = 0;
			for (int i = 0; i < 8; ++i) out |= static_cast<uint64_t>(bytes[cursor + i]) << (8 * i);
			cursor += 8;
			return true;
		}
		bool ReadFloat(std::span<const uint8_t> bytes, size_t& cursor, float& out)
		{
			uint32_t raw = 0;
			if (!ReadU32(bytes, cursor, raw)) return false;
			out = std::bit_cast<float>(raw);
			return std::isfinite(out);
		}

		LightmapBakeResult BakeInternal(
			const BakeSceneSnapshot& snapshot,
			const LightmapBakeResult* previous,
			const LightmapBakeSettings& settings,
			LightmapBaker::ProgressCallback progress,
			const std::atomic<bool>* cancelFlag)
		{
			const auto tStart = std::chrono::steady_clock::now();
			LightmapBakeResult result;
			result.Settings = settings;
			result.SkyHash = snapshot.Sky.Hash;
			result.DirectionalLightsHash = snapshot.DirectionalLightsHash;
			for (const auto& l : snapshot.Lights)
				if (l.Type != 0) result.CachedLocalLights.push_back(l);

			auto isCanceled = [&]() -> bool {
				return cancelFlag && cancelFlag->load(std::memory_order_relaxed);
			};
			auto report = [&](float p, const char* stage) -> bool {
				if (isCanceled()) return false;
				if (progress && !progress(p, stage)) return false;
				return !isCanceled();
			};

			if (!report(0.02f, "Packing lightmap atlas")) {
				result.Canceled = true;
				return result;
			}

			std::vector<PackedChart> charts;
			uint32_t pageCount = 0;
			PackAtlasCharts(snapshot, settings, charts, pageCount);
			const uint32_t atlasRes = std::clamp(settings.AtlasResolution, 32u, 4096u);
			result.Pages.resize(pageCount);
			for (auto& page : result.Pages) {
				page.Width = atlasRes;
				page.Height = atlasRes;
				page.Texels.assign(size_t(atlasRes) * atlasRes, glm::vec4(0.0f));
			}

			// Determine incremental dirty regions when a compatible previous bake exists.
			bool fullDirty = true;
			std::vector<std::pair<glm::vec3, glm::vec3>> dirtyBoxes;
			std::unordered_map<InstanceKey, const BakedInstanceMapping*, InstanceKeyHash> prevInstMap;
			std::unordered_map<uint64_t, const BakedProbeVolumeData*> prevProbeMap;

			if (previous && previous->Succeeded
				&& previous->Settings.AtlasResolution == settings.AtlasResolution
				&& previous->Settings.SamplesPerTexel == settings.SamplesPerTexel
				&& previous->Settings.ProbeSamples == settings.ProbeSamples
				&& previous->Settings.Bounces == settings.Bounces
				&& previous->Settings.Seed == settings.Seed
				&& std::abs(previous->Settings.IndirectIntensity - settings.IndirectIntensity) <= 1e-5f
				&& previous->SkyHash == snapshot.Sky.Hash
				&& previous->DirectionalLightsHash == snapshot.DirectionalLightsHash)
			{
				fullDirty = false;
				const glm::vec3 expand(std::max(1.0f, settings.BounceInfluenceRadius));
				for (const auto& m : previous->Instances)
					prevInstMap[{ uint64_t(m.EntityID), m.SubmeshIndex }] = &m;
				for (const auto& pv : previous->ProbeVolumes)
					prevProbeMap[uint64_t(pv.EntityID)] = &pv;

				std::unordered_map<InstanceKey, const BakeInstance*, InstanceKeyHash> curInstMap;
				for (const auto& inst : snapshot.Instances) {
					if (!inst.ContributeGI && !inst.ReceiveLightmap) continue;
					const InstanceKey key{ uint64_t(inst.EntityID), inst.SubmeshIndex };
					curInstMap[key] = &inst;
					auto it = prevInstMap.find(key);
					if (it == prevInstMap.end()) {
						dirtyBoxes.push_back({ inst.BoundsMin - expand, inst.BoundsMax + expand });
					} else if (it->second->GeometryHash != inst.GeometryHash || it->second->MaterialHash != inst.MaterialHash) {
						dirtyBoxes.push_back({ it->second->BoundsMin - expand, it->second->BoundsMax + expand });
						dirtyBoxes.push_back({ inst.BoundsMin - expand, inst.BoundsMax + expand });
					}
				}
				for (const auto& m : previous->Instances) {
					const InstanceKey key{ uint64_t(m.EntityID), m.SubmeshIndex };
					if (curInstMap.find(key) == curInstMap.end())
						dirtyBoxes.push_back({ m.BoundsMin - expand, m.BoundsMax + expand });
				}

				// Compare local lights (Point / Spot) for old and new sphere influence bounds.
				std::unordered_map<uint64_t, const BakeLight*> prevLights, curLights;
				for (const auto& l : previous->CachedLocalLights) prevLights[uint64_t(l.EntityID)] = &l;
				for (const auto& l : snapshot.Lights) if (l.Type != 0) curLights[uint64_t(l.EntityID)] = &l;
				for (const auto& [id, cur] : curLights) {
					auto it = prevLights.find(id);
					if (it == prevLights.end()) {
						const glm::vec3 r(cur->Range + settings.BounceInfluenceRadius);
						dirtyBoxes.push_back({ cur->Position - r, cur->Position + r });
					} else if (it->second->Hash != cur->Hash) {
						const glm::vec3 rOld(it->second->Range + settings.BounceInfluenceRadius);
						const glm::vec3 rNew(cur->Range + settings.BounceInfluenceRadius);
						dirtyBoxes.push_back({ it->second->Position - rOld, it->second->Position + rOld });
						dirtyBoxes.push_back({ cur->Position - rNew, cur->Position + rNew });
					}
				}
				for (const auto& [id, oldL] : prevLights) {
					if (curLights.find(id) == curLights.end()) {
						const glm::vec3 rOld(oldL->Range + settings.BounceInfluenceRadius);
						dirtyBoxes.push_back({ oldL->Position - rOld, oldL->Position + rOld });
					}
				}
			}

			auto isBoundsDirty = [&](const glm::vec3& bMin, const glm::vec3& bMax) -> bool {
				if (fullDirty) return true;
				for (const auto& box : dirtyBoxes)
					if (AABBIntersects(bMin, bMax, box.first, box.second))
						return true;
				return false;
			};

			if (!report(0.08f, "Building static BVH")) {
				result.Canceled = true;
				return result;
			}

			StaticBVH bvh;
			bvh.Build(snapshot);

			result.TotalInstances = static_cast<uint32_t>(charts.size());
			result.Instances.reserve(charts.size());

			const uint32_t samples = std::max(1u, settings.SamplesPerTexel);
			const uint32_t bounces = std::clamp(settings.Bounces, 1u, 4u);
			const float intensity = std::max(0.0f, settings.IndirectIntensity);
			const uint32_t hwThreads = std::max(1u, std::thread::hardware_concurrency());
			const uint32_t workerCount = settings.ThreadCount > 0
				? std::min(settings.ThreadCount, 16u)
				: std::min(hwThreads, 8u);

			// Bake or reuse each packed chart.
			for (size_t ci = 0; ci < charts.size(); ++ci) {
				if (!report(0.10f + 0.65f * float(ci) / float(std::max<size_t>(1, charts.size())), "Baking lightmap charts")) {
					result.Canceled = true;
					return result;
				}
				const auto& chart = charts[ci];
				const auto& inst = snapshot.Instances[chart.InstanceIndex];
				BakedInstanceMapping mapping;
				mapping.EntityID = inst.EntityID;
				mapping.SubmeshIndex = inst.SubmeshIndex;
				mapping.LightmapIndex = static_cast<int32_t>(chart.Page);
				mapping.ScaleOffset = {
					float(chart.W) / float(atlasRes),
					float(chart.H) / float(atlasRes),
					float(chart.X) / float(atlasRes),
					float(chart.Y) / float(atlasRes)
				};
				mapping.BoundsMin = inst.BoundsMin;
				mapping.BoundsMax = inst.BoundsMax;
				mapping.GeometryHash = inst.GeometryHash;
				mapping.MaterialHash = inst.MaterialHash;
				mapping.RectX = chart.X;
				mapping.RectY = chart.Y;
				mapping.RectW = chart.W;
				mapping.RectH = chart.H;
				result.Instances.push_back(mapping);

				// Check if we can reuse cached texels for this chart.
				bool reused = false;
				if (!fullDirty && !isBoundsDirty(inst.BoundsMin, inst.BoundsMax)) {
					const InstanceKey key{ uint64_t(inst.EntityID), inst.SubmeshIndex };
					if (auto it = prevInstMap.find(key); it != prevInstMap.end()) {
						const auto* pm = it->second;
						if (pm->RectW == chart.W && pm->RectH == chart.H
							&& pm->LightmapIndex >= 0 && size_t(pm->LightmapIndex) < previous->Pages.size())
						{
							const auto& srcPage = previous->Pages[size_t(pm->LightmapIndex)];
							auto& dstPage = result.Pages[chart.Page];
							if (pm->RectX + pm->RectW <= srcPage.Width && pm->RectY + pm->RectH <= srcPage.Height) {
								for (uint32_t y = 0; y < chart.H; ++y) {
									for (uint32_t x = 0; x < chart.W; ++x) {
										dstPage.Texels[size_t(chart.Y + y) * atlasRes + size_t(chart.X + x)] =
											srcPage.Texels[size_t(pm->RectY + y) * srcPage.Width + size_t(pm->RectX + x)];
									}
								}
								reused = true;
								++result.ReusedInstances;
							}
						}
					}
				}
				if (reused) continue;
				++result.RebakedInstances;

				std::vector<TexelSamplePoint> grid;
				RasterizeInstanceTexels(inst, chart.W, chart.H, grid);
				std::vector<glm::vec4> rectColors(size_t(chart.W) * chart.H, glm::vec4(0.0f));

				auto bakeRowRange = [&](uint32_t yStart, uint32_t yEnd) {
					for (uint32_t y = yStart; y < yEnd; ++y) {
						if (isCanceled()) return;
						for (uint32_t x = 0; x < chart.W; ++x) {
							const size_t idx = size_t(y) * chart.W + x;
							const auto& pt = grid[idx];
							if (!pt.Valid) continue;
							glm::vec3 accum(0.0f);
							const glm::vec3 origin = pt.Position + pt.GeoNormal * 1.5e-3f;
							for (uint32_t s = 0; s < samples; ++s) {
								uint64_t seed = HashMix(settings.Seed, uint64_t(inst.EntityID));
								seed = HashMix(seed, (uint64_t(inst.SubmeshIndex) << 32) | (uint64_t(y) << 16) | x);
								seed = HashMix(seed, s);
								DeterministicRng rng(seed);
								const glm::vec3 dir = SampleCosineHemisphere(pt.Normal, rng.NextFloat(), rng.NextFloat());
								accum += TraceIndirectRay(snapshot, bvh, origin, dir, bounces, rng);
							}
							const glm::vec3 avg = (accum / float(samples)) * intensity;
							rectColors[idx] = glm::vec4(glm::max(avg, glm::vec3(0.0f)), 1.0f);
						}
					}
				};

				if (workerCount > 1 && chart.H >= 16) {
					const uint32_t threads = std::min(workerCount, chart.H);
					std::vector<std::thread> pool;
					pool.reserve(threads);
					for (uint32_t t = 0; t < threads; ++t) {
						const uint32_t y0 = (chart.H * t) / threads;
						const uint32_t y1 = (chart.H * (t + 1)) / threads;
						pool.emplace_back(bakeRowRange, y0, y1);
					}
					for (auto& th : pool) th.join();
				} else {
					bakeRowRange(0, chart.H);
				}

				if (isCanceled()) {
					result.Canceled = true;
					return result;
				}

				if (settings.FilterAtlas)
					FilterChartRect(rectColors, grid, chart.W, chart.H);

				auto& dstPage = result.Pages[chart.Page];
				for (uint32_t y = 0; y < chart.H; ++y) {
					for (uint32_t x = 0; x < chart.W; ++x) {
						dstPage.Texels[size_t(chart.Y + y) * atlasRes + size_t(chart.X + x)] =
							rectColors[size_t(y) * chart.W + x];
					}
				}
			}

			// Edge dilation & mipmaps per page.
			if (!report(0.78f, "Dilating edges and generating mipmaps")) {
				result.Canceled = true;
				return result;
			}
			const uint32_t dilateIters = std::max(2u, settings.ChartPadding);
			for (auto& page : result.Pages) {
				DilatePage(page, dilateIters);
				if (settings.GenerateMipmaps)
					BuildPageMipChain(page);
			}

			// Bake LightProbeVolumes (L2 Spherical Harmonics).
			const uint32_t probeSamples = std::max(16u, settings.ProbeSamples);
			const float solidAngle = (4.0f * kPi) / float(probeSamples);
			result.ProbeVolumes.reserve(snapshot.ProbeVolumes.size());
			for (size_t vi = 0; vi < snapshot.ProbeVolumes.size(); ++vi) {
				if (!report(0.82f + 0.16f * float(vi) / float(std::max<size_t>(1, snapshot.ProbeVolumes.size())), "Baking light probes")) {
					result.Canceled = true;
					return result;
				}
				const auto& vol = snapshot.ProbeVolumes[vi];
				const glm::ivec3 res = glm::clamp(vol.Resolution, glm::ivec3(1), glm::ivec3(32));
				const uint32_t count = static_cast<uint32_t>(res.x * res.y * res.z);
				result.TotalProbes += count;

				BakedProbeVolumeData bakedVol;
				bakedVol.EntityID = vol.EntityID;
				bakedVol.Resolution = res;
				bakedVol.BoundsMin = vol.BoundsMin;
				bakedVol.BoundsMax = vol.BoundsMax;
				bakedVol.Hash = vol.Hash;
				bakedVol.Probes.resize(count);

				bool reuseVol = false;
				if (!fullDirty && !isBoundsDirty(vol.BoundsMin, vol.BoundsMax)) {
					if (auto it = prevProbeMap.find(uint64_t(vol.EntityID)); it != prevProbeMap.end()) {
						if (it->second->Hash == vol.Hash && it->second->Resolution == res && it->second->Probes.size() == count) {
							bakedVol.Probes = it->second->Probes;
							reuseVol = true;
							result.ReusedProbes += count;
						}
					}
				}
				if (!reuseVol) {
					result.RebakedProbes += count;
					for (int z = 0; z < res.z; ++z) {
						const float fz = res.z > 1 ? (float(z) / float(res.z - 1)) * 2.0f - 1.0f : 0.0f;
						for (int y = 0; y < res.y; ++y) {
							const float fy = res.y > 1 ? (float(y) / float(res.y - 1)) * 2.0f - 1.0f : 0.0f;
							for (int x = 0; x < res.x; ++x) {
								if (isCanceled()) {
									result.Canceled = true;
									return result;
								}
								const float fx = res.x > 1 ? (float(x) / float(res.x - 1)) * 2.0f - 1.0f : 0.0f;
								const glm::vec3 localPos = glm::vec3(fx, fy, fz) * vol.Extents;
								const glm::vec3 worldPos = glm::vec3(vol.LocalToWorld * glm::vec4(localPos, 1.0f));
								const uint32_t pIdx = static_cast<uint32_t>((z * res.y + y) * res.x + x);
								SH9 sh;
								sh.Clear();
								for (uint32_t s = 0; s < probeSamples; ++s) {
									uint64_t seed = HashMix(settings.Seed ^ 0x51a7f3c9ULL, uint64_t(vol.EntityID));
									seed = HashMix(seed, (uint64_t(pIdx) << 20) | s);
									DeterministicRng rng(seed);
									const glm::vec3 dir = SampleUniformSphere(rng.NextFloat(), rng.NextFloat());
									const glm::vec3 rad = TraceIndirectRay(snapshot, bvh, worldPos, dir, bounces, rng) * intensity;
									sh.AccumulateRadiance(dir, rad, solidAngle);
								}
								sh.FinalizeIrradiance();
								bakedVol.Probes[pIdx] = sh;
							}
						}
					}
				}
				result.ProbeVolumes.push_back(std::move(bakedVol));
			}

			result.Succeeded = true;
			result.ElapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tStart).count();
			(void)report(1.0f, "Complete");
			return result;
		}

		void AppendMeshInstance(
			BakeSceneSnapshot& snapshot,
			UUID entityID,
			uint32_t submeshIndex,
			const Mesh& mesh,
			const glm::mat4& worldTransform,
			bool contributeGI,
			bool receiveLightmap,
			bool doubleSided,
			const glm::vec3& albedo,
			float metallic,
			float roughness,
			const glm::vec3& emission)
		{
			const auto& cpuVerts = mesh.GetVertices();
			const auto& indices = mesh.GetTriangleIndices();
			if (!cpuVerts || cpuVerts->empty() || indices.size() < 3)
				return;

			BakeInstance inst;
			inst.EntityID = entityID;
			inst.SubmeshIndex = submeshIndex;
			inst.ContributeGI = contributeGI;
			inst.ReceiveLightmap = receiveLightmap;
			inst.DoubleSided = doubleSided;
			inst.Albedo = glm::clamp(albedo, glm::vec3(0.0f), glm::vec3(1.0f));
			inst.Metallic = glm::clamp(metallic, 0.0f, 1.0f);
			inst.Roughness = glm::clamp(roughness, 0.045f, 1.0f);
			inst.Emission = glm::max(emission, glm::vec3(0.0f));

			const glm::mat3 normalMat = glm::inverseTranspose(glm::mat3(worldTransform));
			inst.Vertices.resize(cpuVerts->size());
			inst.BoundsMin = glm::vec3(1e30f);
			inst.BoundsMax = glm::vec3(-1e30f);
			uint64_t geoHash = 14695981039346656037ULL;
			for (size_t i = 0; i < cpuVerts->size(); ++i) {
				const auto& src = (*cpuVerts)[i];
				const glm::vec3 wp = glm::vec3(worldTransform * glm::vec4(src.Position, 1.0f));
				glm::vec3 wn = normalMat * src.Normal;
				const float wnLen = glm::length(wn);
				wn = wnLen > 1e-6f ? wn / wnLen : glm::vec3(0.0f, 1.0f, 0.0f);
				inst.Vertices[i] = { wp, wn, src.TexCoord2 };
				inst.BoundsMin = glm::min(inst.BoundsMin, wp);
				inst.BoundsMax = glm::max(inst.BoundsMax, wp);
				geoHash = HashVec3(geoHash, wp);
				geoHash = HashFloat(geoHash, src.TexCoord2.x);
				geoHash = HashFloat(geoHash, src.TexCoord2.y);
			}
			inst.Indices = indices;
			float area = 0.0f;
			for (size_t i = 0; i + 2 < indices.size(); i += 3) {
				const glm::vec3& a = inst.Vertices[indices[i]].Position;
				const glm::vec3& b = inst.Vertices[indices[i + 1]].Position;
				const glm::vec3& c = inst.Vertices[indices[i + 2]].Position;
				area += 0.5f * glm::length(glm::cross(b - a, c - a));
			}
			inst.SurfaceArea = area;
			inst.GeometryHash = geoHash;

			uint64_t matHash = 14695981039346656037ULL;
			matHash = HashVec3(matHash, inst.Albedo);
			matHash = HashFloat(matHash, inst.Metallic);
			matHash = HashFloat(matHash, inst.Roughness);
			matHash = HashVec3(matHash, inst.Emission);
			matHash = HashMix(matHash, (contributeGI ? 1ULL : 0ULL) | (receiveLightmap ? 2ULL : 0ULL) | (doubleSided ? 4ULL : 0ULL));
			inst.MaterialHash = matHash;

			snapshot.Instances.push_back(std::move(inst));
		}

	} // namespace

	glm::vec3 SH9::Evaluate(const glm::vec3& normal) const
	{
		const float len = glm::length(normal);
		const glm::vec3 n = len > 1e-6f ? normal / len : glm::vec3(0.0f, 1.0f, 0.0f);
		const auto basis = EvalSHBasis(n);
		glm::vec3 result(0.0f);
		for (size_t i = 0; i < 9; ++i)
			result += Coeffs[i] * basis[i];
		return glm::max(result, glm::vec3(0.0f));
	}

	void SH9::AccumulateRadiance(const glm::vec3& dir, const glm::vec3& radiance, float solidAngle)
	{
		const auto basis = EvalSHBasis(dir);
		const glm::vec3 weighted = radiance * solidAngle;
		for (size_t i = 0; i < 9; ++i)
			Coeffs[i] += weighted * basis[i];
	}

	void SH9::FinalizeIrradiance()
	{
		// Cosine lobe convolution factors divided by PI: A0/PI = 1, A1/PI = 2/3, A2/PI = 1/4
		Coeffs[0] *= 1.0f;
		for (size_t i = 1; i <= 3; ++i) Coeffs[i] *= (2.0f / 3.0f);
		for (size_t i = 4; i <= 8; ++i) Coeffs[i] *= 0.25f;
	}

	SH9 SH9::Lerp(const SH9& a, const SH9& b, float t)
	{
		SH9 out;
		for (size_t i = 0; i < 9; ++i)
			out.Coeffs[i] = glm::mix(a.Coeffs[i], b.Coeffs[i], t);
		return out;
	}

	BakeSceneSnapshot LightmapBaker::CaptureSnapshot(Scene& scene)
	{
		BakeSceneSnapshot snapshot;
		auto& registry = scene.GetRegistry();

		// Capture active Environment3D sky.
		{
			auto envView = registry.view<Environment3D>();
			for (auto e : envView) {
				Entity entity{ e, &scene };
				if (!scene.IsActiveInHierarchy(entity)) continue;
				const auto& env = envView.get<Environment3D>(e);
				if (!env.Enabled) continue;
				snapshot.Sky.SkyColor = glm::vec3(env.SkyColor);
				snapshot.Sky.GroundColor = glm::vec3(env.GroundColor);
				snapshot.Sky.Intensity = env.Intensity;
				snapshot.Sky.AmbientIntensity = env.AmbientIntensity;
				break;
			}
			uint64_t sh = 14695981039346656037ULL;
			sh = HashVec3(sh, snapshot.Sky.SkyColor);
			sh = HashVec3(sh, snapshot.Sky.GroundColor);
			sh = HashFloat(sh, snapshot.Sky.Intensity);
			sh = HashFloat(sh, snapshot.Sky.AmbientIntensity);
			snapshot.Sky.Hash = sh;
		}

		// Capture enabled Light3D entities.
		uint64_t dirHash = 14695981039346656037ULL;
		{
			auto lightView = registry.view<Transform, Light3D, ID>();
			for (auto e : lightView) {
				Entity entity{ e, &scene };
				if (!scene.IsActiveInHierarchy(entity)) continue;
				const auto& lc = lightView.get<Light3D>(e);
				if (!lc.Enabled || lc.Intensity <= 0.0f) continue;
				const auto& tc = lightView.get<Transform>(e);
				const glm::mat4 world = tc.GetTransform();
				BakeLight bl;
				bl.EntityID = lightView.get<ID>(e).id;
				bl.Type = lc.Type;
				bl.Position = glm::vec3(world[3]);
				const glm::vec3 rawDir = glm::vec3(world * glm::vec4(0.0f, 0.0f, 1.0f, 0.0f));
				bl.Direction = glm::length(rawDir) > 1e-6f ? glm::normalize(rawDir) : glm::vec3(0.0f, -1.0f, 0.0f);
				bl.Color = glm::vec3(lc.Color);
				bl.Intensity = lc.Intensity;
				bl.Range = std::max(0.01f, lc.Range);
				const float outerDeg = glm::clamp(lc.OuterAngle, 0.1f, 89.0f);
				const float innerDeg = glm::clamp(lc.InnerAngle, 0.0f, outerDeg - 0.01f);
				bl.InnerCos = std::cos(glm::radians(innerDeg));
				bl.OuterCos = std::cos(glm::radians(outerDeg));
				bl.CastShadows = lc.CastShadows;
				uint64_t lh = HashMix(uint64_t(bl.EntityID), static_cast<uint64_t>(bl.Type));
				lh = HashVec3(lh, bl.Position);
				lh = HashVec3(lh, bl.Direction);
				lh = HashVec3(lh, bl.Color);
				lh = HashFloat(lh, bl.Intensity);
				lh = HashFloat(lh, bl.Range);
				lh = HashFloat(lh, bl.InnerCos);
				lh = HashFloat(lh, bl.OuterCos);
				lh = HashMix(lh, bl.CastShadows ? 1ULL : 0ULL);
				bl.Hash = lh;
				if (bl.Type == 0)
					dirHash = HashMix(dirHash, lh);
				snapshot.Lights.push_back(bl);
			}
		}
		snapshot.DirectionalLightsHash = dirHash;

		// Capture static MeshComponent instances (skip skinned dynamic meshes).
		{
			auto meshView = registry.view<Transform, MeshComponent, ID>();
			for (auto e : meshView) {
				if (registry.all_of<SkinnedMeshComponent>(e)) continue;
				Entity entity{ e, &scene };
				if (!scene.IsActiveInHierarchy(entity)) continue;
				auto& mc = meshView.get<MeshComponent>(e);
				if (!mc.Enabled || (!mc.ContributeGI && !mc.ReceiveLightmap)) continue;
				const glm::mat4 world = meshView.get<Transform>(e).GetTransform();
				const UUID entityID = meshView.get<ID>(e).id;

				// Ensure primitive or mesh asset is resolved on CPU for baking.
				if (!mc.MeshAsset && !mc.Model && mc.PrimitiveType > 0) {
					mc.MeshAsset = Mesh::GetSharedPrimitive(static_cast<MeshPrimitive>(mc.PrimitiveType));
				} else if (!mc.MeshAsset && !mc.Model && uint64_t(mc.MeshHandle) != 0) {
					auto loaded = AssetManager::Get().LoadMesh(mc.MeshHandle);
					if (loaded.Succeeded()) {
						if (!loaded.Asset.GetParts().empty()) {
							mc.Model = Model::FromArtifact(loaded.Asset);
						} else {
							std::vector<Vertex> verts(loaded.Asset.GetVertexCount());
							std::vector<uint32_t> inds(loaded.Asset.GetIndexCount());
							bool ok = true;
							for (uint32_t i = 0; i < verts.size() && ok; ++i) {
								MeshArtifactVertex av;
								ok = loaded.Asset.DecodeVertex(i, av);
								verts[i] = {
									{ av.Position[0], av.Position[1], av.Position[2] },
									{ av.Normal[0], av.Normal[1], av.Normal[2] },
									{ av.TexCoord[0], av.TexCoord[1] },
									{ av.Tangent[0], av.Tangent[1], av.Tangent[2], av.Tangent[3] },
									{ av.TexCoord2[0], av.TexCoord2[1] }
								};
							}
							for (uint32_t i = 0; i < inds.size() && ok; ++i)
								ok = loaded.Asset.DecodeIndex(i, inds[i]);
							if (ok) mc.MeshAsset = Mesh::Create(verts, inds);
						}
					}
				}

				if (mc.Model && !mc.Model->GetSubmeshes().empty()) {
					const auto& subs = mc.Model->GetSubmeshes();
					for (uint32_t si = 0; si < subs.size(); ++si) {
						const auto& sub = subs[si];
						if (!sub.Mesh) continue;
						const auto mat = mc.SlotMaterial(si) ? mc.SlotMaterial(si) : sub.Material;
						const glm::vec3 albedo = mat ? glm::vec3(mat->BaseColor) * glm::vec3(mc.Color) : glm::vec3(sub.DiffuseColor) * glm::vec3(mc.Color);
						const float metal = mat ? mat->Metallic : mc.Metallic;
						const float rough = mat ? mat->Roughness : mc.Roughness;
						const glm::vec3 emiss = mat ? mat->Emission : glm::vec3(mc.Emission) * mc.EmissionIntensity;
						const bool dbl = mat ? mat->DoubleSided : false;
						AppendMeshInstance(snapshot, entityID, si, *sub.Mesh, world,
							mc.ContributeGI, mc.ReceiveLightmap, dbl, albedo, metal, rough, emiss);
					}
				} else if (mc.MeshAsset) {
					const auto mat = mc.SlotMaterial(0);
					const glm::vec3 albedo = mat ? glm::vec3(mat->BaseColor) * glm::vec3(mc.Color) : glm::vec3(mc.Color);
					const float metal = mat ? mat->Metallic : mc.Metallic;
					const float rough = mat ? mat->Roughness : mc.Roughness;
					const glm::vec3 emiss = mat ? mat->Emission : glm::vec3(mc.Emission) * mc.EmissionIntensity;
					const bool dbl = mat ? mat->DoubleSided : false;
					AppendMeshInstance(snapshot, entityID, 0, *mc.MeshAsset, world,
						mc.ContributeGI, mc.ReceiveLightmap, dbl, albedo, metal, rough, emiss);
				}
			}
		}

		// Capture static Terrain surfaces.
		{
			auto terrainView = registry.view<Transform, Terrain, ID>();
			for (auto e : terrainView) {
				Entity entity{ e, &scene };
				if (!scene.IsActiveInHierarchy(entity)) continue;
				const auto& tc = terrainView.get<Terrain>(e);
				if (!tc.Enabled || (!tc.ContributeGI && !tc.ReceiveLightmap) || uint64_t(tc.Data) == 0)
					continue;
				auto loaded = AssetManager::Get().LoadMesh(tc.Data);
				if (!loaded.Succeeded()) continue;
				std::vector<Vertex> verts(loaded.Asset.GetVertexCount());
				std::vector<uint32_t> inds(loaded.Asset.GetIndexCount());
				bool ok = true;
				for (uint32_t i = 0; i < verts.size() && ok; ++i) {
					MeshArtifactVertex av;
					ok = loaded.Asset.DecodeVertex(i, av);
					verts[i] = {
						{ av.Position[0], av.Position[1], av.Position[2] },
						{ av.Normal[0], av.Normal[1], av.Normal[2] },
						{ av.TexCoord[0], av.TexCoord[1] },
						{ av.Tangent[0], av.Tangent[1], av.Tangent[2], av.Tangent[3] },
						{ av.TexCoord2[0], av.TexCoord2[1] }
					};
				}
				for (uint32_t i = 0; i < inds.size() && ok; ++i)
					ok = loaded.Asset.DecodeIndex(i, inds[i]);
				if (!ok || verts.empty() || inds.empty()) continue;
				auto mesh = Mesh::Create(verts, inds);
				AppendMeshInstance(snapshot, terrainView.get<ID>(e).id, 0, *mesh,
					terrainView.get<Transform>(e).GetTransform(),
					tc.ContributeGI, tc.ReceiveLightmap, false, glm::vec3(0.75f), 0.0f, 0.9f, glm::vec3(0.0f));
			}
		}

		// Capture LightProbeVolume entities.
		{
			auto probeView = registry.view<Transform, LightProbeVolume, ID>();
			for (auto e : probeView) {
				Entity entity{ e, &scene };
				if (!scene.IsActiveInHierarchy(entity)) continue;
				const auto& pv = probeView.get<LightProbeVolume>(e);
				if (!pv.Enabled) continue;
				const glm::mat4 world = probeView.get<Transform>(e).GetTransform();
				BakeProbeVolume bpv;
				bpv.EntityID = probeView.get<ID>(e).id;
				bpv.LocalToWorld = world;
				bpv.WorldToLocal = glm::inverse(world);
				bpv.Extents = glm::max(pv.Extents, glm::vec3(0.05f));
				bpv.Resolution = glm::clamp(glm::ivec3(pv.ResolutionX, pv.ResolutionY, pv.ResolutionZ), glm::ivec3(1), glm::ivec3(32));
				bpv.BlendDistance = std::max(0.0f, pv.BlendDistance);
				bpv.Intensity = std::max(0.0f, pv.Intensity);
				bpv.Priority = pv.Priority;
				bpv.BoundsMin = glm::vec3(1e30f);
				bpv.BoundsMax = glm::vec3(-1e30f);
				for (int cz = -1; cz <= 1; cz += 2)
					for (int cy = -1; cy <= 1; cy += 2)
						for (int cx = -1; cx <= 1; cx += 2) {
							const glm::vec3 corner = glm::vec3(world * glm::vec4(
								cx * bpv.Extents.x, cy * bpv.Extents.y, cz * bpv.Extents.z, 1.0f));
							bpv.BoundsMin = glm::min(bpv.BoundsMin, corner);
							bpv.BoundsMax = glm::max(bpv.BoundsMax, corner);
						}
				uint64_t vh = uint64_t(bpv.EntityID);
				vh = HashVec3(vh, bpv.Extents);
				vh = HashVec3(vh, bpv.BoundsMin);
				vh = HashVec3(vh, bpv.BoundsMax);
				vh = HashMix(vh, (uint64_t(bpv.Resolution.x) << 16) | (uint64_t(bpv.Resolution.y) << 8) | uint64_t(bpv.Resolution.z));
				bpv.Hash = vh;
				snapshot.ProbeVolumes.push_back(bpv);
			}
		}

		return snapshot;
	}

	LightmapBakeResult LightmapBaker::Bake(
		const BakeSceneSnapshot& snapshot,
		const LightmapBakeSettings& settings,
		ProgressCallback progress,
		const std::atomic<bool>* cancelFlag)
	{
		return BakeInternal(snapshot, nullptr, settings, std::move(progress), cancelFlag);
	}

	LightmapBakeResult LightmapBaker::BakeIncremental(
		const BakeSceneSnapshot& snapshot,
		const LightmapBakeResult& previous,
		const LightmapBakeSettings& settings,
		ProgressCallback progress,
		const std::atomic<bool>* cancelFlag)
	{
		return BakeInternal(snapshot, &previous, settings, std::move(progress), cancelFlag);
	}

	Ref<Texture2D> LightmapBaker::CreateLightmapTexture(
		const LightmapAtlasPage& page,
		const std::string& debugName)
	{
		if (page.Width == 0 || page.Height == 0 || page.Texels.size() != size_t(page.Width) * page.Height)
			return nullptr;
		const uint32_t mipCount = 1u + static_cast<uint32_t>(page.MipChain.size());
		constexpr uint32_t headerSize = 32;
		constexpr uint32_t mipEntrySize = 24;
		uint64_t totalPayload = uint64_t(page.Texels.size()) * sizeof(glm::vec4);
		for (const auto& mip : page.MipChain)
			totalPayload += uint64_t(mip.size()) * sizeof(glm::vec4);

		std::vector<uint8_t> artifact;
		artifact.reserve(size_t(headerSize + mipCount * mipEntrySize + totalPayload));
		auto push16 = [&](uint16_t v) { artifact.push_back(uint8_t(v)); artifact.push_back(uint8_t(v >> 8)); };
		auto push32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) artifact.push_back(uint8_t(v >> (8 * i))); };
		auto push64 = [&](uint64_t v) { for (int i = 0; i < 8; ++i) artifact.push_back(uint8_t(v >> (8 * i))); };

		artifact.insert(artifact.end(), { 'T', 'C', 'T', 'X' });
		push16(2); push16(headerSize);
		push32(page.Width); push32(page.Height); push32(mipCount);
		push32(7); // TextureArtifactFormat::RGBA32F (linear HDR)
		push32(4u | 8u); // Linear filtering + ClampU + ClampV (bit 0 = sRGB=0, bit 1 = Nearest=0)
		push32(headerSize);

		uint64_t dataOffset = headerSize + uint64_t(mipCount) * mipEntrySize;
		uint32_t w = page.Width, h = page.Height;
		for (uint32_t level = 0; level < mipCount; ++level) {
			const auto& src = (level == 0) ? page.Texels : page.MipChain[level - 1];
			const uint64_t bytes = uint64_t(src.size()) * sizeof(glm::vec4);
			push32(w); push32(h); push64(dataOffset); push64(bytes);
			dataOffset += bytes;
			w = std::max(1u, w / 2u);
			h = std::max(1u, h / 2u);
		}
		for (uint32_t level = 0; level < mipCount; ++level) {
			const auto& src = (level == 0) ? page.Texels : page.MipChain[level - 1];
			const auto* raw = reinterpret_cast<const uint8_t*>(src.data());
			artifact.insert(artifact.end(), raw, raw + src.size() * sizeof(glm::vec4));
		}
		return Texture2D::Create(artifact.data(), artifact.size(), debugName);
	}

	bool LightmapBaker::SaveLightmapBundle(
		const std::filesystem::path& path,
		const LightmapBakeResult& result,
		std::string& error)
	{
		error.clear();
		if (!result.Succeeded) {
			error = "Cannot save an unsuccessful or canceled lightmap bake";
			return false;
		}
		std::vector<uint8_t> out;
		out.insert(out.end(), kBundleMagic.begin(), kBundleMagic.end());
		AppendU32(out, kBundleVersion);
		AppendU32(out, result.Settings.AtlasResolution);
		AppendU32(out, result.Settings.SamplesPerTexel);
		AppendU32(out, result.Settings.ProbeSamples);
		AppendU32(out, result.Settings.Bounces);
		AppendU32(out, result.Settings.Seed);
		AppendFloat(out, result.Settings.IndirectIntensity);
		AppendU64(out, result.SkyHash);
		AppendU64(out, result.DirectionalLightsHash);

		AppendU32(out, static_cast<uint32_t>(result.Pages.size()));
		for (const auto& page : result.Pages) {
			AppendU32(out, page.Width);
			AppendU32(out, page.Height);
			for (const auto& texel : page.Texels) {
				AppendFloat(out, texel.r); AppendFloat(out, texel.g);
				AppendFloat(out, texel.b); AppendFloat(out, texel.a);
			}
		}

		AppendU32(out, static_cast<uint32_t>(result.Instances.size()));
		for (const auto& inst : result.Instances) {
			AppendU64(out, uint64_t(inst.EntityID));
			AppendU32(out, inst.SubmeshIndex);
			AppendU32(out, static_cast<uint32_t>(inst.LightmapIndex));
			for (int c = 0; c < 4; ++c) AppendFloat(out, inst.ScaleOffset[c]);
			for (int c = 0; c < 3; ++c) AppendFloat(out, inst.BoundsMin[c]);
			for (int c = 0; c < 3; ++c) AppendFloat(out, inst.BoundsMax[c]);
			AppendU64(out, inst.GeometryHash);
			AppendU64(out, inst.MaterialHash);
			AppendU32(out, inst.RectX); AppendU32(out, inst.RectY);
			AppendU32(out, inst.RectW); AppendU32(out, inst.RectH);
		}

		AppendU32(out, static_cast<uint32_t>(result.ProbeVolumes.size()));
		for (const auto& pv : result.ProbeVolumes) {
			AppendU64(out, uint64_t(pv.EntityID));
			AppendU32(out, static_cast<uint32_t>(pv.Resolution.x));
			AppendU32(out, static_cast<uint32_t>(pv.Resolution.y));
			AppendU32(out, static_cast<uint32_t>(pv.Resolution.z));
			for (int c = 0; c < 3; ++c) AppendFloat(out, pv.BoundsMin[c]);
			for (int c = 0; c < 3; ++c) AppendFloat(out, pv.BoundsMax[c]);
			AppendU64(out, pv.Hash);
			AppendU32(out, static_cast<uint32_t>(pv.Probes.size()));
			for (const auto& sh : pv.Probes) {
				for (const auto& coeff : sh.Coeffs) {
					AppendFloat(out, coeff.r); AppendFloat(out, coeff.g); AppendFloat(out, coeff.b);
				}
			}
		}

		AppendU32(out, static_cast<uint32_t>(result.CachedLocalLights.size()));
		for (const auto& l : result.CachedLocalLights) {
			AppendU64(out, uint64_t(l.EntityID));
			AppendU32(out, static_cast<uint32_t>(l.Type));
			for (int c = 0; c < 3; ++c) AppendFloat(out, l.Position[c]);
			AppendFloat(out, l.Range);
			AppendU64(out, l.Hash);
		}

		std::error_code ec;
		if (path.has_parent_path())
			std::filesystem::create_directories(path.parent_path(), ec);
		const auto tmpPath = path.string() + ".tmp";
		std::ofstream file(tmpPath, std::ios::binary | std::ios::trunc);
		if (!file) {
			error = "Failed to open lightmap bundle for writing: " + path.string();
			return false;
		}
		file.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
		file.close();
		if (!file) {
			error = "Failed writing lightmap bundle: " + path.string();
			return false;
		}
		std::filesystem::rename(tmpPath, path, ec);
		if (ec) {
			std::filesystem::remove(path, ec);
			ec.clear();
			std::filesystem::rename(tmpPath, path, ec);
			if (ec) {
				error = "Failed to finalize lightmap bundle: " + ec.message();
				return false;
			}
		}
		return true;
	}

	bool LightmapBaker::LoadLightmapBundle(
		const std::filesystem::path& path,
		LightmapBakeResult& result,
		std::string& error)
	{
		error.clear();
		result = {};
		std::ifstream file(path, std::ios::binary);
		if (!file) {
			error = "Failed to open lightmap bundle: " + path.string();
			return false;
		}
		std::vector<uint8_t> bytes(std::istreambuf_iterator<char>(file), {});
		if (bytes.size() < 48 || !std::equal(kBundleMagic.begin(), kBundleMagic.end(), bytes.begin())) {
			error = "Invalid lightmap bundle header";
			return false;
		}
		size_t cursor = 4;
		uint32_t version = 0;
		if (!ReadU32(bytes, cursor, version) || version != kBundleVersion) {
			error = "Unsupported lightmap bundle version";
			return false;
		}
		if (!ReadU32(bytes, cursor, result.Settings.AtlasResolution)
			|| !ReadU32(bytes, cursor, result.Settings.SamplesPerTexel)
			|| !ReadU32(bytes, cursor, result.Settings.ProbeSamples)
			|| !ReadU32(bytes, cursor, result.Settings.Bounces)
			|| !ReadU32(bytes, cursor, result.Settings.Seed)
			|| !ReadFloat(bytes, cursor, result.Settings.IndirectIntensity)
			|| !ReadU64(bytes, cursor, result.SkyHash)
			|| !ReadU64(bytes, cursor, result.DirectionalLightsHash))
		{
			error = "Corrupt lightmap bundle metadata";
			return false;
		}

		uint32_t pageCount = 0;
		if (!ReadU32(bytes, cursor, pageCount) || pageCount > 256) {
			error = "Invalid lightmap page count";
			return false;
		}
		result.Pages.resize(pageCount);
		for (auto& page : result.Pages) {
			if (!ReadU32(bytes, cursor, page.Width) || !ReadU32(bytes, cursor, page.Height)
				|| page.Width == 0 || page.Height == 0 || page.Width > 4096 || page.Height > 4096) {
				error = "Invalid lightmap page dimensions";
				return false;
			}
			const size_t count = size_t(page.Width) * page.Height;
			page.Texels.resize(count);
			for (size_t i = 0; i < count; ++i) {
				if (!ReadFloat(bytes, cursor, page.Texels[i].r)
					|| !ReadFloat(bytes, cursor, page.Texels[i].g)
					|| !ReadFloat(bytes, cursor, page.Texels[i].b)
					|| !ReadFloat(bytes, cursor, page.Texels[i].a)) {
					error = "Truncated lightmap page data";
					return false;
				}
			}
			BuildPageMipChain(page);
		}

		uint32_t instCount = 0;
		if (!ReadU32(bytes, cursor, instCount) || instCount > 1'000'000) {
			error = "Invalid lightmap instance count";
			return false;
		}
		result.Instances.resize(instCount);
		for (auto& inst : result.Instances) {
			uint64_t eid = 0; uint32_t lmIdx = 0;
			if (!ReadU64(bytes, cursor, eid) || !ReadU32(bytes, cursor, inst.SubmeshIndex)
				|| !ReadU32(bytes, cursor, lmIdx)) {
				error = "Truncated lightmap instance record";
				return false;
			}
			inst.EntityID = UUID(eid);
			inst.LightmapIndex = static_cast<int32_t>(lmIdx);
			for (int c = 0; c < 4; ++c) if (!ReadFloat(bytes, cursor, inst.ScaleOffset[c])) { error = "Truncated scale/offset"; return false; }
			for (int c = 0; c < 3; ++c) if (!ReadFloat(bytes, cursor, inst.BoundsMin[c])) { error = "Truncated bounds"; return false; }
			for (int c = 0; c < 3; ++c) if (!ReadFloat(bytes, cursor, inst.BoundsMax[c])) { error = "Truncated bounds"; return false; }
			if (!ReadU64(bytes, cursor, inst.GeometryHash) || !ReadU64(bytes, cursor, inst.MaterialHash)
				|| !ReadU32(bytes, cursor, inst.RectX) || !ReadU32(bytes, cursor, inst.RectY)
				|| !ReadU32(bytes, cursor, inst.RectW) || !ReadU32(bytes, cursor, inst.RectH)) {
				error = "Truncated lightmap instance hash/rect";
				return false;
			}
		}

		uint32_t pvCount = 0;
		if (!ReadU32(bytes, cursor, pvCount) || pvCount > 65536) {
			error = "Invalid light probe volume count";
			return false;
		}
		result.ProbeVolumes.resize(pvCount);
		for (auto& pv : result.ProbeVolumes) {
			uint64_t eid = 0; uint32_t rx = 0, ry = 0, rz = 0, pCount = 0;
			if (!ReadU64(bytes, cursor, eid) || !ReadU32(bytes, cursor, rx) || !ReadU32(bytes, cursor, ry) || !ReadU32(bytes, cursor, rz)) {
				error = "Truncated probe volume header";
				return false;
			}
			pv.EntityID = UUID(eid);
			pv.Resolution = { int32_t(rx), int32_t(ry), int32_t(rz) };
			for (int c = 0; c < 3; ++c) if (!ReadFloat(bytes, cursor, pv.BoundsMin[c])) { error = "Truncated probe bounds"; return false; }
			for (int c = 0; c < 3; ++c) if (!ReadFloat(bytes, cursor, pv.BoundsMax[c])) { error = "Truncated probe bounds"; return false; }
			if (!ReadU64(bytes, cursor, pv.Hash) || !ReadU32(bytes, cursor, pCount) || pCount > 1'000'000) {
				error = "Invalid probe sample count";
				return false;
			}
			pv.Probes.resize(pCount);
			for (auto& sh : pv.Probes) {
				for (auto& coeff : sh.Coeffs) {
					if (!ReadFloat(bytes, cursor, coeff.r) || !ReadFloat(bytes, cursor, coeff.g) || !ReadFloat(bytes, cursor, coeff.b)) {
						error = "Truncated probe SH data";
						return false;
					}
				}
			}
		}

		uint32_t lightCount = 0;
		if (!ReadU32(bytes, cursor, lightCount) || lightCount > 65536) {
			error = "Invalid cached local light count";
			return false;
		}
		result.CachedLocalLights.resize(lightCount);
		for (auto& l : result.CachedLocalLights) {
			uint64_t eid = 0; uint32_t type = 0;
			if (!ReadU64(bytes, cursor, eid) || !ReadU32(bytes, cursor, type)) { error = "Truncated cached light"; return false; }
			l.EntityID = UUID(eid);
			l.Type = static_cast<int32_t>(type);
			for (int c = 0; c < 3; ++c) if (!ReadFloat(bytes, cursor, l.Position[c])) { error = "Truncated cached light pos"; return false; }
			if (!ReadFloat(bytes, cursor, l.Range) || !ReadU64(bytes, cursor, l.Hash)) { error = "Truncated cached light hash"; return false; }
		}

		result.Succeeded = true;
		return true;
	}

	uint32_t LightmapBaker::ApplyBakeResultToScene(
		Scene& scene,
		const LightmapBakeResult& result,
		std::vector<Ref<Texture2D>>* outTextures)
	{
		if (!result.Succeeded)
			return 0;

		std::vector<Ref<Texture2D>> pageTextures;
		pageTextures.reserve(result.Pages.size());
		for (size_t i = 0; i < result.Pages.size(); ++i)
			pageTextures.push_back(CreateLightmapTexture(result.Pages[i], "TomCat.Lightmap.Page" + std::to_string(i)));
		if (outTextures)
			*outTextures = pageTextures;

		uint32_t applied = 0;
		for (const auto& inst : result.Instances) {
			if (inst.SubmeshIndex != 0) continue; // Primary submesh / single-mesh mapping
			Entity entity = scene.FindEntityByUUID(inst.EntityID);
			if (!entity) continue;
			Ref<Texture2D> pageTex = (inst.LightmapIndex >= 0 && size_t(inst.LightmapIndex) < pageTextures.size())
				? pageTextures[size_t(inst.LightmapIndex)] : nullptr;
			if (entity.HasComponent<MeshComponent>()) {
				auto& mc = entity.GetComponent<MeshComponent>();
				mc.ReceiveLightmap = pageTex != nullptr;
				mc.LightmapIndex = inst.LightmapIndex;
				mc.LightmapScaleOffset = inst.ScaleOffset;
				mc.LightmapTexture = pageTex;
				++applied;
			} else if (entity.HasComponent<Terrain>()) {
				auto& tc = entity.GetComponent<Terrain>();
				tc.ReceiveLightmap = pageTex != nullptr;
				tc.LightmapIndex = inst.LightmapIndex;
				tc.LightmapScaleOffset = inst.ScaleOffset;
				tc.LightmapTexture = pageTex;
				++applied;
			}
		}

		for (const auto& pv : result.ProbeVolumes) {
			Entity entity = scene.FindEntityByUUID(pv.EntityID);
			if (!entity || !entity.HasComponent<LightProbeVolume>()) continue;
			auto& comp = entity.GetComponent<LightProbeVolume>();
			comp.ResolutionX = pv.Resolution.x;
			comp.ResolutionY = pv.Resolution.y;
			comp.ResolutionZ = pv.Resolution.z;
			comp.BakedSH.resize(pv.Probes.size());
			for (size_t i = 0; i < pv.Probes.size(); ++i)
				comp.BakedSH[i] = pv.Probes[i].Coeffs;
			++comp.BakedRevision;
			++applied;
		}
		return applied;
	}

	bool LightmapBaker::EvaluateLightProbesAt(
		const Scene& scene,
		const glm::vec3& worldPos,
		SH9& outSH,
		float& outWeight)
	{
		outSH.Clear();
		outWeight = 0.0f;
		const auto& registry = scene.GetRegistry();
		auto view = registry.view<const Transform, const LightProbeVolume>();

		struct Candidate {
			int32_t Priority = 0;
			float Weight = 0.0f;
			SH9 SH;
		};
		std::vector<Candidate> candidates;

		for (auto e : view) {
			const auto& pv = view.get<const LightProbeVolume>(e);
			if (!pv.Enabled || pv.BakedSH.empty()) continue;
			const glm::ivec3 res = glm::clamp(glm::ivec3(pv.ResolutionX, pv.ResolutionY, pv.ResolutionZ), glm::ivec3(1), glm::ivec3(32));
			if (pv.BakedSH.size() != size_t(res.x) * size_t(res.y) * size_t(res.z))
				continue;
			const glm::mat4 world = view.get<const Transform>(e).GetTransform();
			const glm::vec3 local = glm::vec3(glm::inverse(world) * glm::vec4(worldPos, 1.0f));
			const glm::vec3 ext = glm::max(pv.Extents, glm::vec3(0.05f));
			const glm::vec3 over = glm::max(glm::abs(local) - ext, glm::vec3(0.0f));
			const float distOutside = glm::length(over);
			float weight = 0.0f;
			if (distOutside <= 1e-5f) {
				weight = 1.0f;
			} else if (pv.BlendDistance > 1e-4f && distOutside < pv.BlendDistance) {
				const float t = 1.0f - (distOutside / pv.BlendDistance);
				weight = t * t * (3.0f - 2.0f * t);
			}
			if (weight <= 1e-4f) continue;

			// Trilinear interpolation over [0, res - 1]
			const glm::vec3 uvw = glm::clamp((local / ext) * 0.5f + 0.5f, glm::vec3(0.0f), glm::vec3(1.0f));
			const glm::vec3 f = uvw * glm::vec3(float(std::max(0, res.x - 1)), float(std::max(0, res.y - 1)), float(std::max(0, res.z - 1)));
			const glm::ivec3 i0 = glm::min(glm::ivec3(glm::floor(f)), res - 1);
			const glm::ivec3 i1 = glm::min(i0 + 1, res - 1);
			const glm::vec3 frac = f - glm::vec3(i0);

			auto sampleGrid = [&](int x, int y, int z) -> SH9 {
				SH9 s;
				s.Coeffs = pv.BakedSH[size_t((z * res.y + y) * res.x + x)];
				return s;
			};

			const SH9 c000 = sampleGrid(i0.x, i0.y, i0.z);
			const SH9 c100 = sampleGrid(i1.x, i0.y, i0.z);
			const SH9 c010 = sampleGrid(i0.x, i1.y, i0.z);
			const SH9 c110 = sampleGrid(i1.x, i1.y, i0.z);
			const SH9 c001 = sampleGrid(i0.x, i0.y, i1.z);
			const SH9 c101 = sampleGrid(i1.x, i0.y, i1.z);
			const SH9 c011 = sampleGrid(i0.x, i1.y, i1.z);
			const SH9 c111 = sampleGrid(i1.x, i1.y, i1.z);

			const SH9 c00 = SH9::Lerp(c000, c100, frac.x);
			const SH9 c10 = SH9::Lerp(c010, c110, frac.x);
			const SH9 c01 = SH9::Lerp(c001, c101, frac.x);
			const SH9 c11 = SH9::Lerp(c011, c111, frac.x);
			const SH9 c0 = SH9::Lerp(c00, c10, frac.y);
			const SH9 c1 = SH9::Lerp(c01, c11, frac.y);
			SH9 interp = SH9::Lerp(c0, c1, frac.z);
			for (auto& coeff : interp.Coeffs)
				coeff *= std::max(0.0f, pv.Intensity);
			candidates.push_back({ pv.Priority, weight, interp });
		}

		if (candidates.empty()) return false;

		// Highest priority wins; equal-priority overlapping volumes blend smoothly by weight.
		std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
			return a.Priority > b.Priority;
		});
		const int32_t topPriority = candidates.front().Priority;
		float totalWeight = 0.0f;
		float maxWeight = 0.0f;
		for (const auto& c : candidates) {
			if (c.Priority != topPriority) break;
			for (size_t k = 0; k < 9; ++k)
				outSH.Coeffs[k] += c.SH.Coeffs[k] * c.Weight;
			totalWeight += c.Weight;
			maxWeight = std::max(maxWeight, c.Weight);
		}
		if (totalWeight <= 1e-5f) return false;
		const float invW = 1.0f / totalWeight;
		for (size_t k = 0; k < 9; ++k)
			outSH.Coeffs[k] *= invW;
		outWeight = glm::clamp(maxWeight, 0.0f, 1.0f);
		return true;
	}

}
