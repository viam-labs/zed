#pragma once

#include <dlfcn.h>

#include <sl/Camera.hpp>
#include <stdexcept>
#include <string>

namespace zed {

// NEURAL depth needs TensorRT. Without it, sl::Camera::open fails only after the camera
// stream has started, and the SDK then segfaults in close() (ZED SDK 5.3.1), killing the
// whole module. Load what the SDK loads before open, so a missing TensorRT is a configuration
// error instead:
// - libnvinfer.so: the SDK dlopens this unversioned name, which only TensorRT's -dev
//   package (libnvinfer-dev) installs. The runtime package alone isn't enough.
// - libsl_ai.so: the SDK's NEURAL engine, which links libnvinfer, its plugins and the ONNX
//   parser.
// RTLD_LAZY checks only that each library and the libraries it needs load.
inline void require_neural_depth_libs(sl::DEPTH_MODE mode) {
  if (mode != sl::DEPTH_MODE::NEURAL) {
    return;
  }
  for (const char* lib : {"libnvinfer.so", "libsl_ai.so"}) {
    void* handle = dlopen(lib, RTLD_LAZY | RTLD_LOCAL);
    if (handle == nullptr) {
      throw std::runtime_error(
          std::string("depth_mode neural needs TensorRT, including its -dev package "
                      "(libnvinfer-dev), but ") +
          lib + " can't load: " + dlerror());
    }
    dlclose(handle);
  }
}

}  // namespace zed
