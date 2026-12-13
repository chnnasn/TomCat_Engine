#include "tcpch.h"
#include "OpenGLProfiler.h"
#include "OpenGLApi.h"
#include "TomCat/Debug/FrameProfiler.h"

namespace TomCat {
#ifndef TC_PLATFORM_WEB
	namespace {
		constexpr size_t MaxGpuPasses = 24;
		struct PassSlot {
			GLuint StartQuery = 0;
			GLuint EndQuery = 0;
			const char* Name = nullptr;
			bool Ended = false;
		};
		struct QuerySlot {
			GLuint Query = 0;
			uint64_t Frame = 0;
			bool Pending = false;
			std::array<PassSlot, MaxGpuPasses> Passes{};
			uint32_t PassCount = 0;
			int ActivePass = -1;
		};
		std::array<QuerySlot, 4> s_Queries;
		int s_Active = -1;
	}
#endif
	bool OpenGLProfiler::IsSupported()
	{
#ifdef TC_PLATFORM_WEB
		return false;
#else
		return glGenQueries && glBeginQuery && glEndQuery && glGetQueryObjectiv && glGetQueryObjectui64v;
#endif
	}

	void OpenGLProfiler::BeginFrame(uint64_t frame)
	{
#ifndef TC_PLATFORM_WEB
		if (!IsSupported()) return;
		for (auto& slot : s_Queries)
		{
			if (!slot.Pending) continue;
			GLint ready = GL_FALSE;
			glGetQueryObjectiv(slot.Query, GL_QUERY_RESULT_AVAILABLE, &ready);
			if (!ready) continue;
			GLuint64 nanoseconds = 0;
			glGetQueryObjectui64v(slot.Query, GL_QUERY_RESULT, &nanoseconds);
			FrameProfiler::Get().SetGpuTime(slot.Frame, static_cast<double>(nanoseconds) / 1000000.0);
			for (uint32_t p = 0; p < slot.PassCount; ++p)
			{
				const auto& pass = slot.Passes[p];
				if (!pass.Ended || !pass.Name || !pass.StartQuery || !pass.EndQuery) continue;
				GLint startReady = GL_FALSE, endReady = GL_FALSE;
				glGetQueryObjectiv(pass.StartQuery, GL_QUERY_RESULT_AVAILABLE, &startReady);
				glGetQueryObjectiv(pass.EndQuery, GL_QUERY_RESULT_AVAILABLE, &endReady);
				if (!startReady || !endReady) continue;
				GLuint64 t0 = 0, t1 = 0;
				glGetQueryObjectui64v(pass.StartQuery, GL_QUERY_RESULT, &t0);
				glGetQueryObjectui64v(pass.EndQuery, GL_QUERY_RESULT, &t1);
				if (t1 >= t0)
					FrameProfiler::Get().RecordGpuPass(slot.Frame, pass.Name, static_cast<double>(t1 - t0) / 1000000.0);
			}
			slot.PassCount = 0;
			slot.ActivePass = -1;
			slot.Pending = false;
		}
		if (!frame || s_Active >= 0) return;
		for (size_t i = 0; i < s_Queries.size(); ++i)
		{
			auto& slot = s_Queries[i];
			if (slot.Pending) continue;
			if (!slot.Query) glGenQueries(1, &slot.Query);
			if (!slot.Query) return;
			slot.Frame = frame;
			slot.PassCount = 0;
			slot.ActivePass = -1;
			glBeginQuery(GL_TIME_ELAPSED, slot.Query);
			s_Active = static_cast<int>(i);
			break;
		}
#endif
	}

	void OpenGLProfiler::BeginPass(const char* name)
	{
#ifndef TC_PLATFORM_WEB
		if (s_Active < 0 || !name || !glQueryCounter) return;
		auto& slot = s_Queries[s_Active];
		if (slot.ActivePass >= 0 || slot.PassCount >= MaxGpuPasses) return;
		auto& pass = slot.Passes[slot.PassCount];
		if (!pass.StartQuery) glGenQueries(1, &pass.StartQuery);
		if (!pass.EndQuery) glGenQueries(1, &pass.EndQuery);
		if (!pass.StartQuery || !pass.EndQuery) return;
		pass.Name = name;
		pass.Ended = false;
		glQueryCounter(pass.StartQuery, GL_TIMESTAMP);
		slot.ActivePass = static_cast<int>(slot.PassCount++);
#else
		(void)name;
#endif
	}

	void OpenGLProfiler::EndPass()
	{
#ifndef TC_PLATFORM_WEB
		if (s_Active < 0 || !glQueryCounter) return;
		auto& slot = s_Queries[s_Active];
		if (slot.ActivePass < 0) return;
		auto& pass = slot.Passes[slot.ActivePass];
		glQueryCounter(pass.EndQuery, GL_TIMESTAMP);
		pass.Ended = true;
		slot.ActivePass = -1;
#endif
	}

	void OpenGLProfiler::EndFrame()
	{
#ifndef TC_PLATFORM_WEB
		if (s_Active < 0) return;
		EndPass();
		glEndQuery(GL_TIME_ELAPSED);
		s_Queries[s_Active].Pending = true;
		s_Active = -1;
#endif
	}

	void OpenGLProfiler::Shutdown()
	{
#ifndef TC_PLATFORM_WEB
		EndFrame();
		for (auto& slot : s_Queries)
		{
			if (slot.Query) glDeleteQueries(1, &slot.Query);
			for (auto& pass : slot.Passes)
			{
				if (pass.StartQuery) glDeleteQueries(1, &pass.StartQuery);
				if (pass.EndQuery) glDeleteQueries(1, &pass.EndQuery);
			}
			slot = {};
		}
#endif
	}
}
