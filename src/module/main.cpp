#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <viam/sdk/common/instance.hpp>
#include <viam/sdk/components/camera.hpp>
#include <viam/sdk/module/service.hpp>

#ifdef VIAM_ZED_SDK
#include <sl/Camera.hpp>

#include "zed_camera.hpp"
#include "zed_x.hpp"
#else
#include "zed_cpu.hpp"
#endif

namespace vsdk = ::viam::sdk;

int serve(int argc, char** argv) try {
  vsdk::Instance inst;

  std::vector<std::shared_ptr<vsdk::ModelRegistration>> registrations;

#ifdef VIAM_ZED_SDK
  VIAM_SDK_LOG(info) << "[serve] ZED SDK version: " << sl::Camera::getSDKVersion();
  VIAM_SDK_LOG(info) << "[serve] Starting ZED module";

  registrations.push_back(std::make_shared<vsdk::ModelRegistration>(
      vsdk::API::get<vsdk::Camera>(), zed::Zed2i::model,
      [](vsdk::Dependencies deps, vsdk::ResourceConfig cfg) {
        return std::make_unique<zed::Zed2i>(std::move(deps), std::move(cfg));
      },
      &zed::Zed2i::validate));

  registrations.push_back(std::make_shared<vsdk::ModelRegistration>(
      vsdk::API::get<vsdk::Camera>(), zed::ZedX::model,
      [](vsdk::Dependencies deps, vsdk::ResourceConfig cfg) {
        return std::make_unique<zed::ZedX>(std::move(deps), std::move(cfg));
      },
      &zed::ZedX::validate));
#else
  VIAM_SDK_LOG(info) << "[serve] Starting ZED module (CPU-only, no ZED SDK)";

  registrations.push_back(std::make_shared<vsdk::ModelRegistration>(
      vsdk::API::get<vsdk::Camera>(), zed::ZedCpu::model,
      [](vsdk::Dependencies deps, vsdk::ResourceConfig cfg) {
        return std::make_unique<zed::ZedCpu>(std::move(deps), std::move(cfg));
      },
      &zed::ZedCpu::validate));
#endif

  auto module_service = std::make_shared<vsdk::ModuleService>(argc, argv, std::move(registrations));
  module_service->serve();

  return EXIT_SUCCESS;
} catch (const std::exception& ex) {
  std::cerr << "ERROR: std::exception from `serve`: " << ex.what() << std::endl;
  return EXIT_FAILURE;
} catch (...) {
  std::cerr << "ERROR: unknown exception from `serve`" << std::endl;
  return EXIT_FAILURE;
}

int main(int argc, char* argv[]) {
  const std::string usage = "usage: viam-camera-zed /path/to/unix/socket";
  if (argc < 2) {
    std::cout << "ERROR: insufficient arguments\n" << usage << "\n";
    return EXIT_FAILURE;
  }
  return serve(argc, argv);
}
