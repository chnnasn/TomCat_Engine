#include "tcpch.h"
#include "platform/OpenGL/OpenGLTexture.h"
#include "TomCat/Asset/TextureArtifact.h"
#include "TomCat/Utils/PathUtils.h"

#include <stb_image.h>

#include <fstream>
#include <limits>
#include <string_view>
#include <vector>

namespace TomCat {
	namespace {
		constexpr GLenum GLCompressedRGBA_S3TCDXT5 = 0x83F3;
		constexpr GLenum GLCompressedSRGBAlpha_S3TCDXT5 = 0x8C4F;

		bool SupportsBC3Textures()
		{
			if (!glGetStringi)
				return false;
			GLint extensionCount = 0;
			glGetIntegerv(GL_NUM_EXTENSIONS, &extensionCount);
			for (GLint index = 0; index < extensionCount; ++index)
			{
				const auto* raw = glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(index));
				if (!raw)
					continue;
				const std::string_view extension(reinterpret_cast<const char*>(raw));
				if (extension == "GL_EXT_texture_compression_s3tc"
					|| extension == "GL_EXT_texture_compression_dxt5"
					|| extension == "GL_NV_texture_compression_vtc")
					return true;
			}
			return false;
		}
	}

	OpenGLTexture2D::OpenGLTexture2D(uint32_t width, uint32_t height)
		: m_Width(width), m_Height(height)
	{
		TC_PROFILE_FUNCTION();
		if (width == 0 || height == 0)
		{
			TC_Core_Error("Cannot create a zero-sized texture ({0}x{1})", width, height);
			return;
		}

		m_InternalFormat = GL_RGBA8;
		m_DataFormat = GL_RGBA;

		glCreateTextures(GL_TEXTURE_2D, 1, &m_RendererID);
		glTextureStorage2D(m_RendererID, 1, m_InternalFormat, m_Width, m_Height);

		glTextureParameteri(m_RendererID, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTextureParameteri(m_RendererID, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

		glTextureParameteri(m_RendererID, GL_TEXTURE_WRAP_S, GL_REPEAT);
		glTextureParameteri(m_RendererID, GL_TEXTURE_WRAP_T, GL_REPEAT);
		m_IsLoaded = true;
		m_ProfileBytes = static_cast<uint64_t>(m_Width) * m_Height * 4;
		ProfileResourceTracker::Get().Texture(1, static_cast<int64_t>(m_ProfileBytes));
	}

	OpenGLTexture2D::OpenGLTexture2D(const std::filesystem::path& path)
		: m_Path(path.lexically_normal())
	{
		TC_PROFILE_FUNCTION();

		std::ifstream input(m_Path, std::ios::binary | std::ios::ate);
		std::streamoff encodedSize = -1;
		if (input)
			encodedSize = static_cast<std::streamoff>(input.tellg());
		if (encodedSize <= 0 || encodedSize > std::numeric_limits<int>::max())
		{
			TC_Core_Error("Failed to read texture '{0}'", PathToUTF8(m_Path));
			return;
		}
		std::vector<stbi_uc> encoded(static_cast<size_t>(encodedSize));
		input.seekg(0, std::ios::beg);
		if (!input.read(reinterpret_cast<char*>(encoded.data()), static_cast<std::streamsize>(encodedSize)))
		{
			TC_Core_Error("Failed to read texture '{0}'", PathToUTF8(m_Path));
			return;
		}

		LoadEncodedImage(encoded.data(), encoded.size());
	}

	OpenGLTexture2D::OpenGLTexture2D(const void* encodedData, size_t encodedSize,
		const std::filesystem::path& sourcePath)
		: m_Path(sourcePath.lexically_normal())
	{
		TC_PROFILE_FUNCTION();
		LoadEncodedImage(encodedData, encodedSize);
	}

	bool OpenGLTexture2D::LoadEncodedImage(const void* encodedData, size_t encodedSize)
	{
		if (!encodedData || encodedSize == 0)
		{
			TC_Core_Error("Cannot decode texture '{0}': invalid encoded byte buffer",
				m_Path.empty() ? std::string("<memory>") : PathToUTF8(m_Path));
			return false;
		}

		const auto bytes = std::span<const uint8_t>(
			static_cast<const uint8_t*>(encodedData), encodedSize);
		if (IsTextureArtifact(bytes))
			return LoadArtifact(bytes);
		if (encodedSize > static_cast<size_t>((std::numeric_limits<int>::max)()))
		{
			TC_Core_Error("Cannot decode texture '{0}': encoded image exceeds the decoder limit",
				m_Path.empty() ? std::string("<memory>") : PathToUTF8(m_Path));
			return false;
		}

		int width = 0, height = 0;
		// A prior heightmap decode can leave a thread override that masks the global flag.
		stbi_set_flip_vertically_on_load_thread(1);
		stbi_uc* data = nullptr;
		{
			TC_PROFILE_SCOPE("stbi_load_from_memory - OpenGLTexture2D");
			data = stbi_load_from_memory(static_cast<const stbi_uc*>(encodedData),
				static_cast<int>(encodedSize), &width, &height, nullptr, STBI_rgb_alpha);
		}

		if (!data || width <= 0 || height <= 0)
		{
			TC_Core_Error("Failed to decode texture '{0}': {1}",
				m_Path.empty() ? std::string("<memory>") : PathToUTF8(m_Path),
				stbi_failure_reason() ? stbi_failure_reason() : "unknown stb_image error");
			if (data)
				stbi_image_free(data);
			return false;
		}

		m_Width = static_cast<uint32_t>(width);
		m_Height = static_cast<uint32_t>(height);
		CreateStorageAndUpload(data);
		stbi_image_free(data);
		return m_IsLoaded;
	}

	bool OpenGLTexture2D::LoadArtifact(std::span<const uint8_t> bytes)
	{
		TextureArtifactView artifact;
		std::string error;
		if (!ParseTextureArtifact(bytes, artifact, error))
		{
			TC_Core_Error("Failed to load texture artifact '{0}': {1}",
				m_Path.empty() ? std::string("<memory>") : PathToUTF8(m_Path), error);
			return false;
		}

		m_Width = artifact.Width;
		m_Height = artifact.Height;
		m_DataFormat = GL_RGBA;
        m_Compressed = ((artifact.Format == TextureArtifactFormat::BC3 || artifact.Format == TextureArtifactFormat::BC1) && SupportsBC3Textures());
#ifndef TC_PLATFORM_WEB
        m_Compressed |= artifact.Format == TextureArtifactFormat::BC5; // RGTC is core in desktop GL 3.0.
#endif
        auto supports = [](GLenum format) { GLint count=0;glGetIntegerv(GL_NUM_COMPRESSED_TEXTURE_FORMATS,&count);std::vector<GLint> formats(std::max(0,count));if(count)glGetIntegerv(GL_COMPRESSED_TEXTURE_FORMATS,formats.data());return std::find(formats.begin(),formats.end(),static_cast<GLint>(format))!=formats.end(); };
        const GLenum mobileFormat = artifact.Format==TextureArtifactFormat::ASTC4x4 ? (artifact.SRGB ? 0x93D0 : 0x93B0) : (artifact.SRGB ? 0x9279 : 0x9278);
        const bool mobile = artifact.Format==TextureArtifactFormat::ASTC4x4 || artifact.Format==TextureArtifactFormat::ETC2RGBA8;
        if(mobile) m_Compressed=supports(mobileFormat);
        const bool exactFloat = artifact.Format == TextureArtifactFormat::RGBA32F
            && artifact.Sampling.Filter == TextureFilterMode::Nearest;
        m_InternalFormat = exactFloat
            ? GL_RGBA32F
            : (artifact.Format == TextureArtifactFormat::RGBA32F
                ? GL_RGBA16F : (artifact.SRGB ? GL_SRGB8_ALPHA8 : GL_RGBA8));
        if (m_Compressed) {
            if (mobile) m_InternalFormat=mobileFormat;
            else if (artifact.Format == TextureArtifactFormat::BC5) m_InternalFormat = 0x8DBD; // GL_COMPRESSED_RG_RGTC2
            else if (artifact.Format == TextureArtifactFormat::BC1) m_InternalFormat = artifact.SRGB ? 0x8C4C : 0x83F0;
            else m_InternalFormat = artifact.SRGB ? GLCompressedSRGBAlpha_S3TCDXT5 : GLCompressedRGBA_S3TCDXT5;
        }

		glCreateTextures(GL_TEXTURE_2D, 1, &m_RendererID);
		if (!m_RendererID)
		{
			TC_Core_Error("Failed to allocate texture artifact '{0}'",
				m_Path.empty() ? std::string("<memory>") : PathToUTF8(m_Path));
			return false;
		}
		glTextureStorage2D(m_RendererID, static_cast<GLsizei>(artifact.Mips.size()),
			m_InternalFormat, static_cast<GLsizei>(m_Width), static_cast<GLsizei>(m_Height));

		std::vector<uint8_t> decoded;
		for (size_t level = 0; level < artifact.Mips.size(); ++level)
		{
			const TextureArtifactMip& mip = artifact.Mips[level];
			if (m_Compressed)
			{
				glCompressedTextureSubImage2D(m_RendererID, static_cast<GLint>(level),
					0, 0, static_cast<GLsizei>(mip.Width), static_cast<GLsizei>(mip.Height),
					m_InternalFormat, static_cast<GLsizei>(mip.Bytes.size()), mip.Bytes.data());
				continue;
			}

			const uint8_t* pixels = mip.Bytes.data();
			if (artifact.Format != TextureArtifactFormat::RGBA8 && artifact.Format != TextureArtifactFormat::RGBA32F)
			{
				if (!DecompressTextureMip(mip, artifact.Format, decoded, error))
				{
					TC_Core_Error("Failed to decompress texture artifact '{0}': {1}",
						m_Path.empty() ? std::string("<memory>") : PathToUTF8(m_Path), error);
					glDeleteTextures(1, &m_RendererID);
					m_RendererID = 0;
					return false;
				}
				pixels = decoded.data();
			}
			glTextureSubImage2D(m_RendererID, static_cast<GLint>(level), 0, 0,
				static_cast<GLsizei>(mip.Width), static_cast<GLsizei>(mip.Height),
				m_DataFormat, artifact.Format == TextureArtifactFormat::RGBA32F ? GL_FLOAT : GL_UNSIGNED_BYTE, pixels);
		}

		const bool nearest = artifact.Sampling.Filter == TextureFilterMode::Nearest;
		glTextureParameteri(m_RendererID, GL_TEXTURE_MIN_FILTER, artifact.Mips.size() > 1
			? (nearest ? GL_NEAREST_MIPMAP_NEAREST : GL_LINEAR_MIPMAP_LINEAR)
			: (nearest ? GL_NEAREST : GL_LINEAR));
		glTextureParameteri(m_RendererID, GL_TEXTURE_MAG_FILTER, nearest ? GL_NEAREST : GL_LINEAR);
		glTextureParameteri(m_RendererID, GL_TEXTURE_WRAP_S,
			artifact.Sampling.WrapU == TextureWrapMode::Clamp ? GL_CLAMP_TO_EDGE : GL_REPEAT);
		glTextureParameteri(m_RendererID, GL_TEXTURE_WRAP_T,
			artifact.Sampling.WrapV == TextureWrapMode::Clamp ? GL_CLAMP_TO_EDGE : GL_REPEAT);
		glTextureParameteri(m_RendererID, GL_TEXTURE_MAX_LEVEL,
			static_cast<GLint>(artifact.Mips.size() - 1));
		m_IsLoaded = true;
		const uint64_t floatBytesPerTexel = exactFloat ? 16 : 8;
		for (const auto& mip : artifact.Mips)
			m_ProfileBytes += m_Compressed ? mip.Bytes.size() : static_cast<uint64_t>(mip.Width) * mip.Height * (artifact.Format == TextureArtifactFormat::RGBA32F ? floatBytesPerTexel : 4);
		ProfileResourceTracker::Get().Texture(1, static_cast<int64_t>(m_ProfileBytes));
		return true;
	}

	void OpenGLTexture2D::CreateStorageAndUpload(const void* rgbaPixels)
	{
		m_InternalFormat = GL_RGBA8;
		m_DataFormat = GL_RGBA;
		m_Compressed = false;

		glCreateTextures(GL_TEXTURE_2D, 1, &m_RendererID);
		glTextureStorage2D(m_RendererID, 1, m_InternalFormat, m_Width, m_Height);

		glTextureParameteri(m_RendererID, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTextureParameteri(m_RendererID, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTextureParameteri(m_RendererID, GL_TEXTURE_WRAP_S, GL_REPEAT);
		glTextureParameteri(m_RendererID, GL_TEXTURE_WRAP_T, GL_REPEAT);
		if (rgbaPixels)
		{
			glTextureSubImage2D(m_RendererID, 0, 0, 0, m_Width, m_Height,
				m_DataFormat, GL_UNSIGNED_BYTE, rgbaPixels);
		}
		m_IsLoaded = m_RendererID != 0;
		if (m_IsLoaded)
		{
			m_ProfileBytes = static_cast<uint64_t>(m_Width) * m_Height * 4;
			ProfileResourceTracker::Get().Texture(1, static_cast<int64_t>(m_ProfileBytes));
		}
	}

	OpenGLTexture2D::~OpenGLTexture2D()
	{
		TC_PROFILE_FUNCTION();

		if (m_RendererID)
			glDeleteTextures(1, &m_RendererID);
		if (m_ProfileBytes)
			ProfileResourceTracker::Get().Texture(-1, -static_cast<int64_t>(m_ProfileBytes));
	}

	void OpenGLTexture2D::SetData(const void* data, uint32_t size)
	{
        MarkContentChanged();
		TC_PROFILE_FUNCTION();

		const bool floatingPoint = m_InternalFormat == GL_RGBA16F || m_InternalFormat == GL_RGBA32F;
		const uint64_t bpp = floatingPoint ? 16ULL : (m_DataFormat == GL_RGBA ? 4ULL : 3ULL);
		const uint64_t expectedSize = static_cast<uint64_t>(m_Width) * m_Height * bpp;
		if (m_Compressed)
		{
			TC_Core_Error("Cannot update a block-compressed texture with raw pixel data");
			return;
		}
		if (!m_IsLoaded || !m_RendererID || !data || expectedSize > std::numeric_limits<uint32_t>::max()
			|| size != expectedSize)
		{
			TC_Core_Error("Invalid texture upload: expected {0} bytes, received {1}", expectedSize, size);
			return;
		}
		glTextureSubImage2D(m_RendererID, 0, 0, 0, m_Width, m_Height, m_DataFormat,
			floatingPoint ? GL_FLOAT : GL_UNSIGNED_BYTE, data);
	}

	void OpenGLTexture2D::Bind(uint32_t slot) const
	{
		TC_PROFILE_FUNCTION();

		glBindTextureUnit(slot, m_RendererID);
	}

	namespace {
		uint32_t ComputeArrayMipLevels(uint32_t width, uint32_t height)
		{
			uint32_t levels = 1;
			uint32_t dim = std::max(width, height);
			while (dim > 1) { dim >>= 1; ++levels; }
			return levels;
		}
	}

	bool OpenGLTexture2DArray::AllocateStorage(uint32_t width, uint32_t height, uint32_t layers, GLenum internalFormat)
	{
		if (width == 0 || height == 0 || layers == 0)
			return false;
		m_Width = width;
		m_Height = height;
		m_Layers = layers;
		m_MipLevels = ComputeArrayMipLevels(width, height);
		m_InternalFormat = internalFormat;
#ifndef TC_PLATFORM_WEB
		glCreateTextures(GL_TEXTURE_2D_ARRAY, 1, &m_RendererID);
		if (!m_RendererID) return false;
		glTextureStorage3D(m_RendererID, static_cast<GLsizei>(m_MipLevels), m_InternalFormat,
			static_cast<GLsizei>(m_Width), static_cast<GLsizei>(m_Height), static_cast<GLsizei>(m_Layers));
		glTextureParameteri(m_RendererID, GL_TEXTURE_MIN_FILTER, m_MipLevels > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
		glTextureParameteri(m_RendererID, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTextureParameteri(m_RendererID, GL_TEXTURE_WRAP_S, GL_REPEAT);
		glTextureParameteri(m_RendererID, GL_TEXTURE_WRAP_T, GL_REPEAT);
		glTextureParameteri(m_RendererID, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(m_MipLevels - 1));
#else
		glGenTextures(1, &m_RendererID);
		if (!m_RendererID) return false;
		GLint prev = 0;
		glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &prev);
		glBindTexture(GL_TEXTURE_2D_ARRAY, m_RendererID);
		glTexStorage3D(GL_TEXTURE_2D_ARRAY, static_cast<GLsizei>(m_MipLevels), m_InternalFormat,
			static_cast<GLsizei>(m_Width), static_cast<GLsizei>(m_Height), static_cast<GLsizei>(m_Layers));
		glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, m_MipLevels > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
		glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT);
		glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(m_MipLevels - 1));
		glBindTexture(GL_TEXTURE_2D_ARRAY, static_cast<GLuint>(prev));
#endif
		m_IsLoaded = true;
		uint64_t bytes = 0;
		for (uint32_t lv = 0; lv < m_MipLevels; ++lv)
			bytes += uint64_t(std::max(1u, m_Width >> lv)) * std::max(1u, m_Height >> lv) * m_Layers * 4ULL;
		m_ProfileBytes = bytes;
		ProfileResourceTracker::Get().Texture(1, static_cast<int64_t>(m_ProfileBytes));
		return true;
	}

	OpenGLTexture2DArray::OpenGLTexture2DArray(uint32_t width, uint32_t height, uint32_t layers, bool srgb)
	{
		TC_PROFILE_FUNCTION();
		AllocateStorage(width, height, layers, srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8);
	}

	OpenGLTexture2DArray::OpenGLTexture2DArray(const OpenGLTexture2D& atlas, uint32_t cols, uint32_t rows, bool srgb)
	{
		TC_PROFILE_FUNCTION();
#ifndef TC_PLATFORM_WEB
		if (!atlas.IsLoaded() || atlas.IsCompressed() || cols == 0 || rows == 0)
			return;
		if (atlas.GetWidth() % cols != 0 || atlas.GetHeight() % rows != 0)
			return;
		const GLenum srcFmt = atlas.GetInternalFormat();
		const GLenum fmt = (srcFmt == GL_SRGB8_ALPHA8 || srcFmt == GL_RGBA8)
			? srcFmt : (srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8);
		const uint32_t tileW = atlas.GetWidth() / cols;
		const uint32_t tileH = atlas.GetHeight() / rows;
		const uint32_t layers = cols * rows;
		if (!AllocateStorage(tileW, tileH, layers, fmt))
			return;
		for (uint32_t i = 0; i < layers; ++i)
		{
			const GLint sx = static_cast<GLint>((i % cols) * tileW);
			const GLint sy = static_cast<GLint>((i / cols) * tileH);
			glCopyImageSubData(atlas.GetRendererID(), GL_TEXTURE_2D, 0, sx, sy, 0,
				m_RendererID, GL_TEXTURE_2D_ARRAY, 0, 0, 0, static_cast<GLint>(i),
				static_cast<GLsizei>(tileW), static_cast<GLsizei>(tileH), 1);
		}
		GenerateMips();
#else
		(void)atlas; (void)cols; (void)rows; (void)srgb;
#endif
	}

	OpenGLTexture2DArray::~OpenGLTexture2DArray()
	{
		if (m_RendererID)
			glDeleteTextures(1, &m_RendererID);
		if (m_ProfileBytes)
			ProfileResourceTracker::Get().Texture(-1, -static_cast<int64_t>(m_ProfileBytes));
	}

	void OpenGLTexture2DArray::SetLayerData(uint32_t layer, const void* rgbaData, uint32_t size)
	{
		if (!m_IsLoaded || !m_RendererID || !rgbaData || layer >= m_Layers)
			return;
		const uint64_t expected = uint64_t(m_Width) * m_Height * 4ULL;
		if (size != expected)
			return;
#ifndef TC_PLATFORM_WEB
		glTextureSubImage3D(m_RendererID, 0, 0, 0, static_cast<GLint>(layer),
			static_cast<GLsizei>(m_Width), static_cast<GLsizei>(m_Height), 1,
			GL_RGBA, GL_UNSIGNED_BYTE, rgbaData);
#else
		GLint prev = 0;
		glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &prev);
		glBindTexture(GL_TEXTURE_2D_ARRAY, m_RendererID);
		glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, static_cast<GLint>(layer),
			static_cast<GLsizei>(m_Width), static_cast<GLsizei>(m_Height), 1,
			GL_RGBA, GL_UNSIGNED_BYTE, rgbaData);
		glBindTexture(GL_TEXTURE_2D_ARRAY, static_cast<GLuint>(prev));
#endif
	}

	void OpenGLTexture2DArray::GenerateMips()
	{
		if (!m_IsLoaded || !m_RendererID || m_MipLevels <= 1)
			return;
#ifndef TC_PLATFORM_WEB
		glGenerateTextureMipmap(m_RendererID);
#else
		GLint prev = 0;
		glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &prev);
		glBindTexture(GL_TEXTURE_2D_ARRAY, m_RendererID);
		glGenerateMipmap(GL_TEXTURE_2D_ARRAY);
		glBindTexture(GL_TEXTURE_2D_ARRAY, static_cast<GLuint>(prev));
#endif
	}

	void OpenGLTexture2DArray::Bind(uint32_t slot) const
	{
		if (!m_RendererID) return;
#ifndef TC_PLATFORM_WEB
		glBindTextureUnit(slot, m_RendererID);
#else
		GLint old = 0;
		glGetIntegerv(GL_ACTIVE_TEXTURE, &old);
		glActiveTexture(GL_TEXTURE0 + slot);
		glBindTexture(GL_TEXTURE_2D_ARRAY, m_RendererID);
		glActiveTexture(old);
#endif
	}
}
