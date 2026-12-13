#pragma once
#include <stdexcept>

namespace TomCat {
// A lost device or a stalled queue cannot be recovered by drawing a simpler pass.
struct GpuExecutionError : std::runtime_error {
    using std::runtime_error::runtime_error;
};
}
