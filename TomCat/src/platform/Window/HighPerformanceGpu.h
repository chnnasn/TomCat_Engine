#pragma once

#ifdef _WIN32
// Hybrid graphics drivers look for these exports in the rendering executable
// before creating its first OpenGL context. The OS or user can override them.
extern "C" {
    __declspec(dllexport) unsigned long NvOptimusEnablement = 1;
    __declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif
