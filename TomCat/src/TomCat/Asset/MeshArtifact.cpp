#include "tcpch.h"
#include "MeshArtifact.h"
#include "SkeletonImport.h"
#include "TomCat/Asset/TextureArtifact.h"
#include "TomCat/Math/MeshTangents.h"
#include "TomCat/Utils/PathUtils.h"

#ifndef TC_PLATFORM_WEB
#include <stb_image.h>
#include "TomCat/Utils/PngWriter.h"
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/postprocess.h>
#include <assimp/material.h>
#include <assimp/GltfMaterial.h>
#include <assimp/MemoryIOWrapper.h>
#include <assimp/DefaultIOSystem.h>
#include <fstream>
#include <glm/gtc/matrix_inverse.hpp>
#include <sstream>
#endif

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <functional>
#include <map>
#include <unordered_map>
#include <meshoptimizer.h>
#include <locale>
#include <sstream>
#include <string_view>
#include <tuple>

namespace TomCat {

	namespace {

#ifndef TC_PLATFORM_WEB
		class ModelSourceIO : public Assimp::IOSystem {
		public:
			ModelSourceIO(std::filesystem::path path, std::span<const uint8_t> bytes, std::vector<std::filesystem::path>* paths = nullptr)
				: m_Path(path.lexically_normal()), m_Bytes(bytes), m_Paths(paths) {}
			bool Exists(const char* path) const override {
				return UTF8ToPath(path).lexically_normal() == m_Path || m_Default.Exists(path);
			}
			Assimp::IOStream* Open(const char* path, const char* mode = "rb") override {
				if (UTF8ToPath(path).lexically_normal() == m_Path)
					return new Assimp::MemoryIOStream(m_Bytes.data(), m_Bytes.size());
				auto* stream = m_Default.Open(path, mode);
				if (stream && m_Paths) m_Paths->push_back(UTF8ToPath(path).lexically_normal());
				return stream;
			}
			char getOsSeparator() const override { return m_Default.getOsSeparator(); }
			void Close(Assimp::IOStream* stream) override { delete stream; }
		private:
			Assimp::DefaultIOSystem m_Default;
			std::filesystem::path m_Path;
			std::span<const uint8_t> m_Bytes;
			std::vector<std::filesystem::path>* m_Paths;
		};
#endif
		constexpr std::array<uint8_t, 4> kMagic = { 'T', 'C', 'M', 'S' };
		constexpr uint32_t kVersion = 1;
		constexpr uint32_t kHeaderSize = 32;
		constexpr uint64_t kMaximumSourceBytes = 512ULL * 1024ULL * 1024ULL;
		constexpr uint32_t kMaximumVertices = 16'000'000;
		constexpr uint32_t kMaximumIndices = 48'000'000;

		struct Vec2 { float X = 0.0f, Y = 0.0f; };
		struct Vec3 { float X = 0.0f, Y = 0.0f, Z = 0.0f; };
		struct VertexBuild
		{
			MeshArtifactVertex Vertex;
			bool HasNormal = false;
			Vec3 AccumulatedNormal;
		};

		void AppendU32(std::vector<uint8_t>& output, uint32_t value)
		{
			for (uint32_t shift = 0; shift < 32; shift += 8)
				output.push_back(static_cast<uint8_t>(value >> shift));
		}

		bool ReadU32(std::span<const uint8_t> bytes, size_t offset, uint32_t& value)
		{
			if (offset > bytes.size() || bytes.size() - offset < 4)
				return false;
			value = 0;
			for (uint32_t index = 0; index < 4; ++index)
				value |= static_cast<uint32_t>(bytes[offset + index]) << (index * 8);
			return true;
		}

		// v3 appends a chain to each material record (one chain for a plain OBJ).
		bool ReadLods(std::span<const uint8_t> bytes, size_t& cursor, uint32_t baseCount,
			uint32_t vertexCount, MeshLodIndices* output = nullptr)
		{
			uint32_t levels = 0;
			if (!ReadU32(bytes, cursor, levels) || levels > 3) return false;
			cursor += 4;
			for (uint32_t l = 0; l < levels; ++l) {
				uint32_t count = 0;
				if (!ReadU32(bytes, cursor, count) || !count || count % 3 || count >= baseCount) return false;
				cursor += 4;
				if (count > (bytes.size() - cursor) / 4) return false;
				auto* indices = output ? &output->emplace_back(count) : nullptr;
				for (uint32_t j = 0; j < count; ++j, cursor += 4) {
					uint32_t value;
					if (!ReadU32(bytes, cursor, value) || value >= vertexCount) return false;
					if (indices) (*indices)[j] = value;
				}
				baseCount = count;
			}
			return true;
		}

		void AppendFloat(std::vector<uint8_t>& output, float value)
		{
			AppendU32(output, std::bit_cast<uint32_t>(value));
		}

		bool ReadFloat(std::span<const uint8_t> bytes, size_t offset, float& value)
		{
			uint32_t raw = 0;
			if (!ReadU32(bytes, offset, raw))
				return false;
			value = std::bit_cast<float>(raw);
			return std::isfinite(value);
		}

        bool ReadPBR(std::span<const uint8_t> bytes,size_t& cursor,MeshArtifactPart* part) {
            uint32_t flags=0;
            if(!ReadU32(bytes,cursor,flags) || (flags & ~7u) || (flags & 3u)>2) return false;
            cursor+=4;
            MeshArtifactMaterial values;
            values.Mode=flags&3u;values.DoubleSided=(flags&4u)!=0;
            for(float* v:{&values.Metallic,&values.Roughness,&values.NormalScale,&values.AlphaCutoff,
                &values.Emission[0],&values.Emission[1],&values.Emission[2]}) {
                if(!ReadFloat(bytes,cursor,*v))return false;
                cursor+=4;
            }
            for(auto& map:values.Maps) {
                uint32_t n=0;if(!ReadU32(bytes,cursor,n) || n>64*1024*1024)return false;
                cursor+=4;if(n>bytes.size()-cursor)return false;
                if(part)map.assign(bytes.begin()+cursor,bytes.begin()+cursor+n);
                cursor+=n;
            }
            if(part){part->Material=std::move(values);part->HasPBR=true;}
            return true;
        }
        void AppendPBR(std::vector<uint8_t>& out,const MeshArtifactMaterial& p) {
            AppendU32(out,p.Mode|(p.DoubleSided?4u:0u));
            for(float v:{p.Metallic,p.Roughness,p.NormalScale,p.AlphaCutoff,p.Emission[0],p.Emission[1],p.Emission[2]}) AppendFloat(out,v);
            for(auto& map:p.Maps){AppendU32(out,static_cast<uint32_t>(map.size()));out.insert(out.end(),map.begin(),map.end());}
        }
        void AppendMorphTargets(std::vector<uint8_t>& out, const std::vector<MeshArtifactMorphTarget>& targets) {
            if (targets.empty()) return;
            out.insert(out.end(), { 'M', 'R', 'P', 'H' });
            AppendU32(out, static_cast<uint32_t>(targets.size()));
            for (const auto& t : targets) {
                AppendU32(out, static_cast<uint32_t>(t.Name.size()));
                out.insert(out.end(), t.Name.begin(), t.Name.end());
                AppendU32(out, static_cast<uint32_t>(t.PositionDeltas.size()));
                for (const auto& d : t.PositionDeltas) { AppendFloat(out, d[0]); AppendFloat(out, d[1]); AppendFloat(out, d[2]); }
                AppendU32(out, static_cast<uint32_t>(t.NormalDeltas.size()));
                for (const auto& d : t.NormalDeltas) { AppendFloat(out, d[0]); AppendFloat(out, d[1]); AppendFloat(out, d[2]); }
            }
        }
        bool ReadMorphTargets(std::span<const uint8_t> bytes, size_t& cursor, uint32_t vertexCount,
            std::vector<MeshArtifactMorphTarget>* output) {
            if (cursor == bytes.size()) return true;
            if (bytes.size() - cursor < 8) return false;
            if (bytes[cursor] != 'M' || bytes[cursor + 1] != 'R' || bytes[cursor + 2] != 'P' || bytes[cursor + 3] != 'H')
                return false;
            cursor += 4;
            uint32_t count = 0;
            if (!ReadU32(bytes, cursor, count) || count > 256) return false;
            cursor += 4;
            for (uint32_t i = 0; i < count; ++i) {
                uint32_t nameLen = 0;
                if (!ReadU32(bytes, cursor, nameLen) || nameLen > 256 || nameLen > bytes.size() - cursor - 4) return false;
                cursor += 4;
                std::string name(reinterpret_cast<const char*>(bytes.data() + cursor), nameLen);
                cursor += nameLen;
                uint32_t posCount = 0;
                if (!ReadU32(bytes, cursor, posCount) || posCount != vertexCount) return false;
                cursor += 4;
                if (static_cast<uint64_t>(posCount) * 12ULL > bytes.size() - cursor) return false;
                MeshArtifactMorphTarget target;
                if (output) { target.Name = std::move(name); target.PositionDeltas.resize(posCount); }
                for (uint32_t v = 0; v < posCount; ++v) {
                    float x = 0, y = 0, z = 0;
                    if (!ReadFloat(bytes, cursor, x) || !ReadFloat(bytes, cursor + 4, y) || !ReadFloat(bytes, cursor + 8, z))
                        return false;
                    cursor += 12;
                    if (output) target.PositionDeltas[v] = { x, y, z };
                }
                uint32_t normCount = 0;
                if (!ReadU32(bytes, cursor, normCount) || (normCount != 0 && normCount != vertexCount)) return false;
                cursor += 4;
                if (static_cast<uint64_t>(normCount) * 12ULL > bytes.size() - cursor) return false;
                if (output) target.NormalDeltas.resize(normCount);
                for (uint32_t v = 0; v < normCount; ++v) {
                    float x = 0, y = 0, z = 0;
                    if (!ReadFloat(bytes, cursor, x) || !ReadFloat(bytes, cursor + 4, y) || !ReadFloat(bytes, cursor + 8, z))
                        return false;
                    cursor += 12;
                    if (output) target.NormalDeltas[v] = { x, y, z };
                }
                if (output) output->push_back(std::move(target));
            }
            return true;
        }
#ifndef TC_PLATFORM_WEB
        std::vector<uint8_t> ReadModelTexture(const aiScene* scene,const aiMaterial* material,
                const std::filesystem::path& source,std::initializer_list<aiTextureType> types) {
            aiString name;
            for(auto type:types) if(material->GetTexture(type,0,&name)==AI_SUCCESS && name.length) break;
            if(!name.length) return {};
            constexpr size_t limit=64*1024*1024;
            if(const auto* image=scene->GetEmbeddedTexture(name.C_Str())) {
                if(image->mHeight) {
                    const uint64_t count=uint64_t(image->mWidth)*image->mHeight;
                    if(!count || count>(limit-65536)/4) return {};
                    std::vector<uint8_t> rgba(size_t(count)*4);
                    for(size_t i=0;i<count;++i) {
                        const auto& pixel=image->pcData[i];
                        rgba[4*i]=pixel.r;rgba[4*i+1]=pixel.g;rgba[4*i+2]=pixel.b;rgba[4*i+3]=pixel.a;
                    }
                    return EncodePngRGBA(image->mWidth,image->mHeight,rgba);
                }
                if(image->mWidth>limit)return {};
                auto* data=reinterpret_cast<const uint8_t*>(image->pcData);
                return {data,data+image->mWidth};
            }
            const auto path=source.parent_path()/UTF8ToPath(name.C_Str());
            std::error_code ec;const auto size=std::filesystem::file_size(path,ec);
            if(ec || size>limit)return {};
            std::ifstream input(path,std::ios::binary);
            return {std::istreambuf_iterator<char>(input),{}};
        }
        std::vector<uint8_t> PackMetallicRoughness(const std::vector<uint8_t>& metal,const std::vector<uint8_t>& rough) {
            if(metal.empty() && rough.empty()) return {};
            if(!metal.empty() && metal==rough) return metal;
            struct Channel {
                std::unique_ptr<stbi_uc,decltype(&stbi_image_free)> Pixels{nullptr,stbi_image_free};
                int W=0,H=0;
                bool Load(const std::vector<uint8_t>& bytes) {
                    if(bytes.empty()) return true;
                    if(!stbi_info_from_memory(bytes.data(),int(bytes.size()),&W,&H,nullptr) || W<=0 || H<=0 || uint64_t(W)*H>16000000) return false;
                    stbi_set_flip_vertically_on_load_thread(0);
                    Pixels.reset(stbi_load_from_memory(bytes.data(),int(bytes.size()),&W,&H,nullptr,4));
                    return bool(Pixels);
                }
                uint8_t Sample(int x,int y,int width,int height) const {
                    return Pixels?Pixels.get()[4*((int64_t(y)*H/height)*W+int64_t(x)*W/width)]:255;
                }
            } m,r;
            if(!m.Load(metal) || !r.Load(rough)) return {};
            const int width=std::max(m.W,r.W),height=std::max(m.H,r.H);
            if(uint64_t(width)*height>16000000) return {};
            std::vector<uint8_t> pixels(size_t(width)*height*4,255);
            for(int y=0;y<height;++y) for(int x=0;x<width;++x) {
                const auto index=4*(size_t(y)*width+x);
                pixels[index+1]=r.Sample(x,y,width,height);pixels[index+2]=m.Sample(x,y,width,height);
            }
            return EncodePngRGBA(width,height,pixels);
        }
#endif
		std::string_view Trim(std::string_view value)
		{
			while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
				value.remove_prefix(1);
			while (!value.empty() && (value.back() == ' ' || value.back() == '\t' || value.back() == '\r'))
				value.remove_suffix(1);
			return value;
		}

		std::vector<std::string_view> SplitWhitespace(std::string_view value)
		{
			std::vector<std::string_view> result;
			while (!value.empty())
			{
				while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
					value.remove_prefix(1);
				if (value.empty())
					break;
				const size_t length = value.find_first_of(" \t");
				result.push_back(value.substr(0, length));
				if (length == std::string_view::npos)
					break;
				value.remove_prefix(length);
			}
			return result;
		}

		bool ParseFloat(std::string_view token, float& value)
		{
#ifdef __EMSCRIPTEN__
			std::istringstream stream{ std::string(token) };
			stream.imbue(std::locale::classic());
			stream >> std::noskipws >> value;
			return stream && stream.peek() == std::char_traits<char>::eof()
				&& std::isfinite(value);
#else
			const auto parsed = std::from_chars(token.data(), token.data() + token.size(),
				value, std::chars_format::general);
			return parsed.ec == std::errc{} && parsed.ptr == token.data() + token.size()
				&& std::isfinite(value);
#endif
		}

		bool ParseInt(std::string_view token, int32_t& value)
		{
			const auto parsed = std::from_chars(token.data(), token.data() + token.size(), value);
			return parsed.ec == std::errc{} && parsed.ptr == token.data() + token.size()
				&& value != 0;
		}

		bool ResolveIndex(int32_t value, size_t count, int32_t& index)
		{
			const int64_t resolved = value > 0 ? static_cast<int64_t>(value) - 1
				: static_cast<int64_t>(count) + value;
			if (resolved < 0 || resolved >= static_cast<int64_t>(count)
				|| resolved > INT32_MAX)
				return false;
			index = static_cast<int32_t>(resolved);
			return true;
		}

		bool ParseFaceIndex(std::string_view token, size_t positions,
			size_t texCoords, size_t normals, std::tuple<int32_t, int32_t, int32_t>& key)
		{
			std::array<std::string_view, 3> fields{};
			size_t fieldCount = 0;
			for (;;)
			{
				if (fieldCount == fields.size())
					return false;
				const size_t slash = token.find('/');
				fields[fieldCount++] = token.substr(0, slash);
				if (slash == std::string_view::npos)
					break;
				token.remove_prefix(slash + 1);
			}
			if (fields[0].empty())
				return false;
			int32_t raw = 0, position = -1, texCoord = -1, normal = -1;
			if (!ParseInt(fields[0], raw) || !ResolveIndex(raw, positions, position))
				return false;
			if (fieldCount > 1 && !fields[1].empty()
				&& (!ParseInt(fields[1], raw) || !ResolveIndex(raw, texCoords, texCoord)))
				return false;
			if (fieldCount > 2 && !fields[2].empty()
				&& (!ParseInt(fields[2], raw) || !ResolveIndex(raw, normals, normal)))
				return false;
			key = { position, texCoord, normal };
			return true;
		}

		Vec3 Cross(const Vec3& left, const Vec3& right)
		{
			return { left.Y * right.Z - left.Z * right.Y,
				left.Z * right.X - left.X * right.Z,
				left.X * right.Y - left.Y * right.X };
		}

		float LengthSquared(const Vec3& value)
		{
			return value.X * value.X + value.Y * value.Y + value.Z * value.Z;
		}

		bool Normalize(Vec3& value)
		{
			const float lengthSquared = LengthSquared(value);
			if (!std::isfinite(lengthSquared) || lengthSquared <= 1.0e-20f)
				return false;
			const float inverse = 1.0f / std::sqrt(lengthSquared);
			value.X *= inverse; value.Y *= inverse; value.Z *= inverse;
			return true;
		}

		std::string LowerExtension(const std::filesystem::path& path)
		{
			std::string extension = path.extension().string();
			std::transform(extension.begin(), extension.end(), extension.begin(),
				[](unsigned char value) { return static_cast<char>(std::tolower(value)); });
			return extension;
		}

	}

	bool MeshArtifactView::DecodeVertex(uint32_t index,
		MeshArtifactVertex& vertex) const noexcept
	{
		vertex = {};
		if ((VertexStride != LegacyMeshArtifactVertexStride
			&& VertexStride != MeshArtifactVertexStride
			&& VertexStride != MeshArtifactUV2VertexStride)
			|| index >= VertexCount || PackedVertices.size() <
			(static_cast<size_t>(index) + 1) * VertexStride)
			return false;
		const size_t offset = static_cast<size_t>(index) * VertexStride;
		const size_t count = VertexStride / 4;
		for (size_t component = 0; component < count; ++component)
		{
			float value = 0.0f;
			if (!ReadFloat(PackedVertices, offset + component * 4, value))
				return false;
			if (component < 3) vertex.Position[component] = value;
			else if (component < 6) vertex.Normal[component - 3] = value;
			else if (component < 8) vertex.TexCoord[component - 6] = value;
			else if (component < 12) vertex.Tangent[component - 8] = value;
			else vertex.TexCoord2[component - 12] = value;
		}
		if (count < 14)
			vertex.TexCoord2 = vertex.TexCoord;
		return true;
	}

	bool MeshArtifactView::DecodeIndex(uint32_t index, uint32_t& value) const noexcept
	{
		return index < IndexCount && ReadU32(PackedIndices,
			static_cast<size_t>(index) * sizeof(uint32_t), value);
	}

	std::span<const uint8_t> MeshArtifact::GetPackedVertices() const noexcept
	{
		const size_t size = static_cast<size_t>(m_VertexCount)
			* m_VertexStride;
		if (m_VertexOffset > m_Bytes.size() || size > m_Bytes.size() - m_VertexOffset)
			return {};
		return std::span<const uint8_t>(m_Bytes).subspan(m_VertexOffset, size);
	}

	std::span<const uint8_t> MeshArtifact::GetPackedIndices() const noexcept
	{
		const size_t size = static_cast<size_t>(m_IndexCount) * sizeof(uint32_t);
		if (m_IndexOffset > m_Bytes.size() || size > m_Bytes.size() - m_IndexOffset)
			return {};
		return std::span<const uint8_t>(m_Bytes).subspan(m_IndexOffset, size);
	}

	bool MeshArtifact::DecodeVertex(uint32_t index,
		MeshArtifactVertex& vertex) const noexcept
	{
		MeshArtifactView view;
		view.VertexStride = m_VertexStride;
		view.VertexCount = m_VertexCount;
		view.IndexCount = m_IndexCount;
		view.PackedVertices = GetPackedVertices();
		view.PackedIndices = GetPackedIndices();
		if (!view.DecodeVertex(index, vertex)) return false;
		if (!m_LegacyTangents.empty()) vertex.Tangent=m_LegacyTangents[index];
		return true;
	}

	bool MeshArtifact::DecodeIndex(uint32_t index, uint32_t& value) const noexcept
	{
		MeshArtifactView view;
		view.VertexStride = m_VertexStride;
		view.VertexCount = m_VertexCount;
		view.IndexCount = m_IndexCount;
		view.PackedVertices = GetPackedVertices();
		view.PackedIndices = GetPackedIndices();
		return view.DecodeIndex(index, value);
	}

	bool IsMeshArtifact(std::span<const uint8_t> bytes)
	{
		return bytes.size() >= kMagic.size()
			&& std::equal(kMagic.begin(), kMagic.end(), bytes.begin());
	}

