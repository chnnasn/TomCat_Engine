#pragma once

#include "TomCat/Renderer/Texture.h"
#include "OpenGLApi.h"

#include <cstddef>
#include <span>

namespace TomCat {

	class OpenGLTexture2D : public Texture2D
	{
	public:
		OpenGLTexture2D(uint32_t width, uint32_t height);
		OpenGLTexture2D(const std::filesystem::path& path);
		OpenGLTexture2D(const void* encodedData, size_t encodedSize,
			const std::filesystem::path& sourcePath = {});
		virtual ~OpenGLTexture2D();



		virtual uint32_t GetWidth() const override { return m_Width; };
		virtual uint32_t GetHeight() const override { return m_Height; };
		virtual uint32_t GetRendererID() const override { return m_RendererID; };
    
		virtual const std::filesystem::path& GetPath() const override { return m_Path; };

		virtual void SetData(const void* data, uint32_t size) override;

		virtual void Bind(uint32_t slot = 0) const override;

		virtual bool IsLoaded() const override { return m_IsLoaded; }
		bool IsCompressed() const { return m_Compressed; }
		GLenum GetInternalFormat() const { return m_InternalFormat; }

		virtual bool operator==(const Texture& other) const override
		{
			return m_RendererID == other.GetRendererID();
		}

	private:
		bool LoadEncodedImage(const void* encodedData, size_t encodedSize);
		bool LoadArtifact(std::span<const uint8_t> bytes);
		void CreateStorageAndUpload(const void* rgbaPixels);

	private:
		std::filesystem::path m_Path;
		bool m_IsLoaded = false;
		uint32_t m_Width = 0, m_Height = 0;
		uint32_t m_RendererID = 0;
		GLenum m_InternalFormat = 0, m_DataFormat = 0;
		bool m_Compressed = false;
		uint64_t m_ProfileBytes = 0;
	};

	class OpenGLTexture2DArray final : public Texture2DArray
	{
	public:
		OpenGLTexture2DArray(uint32_t width, uint32_t height, uint32_t layers, bool srgb = false);
		OpenGLTexture2DArray(const OpenGLTexture2D& atlas, uint32_t cols, uint32_t rows, bool srgb = false);
		~OpenGLTexture2DArray() override;

		uint32_t GetWidth() const override { return m_Width; }
		uint32_t GetHeight() const override { return m_Height; }
		uint32_t GetLayers() const override { return m_Layers; }
		uint32_t GetMipLevels() const override { return m_MipLevels; }
		uint32_t GetRendererID() const override { return m_RendererID; }

		void SetLayerData(uint32_t layer, const void* rgbaData, uint32_t size) override;
		void GenerateMips() override;
		void Bind(uint32_t slot = 0) const override;
		bool IsLoaded() const override { return m_IsLoaded; }

	private:
		bool AllocateStorage(uint32_t width, uint32_t height, uint32_t layers, GLenum internalFormat);

		bool m_IsLoaded = false;
		uint32_t m_Width = 0, m_Height = 0, m_Layers = 0, m_MipLevels = 1;
		uint32_t m_RendererID = 0;
		GLenum m_InternalFormat = GL_RGBA8;
		uint64_t m_ProfileBytes = 0;
	};


}
