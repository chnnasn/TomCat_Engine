#pragma once

#include <filesystem>
#include <cstddef>
#include <cstdint>
#include <string>

#include "TomCat/Core/Base.h"

namespace TomCat {

	class  Texture
	{
	public:
		virtual ~Texture() = default;

		virtual uint32_t GetWidth() const = 0;
		virtual uint32_t GetHeight() const = 0;
		virtual uint32_t GetRendererID() const = 0;
		// UI interop is pointer-sized; Vulkan uses a descriptor set, not a GLuint.
		virtual uintptr_t GetUITextureID() const { return GetRendererID(); }

		virtual void SetData(const void* data, uint32_t size) = 0;

		virtual void Bind(uint32_t slot = 0) const = 0;

		virtual bool IsLoaded() const = 0;

		virtual bool operator==(const Texture& other) const = 0;

	private:

	};

	class Texture2D : public Texture
	{
	public:
		static Ref<Texture2D> Create(uint32_t width, uint32_t height);
		static Ref<Texture2D> Create(const std::filesystem::path& path);
		// Creates a texture from an encoded image held in memory. sourcePath is
		// diagnostic metadata only; the decoder never opens it.
		static Ref<Texture2D> Create(const void* encodedData, size_t encodedSize,
			const std::filesystem::path& sourcePath = {});

		virtual const std::filesystem::path& GetPath() const = 0;
        uint64_t GetContentRevision() const { return m_ContentRevision; }
    protected:
        void MarkContentChanged() { ++m_ContentRevision; }
    private:
        uint64_t m_ContentRevision = 0;
	};

	// Hardware 2D texture array with independent per-layer mip chains and REPEAT wrapping.
	class Texture2DArray
	{
	public:
		virtual ~Texture2DArray() = default;

		static Ref<Texture2DArray> Create(uint32_t width, uint32_t height, uint32_t layers, bool srgb = false);
		static Ref<Texture2DArray> CreateFromAtlas(const Ref<Texture2D>& atlas, uint32_t cols, uint32_t rows, bool srgb = false);

		virtual uint32_t GetWidth() const = 0;
		virtual uint32_t GetHeight() const = 0;
		virtual uint32_t GetLayers() const = 0;
		virtual uint32_t GetMipLevels() const = 0;
		virtual uint32_t GetRendererID() const = 0;

		virtual void SetLayerData(uint32_t layer, const void* rgbaData, uint32_t size) = 0;
		virtual void GenerateMips() = 0;
		virtual void Bind(uint32_t slot = 0) const = 0;
		virtual bool IsLoaded() const = 0;
	};
}
