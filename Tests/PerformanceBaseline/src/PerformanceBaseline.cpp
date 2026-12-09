#include "TomCat/Core/Application.h"
#include "TomCat/Core/Log.h"
#include "TomCat/Renderer/Renderer2D.h"
#include "TomCat/Renderer/RenderCommand.h"
#include "TomCat/Renderer/Framebuffer.h"
#include "TomCat/RHI/RenderDevice.h"
#include "TomCat/Runtime/RuntimeUI.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/Entity.h"
#include <imgui.h>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <glm/gtc/matrix_transform.hpp>

// Keep this harness compatible with 092b018. Both revisions run identical code.
// Per-frame samples include presentation with VSync disabled. A single drain at
// the end of each workload is included separately in total throughput, never in
// the individual frame samples. These are wall times, not GPU timestamps.
int main(int argc, char** argv) {
    using namespace TomCat;
    using Clock = std::chrono::steady_clock;
    Log::Init();
    try {
        if (argc != 2) throw std::runtime_error("Usage: PerformanceBaseline output.csv (run from repository root)");
        std::ofstream output(std::filesystem::absolute(argv[1]));
        if (!output) throw std::runtime_error("Cannot create results file");
        std::filesystem::current_path("Editor/TomCatInut");
        WindowProps props("TomCat performance baseline", 1280, 720);
        props.Visible = false; props.VSync = false;
        Application app(props, true);
        ImGui::GetIO().IniFilename = nullptr;
        ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_ViewportsEnable;
        std::cout << "DEVICE " << RHI::RenderDevice::Get().Capabilities().Name << '\n';
        output << "scenario,frame,wall_ms\n";
        FramebufferSpecification spec;
        spec.Width = 1280; spec.Height = 720;
        spec.Attachments = {FramebufferTextureFormat::RGBA8, FramebufferTextureFormat::RED_INTEGER, FramebufferTextureFormat::DEPTH24STENCIL8};
        auto target = Framebuffer::Create(spec);
        Camera camera(glm::mat4(1));
        auto scene = CreateRef<Scene>();
        auto canvas = scene->CreateEntity("Benchmark Canvas");
        canvas.AddComponent<Canvas>().ScaleMode = CanvasScaleMode::ConstantPixelSize;
        canvas.AddComponent<UIEventSystem>();
        Entity moving;
        for (int i = 0; i < 1000; ++i) {
            auto e = scene->CreateEntity("Image");
            auto& rect = e.AddComponent<RectTransform>();
            rect.AnchorMin = rect.AnchorMax = rect.Pivot = {0, 1};
            rect.AnchoredPosition = {float(i % 40) * 30, -float(i / 40) * 25};
            rect.SizeDelta = {24, 20};
            e.AddComponent<UIImage>();
            if (!scene->SetParent(e, canvas)) throw std::runtime_error("Parent failed");
            moving = e;
        }
        auto draw = [&] {
            for (int batch = 0; batch < 32; ++batch) {
                Renderer2D::BeginScene(camera, glm::mat4(1));
                for (int i = 0; i < 64; ++i) {
                    const auto transform = glm::translate(glm::mat4(1), glm::vec3(float(i % 8) / 4 - 0.9f, float(i / 8) / 4 - 0.9f, 0))
                        * glm::scale(glm::mat4(1), glm::vec3(0.05f));
                    Renderer2D::DrawQuad(transform, glm::vec4(1), i);
                }
                Renderer2D::EndScene();
            }
        };
        for (const std::string scenario : {"draw2d", "hover", "resize", "ui_static", "ui_mutating"}) {
            target->Resize(1280, 720);
            Clock::time_point start;
            for (int frame = -30; frame < 200; ++frame) {
                if (frame == 0) { RHI::RenderDevice::Get().WaitIdle(); start = Clock::now(); }
                const auto begin = Clock::now();
                if (scenario == "resize" && !target->Resize(1280 + (frame & 7) * 8, 720 + (frame & 7) * 4))
                    throw std::runtime_error("Resize failed");
                target->Bind();
                RenderCommand::SetDepthTest(false);
                RenderCommand::SetClearColor({0,0,0,1}); RenderCommand::Clear();
                if (scenario.starts_with("ui_")) {
                    RuntimeUIInputFrame input;
                    RuntimeUISystem::UpdateWithInput(*scene, 1280, 720, 96, input);
                    if (scenario == "ui_mutating") moving.GetComponent<RectTransform>().SizeDelta.x = 24 + float(frame & 1);
                    RuntimeUISystem::RenderScreen(*scene, 1280, 720, 96);
                } else {
                    draw();
                    if (scenario == "hover") {
                        if (!target->RequestPixelReadback(1, 600, 350, 1, uint64_t(frame + 31))) (void)target->ReadPixel(1, 600, 350);
                        AsyncPixelPickResult result;
                        (void)target->TryConsumePixelReadback(result);
                    }
                }
                target->Unbind();
                if (!app.Tick(1.f / 60)) throw std::runtime_error("Application stopped");
                const double ms = std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
                if (frame >= 0) output << scenario << ',' << frame << ',' << ms << '\n';
            }
            const auto drain = Clock::now();
            RHI::RenderDevice::Get().WaitIdle();
            output << scenario << ",-1," << std::chrono::duration<double,std::milli>(Clock::now()-drain).count() << '\n';
            output << scenario << ",-2," << std::chrono::duration<double,std::milli>(Clock::now()-start).count() << '\n';
            output.flush();
        }
        if (RHI::RenderDevice::Get().ValidationErrors()) throw std::runtime_error("Validation errors");
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
