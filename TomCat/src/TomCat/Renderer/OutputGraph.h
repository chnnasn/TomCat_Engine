#pragma once
#include "TomCat/Renderer/Renderer3D.h"
#include <initializer_list>
#include <stdexcept>

namespace TomCat {
    // Append ordered, load-preserving overlays to an already populated camera target.
    // Graph and callbacks live only for the duration of the current render call.
    struct OutputPass {
        const char* Name;
        std::function<void()> Draw;
        RGUsage Usage = RGUsage::ColorWrite;
    };
    inline void ExecuteOutputGraph(uint32_t w, uint32_t h, const Ref<Framebuffer>& target,
                                   std::initializer_list<OutputPass> passes)
    {
        if (!Renderer3D::IsUsingRenderGraph() || !w || !h)
        {
            for (auto& pass : passes) pass.Draw();
            return;
        }
        RenderGraph graph;
        auto color = graph.ImportTexture("CameraColor", target, {w, h});
        for (auto& pass : passes)
            graph.AddPass(pass.Name, [&](RGPassBuilder& b) {
                if (pass.Usage == RGUsage::ColorWrite)
                    color = b.Write(color, pass.Usage, RGLoadOp::Load);
                else
                    b.Read(color, pass.Usage);
                b.SetSideEffect();
                b.SetExecute([draw = pass.Draw](const RGPassContext&) { draw(); });
            });
        std::string error;
        if (!graph.Compile(&error) || !graph.Execute())
            throw std::runtime_error("Output graph failed: " + error);
    }
}
