#include "zed_cpu.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <sstream>
#include <stdexcept>

namespace zed {

namespace fs = std::filesystem;

namespace {

constexpr char kColorSourceName[] = "color";
constexpr char kDepthSourceName[] = "depth";
constexpr char kStereolabsVendorId[] = "2b03";

struct PointXYZRGB {
  float x, y, z;
  uint32_t rgb;
};
static_assert(sizeof(PointXYZRGB) == 16);

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
  return s;
}

std::string trim(const std::string& s) {
  const auto b = s.find_first_not_of(" \t\r\n");
  if (b == std::string::npos) return "";
  return s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1);
}

std::string read_file(const fs::path& p) {
  std::ifstream f(p);
  std::stringstream ss;
  ss << f.rdbuf();
  return trim(ss.str());
}

// Stereolabs calibration files are INI: [SECTION] then key=value. Keys come back
// as "section:key", lower-cased.
std::map<std::string, double> parse_calibration(const std::string& path) {
  std::ifstream f(path);
  if (!f) throw std::runtime_error("cannot open calibration file " + path);
  std::map<std::string, double> out;
  std::string line, section;
  while (std::getline(f, line)) {
    line = trim(line);
    if (line.empty() || line[0] == '#' || line[0] == ';') continue;
    if (line.front() == '[' && line.back() == ']') {
      section = lower(line.substr(1, line.size() - 2));
      continue;
    }
    const auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    try {
      out[section + ":" + lower(trim(line.substr(0, eq)))] = std::stod(line.substr(eq + 1));
    } catch (const std::exception&) {
      // Non-numeric values are not needed.
    }
  }
  return out;
}

double calib_value(const std::map<std::string, double>& calib, const std::string& key) {
  const auto it = calib.find(key);
  if (it == calib.end()) throw std::runtime_error("calibration file is missing " + key);
  return it->second;
}

// Older calibration files have per-resolution TY_<RES>/TZ_<RES>; newer ones have a
// single TY/TZ. zed-open-capture reads 0 when neither is present.
double stereo_offset(const std::map<std::string, double>& calib, const std::string& axis,
                     const std::string& res) {
  for (const auto& key : {"stereo:" + axis + "_" + res, "stereo:" + axis}) {
    const auto it = calib.find(key);
    if (it != calib.end()) return it->second;
  }
  return 0.0;
}

// The ZED's HID interface (sensors) carries the camera serial number; the UVC
// interface does not.
std::string find_serial_number() {
  for (const auto& dev : fs::directory_iterator("/sys/bus/usb/devices")) {
    if (read_file(dev.path() / "idVendor") != kStereolabsVendorId) continue;
    const auto sn = read_file(dev.path() / "serial");
    if (!sn.empty()) return sn;
  }
  throw std::runtime_error(
      "no ZED serial number found under /sys/bus/usb/devices; set serial_number");
}

std::string find_video_path() {
  const fs::path dir = "/dev/v4l/by-id";
  if (fs::exists(dir)) {
    for (const auto& e : fs::directory_iterator(dir)) {
      const auto name = e.path().filename().string();
      if (name.find("ZED") != std::string::npos && name.size() >= 12 &&
          name.compare(name.size() - 12, 12, "video-index0") == 0) {
        return e.path().string();
      }
    }
  }
  throw std::runtime_error("no ZED video device found under /dev/v4l/by-id; set video_path");
}

std::string download_calibration(const std::string& serial) {
  const char* data_dir = std::getenv("VIAM_MODULE_DATA");
  const fs::path dir = data_dir ? fs::path(data_dir) : fs::temp_directory_path();
  const auto path = (dir / ("SN" + serial + ".conf")).string();
  if (fs::exists(path) && fs::file_size(path) > 0) return path;

  // serial is validated as all digits, so it is safe to put in the command.
  const std::string tmp = path + ".part";
  const std::string cmd =
      "curl -fsSL --max-time 30 -o '" + tmp + "' 'https://calib.stereolabs.com/?SN=" + serial + "'";
  if (std::system(cmd.c_str()) != 0 || !fs::exists(tmp) || fs::file_size(tmp) == 0) {
    fs::remove(tmp);
    throw std::runtime_error("failed to download calibration for S/N " + serial +
                             " from calib.stereolabs.com; set calibration_file");
  }
  fs::rename(tmp, path);
  return path;
}

const std::string* string_attr(const viam::sdk::ProtoStruct& attrs, const std::string& key) {
  const auto it = attrs.find(key);
  return it == attrs.end() ? nullptr : it->second.get<std::string>();
}