	bool ParseMeshArtifact(std::span<const uint8_t> bytes,
		MeshArtifactView& artifact, std::string& error)
	{
		artifact = {};
		error.clear();
		uint32_t version = 0, stride = 0, vertexCount = 0, indexCount = 0;
		uint32_t vertexOffset = 0, indexOffset = 0, totalSize = 0;
		if (bytes.size() < kHeaderSize || !IsMeshArtifact(bytes)
			|| !ReadU32(bytes, 4, version) || (version < kVersion || version > 7u)
			|| !ReadU32(bytes, 8, stride)
			|| stride != (version >= 6 ? MeshArtifactUV2VertexStride : version >= 4 ? MeshArtifactVertexStride : LegacyMeshArtifactVertexStride)
			|| !ReadU32(bytes, 12, vertexCount) || vertexCount == 0 || vertexCount > kMaximumVertices
			|| !ReadU32(bytes, 16, indexCount) || indexCount == 0
			|| indexCount > kMaximumIndices || indexCount % 3 != 0
			|| !ReadU32(bytes, 20, vertexOffset) || !ReadU32(bytes, 24, indexOffset)
			|| !ReadU32(bytes, 28, totalSize) || totalSize != bytes.size())
		{
			error = "mesh artifact header is invalid or unsupported";
			return false;
		}
		const uint64_t expectedIndex = static_cast<uint64_t>(kHeaderSize)
			+ static_cast<uint64_t>(vertexCount) * stride;
		const uint64_t expectedSize = expectedIndex
			+ static_cast<uint64_t>(indexCount) * sizeof(uint32_t);
		if (vertexOffset != kHeaderSize || indexOffset != expectedIndex
			|| expectedSize > bytes.size() || (version == 1 && expectedSize != bytes.size()))
		{
			error = "mesh artifact data layout is invalid";
			return false;
		}
		if (version >= 2)
		{
			size_t cursor = static_cast<size_t>(expectedSize);
			uint32_t count = 0, covered = 0;
			if (!ReadU32(bytes, cursor, count) || (!count && version == 2) || count > indexCount / 3) { error = "invalid model part count"; return false; }
			cursor += 4;
			for (uint32_t i = 0; i < count; ++i)
			{
				uint32_t first = 0, size = 0, texture = 0;
				if (!ReadU32(bytes, cursor, first) || !ReadU32(bytes, cursor + 4, size)
					|| first != covered || !size || size % 3 || size > indexCount - covered) { error = "invalid model part range"; return false; }
				for (size_t c = 0; c < 4; ++c) { float value; if (!ReadFloat(bytes, cursor + 8 + c * 4, value)) { error = "invalid model color"; return false; } }
				if (!ReadU32(bytes, cursor + 24, texture) || texture > 64 * 1024 * 1024
					|| cursor + 28 > bytes.size() || texture > bytes.size() - cursor - 28) { error = "invalid model texture"; return false; }
				cursor += 28 + texture;
				if (version >= 3 && !ReadLods(bytes, cursor, size, vertexCount)) { error = "invalid material LOD indices"; return false; }
                if(version>=4 && !ReadPBR(bytes,cursor,nullptr)){error="invalid model PBR material";return false;}
				covered += size;
			}
			if (!count && !ReadLods(bytes, cursor, indexCount, vertexCount)) { error = "invalid mesh LOD indices"; return false; }
			if (version == 5 || version == 7) {
                SkeletonArtifact rig;
                size_t consumed = 0;
                if(!ReadSkeleton(bytes.subspan(cursor),vertexCount,rig,&consumed)){error="invalid skeletal animation data";return false;}
                cursor += consumed;
            }
            if (!ReadMorphTargets(bytes, cursor, vertexCount, nullptr)) { error = "invalid morph target data"; return false; }
            if (cursor != bytes.size() || (count && covered != indexCount)) { error = "incomplete model parts"; return false; }
		}
		artifact.VertexStride = stride;
		artifact.VertexCount = vertexCount;
		artifact.IndexCount = indexCount;
		artifact.HasUV2 = version >= 6;
		artifact.PackedVertices = bytes.subspan(vertexOffset,
			static_cast<size_t>(vertexCount) * stride);
		artifact.PackedIndices = bytes.subspan(indexOffset,
			static_cast<size_t>(indexCount) * sizeof(uint32_t));
		for (uint32_t index = 0; index < vertexCount; ++index)
		{
			MeshArtifactVertex vertex;
			if (!artifact.DecodeVertex(index, vertex)
                || (version >= 4 && (std::abs(vertex.Tangent[3]) != 1.f
                    || std::abs(vertex.Tangent[0]*vertex.Tangent[0]+vertex.Tangent[1]*vertex.Tangent[1]
                        +vertex.Tangent[2]*vertex.Tangent[2]-1.f)>1e-3f)))
			{
				error = "mesh artifact contains an invalid vertex or tangent frame";
				artifact = {};
				return false;
			}
			const float normalLength = vertex.Normal[0] * vertex.Normal[0]
				+ vertex.Normal[1] * vertex.Normal[1] + vertex.Normal[2] * vertex.Normal[2];
			if (!std::isfinite(normalLength) || normalLength < 0.25f || normalLength > 2.25f)
			{
				error = "mesh artifact contains an invalid normal";
				artifact = {};
				return false;
			}
		}
		for (uint32_t index = 0; index < indexCount; ++index)
		{
			uint32_t value = 0;
			if (!artifact.DecodeIndex(index, value) || value >= vertexCount)
			{
				error = "mesh artifact contains an out-of-range index";
				artifact = {};
				return false;
			}
		}
		return true;
	}

	static std::vector<MeshArtifactVertex> VerticesWithTangents(const MeshArtifactView& view) {
		std::vector<MeshArtifactVertex> vertices(view.VertexCount);
		std::vector<uint32_t> indices(view.IndexCount);
		for (uint32_t i=0;i<view.VertexCount;++i) (void)view.DecodeVertex(i,vertices[i]);
		for (uint32_t i=0;i<view.IndexCount;++i) (void)view.DecodeIndex(i,indices[i]);
		GenerateMeshTangents(vertices,indices);
		return vertices;
	}

	bool DecodeMeshArtifact(std::vector<uint8_t> bytes,
		MeshArtifact& artifact, std::string& error)
	{
		artifact = {};
		MeshArtifactView view;
		if (!ParseMeshArtifact(bytes, view, error))
			return false;
		MeshArtifact decoded;
		decoded.m_VertexStride = view.VertexStride;
		if (view.VertexStride == LegacyMeshArtifactVertexStride) {
			decoded.m_LegacyTangents.reserve(view.VertexCount);
			for (const auto& vertex : VerticesWithTangents(view)) decoded.m_LegacyTangents.push_back(vertex.Tangent);
		}
		decoded.m_VertexCount = view.VertexCount;
		decoded.m_IndexCount = view.IndexCount;
		decoded.m_HasUV2 = view.HasUV2;
		decoded.m_VertexOffset = static_cast<uint32_t>(
			view.PackedVertices.data() - bytes.data());
		decoded.m_IndexOffset = static_cast<uint32_t>(
			view.PackedIndices.data() - bytes.data());
		uint32_t version = 0;
		ReadU32(bytes, 4, version);
		if (version >= 2)
		{
			size_t cursor = decoded.m_IndexOffset + static_cast<size_t>(view.IndexCount) * 4;
			uint32_t count = 0;
			ReadU32(bytes, cursor, count); cursor += 4;
			for (uint32_t i = 0; i < count; ++i)
			{
				MeshArtifactPart part;
				ReadU32(bytes, cursor, part.FirstIndex);
				ReadU32(bytes, cursor + 4, part.IndexCount);
				for (size_t c = 0; c < 4; ++c) ReadFloat(bytes, cursor + 8 + c * 4, part.Color[c]);
				uint32_t size = 0; ReadU32(bytes, cursor + 24, size); cursor += 28;
				part.Texture.assign(bytes.begin() + cursor, bytes.begin() + cursor + size);
				cursor += size;
				if (version >= 3) ReadLods(bytes, cursor, part.IndexCount, view.VertexCount, &decoded.m_Lods.emplace_back());
				if(version>=4 && !ReadPBR(bytes,cursor,&part))return false;
				decoded.m_Parts.push_back(std::move(part));
			}
			if (!count) ReadLods(bytes, cursor, view.IndexCount, view.VertexCount, &decoded.m_Lods.emplace_back());
            if (version == 5 || version == 7) {
                size_t consumed = 0;
                if (!ReadSkeleton(std::span<const uint8_t>(bytes).subspan(cursor), view.VertexCount, decoded.m_Skeleton, &consumed)) return false;
                cursor += consumed;
            }
            if (!ReadMorphTargets(bytes, cursor, view.VertexCount, &decoded.m_MorphTargets)) return false;
		}
		decoded.m_Bytes = std::move(bytes);
		artifact = std::move(decoded);
		return true;
	}

	bool CollectModelDependencies(std::span<const uint8_t> source,
		const std::filesystem::path& sourcePath, std::vector<std::filesystem::path>& paths, std::string& error)
	{
		paths.clear();
#ifndef TC_PLATFORM_WEB
		const auto extension = LowerExtension(sourcePath);
		if (extension == ".obj" && std::string_view(reinterpret_cast<const char*>(source.data()), source.size()).find("mtllib") == std::string_view::npos) return true;
		Assimp::Importer importer;
		importer.SetIOHandler(new ModelSourceIO(sourcePath, source, &paths));
		const auto* scene = importer.ReadFile(PathToUTF8(sourcePath), aiProcess_Triangulate);
		if (!scene) { error = importer.GetErrorString(); return false; }
		for (uint32_t m = 0; m < scene->mNumMaterials; ++m) {
            const auto* material=scene->mMaterials[m];
            for(auto type:{aiTextureType_DIFFUSE,aiTextureType_BASE_COLOR,aiTextureType_NORMALS,aiTextureType_NORMAL_CAMERA,
                aiTextureType_GLTF_METALLIC_ROUGHNESS,aiTextureType_METALNESS,aiTextureType_DIFFUSE_ROUGHNESS,aiTextureType_AMBIENT_OCCLUSION,aiTextureType_LIGHTMAP,aiTextureType_EMISSIVE,aiTextureType_EMISSION_COLOR}) {
                aiString texture;
                if(material->GetTexture(type,0,&texture)==AI_SUCCESS && texture.length && !scene->GetEmbeddedTexture(texture.C_Str()))
                    paths.push_back((sourcePath.parent_path()/UTF8ToPath(texture.C_Str())).lexically_normal());
            }
		}
		std::sort(paths.begin(), paths.end());
		paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
#endif
		return true;
	}

	static bool ParseModelImportOptions(const AssetImportSettings& settings,
		float& outScale, bool& outFlipUVs, bool& outImportAnimations, std::string& error)
	{
		outScale = 1.0f;
		outFlipUVs = true;
		outImportAnimations = true;
		if (auto it = settings.find("modelScale"); it != settings.end() && !it->second.empty())
		{
			float v = 1.0f;
			if (!ParseFloat(it->second, v) || !std::isfinite(v) || v <= 0.0f || v > 10000.0f)
			{
				error = "modelScale must be a finite number in (0, 10000]";
				return false;
			}
			outScale = v;
		}
		if (auto it = settings.find("flipUVs"); it != settings.end())
		{
			if (it->second == "false" || it->second == "0") outFlipUVs = false;
			else if (it->second == "true" || it->second == "1") outFlipUVs = true;
			else { error = "flipUVs must be true or false"; return false; }
		}
		if (auto it = settings.find("importAnimations"); it != settings.end())
		{
			if (it->second == "false" || it->second == "0") outImportAnimations = false;
			else if (it->second == "true" || it->second == "1") outImportAnimations = true;
			else { error = "importAnimations must be true or false"; return false; }
		}
		return true;
	}

