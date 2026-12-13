#include "tcpch.h"
#include "TomCat/Renderer/AdvancedRendering.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>

namespace TomCat {

	// ---- 1. Local Reflection Probes ----

	glm::vec3 CubemapFaceHDR::SampleBilinear(float u, float v) const
	{
		if (Size == 0 || Pixels.size() < static_cast<size_t>(Size) * Size)
			return glm::vec3(0.0f);
		u = std::clamp(u, 0.0f, 1.0f);
		v = std::clamp(v, 0.0f, 1.0f);
		const float fx = u * static_cast<float>(Size - 1);
		const float fy = v * static_cast<float>(Size - 1);
		const uint32_t x0 = static_cast<uint32_t>(std::floor(fx));
		const uint32_t y0 = static_cast<uint32_t>(std::floor(fy));
		const uint32_t x1 = std::min(x0 + 1, Size - 1);
		const uint32_t y1 = std::min(y0 + 1, Size - 1);
		const float tx = fx - static_cast<float>(x0);
		const float ty = fy - static_cast<float>(y0);
		const glm::vec3 c00 = Pixels[static_cast<size_t>(y0) * Size + x0];
		const glm::vec3 c10 = Pixels[static_cast<size_t>(y0) * Size + x1];
		const glm::vec3 c01 = Pixels[static_cast<size_t>(y1) * Size + x0];
		const glm::vec3 c11 = Pixels[static_cast<size_t>(y1) * Size + x1];
		return glm::mix(glm::mix(c00, c10, tx), glm::mix(c01, c11, tx), ty);
	}

	namespace {
		void DirectionToCubemapFaceUV(const glm::vec3& dir, uint32_t& outFace, float& outU, float& outV)
		{
			const glm::vec3 a = glm::abs(dir);
			float ma = 1.0f, sc = 0.0f, tc = 0.0f;
			if (a.x >= a.y && a.x >= a.z)
			{
				ma = std::max(a.x, 1e-6f);
				if (dir.x >= 0.0f) { outFace = 0; sc = -dir.z; tc = -dir.y; }
				else { outFace = 1; sc = dir.z; tc = -dir.y; }
			}
			else if (a.y >= a.x && a.y >= a.z)
			{
				ma = std::max(a.y, 1e-6f);
				if (dir.y >= 0.0f) { outFace = 2; sc = dir.x; tc = dir.z; }
				else { outFace = 3; sc = dir.x; tc = -dir.z; }
			}
			else
			{
				ma = std::max(a.z, 1e-6f);
				if (dir.z >= 0.0f) { outFace = 4; sc = dir.x; tc = -dir.y; }
				else { outFace = 5; sc = -dir.x; tc = -dir.y; }
			}
			outU = 0.5f * (sc / ma + 1.0f);
			outV = 0.5f * (tc / ma + 1.0f);
		}
	}

	glm::vec3 PrefilteredCubemap::SampleDirection(const glm::vec3& dir, float roughness) const
	{
		if (Mips.empty())
			return glm::vec3(0.0f);
		const float len = glm::length(dir);
		const glm::vec3 nd = len > 1e-6f ? dir / len : glm::vec3(0.0f, 1.0f, 0.0f);
		uint32_t face = 0;
		float u = 0.5f, v = 0.5f;
		DirectionToCubemapFaceUV(nd, face, u, v);
		const float maxMip = static_cast<float>(Mips.size() - 1);
		const float mipF = std::clamp(roughness, 0.0f, 1.0f) * maxMip;
		const uint32_t m0 = static_cast<uint32_t>(std::floor(mipF));
		const uint32_t m1 = std::min(m0 + 1, static_cast<uint32_t>(Mips.size() - 1));
		const float frac = mipF - static_cast<float>(m0);
		const glm::vec3 c0 = Mips[m0][face].SampleBilinear(u, v);
		const glm::vec3 c1 = Mips[m1][face].SampleBilinear(u, v);
		return glm::mix(c0, c1, frac);
	}