int int_attr(const viam::sdk::ProtoStruct& attrs, const std::string& key, int fallback) {
  const auto it = attrs.find(key);
  if (it == attrs.end()) return fallback;
  if (const auto* d = it->second.get<double>()) return static_cast<int>(*d);
  throw std::invalid_argument(key + " must be a number");
}

}  // namespace

const viam::sdk::Model ZedCpu::model{"viam", "zed", "zed-cpu"};

std::vector<std::string> ZedCpu::validate(viam::sdk::ResourceConfig cfg) {
  const auto& attrs = cfg.attributes();
  if (const auto* sn = string_attr(attrs, "serial_number")) {
    if (sn->empty() || !std::all_of(sn->begin(), sn->end(), ::isdigit)) {
      throw std::invalid_argument("serial_number must be digits only");
    }
  }
  if (const auto* r = string_attr(attrs, "resolution")) {
    if (*r != "vga" && *r != "hd720") {
      throw std::invalid_argument("resolution must be one of: vga, hd720 (got: " + *r + ")");
    }
  }
  if (int_attr(attrs, "num_disparities", 96) % 16 != 0) {
    throw std::invalid_argument("num_disparities must be a multiple of 16");
  }
  if (int_attr(attrs, "block_size", 3) % 2 == 0) {
    throw std::invalid_argument("block_size must be odd");
  }
  return {};
}

ZedCpu::ZedCpu(viam::sdk::Dependencies /*deps*/, viam::sdk::ResourceConfig cfg)
    : viam::sdk::Camera(cfg.name()) {
  const auto& attrs = cfg.attributes();

  const auto* res = string_attr(attrs, "resolution");
  const bool hd = res && *res == "hd720";
  eye_size_ = hd ? cv::Size(1280, 720) : cv::Size(672, 376);
  const std::string calib_res = hd ? "hd" : "vga";
  const int fps = int_attr(attrs, "frame_rate", 30);

  const auto* sn_attr = string_attr(attrs, "serial_number");
  const std::string serial = sn_attr ? *sn_attr : find_serial_number();
  const auto* calib_attr = string_attr(attrs, "calibration_file");
  const std::string calib_path = calib_attr ? *calib_attr : download_calibration(serial);
  const auto* path_attr = string_attr(attrs, "video_path");
  const std::string video_path = path_attr ? *path_attr : find_video_path();

  // ----> Rectification, as in zed-open-capture's examples/include/calibration.hpp
  const auto calib = parse_calibration(calib_path);
  auto cam = [&](const std::string& side, cv::Mat& K, cv::Mat& D) {
    const std::string s = side + "_cam_" + calib_res + ":";
    K = (cv::Mat_<double>(3, 3) << calib_value(calib, s + "fx"), 0, calib_value(calib, s + "cx"), 0,
         calib_value(calib, s + "fy"), calib_value(calib, s + "cy"), 0, 0, 1);
    D = (cv::Mat_<double>(5, 1) << calib_value(calib, s + "k1"), calib_value(calib, s + "k2"),
         calib_value(calib, s + "p1"), calib_value(calib, s + "p2"), calib_value(calib, s + "k3"));
  };
  cv::Mat K_l, D_l, K_r, D_r;
  cam("left", K_l, D_l);
  cam("right", K_r, D_r);
  baseline_mm_ = calib_value(calib, "stereo:baseline");
  const cv::Mat T = (cv::Mat_<double>(3, 1) << baseline_mm_, stereo_offset(calib, "ty", calib_res),
                     stereo_offset(calib, "tz", calib_res));
  const cv::Mat r_vec =
      (cv::Mat_<double>(3, 1) << calib_value(calib, "stereo:rx_" + calib_res),
       calib_value(calib, "stereo:cv_" + calib_res), calib_value(calib, "stereo:rz_" + calib_res));
  cv::Mat R, R1, R2, P1, P2, Q;
  cv::Rodrigues(r_vec, R);
  cv::stereoRectify(K_l, D_l, K_r, D_r, eye_size_, R, T, R1, R2, P1, P2, Q,
                    cv::CALIB_ZERO_DISPARITY, 0, eye_size_);
  cv::initUndistortRectifyMap(K_l, D_l, R1, P1, eye_size_, CV_32FC1, map_lx_, map_ly_);
  cv::initUndistortRectifyMap(K_r, D_r, R2, P2, eye_size_, CV_32FC1, map_rx_, map_ry_);
  fx_ = P1.at<double>(0, 0);
  fy_ = P1.at<double>(1, 1);
  cx_ = P1.at<double>(0, 2);
  cy_ = P1.at<double>(1, 2);
  // <---- Rectification

  max_depth_mm_ = static_cast<float>(int_attr(attrs, "max_depth_mm", 10000));

  // Defaults from zed-open-capture's StereoSgbmPar; tune per scene.
  const int block = int_attr(attrs, "block_size", 3);
  const int num_disp = int_attr(attrs, "num_disparities", 96);
  matcher_ = cv::StereoSGBM::create(0, num_disp, block, 24 * block * block, 96 * block * block, 96,
                                    63, int_attr(attrs, "uniqueness_ratio", 5), 255, 1,
                                    cv::StereoSGBM::MODE_SGBM_3WAY);

  if (!cap_.open(video_path, cv::CAP_V4L2)) {
    throw std::runtime_error("cannot open " + video_path);
  }
  cap_.set(cv::CAP_PROP_FOURCC, cv::VideoWriter::fourcc('Y', 'U', 'Y', 'V'));
  cap_.set(cv::CAP_PROP_FRAME_WIDTH, eye_size_.width * 2);
  cap_.set(cv::CAP_PROP_FRAME_HEIGHT, eye_size_.height);
  cap_.set(cv::CAP_PROP_FPS, fps);
  const int got_w = static_cast<int>(cap_.get(cv::CAP_PROP_FRAME_WIDTH));
  const int got_h = static_cast<int>(cap_.get(cv::CAP_PROP_FRAME_HEIGHT));
  if (got_w != eye_size_.width * 2 || got_h != eye_size_.height) {
    throw std::runtime_error("camera refused " + std::to_string(eye_size_.width * 2) + "x" +
                             std::to_string(eye_size_.height) + ", got " + std::to_string(got_w) +
                             "x" + std::to_string(got_h));
  }

  capture_thread_ = std::thread(&ZedCpu::capture_loop, this);
  VIAM_RESOURCE_LOG(info) << "opened " << video_path << " S/N " << serial << " " << eye_size_.width
                          << "x" << eye_size_.height << "@" << fps << " fx=" << fx_
                          << " baseline_mm=" << baseline_mm_;
}

