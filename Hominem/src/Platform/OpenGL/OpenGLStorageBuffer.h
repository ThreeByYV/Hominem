#pragma once

#include "Hominem/Renderer/RHI/StorageBuffer.h"

namespace Hominem {

	class OpenGLUniformBuffer : public UniformBuffer
	{
	public:
		OpenGLUniformBuffer(uint32_t size, uint32_t binding);
		~OpenGLUniformBuffer() override;
		void SetData(const void* data, uint32_t size, uint32_t offset = 0) override;
	private:
		uint32_t m_RendererID = 0;
	};

	class OpenGLStorageBuffer : public StorageBuffer
	{
	public:
		OpenGLStorageBuffer(uint32_t capacity);
		~OpenGLStorageBuffer() override;

		void SetData(const void* data, uint32_t size, uint32_t offset = 0) override;
		void BindBase(uint32_t slot) const override;

	private:
		void EnsureCreated() const;

		// Created on first use when constructed off the render thread, which has no GL context
		mutable uint32_t m_RendererID = 0;
		uint32_t         m_Capacity   = 0;
	};

	class OpenGLDrawIndirectBuffer : public DrawIndirectBuffer
	{
	public:
		OpenGLDrawIndirectBuffer(uint32_t capacity);
		~OpenGLDrawIndirectBuffer() override;

		void SetData(const void* data, uint32_t size) override;
		void Bind()   const override;
		void Unbind() const override;

	private:
		uint32_t m_RendererID = 0;
	};

}