	glm::vec3 ComputeBoxProjectedDirection(
		const glm::vec3& worldPos,
		const glm::vec3& worldReflDir,
		const ReflectionProbeRuntime& probe,
		bool* outUsedParallax)
	{
		if (outUsedParallax) *outUsedParallax = false;
		const float reflLen = glm::length(worldReflDir);
		if (reflLen <= 1e-6f)
			return glm::vec3(0.0f, 1.0f, 0.0f);
		const glm::vec3 rawDir = worldReflDir / reflLen;
		if (!probe.BoxProjection)
			return rawDir;

		const glm::vec3 halfExt = glm::max(probe.ProjectionHalfExtents, glm::vec3(1e-4f));
		const glm::vec3 localPos = probe.WorldToLocalRot * (worldPos - probe.WorldPosition);
		const glm::vec3 localDir = probe.WorldToLocalRot * rawDir;

		// Point outside projection box falls back cleanly to unprojected reflection direction.
		if (std::abs(localPos.x) > halfExt.x || std::abs(localPos.y) > halfExt.y || std::abs(localPos.z) > halfExt.z)
			return rawDir;

		float tMin = std::numeric_limits<float>::infinity();
		bool foundHit = false;
		for (int axis = 0; axis < 3; ++axis)
		{
			const float d = localDir[axis];
			if (std::abs(d) <= 1e-6f)
				continue; // Parallel axis: skip cleanly without division by zero
			const float plane = (d > 0.0f) ? halfExt[axis] : -halfExt[axis];
			const float t = (plane - localPos[axis]) / d;
			if (t > 1e-5f && t < tMin)
			{
				tMin = t;
				foundHit = true;
			}
		}

		if (!foundHit || !std::isfinite(tMin))
			return rawDir;

		const glm::vec3 hitLocal = localPos + localDir * tMin;
		const glm::vec3 correctedLocal = hitLocal - probe.CaptureOffsetLocal;
		const float corrLen = glm::length(correctedLocal);
		if (corrLen <= 1e-6f)
			return rawDir;

		if (outUsedParallax) *outUsedParallax = true;
		return glm::normalize(probe.LocalToWorldRot * (correctedLocal / corrLen));
	}

	PrefilteredCubemap PrefilterCubemapMips(
		const std::array<CubemapFaceHDR, 6>& baseFaces,
		uint32_t maxMips)
	{
		PrefilteredCubemap result;
		const uint32_t baseSize = baseFaces[0].Size;
		if (baseSize == 0)
			return result;
		result.BaseResolution = baseSize;
		result.Mips.push_back(baseFaces);

		uint32_t curSize = baseSize;
		while (result.Mips.size() < std::max<uint32_t>(1, maxMips) && curSize > 1)
		{
			const auto& prev = result.Mips.back();
			const uint32_t nextSize = std::max<uint32_t>(1, curSize / 2);
			std::array<CubemapFaceHDR, 6> nextMip;
			for (uint32_t f = 0; f < 6; ++f)
			{
				nextMip[f].Size = nextSize;
				nextMip[f].Pixels.resize(static_cast<size_t>(nextSize) * nextSize, glm::vec3(0.0f));
				for (uint32_t y = 0; y < nextSize; ++y)
				{
					for (uint32_t x = 0; x < nextSize; ++x)
					{
						glm::vec3 sum(0.0f);
						uint32_t count = 0;
						for (uint32_t dy = 0; dy < 2; ++dy)
						{
							for (uint32_t dx = 0; dx < 2; ++dx)
							{
								const uint32_t sx = std::min(x * 2 + dx, prev[f].Size - 1);
								const uint32_t sy = std::min(y * 2 + dy, prev[f].Size - 1);
								sum += prev[f].Pixels[static_cast<size_t>(sy) * prev[f].Size + sx];
								count++;
							}
						}
						nextMip[f].Pixels[static_cast<size_t>(y) * nextSize + x] = sum / static_cast<float>(std::max<uint32_t>(1, count));
					}
				}
			}
			result.Mips.push_back(std::move(nextMip));
			curSize = nextSize;
		}
		return result;
	}

	uint64_t ComputeReflectionProbeCacheKey(
		UUID probeId, uint64_t sceneGeometryHash, uint64_t lightingHash,
		uint32_t resolution, uint32_t cullingMask)
	{
		uint64_t h = 14695981039346656037ULL;
		auto mix = [&](uint64_t v) { h ^= v; h *= 1099511628211ULL; };
		mix(static_cast<uint64_t>(probeId));
		mix(sceneGeometryHash);
		mix(lightingHash);
		mix(resolution);
		mix(cullingMask);
		return h;
	}