ZedCpu::~ZedCpu() {
  running_ = false;
  if (capture_thread_.joinable()) capture_thread_.join();
  cap_.release();
}

// Drains the V4L2 queue continuously so callers always get the newest frame.
void ZedCpu::capture_loop() {
  cv::Mat frame;
  while (running_) {
    if (!cap_.read(frame) || frame.empty()) {
      std::lock_guard<std::mutex> lock(frame_mu_);
      capture_error_ = "failed to read frame from camera";
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      continue;
    }
    std::lock_guard<std::mutex> lock(frame_mu_);
    frame.copyTo(latest_);
    latest_at_ = std::chrono::system_clock::now();
    capture_error_.clear();
  }
}

ZedCpu::Frame ZedCpu::next_frame(bool want_depth) {
  cv::Mat raw;
  Frame out;
  {
    std::lock_guard<std::mutex> lock(frame_mu_);
    if (latest_.empty()) {
      throw std::runtime_error(capture_error_.empty() ? "no frame yet" : capture_error_);
    }
    raw = latest_.clone();
    out.captured_at = latest_at_;
  }

  const cv::Rect left_roi(0, 0, eye_size_.width, eye_size_.height);
  const cv::Rect right_roi(eye_size_.width, 0, eye_size_.width, eye_size_.height);
  cv::remap(raw(left_roi), out.left, map_lx_, map_ly_, cv::INTER_LINEAR);
  if (!want_depth) return out;

  cv::Mat right, left_gray, right_gray, disp16, disp;
  cv::remap(raw(right_roi), right, map_rx_, map_ry_, cv::INTER_LINEAR);
  cv::cvtColor(out.left, left_gray, cv::COLOR_BGR2GRAY);
  cv::cvtColor(right, right_gray, cv::COLOR_BGR2GRAY);
  {
    std::lock_guard<std::mutex> lock(process_mu_);
    const auto start = std::chrono::steady_clock::now();
    matcher_->compute(left_gray, right_gray, disp16);
    VIAM_RESOURCE_LOG(debug) << "stereo matching took "
                             << std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - start)
                                    .count()
                             << " ms";
  }
  disp16.convertTo(disp, CV_32F, 1.0 / 16.0);  // SGBM disparity has 4 fractional bits

  out.depth = cv::Mat::zeros(disp.size(), CV_32F);
  const float num = static_cast<float>(fx_ * baseline_mm_);
  for (int y = 0; y < disp.rows; ++y) {
    const float* d = disp.ptr<float>(y);
    float* z = out.depth.ptr<float>(y);
    for (int x = 0; x < disp.cols; ++x) {
      if (d[x] <= 0.0f) continue;
      const float depth = num / d[x];
      if (depth <= max_depth_mm_) z[x] = depth;
    }
  }
  return out;
}