	static void ScaleSkeleton(SkeletonArtifact& rig, float scale)
	{
		if (std::abs(scale - 1.0f) <= 1e-6f) return;
		for (auto& bone : rig.Bones)
		{
			bone.Rest.Translation *= scale;
			bone.InverseBind[3][0] *= scale;
			bone.InverseBind[3][1] *= scale;
			bone.InverseBind[3][2] *= scale;
		}
		for (auto& clip : rig.Clips)
			for (auto& track : clip.Tracks)
				for (auto& key : track.Position)
					key.Value *= scale;
	}

	static bool BuildBaseMeshArtifact(std::span<const uint8_t> source,
		const std::filesystem::path& sourcePath,
		const AssetImportSettings& importSettings,
		std::vector<uint8_t>& artifact, std::string& error, std::vector<MeshArtifactMaterial>* materials=nullptr,
        SkeletonArtifact* skeleton=nullptr,std::vector<uint32_t>* vertexRemap=nullptr,
        std::vector<std::array<float,2>>* authoredUV2=nullptr,
        std::vector<MeshArtifactMorphTarget>* morphTargets=nullptr)
	{
		artifact.clear();
		error.clear();
		float modelScale = 1.0f;
		bool flipUVs = true;
		bool importAnimations = true;
		if (!ParseModelImportOptions(importSettings, modelScale, flipUVs, importAnimations, error))
			return false;
#ifndef TC_PLATFORM_WEB
		const auto extension = LowerExtension(sourcePath);
		if (extension == ".fbx" || extension == ".gltf" || extension == ".glb"
			|| (extension == ".obj" && std::string_view(reinterpret_cast<const char*>(source.data()), source.size()).find("mtllib") != std::string_view::npos))
		{
			if (source.empty() || source.size() > kMaximumSourceBytes) { error = "Model source is empty or oversized"; return false; }
			Assimp::Importer importer;
			importer.SetIOHandler(new ModelSourceIO(sourcePath, source));
			unsigned flags = aiProcess_Triangulate | aiProcess_JoinIdenticalVertices | aiProcess_GenNormals;
			if (flipUVs) flags |= aiProcess_FlipUVs;
			const auto* scene = importer.ReadFile(PathToUTF8(sourcePath), flags);
			if (!scene) { error = importer.GetErrorString(); return false; }
			if (!scene->HasMeshes())
			{
				if (!importAnimations || !scene->HasAnimations() || !skeleton)
				{
					error = importer.GetErrorString();
					if (error.empty()) error = "Model contains no meshes";
					return false;
				}
				std::vector<glm::mat4> meshWorld;
				if (!ImportSkeleton(*scene, *skeleton, meshWorld, error))
					return false;
				if (skeleton->Bones.empty())
				{
					error = "Animation-only model contains no skeleton bones";
					return false;
				}
				ScaleSkeleton(*skeleton, modelScale);
				skeleton->Skin.assign(3, SkinWeights{ { 0, 0, 0, 0 }, { 1.0f, 0.0f, 0.0f, 0.0f } });
				// Non-degenerate microscopic triangle so the OBJ parser and bounds stay valid.
				const std::string placeholder = "v 0 0 0\nv 0.001 0 0\nv 0 0.001 0\nvn 0 0 1\nvt 0 0\nf 1/1/1 2/1/1 3/1/1\n";
				std::vector<uint32_t> remap;
				if (!BuildBaseMeshArtifact(
					{ reinterpret_cast<const uint8_t*>(placeholder.data()), placeholder.size() },
					"placeholder.obj", { { "flipUVs", "false" } }, artifact, error, nullptr, nullptr, &remap))
					return false;
				if (vertexRemap) *vertexRemap = remap;
				if (materials) materials->assign(1, MeshArtifactMaterial{});
				AppendU32(artifact, 1u);
				AppendU32(artifact, 0u);
				AppendU32(artifact, 3u);
				for (float c : std::array<float, 4>{ 1.0f, 1.0f, 1.0f, 1.0f }) AppendFloat(artifact, c);
				AppendU32(artifact, 0u);
				if (artifact.size() > UINT32_MAX) { error = "Model artifact too large"; artifact.clear(); return false; }
				artifact[4] = 2;
				for (uint32_t i = 0; i < 4; ++i) artifact[28 + i] = static_cast<uint8_t>(artifact.size() >> (i * 8));
				MeshArtifactView validation;
				return ParseMeshArtifact(artifact, validation, error);
			}
            bool rigged = importAnimations && scene->HasAnimations();
            bool hasMorphs = false;
            for(unsigned i=0;i<scene->mNumMeshes;++i) {
                rigged |= scene->mMeshes[i]->HasBones();
                hasMorphs |= (scene->mMeshes[i]->mNumAnimMeshes > 0);
            }
            std::vector<glm::mat4> meshWorld;
            if(rigged) {
                if(!skeleton || !ImportSkeleton(*scene,*skeleton,meshWorld,error))return false;
                if(!importAnimations) skeleton->Clips.clear();
                ScaleSkeleton(*skeleton, modelScale);
            } else if (hasMorphs) {
                // aiProcess_PreTransformVertices strips Assimp mAnimMeshes; preserve morph targets
                // and compute node world transforms manually.
                meshWorld.assign(scene->mNumMeshes, glm::mat4(1.0f));
                auto toGlm = [](const aiMatrix4x4& a) {
                    glm::mat4 m(1.0f);
                    for (int r = 0; r < 4; ++r)
                        for (int c = 0; c < 4; ++c)
                            m[c][r] = a[r][c];
                    return m;
                };
                std::function<void(const aiNode*, const glm::mat4&)> walkNode = [&](const aiNode* node, const glm::mat4& parent) {
                    if (!node) return;
                    const glm::mat4 cur = parent * toGlm(node->mTransformation);
                    for (unsigned i = 0; i < node->mNumMeshes; ++i) {
                        const unsigned mi = node->mMeshes[i];
                        if (mi < meshWorld.size()) meshWorld[mi] = cur;
                    }
                    for (unsigned c = 0; c < node->mNumChildren; ++c)
                        walkNode(node->mChildren[c], cur);
                };
                walkNode(scene->mRootNode, glm::mat4(1.0f));
            } else {
                scene=importer.ApplyPostProcessing(aiProcess_PreTransformVertices);
                if(!scene){error=importer.GetErrorString();return false;}
            }
            const bool applyMeshWorld = rigged || hasMorphs;
			std::ostringstream obj;
			obj.imbue(std::locale::classic());
			obj.precision(9);
			uint64_t offset = 1;
			std::vector<MeshArtifactPart> parts;
			std::vector<std::array<float, 2>> rawUV2;
			std::vector<MeshArtifactMorphTarget> rawMorphs;
			std::unordered_map<std::string, size_t> morphNameIndex;
			bool hasAnyUV2 = false;
			uint32_t firstIndex = 0;
			uint32_t totalRawVertices = 0;
			for (uint32_t m = 0; m < scene->mNumMeshes; ++m)
				totalRawVertices += scene->mMeshes[m]->mNumVertices;
			for (uint32_t m = 0; m < scene->mNumMeshes; ++m)
			{
				const aiMesh* mesh = scene->mMeshes[m];
				const uint32_t meshBaseVertex = static_cast<uint32_t>(offset - 1);
				MeshArtifactPart part;
				part.FirstIndex = firstIndex;
				if (mesh->mMaterialIndex < scene->mNumMaterials)
				{
					const auto* material = scene->mMaterials[mesh->mMaterialIndex];
					aiColor4D color(1,1,1,1);
					if(material->Get(AI_MATKEY_BASE_COLOR,color)!=AI_SUCCESS)material->Get(AI_MATKEY_COLOR_DIFFUSE, color);
					part.Color = {color.r,color.g,color.b,color.a};
                    part.Texture=ReadModelTexture(scene,material,sourcePath,{aiTextureType_BASE_COLOR,aiTextureType_DIFFUSE});
                    auto& p=part.Material;
                    material->Get(AI_MATKEY_METALLIC_FACTOR,p.Metallic);
                    material->Get(AI_MATKEY_ROUGHNESS_FACTOR,p.Roughness);
                    material->Get(AI_MATKEY_GLTF_ALPHACUTOFF,p.AlphaCutoff);
                    material->Get(AI_MATKEY_GLTF_TEXTURE_SCALE(aiTextureType_NORMALS,0),p.NormalScale);
                    int twoSided=0;material->Get(AI_MATKEY_TWOSIDED,twoSided);p.DoubleSided=twoSided!=0;
                    aiColor3D emissive(0,0,0);material->Get(AI_MATKEY_COLOR_EMISSIVE,emissive);p.Emission={emissive.r,emissive.g,emissive.b};
                    aiString mode;material->Get(AI_MATKEY_GLTF_ALPHAMODE,mode);
                    const std::string_view alpha=mode.C_Str();
                    p.Mode=alpha=="MASK"?1u:(alpha=="BLEND" || (alpha.empty() && color.a<1.f))?2u:0u;
                    p.Maps[0]=ReadModelTexture(scene,material,sourcePath,{aiTextureType_NORMALS,aiTextureType_NORMAL_CAMERA});
                    p.Maps[1]=ReadModelTexture(scene,material,sourcePath,{aiTextureType_GLTF_METALLIC_ROUGHNESS});
                    if(p.Maps[1].empty()) {
                        auto metal=ReadModelTexture(scene,material,sourcePath,{aiTextureType_METALNESS});
                        auto rough=ReadModelTexture(scene,material,sourcePath,{aiTextureType_DIFFUSE_ROUGHNESS});
                        if(!metal.empty() && material->Get(AI_MATKEY_METALLIC_FACTOR,p.Metallic)!=AI_SUCCESS) p.Metallic=1;
                        if(!rough.empty() && material->Get(AI_MATKEY_ROUGHNESS_FACTOR,p.Roughness)!=AI_SUCCESS) p.Roughness=1;
                        p.Maps[1]=PackMetallicRoughness(metal,rough);
                    }
                    p.Maps[2]=ReadModelTexture(scene,material,sourcePath,{aiTextureType_AMBIENT_OCCLUSION,aiTextureType_LIGHTMAP});
                    p.Maps[3]=ReadModelTexture(scene,material,sourcePath,{aiTextureType_EMISSIVE,aiTextureType_EMISSION_COLOR});
                    // glTF base color and emission are sRGB. Normals, ORM and AO are linear.
                    // Store mip chains in the mesh DDC so playback can upload them directly.
                    auto cookMap=[&](std::vector<uint8_t>& image,bool srgb) {
                        if(image.empty()) return true;
                        std::vector<uint8_t> cooked;
                        AssetImportSettings settings{{"sRGB",srgb?"true":"false"},{"compression","BC3"}};
                        if(!BuildTextureArtifact(image,settings,"editor",cooked,error)) return false;
                        if(cooked.size()>64*1024*1024) {error="Cooked model texture exceeds 64 MiB";return false;}
                        image=std::move(cooked);return true;
                    };
                    if(!cookMap(part.Texture,true)) return false;
                    for(size_t j=0;j<p.Maps.size();++j) if(!cookMap(p.Maps[j],j==3)) return false;
				}
				if (offset + mesh->mNumVertices > kMaximumVertices) { error = "Model exceeds vertex limit"; return false; }
				obj.precision(9);
				std::vector<Vec3> meshPositions(mesh->mNumVertices);
				for (uint32_t v = 0; v < mesh->mNumVertices; ++v)
				{
                    auto p=mesh->mVertices[v];
                    auto n=mesh->HasNormals()?mesh->mNormals[v]:aiVector3D(0,1,0);
                    if(applyMeshWorld){
                        const auto w=meshWorld[m]*glm::vec4(p.x,p.y,p.z,1);
                        const auto rawN=glm::inverseTranspose(glm::mat3(meshWorld[m]))*glm::vec3(n.x,n.y,n.z);
                        const auto norm=glm::dot(rawN,rawN)>1e-12f?glm::normalize(rawN):glm::vec3(0,1,0);
                        p={w.x,w.y,w.z};n={norm.x,norm.y,norm.z};
                    }
                    p *= modelScale;
                    meshPositions[v] = { p.x, p.y, p.z };
                    const auto uv = mesh->HasTextureCoords(0) ? mesh->mTextureCoords[0][v] : aiVector3D();
                    if (mesh->HasTextureCoords(1)) {
                        hasAnyUV2 = true;
                        const auto uv2 = mesh->mTextureCoords[1][v];
                        rawUV2.push_back({ uv2.x, uv2.y });
                    } else {
                        rawUV2.push_back({ uv.x, uv.y });
                    }
					obj << "v " << p.x << ' ' << p.y << ' ' << p.z << '\n';
					obj << "vn " << n.x << ' ' << n.y << ' ' << n.z << '\n';
					obj << "vt " << uv.x << ' ' << uv.y << '\n';
				}
				if (morphTargets && mesh->mNumAnimMeshes > 0)
				{
					const glm::mat3 normalMat = applyMeshWorld ? glm::inverseTranspose(glm::mat3(meshWorld[m])) : glm::mat3(1.0f);
					for (uint32_t am = 0; am < mesh->mNumAnimMeshes; ++am)
					{
						const aiAnimMesh* animMesh = mesh->mAnimMeshes[am];
						if (!animMesh || !animMesh->mVertices || animMesh->mNumVertices != mesh->mNumVertices)
							continue;
						std::string chName = animMesh->mName.length ? std::string(animMesh->mName.C_Str()) : ("Morph_" + std::to_string(am));
						auto [it, inserted] = morphNameIndex.emplace(chName, rawMorphs.size());
						if (inserted) {
							MeshArtifactMorphTarget mt;
							mt.Name = chName;
							mt.PositionDeltas.assign(totalRawVertices, { 0.0f, 0.0f, 0.0f });
							mt.NormalDeltas.assign(totalRawVertices, { 0.0f, 0.0f, 0.0f });
							rawMorphs.push_back(std::move(mt));
						}
						auto& dst = rawMorphs[it->second];
						for (uint32_t v = 0; v < mesh->mNumVertices; ++v)
						{
							aiVector3D baseP = mesh->mVertices[v];
							aiVector3D targetP = animMesh->mVertices[v];
							if (applyMeshWorld) {
								const auto wb = meshWorld[m] * glm::vec4(baseP.x, baseP.y, baseP.z, 1.0f);
								const auto wt = meshWorld[m] * glm::vec4(targetP.x, targetP.y, targetP.z, 1.0f);
								baseP = { wb.x, wb.y, wb.z };
								targetP = { wt.x, wt.y, wt.z };
							}
							const aiVector3D dp = (targetP - baseP) * modelScale;
							dst.PositionDeltas[meshBaseVertex + v] = { dp.x, dp.y, dp.z };
							if (animMesh->HasNormals() && mesh->HasNormals()) {
								glm::vec3 bn(mesh->mNormals[v].x, mesh->mNormals[v].y, mesh->mNormals[v].z);
								glm::vec3 tn(animMesh->mNormals[v].x, animMesh->mNormals[v].y, animMesh->mNormals[v].z);
								if (applyMeshWorld) { bn = normalMat * bn; tn = normalMat * tn; }
								const glm::vec3 dn = tn - bn;
								dst.NormalDeltas[meshBaseVertex + v] = { dn.x, dn.y, dn.z };
							}
						}
					}
				}
				for (uint32_t f = 0; f < mesh->mNumFaces; ++f)
				{
					const auto& face = mesh->mFaces[f];
					if (face.mNumIndices != 3) continue;
					const uint32_t i0 = face.mIndices[0], i1 = face.mIndices[1], i2 = face.mIndices[2];
					if (i0 == i1 || i1 == i2 || i0 == i2
						|| i0 >= meshPositions.size() || i1 >= meshPositions.size() || i2 >= meshPositions.size())
						continue;
					const auto& a = meshPositions[i0];
					const auto& b = meshPositions[i1];
					const auto& c = meshPositions[i2];
					const Vec3 ab{ b.X - a.X, b.Y - a.Y, b.Z - a.Z };
					const Vec3 ac{ c.X - a.X, c.Y - a.Y, c.Z - a.Z };
					if (LengthSquared(Cross(ab, ac)) <= 1.0e-18f)
						continue;
					part.IndexCount += 3;
					obj << "f";
					for (uint32_t j = 0; j < 3; ++j) { const auto i = offset + face.mIndices[j]; obj << ' ' << i << '/' << i << '/' << i; }
					obj << '\n';
				}
				offset += mesh->mNumVertices;
				firstIndex += part.IndexCount;
				if (part.IndexCount) parts.push_back(std::move(part));
			}
			const std::string text = obj.str();
			std::vector<uint32_t> remap;
            if (!BuildBaseMeshArtifact(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), text.size()), "model.obj", { { "flipUVs", "false" } }, artifact, error,nullptr,nullptr,(rigged || hasAnyUV2 || !rawMorphs.empty())?&remap:nullptr)) return false;
            if(rigged){
                auto original=std::move(skeleton->Skin);skeleton->Skin.clear();
                for(auto index:remap)skeleton->Skin.push_back(original.at(index));
            }
            if(hasAnyUV2 && authoredUV2) {
                authoredUV2->clear();
                authoredUV2->reserve(remap.size());
                for(auto index:remap) authoredUV2->push_back(index < rawUV2.size() ? rawUV2[index] : std::array<float,2>{0.0f, 0.0f});
            }
            if (morphTargets && !rawMorphs.empty()) {
                morphTargets->clear();
                morphTargets->reserve(rawMorphs.size());
                for (const auto& rm : rawMorphs) {
                    MeshArtifactMorphTarget remapped;
                    remapped.Name = rm.Name;
                    remapped.PositionDeltas.reserve(remap.size());
                    remapped.NormalDeltas.reserve(remap.size());
                    for (uint32_t idx : remap) {
                        remapped.PositionDeltas.push_back(idx < rm.PositionDeltas.size() ? rm.PositionDeltas[idx] : std::array<float,3>{0.0f, 0.0f, 0.0f});
                        remapped.NormalDeltas.push_back(idx < rm.NormalDeltas.size() ? rm.NormalDeltas[idx] : std::array<float,3>{0.0f, 0.0f, 0.0f});
                    }
                    morphTargets->push_back(std::move(remapped));
                }
            }
			AppendU32(artifact, static_cast<uint32_t>(parts.size()));
			for (auto& part : parts) {
                if(materials)materials->push_back(std::move(part.Material));
				AppendU32(artifact, part.FirstIndex); AppendU32(artifact, part.IndexCount);
				for (float c : part.Color) AppendFloat(artifact, c);
				AppendU32(artifact, static_cast<uint32_t>(part.Texture.size()));
				artifact.insert(artifact.end(), part.Texture.begin(), part.Texture.end());
			}
			if (artifact.size() > UINT32_MAX) { error = "Model artifact too large"; artifact.clear(); return false; }
			artifact[4] = 2;
			for (uint32_t i = 0; i < 4; ++i) artifact[28 + i] = static_cast<uint8_t>(artifact.size() >> (i * 8));
			MeshArtifactView validation;
			return ParseMeshArtifact(artifact, validation, error);
		}