	ReflectionBlendResult BlendReflectionProbes(
		const glm::vec3& worldPos,
		const glm::vec3& worldNormal,
		const glm::vec3& viewDir,
		float roughness,
		const std::vector<ReflectionProbeRuntime>& probes,
		const glm::vec3& skySpecular,
		const glm::vec3& ssrColor,
		float ssrConfidence)
	{
		ReflectionBlendResult out;
		const glm::vec3 n = glm::length(worldNormal) > 1e-6f ? glm::normalize(worldNormal) : glm::vec3(0.0f, 1.0f, 0.0f);
		const glm::vec3 v = glm::length(viewDir) > 1e-6f ? glm::normalize(viewDir) : glm::vec3(0.0f, 0.0f, 1.0f);
		const glm::vec3 refl = glm::reflect(-v, n);

		struct Candidate
		{
			const ReflectionProbeRuntime* Probe = nullptr;
			float Weight = 0.0f;
		};
		std::vector<Candidate> hits;
		for (const auto& p : probes)
		{
			if (!p.Cubemap || p.Cubemap->Mips.empty())
				continue;
			const glm::vec3 local = p.WorldToLocalRot * (worldPos - p.WorldPosition);
			const glm::vec3 half = glm::max(p.InfluenceHalfExtents, glm::vec3(1e-4f));
			const glm::vec3 distToEdge = half - glm::abs(local);
			const float minEdge = std::min({ distToEdge.x, distToEdge.y, distToEdge.z });
			if (minEdge <= 0.0f)
				continue;
			const float blendDist = std::max(1e-4f, p.BlendDistance);
			const float w = std::clamp(minEdge / blendDist, 0.0f, 1.0f);
			hits.push_back({ &p, w });
		}

		std::sort(hits.begin(), hits.end(), [](const Candidate& a, const Candidate& b) {
			if (a.Probe->Priority != b.Probe->Priority)
				return a.Probe->Priority > b.Probe->Priority;
			return a.Weight > b.Weight;
		});

		glm::vec3 envColor(0.0f);
		float remaining = 1.0f;
		if (!hits.empty())
		{
			const auto& c0 = hits[0];
			const float w0 = std::min(c0.Weight, remaining);
			const glm::vec3 d0 = ComputeBoxProjectedDirection(worldPos, refl, *c0.Probe);
			envColor += c0.Probe->Cubemap->SampleDirection(d0, roughness) * (c0.Probe->Intensity * w0);
			out.PrimaryProbeId = c0.Probe->Id;
			out.PrimaryWeight = w0;
			remaining -= w0;
		}
		if (hits.size() >= 2 && remaining > 1e-4f)
		{
			const auto& c1 = hits[1];
			const float w1 = std::min(c1.Weight, remaining);
			const glm::vec3 d1 = ComputeBoxProjectedDirection(worldPos, refl, *c1.Probe);
			envColor += c1.Probe->Cubemap->SampleDirection(d1, roughness) * (c1.Probe->Intensity * w1);
			out.SecondaryProbeId = c1.Probe->Id;
			out.SecondaryWeight = w1;
			remaining -= w1;
		}
		out.SkyWeight = std::max(0.0f, remaining);
		envColor += skySpecular * out.SkyWeight;

		// Energy-conserving SSR replacement: never double-accumulate specular radiance.
		const float ssrW = std::clamp(ssrConfidence, 0.0f, 1.0f);
		out.Color = glm::mix(envColor, ssrColor, ssrW);
		return out;
	}

	// ---- 2. Point Light 6-Face Cubemap Shadows ----

	void PointLightShadowManager::SetBudget(uint32_t maxShadowCastingPointLights, uint32_t defaultFaceResolution)
	{
		m_MaxLights = std::max<uint32_t>(1, maxShadowCastingPointLights);
		m_DefaultResolution = std::clamp<uint32_t>(defaultFaceResolution, 64, 1024);
	}

