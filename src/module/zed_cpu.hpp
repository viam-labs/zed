#pragma once

#include <atomic>
#include <chrono>
#include <mutex>
#include <opencv2/calib3d.hpp>
#include <opencv2/videoio.hpp>
#include <string>
#include <thread>
#include <vector>
#include <viam/sdk/components/camera.hpp>
#include <viam/sdk/config/resource.hpp>

namespace zed {

// CPU-only driver for USB ZED cameras (ZED, ZED Mini, ZED 2, ZED 2i). Reads the
// side-by-side UVC stream over V4L2, rectifies it with the camera's factory
// calibration, and computes depth with OpenCV's StereoSGBM. No ZED SDK or CUDA.
class ZedCpu final : public viam::sdk::Camera {
 public:
  static const viam::sdk::Model model;
  static std::vector<std::string> validate(viam::sdk::ResourceConfig cfg);

  ZedCpu(viam::sdk::Dependencies deps, viam::sdk::ResourceConfig cfg);
  ~ZedCpu() override;

  viam::sdk::Camera::image_collection get_images(std::vector<std::string> filter_source_names,
                                                 const viam::sdk::ProtoStruct& extra) override;
  viam::sdk::Camera::point_cloud get_point_cloud(std::string mime_type,
                                                 const viam::sdk::ProtoStruct& extra) override;
  viam::sdk::Camera::properties get_properties() override;
  viam::sdk::ProtoStruct get_status() override;
  std::vector<viam::sdk::GeometryConfig> get_geometries(
      const viam::sdk::ProtoStruct& extra) override;
  viam::sdk::ProtoStruct do_command(const viam::sdk::ProtoStruct& command) override;

 private:
  struct Frame {
    cv::Mat left;   // rectified BGR
    cv::Mat depth;  // CV_32F millimeters, 0 = invalid; empty unless requested
    std::chrono::system_clock::time_point captured_at;
  };

  Frame next_frame(bool want_depth);
  void capture_loop();

  cv::VideoCapture cap_;
  cv::Size eye_size_;
  cv::Mat map_lx_, map_ly_, map_rx_, map_ry_;
  double fx_ = 0, fy_ = 0, cx_ = 0, cy_ = 0, baseline_mm_ = 0;
  float max_depth_mm_ = 10000;
  cv::Ptr<cv::StereoSGBM> matcher_;

  std::mutex frame_mu_;
  cv::Mat latest_;  // raw side-by-side BGR
  std::chrono::system_clock::time_point latest_at_;
  std::string capture_error_;

  std::mutex process_mu_;  // StereoSGBM is not thread-safe
  std::atomic<bool> running_{true};
  std::thread capture_thread_;
};

}  // namespace zed
