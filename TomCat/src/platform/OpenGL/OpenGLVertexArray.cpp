#include "tcpch.h"
#include "platform/OpenGL/OpenGLVertexArray.h"

#include "OpenGLApi.h"

namespace TomCat {

	static GLenum ShaderDataTypeToOpenGLBaseType(ShaderDataType type)
	{
		switch (type)
		{
		case ShaderDataType::Float:    return GL_FLOAT;
		case ShaderDataType::Float2:   return GL_FLOAT;
		case ShaderDataType::Float3:   return GL_FLOAT;
		case ShaderDataType::Float4:   return GL_FLOAT;
		case ShaderDataType::Mat3:     return GL_FLOAT;
		case ShaderDataType::Mat4:     return GL_FLOAT;
		case ShaderDataType::Int:      return GL_INT;
		case ShaderDataType::Int2:     return GL_INT;
		case ShaderDataType::Int3:     return GL_INT;
		case ShaderDataType::Int4:     return GL_INT;
		case ShaderDataType::Bool:     return GL_BOOL;
		}

		TC_Core_Assert(false, "Unknown ShaderDataType!");
		return 0;
	}

	OpenGLVertexArray::OpenGLVertexArray()
	{
		TC_PROFILE_FUNCTION();

		glCreateVertexArrays(1, &m_RendererID);
	}

	OpenGLVertexArray::~OpenGLVertexArray()
	{
		TC_PROFILE_FUNCTION();

		glDeleteVertexArrays(1, &m_RendererID);
	}

	void OpenGLVertexArray::Bind() const
	{
		TC_PROFILE_FUNCTION();

		glBindVertexArray(m_RendererID);
	}

	void OpenGLVertexArray::Unbind() const
	{
		TC_PROFILE_FUNCTION();

		glBindVertexArray(0);
	}

	void OpenGLVertexArray::AddVertexBuffer(const Ref<VertexBuffer>& vertexBuffer)
	{
		TC_PROFILE_FUNCTION();

		TC_Core_Assert(vertexBuffer->GetLayout().GetElements().size(), "Vertex Buffer has no layout!");

		glBindVertexArray(m_RendererID);
		vertexBuffer->Bind();

		const auto& layout = vertexBuffer->GetLayout();
		for (const auto& element : layout)
		{
			if (element.Location == -2)
				continue;
			const bool explicitLocation = element.Location >= 0;
			const uint32_t baseLocation = explicitLocation ? static_cast<uint32_t>(element.Location) : m_VertexBufferIndex;
			switch (element.Type)
			{
			case ShaderDataType::Float:
			case ShaderDataType::Float2:
			case ShaderDataType::Float3:
			case ShaderDataType::Float4:
			{
				glEnableVertexAttribArray(baseLocation);
				glVertexAttribPointer(baseLocation,
					element.GetComponentCount(),
					ShaderDataTypeToOpenGLBaseType(element.Type),
					element.Normalized ? GL_TRUE : GL_FALSE,
					layout.GetStride(),
					reinterpret_cast<const void*>(static_cast<uintptr_t>(element.Offset)));
				glVertexAttribDivisor(baseLocation, element.Instanced ? 1 : 0);
				if (!explicitLocation)
					m_VertexBufferIndex++;
				break;
			}
			case ShaderDataType::Int:
			case ShaderDataType::Int2:
			case ShaderDataType::Int3:
			case ShaderDataType::Int4:
			case ShaderDataType::Bool:
			{
				glEnableVertexAttribArray(baseLocation);
				glVertexAttribIPointer(baseLocation,
					element.GetComponentCount(),
					ShaderDataTypeToOpenGLBaseType(element.Type),
					layout.GetStride(),
					reinterpret_cast<const void*>(static_cast<uintptr_t>(element.Offset)));
				glVertexAttribDivisor(baseLocation, element.Instanced ? 1 : 0);
				if (!explicitLocation)
					m_VertexBufferIndex++;
				break;
			}
			case ShaderDataType::Mat3:
			case ShaderDataType::Mat4:
			{
				uint8_t count = element.GetComponentCount();
				for (uint8_t i = 0; i < count; i++)
				{
					const uint32_t loc = baseLocation + i;
					glEnableVertexAttribArray(loc);
					glVertexAttribPointer(loc,
						count,
						ShaderDataTypeToOpenGLBaseType(element.Type),
						element.Normalized ? GL_TRUE : GL_FALSE,
						layout.GetStride(),
						(const void*)(element.Offset + sizeof(float) * count * i));
					glVertexAttribDivisor(loc, element.Instanced ? 1 : 0);
					if (!explicitLocation)
						m_VertexBufferIndex++;
				}
				break;
			}
			default:
				TC_Core_Assert(false, "Unknown ShaderDataType!");
			}
		}

		m_VertexBuffers.push_back(vertexBuffer);
	}

    void OpenGLVertexArray::SetFirstInstance(uint32_t first) const
    {
        uint32_t location = 0;
        for (const auto& buffer : m_VertexBuffers) {
            const auto& layout = buffer->GetLayout();
            for (const auto& element : layout) {
                const auto count = element.GetComponentCount();
                const auto columns = element.Type == ShaderDataType::Mat3 || element.Type == ShaderDataType::Mat4 ? count : 1u;
                if (element.Instanced) {
                    buffer->Bind();
                    for (uint32_t column = 0; column < columns; ++column) {
                        const auto offset = uintptr_t(first) * layout.GetStride() + element.Offset + column * count * sizeof(float);
                        const auto type = ShaderDataTypeToOpenGLBaseType(element.Type);
                        if (type == GL_FLOAT)
                            glVertexAttribPointer(location + column, count, type, element.Normalized,
                                layout.GetStride(), reinterpret_cast<const void*>(offset));
                        else
                            glVertexAttribIPointer(location + column, count, type,
                                layout.GetStride(), reinterpret_cast<const void*>(offset));
                    }
                }
                location += columns;
            }
        }
    }

	void OpenGLVertexArray::SetIndexBuffer(const Ref<IndexBuffer>& indexBuffer)
	{
		TC_PROFILE_FUNCTION();

		glBindVertexArray(m_RendererID);
		indexBuffer->Bind();

		m_IndexBuffer = indexBuffer;
	}

}