	std::array<glm::mat4, 6> PointLightShadowManager::BuildCubemapFaceMatrices(
		const glm::vec3& lightPosition, float nearPlane, float farPlane)
	{
		const float n = std::max(0.01f, nearPlane);
		const float f = std::max(n + 0.1f, farPlane);
		const glm::mat4 proj = glm::perspective(glm::radians(90.0f), 1.0f, n, f);
		return {
			proj * glm::lookAt(lightPosition, lightPosition + glm::vec3( 1,  0,  0), glm::vec3(0, -1,  0)),
			proj * glm::lookAt(lightPosition, lightPosition + glm::vec3(-1,  0,  0), glm::vec3(0, -1,  0)),
			proj * glm::lookAt(lightPosition, lightPosition + glm::vec3( 0,  1,  0), glm::vec3(0,  0,  1)),
			proj * glm::lookAt(lightPosition, lightPosition + glm::vec3( 0, -1,  0), glm::vec3(0,  0, -1)),
			proj * glm::lookAt(lightPosition, lightPosition + glm::vec3( 0,  0,  1), glm::vec3(0, -1,  0)),
			proj * glm::lookAt(lightPosition, lightPosition + glm::vec3( 0,  0, -1), glm::vec3(0, -1,  0))
		};
	}

	std::vector<PointLightShadowSlot> PointLightShadowManager::SelectAndUpdate(
		const glm::vec3& cameraPosition,
		const std::vector<PointLightShadowCandidate>& candidates)
	{
		struct Scored
		{
			const PointLightShadowCandidate* Light = nullptr;
			float Score = 0.0f;
			bool WasCached = false;
		};
		std::vector<Scored> scored;
		scored.reserve(candidates.size());
		for (const auto& c : candidates)
		{
			const float dist = std::max(0.25f, glm::length(c.Position - cameraPosition));
			const bool wasCached = std::find(m_CachedLights.begin(), m_CachedLights.end(), c.LightId) != m_CachedLights.end();
			// Screen impact (range/dist) + intensity + history stickiness + moving light urgency.
			float score = (c.Range * std::max(0.1f, c.Intensity)) / dist;
			if (wasCached) score *= 1.15f;
			if (c.MovedThisFrame || c.OccluderDirty) score *= 1.25f;
			scored.push_back({ &c, score, wasCached });
		}
		std::sort(scored.begin(), scored.end(), [](const Scored& a, const Scored& b) {
			return a.Score > b.Score;
		});

		const size_t keepCount = std::min<size_t>(scored.size(), m_MaxLights);
		m_LastEvictedCount = static_cast<uint32_t>(scored.size() - keepCount);

		std::vector<PointLightShadowSlot> slots;
		std::vector<UUID> nextCached;
		slots.reserve(keepCount);
		nextCached.reserve(keepCount);
		for (size_t i = 0; i < keepCount; ++i)
		{
			const auto* l = scored[i].Light;
			PointLightShadowSlot slot;
			slot.LightId = l->LightId;
			slot.Resolution = m_DefaultResolution;
			slot.NeedsRedraw = !scored[i].WasCached || l->MovedThisFrame || l->OccluderDirty;
			slot.FaceViewProjections = BuildCubemapFaceMatrices(l->Position, 0.05f, std::max(0.5f, l->Range));
			slots.push_back(slot);
			nextCached.push_back(l->LightId);
		}
		m_CachedLights = std::move(nextCached);
		return slots;
	}

	// ---- 3. Shadowmask 4-Channel Allocator ----