viam::sdk::Camera::image_collection ZedCpu::get_images(std::vector<std::string> filter_source_names,
                                                       const viam::sdk::ProtoStruct& /*extra*/) {
  auto wants = [&](const char* name) {
    return filter_source_names.empty() ||
           std::find(filter_source_names.begin(), filter_source_names.end(), name) !=
               filter_source_names.end();
  };
  const bool want_color = wants(kColorSourceName);
  const bool want_depth = wants(kDepthSourceName);
  if (!want_color && !want_depth) return {};

  const Frame f = next_frame(want_depth);
  viam::sdk::Camera::image_collection out;

  if (want_color) {
    viam::sdk::Camera::raw_image color;
    color.source_name = kColorSourceName;
    color.mime_type = "image/jpeg";
    cv::imencode(".jpg", f.left, color.bytes, {cv::IMWRITE_JPEG_QUALITY, 85});
    out.images.push_back(std::move(color));
  }

  if (want_depth) {
    auto dm = viam::sdk::Camera::depth_map::from_shape(
        {static_cast<size_t>(f.depth.rows), static_cast<size_t>(f.depth.cols)});
    for (int y = 0; y < f.depth.rows; ++y) {
      const float* z = f.depth.ptr<float>(y);
      for (int x = 0; x < f.depth.cols; ++x) {
        dm(y, x) = (z[x] > 0.0f && z[x] < 65535.0f) ? static_cast<uint16_t>(std::lround(z[x])) : 0;
      }
    }
    viam::sdk::Camera::raw_image depth;
    depth.source_name = kDepthSourceName;
    depth.mime_type = "image/vnd.viam.dep";
    depth.bytes = viam::sdk::Camera::encode_depth_map(dm);
    out.images.push_back(std::move(depth));
  }

  out.metadata.captured_at = f.captured_at;
  return out;
}

viam::sdk::Camera::point_cloud ZedCpu::get_point_cloud(std::string /*mime_type*/,
                                                       const viam::sdk::ProtoStruct& /*extra*/) {
  const Frame f = next_frame(true);

  std::vector<PointXYZRGB> points;
  points.reserve(f.depth.total());
  for (int v = 0; v < f.depth.rows; ++v) {
    const float* z = f.depth.ptr<float>(v);
    const auto* bgr = f.left.ptr<cv::Vec3b>(v);
    for (int u = 0; u < f.depth.cols; ++u) {
      if (z[u] <= 0.0f) continue;
      const float zm = z[u] / 1000.0f;
      points.push_back({static_cast<float>((u - cx_) * zm / fx_),
                        static_cast<float>((v - cy_) * zm / fy_), zm,
                        (uint32_t(bgr[u][2]) << 16) | (uint32_t(bgr[u][1]) << 8) | bgr[u][0]});
    }
  }

  std::stringstream header;
  header << "VERSION .7\nFIELDS x y z rgb\nSIZE 4 4 4 4\nTYPE F F F U\nCOUNT 1 1 1 1\n"
         << "WIDTH " << points.size() << "\nHEIGHT 1\nVIEWPOINT 0 0 0 1 0 0 0\n"
         << "POINTS " << points.size() << "\nDATA binary\n";
  const std::string h = header.str();
  std::vector<unsigned char> bytes(h.begin(), h.end());
  const auto* raw = reinterpret_cast<const unsigned char*>(points.data());
  bytes.insert(bytes.end(), raw, raw + points.size() * sizeof(PointXYZRGB));
  return viam::sdk::Camera::point_cloud{"pointcloud/pcd", std::move(bytes)};
}

viam::sdk::Camera::properties ZedCpu::get_properties() {
  viam::sdk::Camera::properties out;
  out.supports_pcd = true;
  out.intrinsic_parameters.width_px = eye_size_.width;
  out.intrinsic_parameters.height_px = eye_size_.height;
  out.intrinsic_parameters.focal_x_px = fx_;
  out.intrinsic_parameters.focal_y_px = fy_;
  out.intrinsic_parameters.center_x_px = cx_;
  out.intrinsic_parameters.center_y_px = cy_;
  // Images are rectified, so there is no distortion left.
  out.distortion_parameters.model = "brown_conrady";
  out.distortion_parameters.parameters = {0, 0, 0, 0, 0};
  return out;
}

viam::sdk::ProtoStruct ZedCpu::get_status() { return {}; }

std::vector<viam::sdk::GeometryConfig> ZedCpu::get_geometries(
    const viam::sdk::ProtoStruct& /*extra*/) {
  return {};
}

viam::sdk::ProtoStruct ZedCpu::do_command(const viam::sdk::ProtoStruct& /*command*/) {
  throw std::runtime_error("do_command not implemented");
}

}  // namespace zed
