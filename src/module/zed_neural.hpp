#pragma once

#include <dlfcn.h>

#include <sl/Camera.hpp>
#include <stdexcept>
#include <string>

namespace zed {

// NEURAL depth runs in the SDK's libsl_ai.so, which needs TensorRT. Without TensorRT,
// sl::Camera::open fails only after the camera stream has started, and the SDK then
// segfaults in close() (ZED SDK 5.3.1), killing the whole module. Loading libsl_ai.so
// before open turns a missing TensorRT into a configuration error. RTLD_LAZY checks only
// that the library and the libraries it needs load.
inline void require_neural_depth_libs(sl::DEPTH_MODE mode) {
  if (mode != sl::DEPTH_MODE::NEURAL) {
    return;
  }
  void* handle = dlopen("libsl_ai.so", RTLD_LAZY | RTLD_LOCAL);
  if (handle == nullptr) {
    throw std::runtime_error(
        std::string(
            "depth_mode neural needs TensorRT, but the ZED SDK's libsl_ai.so can't load: ") +
        dlerror());
  }
  dlclose(handle);
}

}  // namespace zed