	std::vector<ShadowmaskChannelAssignment> ShadowmaskAllocator::AllocateChannels(
		const std::vector<MixedLightDesc>& mixedLights)
	{
		const size_t n = mixedLights.size();
		std::vector<ShadowmaskChannelAssignment> results(n);
		auto overlaps = [&](size_t i, size_t j) -> bool {
			const auto& a = mixedLights[i];
			const auto& b = mixedLights[j];
			if (a.IsDirectional || b.IsDirectional)
				return true;
			const float sumR = std::max(0.0f, a.Range) + std::max(0.0f, b.Range);
			return glm::length(a.Position - b.Position) < sumR;
		};

		for (size_t i = 0; i < n; ++i)
		{
			results[i].LightId = mixedLights[i].LightId;
			bool usedChannels[4] = { false, false, false, false };
			for (size_t j = 0; j < i; ++j)
			{
				if (results[j].Channel >= 0 && results[j].Channel < 4 && overlaps(i, j))
					usedChannels[results[j].Channel] = true;
			}
			int chosen = -1;
			for (int ch = 0; ch < 4; ++ch)
			{
				if (!usedChannels[ch]) { chosen = ch; break; }
			}
			if (chosen >= 0)
			{
				results[i].Channel = chosen;
				results[i].FallbackRealtime = false;
			}
			else
			{
				results[i].Channel = -1;
				results[i].FallbackRealtime = true;
				results[i].Diagnostic = "Exceeded 4 overlapping Shadowmask channels; falling back to realtime shadows.";
			}
		}
		return results;
	}

	float ShadowmaskAllocator::BlendShadowmaskVisibility(
		float realtimeVisibility, float bakedVisibility,
		float viewDistance, float shadowDistance, float fadeRange)
	{
		const float safeFade = std::max(1e-4f, fadeRange);
		const float t = std::clamp((viewDistance - (shadowDistance - safeFade)) / safeFade, 0.0f, 1.0f);
		return glm::mix(std::clamp(realtimeVisibility, 0.0f, 1.0f),
			std::clamp(bakedVisibility, 0.0f, 1.0f), t);
	}

	// ---- 4. Decals ----

	DecalProjectionSample EvaluateDecalProjection(
		const glm::vec3& worldPos,
		const glm::vec3& worldNormal,
		uint32_t receiverLayerBit,
		const DecalInstance& decal)
	{
		DecalProjectionSample out;
		if ((decal.ReceiverLayerMask & receiverLayerBit) == 0)
			return out;

		const glm::vec3 local = decal.WorldToLocalRot * (worldPos - decal.Position);
		const glm::vec3 half = glm::max(decal.HalfExtents, glm::vec3(1e-4f));
		if (std::abs(local.x) > half.x || std::abs(local.y) > half.y || std::abs(local.z) > half.z)
			return out;

		// Projection axis is local -Z (forward); reject back-facing surfaces to prevent thin-wall bleed.
		const glm::vec3 localNormal = glm::normalize(decal.WorldToLocalRot * worldNormal);
		const float minCos = std::cos(glm::radians(std::clamp(decal.MaxNormalAngleDeg, 0.0f, 89.0f)));
		if (localNormal.z < minCos)
			return out;

		out.Hit = true;
		out.UV = glm::vec2(local.x / (2.0f * half.x) + 0.5f, local.y / (2.0f * half.y) + 0.5f);
		const float zFade = 1.0f - std::clamp(std::abs(local.z) / half.z, 0.0f, 1.0f);
		const float angleFade = std::clamp((localNormal.z - minCos) / std::max(1e-4f, 1.0f - minCos), 0.0f, 1.0f);
		out.Fade = std::clamp(zFade * angleFade, 0.0f, 1.0f);
		out.Albedo = decal.AlbedoTint;
		out.Albedo.a *= out.Fade;
		out.Roughness = decal.Roughness;
		return out;
	}

