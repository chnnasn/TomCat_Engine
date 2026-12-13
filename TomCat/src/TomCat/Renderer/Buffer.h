#pragma once
#include "TomCat/Core/Base.h"
#include <cstdint>
#include <string>
#include <vector>

namespace TomCat {

	enum class ShaderDataType
	{
		None = 0,
		Float,
		Float2,
		Float3,
		Float4,
		Mat3,
		Mat4,
		Int,
		Int2,
		Int3,
		Int4,
		Bool

	};

	static uint32_t ShaderDataTypeSize(ShaderDataType type)
	{
		switch (type)
		{
			case ShaderDataType::Float:		return 4;
			case ShaderDataType::Float2:	return 4 * 2;
			case ShaderDataType::Float3:	return 4 * 3;
			case ShaderDataType::Float4:	return 4 * 4;
			case ShaderDataType::Int:	return 4;
			case ShaderDataType::Int2:	return 4 * 2;
			case ShaderDataType::Int3:	return 4 * 3;
			case ShaderDataType::Int4:	return 4 * 4;
			case ShaderDataType::Mat3:	return 4 * 3 * 3;
			case ShaderDataType::Mat4:	return 4 * 4 * 4;
			case ShaderDataType::Bool:	return 1;
		}

		TC_Core_Assert(false,"ShaderDataType is null");
		return 0;

	}


	struct BufferElement
	{
		std::string Name;
		ShaderDataType Type;
		uint32_t Size;
		uint32_t Offset;
		bool Normalized;
		bool Instanced = false;
		int Location = -1; // -1: sequential auto, >=0: explicit location, -2: padding/non-shader

		BufferElement() = default;

		BufferElement(ShaderDataType type, const std::string& name, bool normalized = false, bool instanced = false, int location = -1)
			:Name(name), Type(type), Size(ShaderDataTypeSize(type)), Offset(0), Normalized(normalized), Instanced(instanced), Location(location)
		{
		}

		uint32_t GetComponentCount() const
		{
			switch(Type)
			{
				case ShaderDataType::Float:		return 1;
				case ShaderDataType::Float2:	return 2;
				case ShaderDataType::Float3:	return 3;
				case ShaderDataType::Float4:	return 4;
				case ShaderDataType::Int:	return 1;
				case ShaderDataType::Int2:	return 2;
				case ShaderDataType::Int3:	return 3;
				case ShaderDataType::Int4:	return 4;
				case ShaderDataType::Mat3:	return 3;
				case ShaderDataType::Mat4:	return 4;
				case ShaderDataType::Bool:	return 1;
			}
			return 0;
		}
	};

	class BufferLayout
	{
	public:

		BufferLayout() {}

		BufferLayout(const std::initializer_list<BufferElement>& elements)
			: m_Elements(elements)
		{
			CalculateOffsetsAndStride();
		
		}

		inline const std::vector<BufferElement>& GetElements() const { return m_Elements; };
		inline uint32_t GetStride() const { return m_Stride; };
		inline uint64_t GetLayoutHash() const { return m_LayoutHash; };

		bool operator==(const BufferLayout& other) const
		{
			if (m_Stride != other.m_Stride || m_LayoutHash != other.m_LayoutHash
				|| m_Elements.size() != other.m_Elements.size())
				return false;
			for (size_t i = 0; i < m_Elements.size(); ++i)
			{
				const auto& a = m_Elements[i];
				const auto& b = other.m_Elements[i];
				if (a.Type != b.Type || a.Offset != b.Offset || a.Instanced != b.Instanced || a.Location != b.Location)
					return false;
			}
			return true;
		}

		std::vector<BufferElement>::iterator begin() { return m_Elements.begin(); }
		std::vector<BufferElement>::iterator end() { return m_Elements.end(); }
		std::vector<BufferElement>::const_iterator begin() const { return m_Elements.begin(); }
		std::vector<BufferElement>::const_iterator end() const { return m_Elements.end(); }


	private:
		void CalculateOffsetsAndStride()
		{
			uint32_t offset = 0;
			m_Stride = 0;
			uint64_t h = 14695981039346656037ULL;
			auto mix = [&](uint64_t v)
			{
				h ^= v;
				h *= 1099511628211ULL;
			};
			for (auto& element : m_Elements) 
			{
				element.Offset = offset;
				offset += element.Size;
				m_Stride += element.Size;
				mix(static_cast<uint64_t>(element.Type));
				mix(static_cast<uint64_t>(element.Offset));
				mix(element.Instanced ? 1ULL : 0ULL);
				mix(static_cast<uint64_t>(static_cast<int64_t>(element.Location) + 16));
			}
			mix(static_cast<uint64_t>(m_Stride));
			m_LayoutHash = h;
		}


	private:
		std::vector<BufferElement> m_Elements;
		std::uint32_t m_Stride = 0;
		uint64_t m_LayoutHash = 0;
	};


	class VertexBuffer
	{
	public:
		virtual ~VertexBuffer() {}

		virtual void Bind() const = 0;
		virtual void Unbind() const = 0;

		virtual void SetData(const void* data, uint32_t size) = 0;

		virtual void SetLayout(const BufferLayout& layout) = 0;
		virtual const BufferLayout& GetLayout() const = 0;

		static Ref<VertexBuffer> Create(uint32_t size);
		static Ref<VertexBuffer> Create(float* vertices, uint32_t size);

	};

	class IndexBuffer
	{
	public:
		virtual ~IndexBuffer() {}

		virtual void Bind() const = 0;
		virtual void Unbind() const = 0;

		virtual uint32_t GetCount() const = 0;

		static Ref<IndexBuffer> Create(uint32_t* indices, uint32_t count);

	};


}