#endif
		if (LowerExtension(sourcePath) != ".obj")
		{
			error = "mesh format is unsupported; the built-in importer currently supports OBJ only";
			return false;
		}
		if (source.empty() || source.size() > kMaximumSourceBytes
			|| std::find(source.begin(), source.end(), uint8_t{ 0 }) != source.end())
		{
			error = "OBJ source is empty, oversized, or contains NUL bytes";
			return false;
		}

		std::vector<Vec3> positions;
		std::vector<Vec2> texCoords;
		std::vector<Vec3> normals;
		std::vector<VertexBuild> vertices;
		std::vector<uint32_t> indices;
		std::map<std::tuple<int32_t, int32_t, int32_t>, uint32_t> vertexMap;
		const std::string text(source.begin(), source.end());
		size_t cursor = 0;
		uint32_t lineNumber = 0;
		auto fail = [&](std::string_view message)
		{
			error = "OBJ line " + std::to_string(lineNumber) + ": " + std::string(message);
			return false;
		};
		while (cursor <= text.size())
		{
			++lineNumber;
			const size_t end = text.find('\n', cursor);
			std::string_view line(text.data() + cursor,
				(end == std::string::npos ? text.size() : end) - cursor);
			cursor = end == std::string::npos ? text.size() + 1 : end + 1;
			const size_t comment = line.find('#');
			if (comment != std::string_view::npos)
				line = line.substr(0, comment);
			line = Trim(line);
			if (line.empty())
				continue;
			const std::vector<std::string_view> tokens = SplitWhitespace(line);
			if (tokens.empty())
				continue;
			if (tokens[0] == "v")
			{
				if (tokens.size() != 4 && tokens.size() != 5)
					return fail("vertex position must have three coordinates and optional w");
				Vec3 value;
				if (!ParseFloat(tokens[1], value.X) || !ParseFloat(tokens[2], value.Y)
					|| !ParseFloat(tokens[3], value.Z))
					return fail("vertex position contains an invalid number");
				if (tokens.size() == 5)
				{
					float w = 0.0f;
					if (!ParseFloat(tokens[4], w) || std::abs(w) <= 1.0e-20f)
						return fail("vertex homogeneous coordinate is invalid or zero");
					value.X /= w; value.Y /= w; value.Z /= w;
				}
				value.X *= modelScale; value.Y *= modelScale; value.Z *= modelScale;
				positions.push_back(value);
			}
			else if (tokens[0] == "vt")
			{
				if (tokens.size() < 2 || tokens.size() > 4)
					return fail("texture coordinate must have one to three coordinates");
				Vec2 value;
				if (!ParseFloat(tokens[1], value.X)
					|| (tokens.size() >= 3 && !ParseFloat(tokens[2], value.Y)))
					return fail("texture coordinate contains an invalid number");
				float ignored = 0.0f;
				if (tokens.size() == 4 && !ParseFloat(tokens[3], ignored))
					return fail("texture coordinate contains an invalid third number");
				if (flipUVs && importSettings.find("flipUVs") != importSettings.end())
					value.Y = 1.0f - value.Y;
				texCoords.push_back(value);
			}
			else if (tokens[0] == "vn")
			{
				if (tokens.size() != 4)
					return fail("normal must have three coordinates");
				Vec3 value;
				if (!ParseFloat(tokens[1], value.X) || !ParseFloat(tokens[2], value.Y)
					|| !ParseFloat(tokens[3], value.Z) || !Normalize(value))
					return fail("normal is invalid or has zero length");
				normals.push_back(value);
			}
			else if (tokens[0] == "f")
			{
				if (tokens.size() < 4 || tokens.size() > 1'000'001)
					return fail("face must contain between 3 and 1,000,000 vertices");
				std::vector<uint32_t> face;
				face.reserve(tokens.size() - 1);
				for (size_t tokenIndex = 1; tokenIndex < tokens.size(); ++tokenIndex)
				{
					std::tuple<int32_t, int32_t, int32_t> key;
					if (!ParseFaceIndex(tokens[tokenIndex], positions.size(),
						texCoords.size(), normals.size(), key))
						return fail("face contains an invalid or out-of-range index");
					const auto found = vertexMap.find(key);
					if (found != vertexMap.end())
					{
						face.push_back(found->second);
						continue;
					}
					if (vertices.size() >= kMaximumVertices)
						return fail("mesh exceeds the vertex limit");
					const auto [positionIndex, texCoordIndex, normalIndex] = key;
					VertexBuild vertex;
					const Vec3& position = positions[static_cast<size_t>(positionIndex)];
					vertex.Vertex.Position = { position.X, position.Y, position.Z };
					if (texCoordIndex >= 0)
					{
						const Vec2& texCoord = texCoords[static_cast<size_t>(texCoordIndex)];
						vertex.Vertex.TexCoord = { texCoord.X, texCoord.Y };
					}
					if (normalIndex >= 0)
					{
						const Vec3& normal = normals[static_cast<size_t>(normalIndex)];
						vertex.Vertex.Normal = { normal.X, normal.Y, normal.Z };
						vertex.HasNormal = true;
					}
					const uint32_t index = static_cast<uint32_t>(vertices.size());
					vertices.push_back(vertex);
                    if(vertexRemap) vertexRemap->push_back(uint32_t(positionIndex));
					vertexMap.emplace(key, index);
					face.push_back(index);
				}
				for (size_t triangle = 1; triangle + 1 < face.size(); ++triangle)
				{
					if (indices.size() > kMaximumIndices - 3)
						return fail("mesh exceeds the index limit");
					const std::array<uint32_t, 3> triangleIndices = {
						face[0], face[triangle], face[triangle + 1] };
					const auto& a = vertices[triangleIndices[0]].Vertex.Position;
					const auto& b = vertices[triangleIndices[1]].Vertex.Position;
					const auto& c = vertices[triangleIndices[2]].Vertex.Position;
					const Vec3 ab{ b[0] - a[0], b[1] - a[1], b[2] - a[2] };
					const Vec3 ac{ c[0] - a[0], c[1] - a[1], c[2] - a[2] };
					const Vec3 faceNormal = Cross(ab, ac);
					if (LengthSquared(faceNormal) <= 1.0e-20f)
						return fail("face triangulation produced a degenerate triangle");
					for (uint32_t index : triangleIndices)
					{
						VertexBuild& vertex = vertices[index];
						if (!vertex.HasNormal)
						{
							vertex.AccumulatedNormal.X += faceNormal.X;
							vertex.AccumulatedNormal.Y += faceNormal.Y;
							vertex.AccumulatedNormal.Z += faceNormal.Z;
						}
					}
					indices.insert(indices.end(), triangleIndices.begin(), triangleIndices.end());
				}
			}
			// Object/group/material/smoothing declarations and non-triangle primitive
			// records do not alter packed triangle geometry and are intentionally ignored.
		}
		if (positions.empty() || vertices.empty() || indices.empty())
		{
			error = "OBJ source contains no renderable triangle geometry";
			return false;
		}
		for (VertexBuild& vertex : vertices)
		{
			if (vertex.HasNormal)
				continue;
			if (!Normalize(vertex.AccumulatedNormal))
			{
				error = "OBJ source could not generate a normal for every vertex";
				return false;
			}
			vertex.Vertex.Normal = { vertex.AccumulatedNormal.X,
				vertex.AccumulatedNormal.Y, vertex.AccumulatedNormal.Z };
		}

		const uint64_t vertexBytes = static_cast<uint64_t>(vertices.size())
			* LegacyMeshArtifactVertexStride;
		const uint64_t totalSize = kHeaderSize + vertexBytes
			+ static_cast<uint64_t>(indices.size()) * sizeof(uint32_t);
		if (totalSize > UINT32_MAX)
		{
			error = "mesh artifact exceeds the 4 GiB format limit";
			return false;
		}
		artifact.reserve(static_cast<size_t>(totalSize));
		artifact.insert(artifact.end(), kMagic.begin(), kMagic.end());
		AppendU32(artifact, kVersion);
		AppendU32(artifact, LegacyMeshArtifactVertexStride);
		AppendU32(artifact, static_cast<uint32_t>(vertices.size()));
		AppendU32(artifact, static_cast<uint32_t>(indices.size()));
		AppendU32(artifact, kHeaderSize);
		AppendU32(artifact, kHeaderSize + static_cast<uint32_t>(vertexBytes));
		AppendU32(artifact, static_cast<uint32_t>(totalSize));
		for (const VertexBuild& vertex : vertices)
		{
			for (float value : vertex.Vertex.Position) AppendFloat(artifact, value);
			for (float value : vertex.Vertex.Normal) AppendFloat(artifact, value);
			for (float value : vertex.Vertex.TexCoord) AppendFloat(artifact, value);
		}
		for (uint32_t index : indices) AppendU32(artifact, index);
		MeshArtifactView validation;
		if (!ParseMeshArtifact(artifact, validation, error))
		{
			artifact.clear();
			return false;
		}
		return true;
	}

    static MeshLodIndices SimplifyPart(const MeshArtifactView &view, uint32_t first, uint32_t count) {
        MeshLodIndices levels;
        if (count < 384)
            return levels;
        std::vector<uint32_t> local(count), globals;
        std::vector<std::array<float, 8>> vertices;
        std::unordered_map<uint32_t, uint32_t> remap;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t global;
            if (!view.DecodeIndex(first + i, global))
                return {};
            auto [it, inserted] = remap.emplace(global, static_cast<uint32_t>(vertices.size()));
            if (inserted) {
                MeshArtifactVertex v;
                if (!view.DecodeVertex(global, v))
                    return {};
                vertices.push_back({v.Position[0], v.Position[1], v.Position[2], v.Normal[0], v.Normal[1], v.Normal[2],
                                    v.TexCoord[0], v.TexCoord[1]});
                globals.push_back(global);
            }
            local[i] = it->second;
        }
        constexpr float weights[]{.25f, .25f, .25f, 1.f, 1.f};
        std::vector<uint32_t> reduced(count);
        for (unsigned level = 1; level <= 3; ++level) {
            const auto size = meshopt_simplifyWithAttributes(
                reduced.data(), local.data(), count, vertices.front().data(), vertices.size(), sizeof(vertices.front()),
                vertices.front().data() + 3, sizeof(vertices.front()), weights, 5, nullptr, (count / 3 >> level) * 3,
                .01f * (1u << (level - 1)), meshopt_SimplifyLockBorder, nullptr);
            if (!size || size >= (levels.empty() ? count : levels.back().size()))
                break;
            auto &indices = levels.emplace_back(size);
            for (size_t i = 0; i < size; ++i)
                indices[i] = globals[reduced[i]];
        }
        return levels;
    }

    LightmapUVValidation ValidateLightmapUV2(
        std::span<const MeshArtifactVertex> vertices,
        std::span<const uint32_t> indices,
        uint32_t gridResolution)
    {
        LightmapUVValidation result;
        if (vertices.empty() || indices.size() < 3 || (indices.size() % 3) != 0)
            return result;
        const uint32_t res = std::clamp(gridResolution, 16u, 256u);
        std::vector<int32_t> owner(size_t(res) * res, -1);
        float minU = 1.0f, maxU = 0.0f, minV = 1.0f, maxV = 0.0f;
        uint32_t overlapCells = 0;
        uint32_t filledCells = 0;
        const uint32_t triCount = static_cast<uint32_t>(indices.size() / 3);
        std::vector<uint8_t> overlapMarked(triCount, 0);
        for (uint32_t t = 0; t < triCount; ++t) {
            const uint32_t i0 = indices[t * 3 + 0];
            const uint32_t i1 = indices[t * 3 + 1];
            const uint32_t i2 = indices[t * 3 + 2];
            if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size()) {
                result.HasDegenerateTriangles = true;
                result.DegenerateTriangles.push_back(t);
                return result;
            }
            const auto& u0 = vertices[i0].TexCoord2;
            const auto& u1 = vertices[i1].TexCoord2;
            const auto& u2 = vertices[i2].TexCoord2;
            bool triOob = false;
            for (const auto& uv : { u0, u1, u2 }) {
                if (!std::isfinite(uv[0]) || !std::isfinite(uv[1]) || uv[0] < -1e-4f || uv[0] > 1.0001f || uv[1] < -1e-4f || uv[1] > 1.0001f) {
                    result.HasOutOfBounds = true;
                    triOob = true;
                }
                minU = std::min(minU, uv[0]); maxU = std::max(maxU, uv[0]);
                minV = std::min(minV, uv[1]); maxV = std::max(maxV, uv[1]);
            }
            if (triOob)
                result.OutOfBoundsTriangles.push_back(t);
            const float area2 = (u1[0] - u0[0]) * (u2[1] - u0[1]) - (u2[0] - u0[0]) * (u1[1] - u0[1]);
            if (!std::isfinite(area2) || std::abs(area2) <= 1e-9f) {
                result.HasDegenerateTriangles = true;
                result.DegenerateTriangles.push_back(t);
                continue;
            }
            const float triMinU = std::clamp(std::min({ u0[0], u1[0], u2[0] }), 0.0f, 1.0f);
            const float triMaxU = std::clamp(std::max({ u0[0], u1[0], u2[0] }), 0.0f, 1.0f);
            const float triMinV = std::clamp(std::min({ u0[1], u1[1], u2[1] }), 0.0f, 1.0f);
            const float triMaxV = std::clamp(std::max({ u0[1], u1[1], u2[1] }), 0.0f, 1.0f);
            const int x0 = std::clamp(int(std::floor(triMinU * float(res))), 0, int(res) - 1);
            const int x1 = std::clamp(int(std::ceil(triMaxU * float(res))) - 1, 0, int(res) - 1);
            const int y0 = std::clamp(int(std::floor(triMinV * float(res))), 0, int(res) - 1);
            const int y1 = std::clamp(int(std::ceil(triMaxV * float(res))) - 1, 0, int(res) - 1);
            const float invArea2 = 1.0f / area2;
            for (int y = y0; y <= y1; ++y) {
                const float pv = (float(y) + 0.5f) / float(res);
                for (int x = x0; x <= x1; ++x) {
                    const float pu = (float(x) + 0.5f) / float(res);
                    const float w0 = ((u1[0] - pu) * (u2[1] - pv) - (u2[0] - pu) * (u1[1] - pv)) * invArea2;
                    const float w1 = ((u2[0] - pu) * (u0[1] - pv) - (u0[0] - pu) * (u2[1] - pv)) * invArea2;
                    const float w2 = 1.0f - w0 - w1;
                    // Strictly interior samples avoid flagging shared triangle edges as overlap.
                    if (w0 > 1e-3f && w1 > 1e-3f && w2 > 1e-3f) {
                        auto& slot = owner[size_t(y) * res + size_t(x)];
                        if (slot >= 0 && slot != int32_t(t)) {
                            ++overlapCells;
                            if (!overlapMarked[t]) {
                                overlapMarked[t] = 1;
                                result.OverlapTriangles.push_back(t);
                            }
                            if (static_cast<uint32_t>(slot) < triCount && !overlapMarked[slot]) {
                                overlapMarked[slot] = 1;
                                result.OverlapTriangles.push_back(static_cast<uint32_t>(slot));
                            }
                        }
                        else if (slot < 0) {
                            slot = int32_t(t);
                            ++filledCells;
                        }
                    }
                }
            }
        }
        std::sort(result.OverlapTriangles.begin(), result.OverlapTriangles.end());
        result.HasOverlap = overlapCells > 0 && (overlapCells * 20u > std::max(1u, filledCells));
        result.MinMargin = std::max(0.0f, std::min({ minU, minV, 1.0f - maxU, 1.0f - maxV }));
        result.Valid = !result.HasOutOfBounds && !result.HasDegenerateTriangles && !result.HasOverlap;
        return result;
    }

    void GenerateLightmapUV2(
        std::vector<MeshArtifactVertex>& vertices,
        std::vector<uint32_t>& indices,
        float margin,
        bool allowVertexSplit)
    {
        if (vertices.empty() || indices.size() < 3 || (indices.size() % 3) != 0)
            return;
        margin = std::clamp(margin, 0.002f, 0.1f);
        const uint32_t triCount = static_cast<uint32_t>(indices.size() / 3);
        struct Chart {
            int Axis = 0; // 0:+X 1:-X 2:+Y 3:-Y 4:+Z 5:-Z
            std::vector<uint32_t> Triangles;
            std::vector<std::array<float, 2>> RawUV; // per triangle*3
            float MinU = 0.0f, MinV = 0.0f, Width = 0.0f, Height = 0.0f;
            float PackU = 0.0f, PackV = 0.0f;
        };
        auto projectPoint = [](const std::array<float, 3>& p, int axis) -> std::array<float, 2> {
            switch (axis) {
                case 0: return { p[2], p[1] };
                case 1: return { -p[2], p[1] };
                case 2: return { p[0], p[2] };
                case 3: return { p[0], -p[2] };
                case 4: return { p[0], p[1] };
                default: return { -p[0], p[1] };
            }
        };
        std::array<std::vector<uint32_t>, 6> buckets;
        for (uint32_t t = 0; t < triCount; ++t) {
            const auto& a = vertices[indices[t * 3 + 0]].Position;
            const auto& b = vertices[indices[t * 3 + 1]].Position;
            const auto& c = vertices[indices[t * 3 + 2]].Position;
            const Vec3 ab{ b[0] - a[0], b[1] - a[1], b[2] - a[2] };
            const Vec3 ac{ c[0] - a[0], c[1] - a[1], c[2] - a[2] };
            Vec3 n = Cross(ab, ac);
            if (!Normalize(n)) {
                const auto& vn = vertices[indices[t * 3 + 0]].Normal;
                n = { vn[0], vn[1], vn[2] };
            }
            const float ax = std::abs(n.X), ay = std::abs(n.Y), az = std::abs(n.Z);
            int axis = 2;
            if (ax >= ay && ax >= az) axis = n.X >= 0.0f ? 0 : 1;
            else if (ay >= ax && ay >= az) axis = n.Y >= 0.0f ? 2 : 3;
            else axis = n.Z >= 0.0f ? 4 : 5;
            buckets[axis].push_back(t);
        }

        // Split each normal bucket into connected triangle components by shared vertex index
        // so non-coplanar islands do not overlap on the same projection plane.
        std::vector<Chart> charts;
        for (int axis = 0; axis < 6; ++axis) {
            const auto& bucket = buckets[axis];
            if (bucket.empty()) continue;
            std::unordered_map<uint32_t, std::vector<uint32_t>> vertToTris;
            for (uint32_t localIdx = 0; localIdx < bucket.size(); ++localIdx) {
                const uint32_t t = bucket[localIdx];
                for (int k = 0; k < 3; ++k)
                    vertToTris[indices[t * 3 + k]].push_back(localIdx);
            }
            std::vector<uint8_t> visited(bucket.size(), 0);
            std::vector<uint32_t> queue;
            for (uint32_t start = 0; start < bucket.size(); ++start) {
                if (visited[start]) continue;
                visited[start] = 1;
                queue.clear();
                queue.push_back(start);
                Chart chart;
                chart.Axis = axis;
                for (size_t q = 0; q < queue.size(); ++q) {
                    const uint32_t cur = queue[q];
                    const uint32_t t = bucket[cur];
                    chart.Triangles.push_back(t);
                    for (int k = 0; k < 3; ++k) {
                        for (uint32_t nb : vertToTris[indices[t * 3 + k]]) {
                            if (!visited[nb]) {
                                visited[nb] = 1;
                                queue.push_back(nb);
                            }
                        }
                    }
                }
                chart.MinU = 1e30f; chart.MinV = 1e30f;
                float maxU = -1e30f, maxV = -1e30f;
                chart.RawUV.reserve(chart.Triangles.size() * 3);
                for (uint32_t t : chart.Triangles) {
                    for (int k = 0; k < 3; ++k) {
                        auto uv = projectPoint(vertices[indices[t * 3 + k]].Position, axis);
                        chart.MinU = std::min(chart.MinU, uv[0]);
                        chart.MinV = std::min(chart.MinV, uv[1]);
                        maxU = std::max(maxU, uv[0]);
                        maxV = std::max(maxV, uv[1]);
                        chart.RawUV.push_back(uv);
                    }
                }
                chart.Width = std::max(1e-4f, maxU - chart.MinU);
                chart.Height = std::max(1e-4f, maxV - chart.MinV);
                charts.push_back(std::move(chart));
            }
        }
        if (charts.empty()) return;

        // Deterministic shelf packing into a square, normalized into [margin, 1-margin].
        std::sort(charts.begin(), charts.end(), [](const Chart& a, const Chart& b) {
            if (std::abs(a.Height - b.Height) > 1e-5f) return a.Height > b.Height;
            return a.Width > b.Width;
        });
        float totalArea = 0.0f;
        float maxW = 0.0f, maxH = 0.0f;
        for (const auto& c : charts) {
            totalArea += c.Width * c.Height;
            maxW = std::max(maxW, c.Width);
            maxH = std::max(maxH, c.Height);
        }
        const float chartPad = std::max(std::sqrt(std::max(totalArea, 1e-6f)) * margin, 1e-4f);
        const float targetWidth = std::max(maxW + chartPad * 2.0f, std::sqrt(totalArea * 1.35f) + chartPad * 4.0f);
        float curX = chartPad, curY = chartPad, rowH = 0.0f;
        float usedW = 0.0f, usedH = 0.0f;
        for (auto& c : charts) {
            if (curX > chartPad && curX + c.Width + chartPad > targetWidth) {
                curX = chartPad;
                curY += rowH + chartPad;
                rowH = 0.0f;
            }
            c.PackU = curX;
            c.PackV = curY;
            curX += c.Width + chartPad;
            rowH = std::max(rowH, c.Height);
            usedW = std::max(usedW, curX);
            usedH = std::max(usedH, curY + rowH + chartPad);
        }
        const float side = std::max({ usedW, usedH, 1e-4f });
        const float usable = 1.0f - 2.0f * margin;

        std::vector<int32_t> vertexChart(vertices.size(), -1);
        for (size_t ci = 0; ci < charts.size(); ++ci) {
            const auto& c = charts[ci];
            std::unordered_map<uint32_t, uint32_t> splitMap;
            for (size_t ti = 0; ti < c.Triangles.size(); ++ti) {
                const uint32_t t = c.Triangles[ti];
                for (int k = 0; k < 3; ++k) {
                    const uint32_t oldIdx = indices[t * 3 + k];
                    const auto& raw = c.RawUV[ti * 3 + k];
                    const float u = margin + ((c.PackU + (raw[0] - c.MinU)) / side) * usable;
                    const float v = margin + ((c.PackV + (raw[1] - c.MinV)) / side) * usable;
                    uint32_t targetIdx = oldIdx;
                    if (vertexChart[oldIdx] == -1 || vertexChart[oldIdx] == int32_t(ci)) {
                        vertexChart[oldIdx] = int32_t(ci);
                    } else if (allowVertexSplit) {
                        auto [it, inserted] = splitMap.emplace(oldIdx, uint32_t(vertices.size()));
                        if (inserted) {
                            vertices.push_back(vertices[oldIdx]);
                            vertexChart.push_back(int32_t(ci));
                        }
                        targetIdx = it->second;
                        indices[t * 3 + k] = targetIdx;
                    }
                    vertices[targetIdx].TexCoord2 = { std::clamp(u, 0.0f, 1.0f), std::clamp(v, 0.0f, 1.0f) };
                }
            }
        }
    }

    bool BuildMeshArtifact(std::span<const uint8_t> source, const std::filesystem::path& path,
		std::vector<uint8_t>& artifact, std::string& error)
	{
		return BuildMeshArtifact(source, path, AssetImportSettings{}, artifact, error);
	}

    bool BuildMeshArtifact(std::span<const uint8_t> source, const std::filesystem::path& path,
		const AssetImportSettings& settings, std::vector<uint8_t>& artifact, std::string& error)
	{
		std::vector<MeshArtifactMaterial> materials;
		SkeletonArtifact rig;
		std::vector<std::array<float, 2>> authoredUV2;
		std::vector<MeshArtifactMorphTarget> morphTargets;
        if (!BuildBaseMeshArtifact(source, path, settings, artifact, error, &materials, &rig, nullptr, &authoredUV2, &morphTargets)) return false;
		MeshArtifactView view;
		if (!ParseMeshArtifact(artifact, view, error)) return false;
		bool wantUV2 = !authoredUV2.empty();
		if (auto it = settings.find("generateLightmapUV2"); it != settings.end() && (it->second == "true" || it->second == "1"))
			wantUV2 = true;
		auto vertices = VerticesWithTangents(view);
		std::vector<uint32_t> decodedIndices(view.IndexCount);
		for (uint32_t i = 0; i < view.IndexCount; ++i) (void)view.DecodeIndex(i, decodedIndices[i]);
		bool hasValidUV2 = false;
		if (wantUV2) {
			if (authoredUV2.size() == vertices.size()) {
				for (size_t i = 0; i < vertices.size(); ++i)
					vertices[i].TexCoord2 = authoredUV2[i];
				const auto validation = ValidateLightmapUV2(vertices, decodedIndices);
				hasValidUV2 = validation.Valid;
			}
			if (!hasValidUV2) {
				// Auto-unwrap non-overlapping UV2 when authored UV2 is missing or invalid.
				// Avoid splitting vertices when rigged or multi-part so part ranges and skin weights stay intact.
				GenerateLightmapUV2(vertices, decodedIndices, 0.02f, rig.Bones.empty() && artifact[4] != 2);
				hasValidUV2 = true;
			}
		}
		const size_t offset = view.PackedIndices.data() - artifact.data() + view.PackedIndices.size();
		size_t cursor = offset;
		uint32_t parts = 0;
		if (artifact[4] == 2) { ReadU32(artifact, cursor, parts); cursor += 4; }
		std::vector<uint8_t> tail;
		AppendU32(tail, parts);
		// Build a view over updated vertices/indices for LOD simplification when UV2 split vertices.
		std::vector<uint8_t> tempPackedVerts;
		std::vector<uint8_t> tempPackedIndices;
		MeshArtifactView lodView = view;
		if (vertices.size() != view.VertexCount) {
			tempPackedVerts.reserve(vertices.size() * MeshArtifactVertexStride);
			for (const auto& v : vertices) {
				for (float f : v.Position) AppendFloat(tempPackedVerts, f);
				for (float f : v.Normal) AppendFloat(tempPackedVerts, f);
				for (float f : v.TexCoord) AppendFloat(tempPackedVerts, f);
				for (float f : v.Tangent) AppendFloat(tempPackedVerts, f);
			}
			tempPackedIndices.reserve(decodedIndices.size() * 4);
			for (uint32_t idx : decodedIndices) AppendU32(tempPackedIndices, idx);
			lodView.VertexStride = MeshArtifactVertexStride;
			lodView.VertexCount = static_cast<uint32_t>(vertices.size());
			lodView.IndexCount = static_cast<uint32_t>(decodedIndices.size());
			lodView.PackedVertices = tempPackedVerts;
			lodView.PackedIndices = tempPackedIndices;
		}
		for (uint32_t i = 0; i < std::max(1u, parts); ++i) {
			uint32_t first = 0, count = lodView.IndexCount, texture = 0;
			if (parts) {
				ReadU32(artifact, cursor, first);
				ReadU32(artifact, cursor + 4, count);
				ReadU32(artifact, cursor + 24, texture);
				tail.insert(tail.end(), artifact.begin() + cursor, artifact.begin() + cursor + 28 + texture);
				cursor += 28 + texture;
			}
			const auto levels = SimplifyPart(lodView, first, count);
			AppendU32(tail, static_cast<uint32_t>(levels.size()));
			for (const auto& indices : levels) {
				AppendU32(tail, static_cast<uint32_t>(indices.size()));
				for (uint32_t index : indices) AppendU32(tail, index);
			}
			if(parts)AppendPBR(tail,materials.at(i));
		}
		if(!rig.Bones.empty())WriteSkeleton(rig,tail);
		if(!morphTargets.empty() && morphTargets[0].PositionDeltas.size() == vertices.size())
			AppendMorphTargets(tail, morphTargets);
		const uint32_t outStride = wantUV2 ? MeshArtifactUV2VertexStride : MeshArtifactVertexStride;
		const uint32_t outVersion = wantUV2 ? (rig.Bones.empty() ? 6u : 7u) : (rig.Bones.empty() ? 4u : 5u);
		const uint32_t outVertCount = static_cast<uint32_t>(vertices.size());
		const uint32_t outIdxCount = static_cast<uint32_t>(decodedIndices.size());
        const uint64_t indexOffset = kHeaderSize + uint64_t(outVertCount) * outStride;
		const uint64_t size = indexOffset + uint64_t(outIdxCount) * sizeof(uint32_t) + tail.size();
		if (size > UINT32_MAX) { error="Mesh artifact too large"; artifact.clear(); return false; }
		std::vector<uint8_t> packed;
		packed.reserve(static_cast<size_t>(size));
		packed.insert(packed.end(),kMagic.begin(),kMagic.end());
		for (uint32_t field : {outVersion, outStride, outVertCount, outIdxCount, kHeaderSize,
			static_cast<uint32_t>(indexOffset), static_cast<uint32_t>(size)}) AppendU32(packed,field);
		for (const auto& vertex : vertices) {
			for(float v : vertex.Position) AppendFloat(packed,v);
			for(float v : vertex.Normal) AppendFloat(packed,v);
			for(float v : vertex.TexCoord) AppendFloat(packed,v);
			for(float v : vertex.Tangent) AppendFloat(packed,v);
			if (wantUV2)
				for (float v : vertex.TexCoord2) AppendFloat(packed, v);
		}
		for (uint32_t idx : decodedIndices) AppendU32(packed, idx);
		packed.insert(packed.end(),tail.begin(),tail.end());
		artifact=std::move(packed);
		return true;
	}

	MeshArtifactDiagnosticReport InspectMeshArtifactDiagnostics(
		const MeshArtifact& artifact, uint32_t uvGridResolution)
	{
		MeshArtifactDiagnosticReport report;
		report.VertexCount = artifact.GetVertexCount();
		report.IndexCount = artifact.GetIndexCount();
		report.TriangleCount = artifact.GetIndexCount() / 3;
		report.VertexStride = artifact.GetVertexStride();
		report.HasUV2 = artifact.HasUV2();

		std::vector<MeshArtifactVertex> vertices(report.VertexCount);
		std::vector<uint32_t> indices(report.IndexCount);
		std::array<float, 3> gmin{ 1e30f, 1e30f, 1e30f };
		std::array<float, 3> gmax{ -1e30f, -1e30f, -1e30f };
		uint32_t validTangentCount = 0;
		for (uint32_t i = 0; i < report.VertexCount; ++i)
		{
			if (!artifact.DecodeVertex(i, vertices[i]))
				continue;
			for (int a = 0; a < 3; ++a)
			{
				gmin[a] = std::min(gmin[a], vertices[i].Position[a]);
				gmax[a] = std::max(gmax[a], vertices[i].Position[a]);
			}
			const auto& t = vertices[i].Tangent;
			const float lenSq = t[0] * t[0] + t[1] * t[1] + t[2] * t[2];
			if (std::isfinite(lenSq) && lenSq > 1e-4f && std::isfinite(t[3]) && std::abs(t[3]) > 0.5f)
				++validTangentCount;
		}
		for (uint32_t i = 0; i < report.IndexCount; ++i)
			(void)artifact.DecodeIndex(i, indices[i]);

		if (report.VertexCount > 0)
		{
			report.BoundsMin = gmin;
			report.BoundsMax = gmax;
		}

		if (report.VertexStride < MeshArtifactVertexStride)
		{
			report.HasValidTangents = false;
			report.TangentUnavailableReason = "Legacy mesh artifact (32-byte stride) does not store tangent vectors.";
		}
		else if (validTangentCount == 0 && report.VertexCount > 0)
		{
			report.HasValidTangents = false;
			report.TangentUnavailableReason = "Mesh contains no non-zero tangent vectors (UVs may be missing or degenerate).";
		}
		else
		{
			report.HasValidTangents = report.VertexCount > 0;
		}

		if (report.HasUV2)
			report.UV2Validation = ValidateLightmapUV2(vertices, indices, uvGridResolution);

		const auto& parts = artifact.GetParts();
		const size_t partCount = parts.empty() ? 1u : parts.size();
		report.Parts.reserve(partCount);
		constexpr std::array<float, 4> kTargetRatios{ 1.0f, 0.5f, 0.25f, 0.125f };
		for (size_t p = 0; p < partCount; ++p)
		{
			MeshPartDiagnostic pd;
			pd.PartIndex = static_cast<uint32_t>(p);
			pd.Name = "Part_" + std::to_string(p);
			pd.FirstIndex = parts.empty() ? 0u : parts[p].FirstIndex;
			pd.IndexCount = parts.empty() ? report.IndexCount : parts[p].IndexCount;
			pd.TriangleCount = pd.IndexCount / 3;

			std::array<float, 3> pmin{ 1e30f, 1e30f, 1e30f };
			std::array<float, 3> pmax{ -1e30f, -1e30f, -1e30f };
			bool anyVert = false;
			uint64_t sig = 14695981039346656037ULL;
			auto mixSig = [&](uint64_t v) { sig ^= v; sig *= 1099511628211ULL; };
			mixSig(pd.IndexCount);
			const uint32_t endIndex = std::min(report.IndexCount, pd.FirstIndex + pd.IndexCount);
			for (uint32_t idx = pd.FirstIndex; idx < endIndex; ++idx)
			{
				const uint32_t vi = indices[idx];
				if (vi >= vertices.size())
					continue;
				anyVert = true;
				const auto& pos = vertices[vi].Position;
				for (int a = 0; a < 3; ++a)
				{
					pmin[a] = std::min(pmin[a], pos[a]);
					pmax[a] = std::max(pmax[a], pos[a]);
					mixSig(static_cast<uint64_t>(std::llround(double(pos[a]) * 1000.0)));
				}
			}
			if (anyVert)
			{
				pd.BoundsMin = pmin;
				pd.BoundsMax = pmax;
			}
			pd.Signature = sig;

			MeshLodDiagnostic lod0;
			lod0.Level = 0;
			lod0.TargetTriangles = pd.TriangleCount;
			lod0.ActualTriangles = pd.TriangleCount;
			lod0.ActualIndices = pd.IndexCount;
			lod0.Present = true;
			lod0.Note = "Base imported mesh";
			pd.Lods.push_back(std::move(lod0));

			const auto& lods = artifact.GetLods(p);
			for (size_t li = 0; li < lods.size(); ++li)
			{
				MeshLodDiagnostic ld;
				ld.Level = static_cast<uint32_t>(li + 1);
				const float ratio = (li + 1 < kTargetRatios.size()) ? kTargetRatios[li + 1] : 0.125f;
				ld.TargetTriangles = std::max(1u, static_cast<uint32_t>(std::round(float(pd.TriangleCount) * ratio)));
				ld.ActualIndices = static_cast<uint32_t>(lods[li].size());
				ld.ActualTriangles = ld.ActualIndices / 3;
				ld.Present = true;
				pd.Lods.push_back(std::move(ld));
			}

			if (pd.IndexCount < 384)
			{
				pd.LodSkipReason = "LOD generation skipped: part has fewer than 384 indices (" + std::to_string(pd.IndexCount) + ").";
			}
			else if (lods.size() < 3)
			{
				pd.LodSkipReason = "Stopped at " + std::to_string(lods.size() + 1)
					+ " LOD level(s): further simplification did not reduce triangle count sufficiently.";
			}
			report.Parts.push_back(std::move(pd));
		}
		return report;
	}
}