	DecalTileGridResult BinDecalsToTiles(
		const std::vector<DecalInstance>& decals,
		const glm::mat4& viewProjection,
		uint32_t viewportWidth,
		uint32_t viewportHeight,
		uint32_t tileSize,
		uint32_t maxPerTile)
	{
		DecalTileGridResult res;
		const uint32_t safeTile = std::max<uint32_t>(4, tileSize);
		res.TilesX = (std::max<uint32_t>(1, viewportWidth) + safeTile - 1) / safeTile;
		res.TilesY = (std::max<uint32_t>(1, viewportHeight) + safeTile - 1) / safeTile;
		res.MaxPerTile = std::max<uint32_t>(1, maxPerTile);
		res.TileDecalIndices.resize(static_cast<size_t>(res.TilesX) * res.TilesY);
		std::vector<bool> tileOverflowed(res.TileDecalIndices.size(), false);

		for (uint32_t di = 0; di < static_cast<uint32_t>(decals.size()); ++di)
		{
			const auto& d = decals[di];
			const glm::mat3 localToWorld = glm::transpose(d.WorldToLocalRot);
			float minX = 1.0f, minY = 1.0f, maxX = -1.0f, maxY = -1.0f;
			bool anyInFront = false;
			for (int corner = 0; corner < 8; ++corner)
			{
				const glm::vec3 s(
					(corner & 1) ? d.HalfExtents.x : -d.HalfExtents.x,
					(corner & 2) ? d.HalfExtents.y : -d.HalfExtents.y,
					(corner & 4) ? d.HalfExtents.z : -d.HalfExtents.z);
				const glm::vec3 wp = d.Position + localToWorld * s;
				const glm::vec4 clip = viewProjection * glm::vec4(wp, 1.0f);
				if (clip.w <= 1e-4f) continue;
				anyInFront = true;
				const glm::vec2 ndc = glm::vec2(clip.x, clip.y) / clip.w;
				minX = std::min(minX, ndc.x);
				minY = std::min(minY, ndc.y);
				maxX = std::max(maxX, ndc.x);
				maxY = std::max(maxY, ndc.y);
			}
			if (!anyInFront || maxX < -1.0f || minX > 1.0f || maxY < -1.0f || minY > 1.0f)
				continue;

			const uint32_t tx0 = static_cast<uint32_t>(std::clamp((minX * 0.5f + 0.5f) * res.TilesX, 0.0f, static_cast<float>(res.TilesX - 1)));
			const uint32_t tx1 = static_cast<uint32_t>(std::clamp((maxX * 0.5f + 0.5f) * res.TilesX, 0.0f, static_cast<float>(res.TilesX - 1)));
			const uint32_t ty0 = static_cast<uint32_t>(std::clamp((minY * 0.5f + 0.5f) * res.TilesY, 0.0f, static_cast<float>(res.TilesY - 1)));
			const uint32_t ty1 = static_cast<uint32_t>(std::clamp((maxY * 0.5f + 0.5f) * res.TilesY, 0.0f, static_cast<float>(res.TilesY - 1)));
			for (uint32_t ty = ty0; ty <= ty1; ++ty)
			{
				for (uint32_t tx = tx0; tx <= tx1; ++tx)
				{
					const size_t idx = static_cast<size_t>(ty) * res.TilesX + tx;
					if (res.TileDecalIndices[idx].size() < res.MaxPerTile)
						res.TileDecalIndices[idx].push_back(di);
					else if (!tileOverflowed[idx])
					{
						tileOverflowed[idx] = true;
						res.OverflowTileCount++;
					}
				}
			}
		}
		return res;
	}

	// ---- 5. Transparent Refraction & Water ----

	WaterEvalOutput EvaluateWaterSurface(const WaterEvalInput& input)
	{
		WaterEvalOutput out;
		const float t = input.TimeSeconds * input.RippleSpeed;
		const float s = std::max(0.01f, input.RippleScale);
		// Dual-layer animated wave slopes.
		const float w1x = std::cos(input.WorldPos.x * s * 1.7f + t * 1.3f) * 0.08f;
		const float w1z = std::sin(input.WorldPos.z * s * 1.4f - t * 1.1f) * 0.08f;
		const float w2x = std::sin((input.WorldPos.x + input.WorldPos.z) * s * 2.9f - t * 1.9f) * 0.05f;
		const float w2z = std::cos((input.WorldPos.z - input.WorldPos.x) * s * 2.5f + t * 1.6f) * 0.05f;
		out.SurfaceNormal = glm::normalize(glm::vec3(-(w1x + w2x), 1.0f, -(w1z + w2z)));

		const float waterThickness = std::max(0.0f, input.SceneDepth - input.WaterDepth);
		const float absorb = 1.0f - std::exp(-waterThickness / std::max(0.05f, input.AbsorptionDepth));
		out.AbsorbedColor = glm::mix(input.ShallowColor, input.DeepColor, std::clamp(absorb, 0.0f, 1.0f));

		const glm::vec3 viewDir = glm::length(input.CameraPos - input.WorldPos) > 1e-6f
			? glm::normalize(input.CameraPos - input.WorldPos) : glm::vec3(0.0f, 1.0f, 0.0f);
		const float ndotv = std::clamp(glm::dot(out.SurfaceNormal, viewDir), 0.0f, 1.0f);
		const float f0 = 0.02f;
		out.Fresnel = f0 + (1.0f - f0) * std::pow(1.0f - ndotv, std::max(1.0f, input.FresnelPower));

		if (input.LowQualityDisableRefraction || waterThickness <= 1e-4f)
		{
			out.RefractedUV = input.ScreenUV;
			out.RefractionValid = false;
			return out;
		}

		// Depth-attenuated refraction offset clamped cleanly inside screen edges to avoid bleeding.
		const float depthScale = std::clamp(waterThickness / 1.5f, 0.0f, 1.0f);
		const glm::vec2 offset = glm::vec2(out.SurfaceNormal.x, out.SurfaceNormal.z) * (input.RefractionStrength * depthScale);
		const glm::vec2 candidateUV = input.ScreenUV + offset;
		if (candidateUV.x <= 0.001f || candidateUV.x >= 0.999f || candidateUV.y <= 0.001f || candidateUV.y >= 0.999f)
		{
			out.RefractedUV = glm::clamp(candidateUV, glm::vec2(0.001f), glm::vec2(0.999f));
			out.RefractionValid = false;
		}
		else
		{
			out.RefractedUV = candidateUV;
			out.RefractionValid = true;
		}
		return out;
	}

	// ---- 6. Volumetric Fog Froxel Grid ----

	FroxelFogGrid::FroxelFogGrid(uint32_t gridX, uint32_t gridY, uint32_t gridZ)
	{
		Resize(gridX, gridY, gridZ);
	}

	void FroxelFogGrid::Resize(uint32_t gridX, uint32_t gridY, uint32_t gridZ)
	{
		m_GridX = std::max<uint32_t>(1, gridX);
		m_GridY = std::max<uint32_t>(1, gridY);
		m_GridZ = std::max<uint32_t>(1, gridZ);
		const size_t total = static_cast<size_t>(m_GridX) * m_GridY * m_GridZ;
		m_DensityScattering.assign(total, glm::vec4(0.0f));
		m_HistoryGrid.assign(total, glm::vec4(0.0f));
		m_IntegratedGrid.assign(total, glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
		m_HistoryValid = false;
	}

	void FroxelFogGrid::InvalidateHistory()
	{
		m_HistoryValid = false;
	}

	void FroxelFogGrid::BuildAndIntegrate(
		float nearPlane, float farPlane,
		const glm::vec3& fogAlbedo,
		float baseDensity,
		float scatteringAnisotropy,
		float directionalVisibility,
		float temporalBlend)
	{
		const float safeNear = std::max(0.05f, nearPlane);
		const float safeFar = std::max(safeNear + 1.0f, farPlane);
		const float density = std::max(0.0f, baseDensity);
		const float phase = 1.0f + std::clamp(scatteringAnisotropy, -0.8f, 0.8f) * 0.5f;
		const float vis = std::clamp(directionalVisibility, 0.0f, 1.0f);
		const float blend = m_HistoryValid ? std::clamp(temporalBlend, 0.0f, 0.95f) : 0.0f;

		const size_t sliceStride = static_cast<size_t>(m_GridX) * m_GridY;
		for (uint32_t y = 0; y < m_GridY; ++y)
		{
			for (uint32_t x = 0; x < m_GridX; ++x)
			{
				glm::vec3 accumLight(0.0f);
				float transmittance = 1.0f;
				for (uint32_t z = 0; z < m_GridZ; ++z)
				{
					const size_t idx = static_cast<size_t>(z) * sliceStride + static_cast<size_t>(y) * m_GridX + x;
					const float t0 = static_cast<float>(z) / static_cast<float>(m_GridZ);
					const float t1 = static_cast<float>(z + 1) / static_cast<float>(m_GridZ);
					const float d0 = safeNear * std::pow(safeFar / safeNear, t0);
					const float d1 = safeNear * std::pow(safeFar / safeNear, t1);
					const float sliceThickness = std::max(1e-4f, d1 - d0);

					glm::vec4 cur(fogAlbedo * (density * phase * (0.25f + 0.75f * vis)), density);
					if (blend > 0.0f)
						cur = glm::mix(cur, m_HistoryGrid[idx], blend);
					m_DensityScattering[idx] = cur;
					m_HistoryGrid[idx] = cur;

					const float sliceTrans = std::exp(-cur.a * sliceThickness);
					const glm::vec3 sliceScatter = (cur.a > 1e-6f)
						? (glm::vec3(cur) * ((1.0f - sliceTrans) / cur.a))
						: (glm::vec3(cur) * sliceThickness);
					accumLight += transmittance * sliceScatter;
					transmittance *= sliceTrans;
					m_IntegratedGrid[idx] = glm::vec4(accumLight, transmittance);
				}
			}
		}
		m_HistoryValid = true;
	}

	glm::vec4 FroxelFogGrid::SampleAtDepth(const glm::vec2& uv, float linearDepth, float nearPlane, float farPlane) const
	{
		if (m_IntegratedGrid.empty())
			return glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
		const float safeNear = std::max(0.05f, nearPlane);
		const float safeFar = std::max(safeNear + 1.0f, farPlane);
		const float d = std::clamp(linearDepth, safeNear, safeFar);
		const float zNorm = std::log(d / safeNear) / std::log(safeFar / safeNear);
		const uint32_t x = static_cast<uint32_t>(std::clamp(uv.x, 0.0f, 0.9999f) * m_GridX);
		const uint32_t y = static_cast<uint32_t>(std::clamp(uv.y, 0.0f, 0.9999f) * m_GridY);
		const uint32_t z = static_cast<uint32_t>(std::clamp(zNorm, 0.0f, 0.9999f) * m_GridZ);
		const size_t idx = static_cast<size_t>(z) * m_GridX * m_GridY + static_cast<size_t>(y) * m_GridX + x;
		return m_IntegratedGrid[idx];
	}

	// ---- 7. Separable Subsurface Scattering Filter ----

	std::vector<glm::vec3> SeparableSSSFilter::FilterScanline(
		const std::vector<SSSPixel>& scanline,
		const SubsurfaceProfile& profile)
	{
		const size_t n = scanline.size();
		std::vector<glm::vec3> out(n, glm::vec3(0.0f));
		const int radius = std::clamp(static_cast<int>(std::ceil(profile.ScatterRadius)), 1, 8);
		const float sigma = std::max(0.25f, profile.ScatterRadius * 0.5f);
		const float inv2Sigma2 = 1.0f / (2.0f * sigma * sigma);

		for (size_t i = 0; i < n; ++i)
		{
			const auto& center = scanline[i];
			// Zero thickness falls back cleanly to standard PBR diffuse (no scatter).
			if (center.Thickness <= 1e-4f)
			{
				out[i] = center.Diffuse;
				continue;
			}
			glm::vec3 sum(0.0f);
			glm::vec3 weightSum(0.0f);
			for (int k = -radius; k <= radius; ++k)
			{
				const int j = static_cast<int>(i) + k;
				if (j < 0 || j >= static_cast<int>(n))
					continue;
				const auto& tap = scanline[static_cast<size_t>(j)];
				if (tap.Thickness <= 1e-4f)
					continue;
				// Reject across depth silhouettes and sharp normal creases (ear/nose/eye boundaries).
				if (std::abs(tap.Depth - center.Depth) > profile.DepthRejectThreshold)
					continue;
				if (glm::dot(tap.Normal, center.Normal) < profile.NormalRejectCos)
					continue;

				const float spatial = std::exp(-static_cast<float>(k * k) * inv2Sigma2);
				const glm::vec3 kernel = (k == 0) ? glm::vec3(1.0f) : (profile.ScatterColor * (spatial * center.Thickness));
				sum += tap.Diffuse * kernel;
				weightSum += kernel;
			}
			out[i] = glm::vec3(
				weightSum.r > 1e-6f ? sum.r / weightSum.r : center.Diffuse.r,
				weightSum.g > 1e-6f ? sum.g / weightSum.g : center.Diffuse.g,
				weightSum.b > 1e-6f ? sum.b / weightSum.b : center.Diffuse.b);
		}
		return out;
	}

} // namespace TomCat
