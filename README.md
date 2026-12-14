# viam-camera-zed

Viam module for Stereolabs ZED stereo cameras (ZED 2i, ZED X, and other SDK-compatible models).

**Status:** Under active development. Not yet published to the Viam module registry.

## Model viam:zed:zed-cpu

A camera driver for USB ZED cameras (ZED Mini, ZED 2, ZED 2i) on hosts **without an NVIDIA GPU**. The ZED SDK needs CUDA, so this model doesn't use it. Instead it follows [zed-open-capture](https://github.com/stereolabs/zed-open-capture)'s depth example:

1. Reads the side-by-side stereo stream over V4L2.
2. Rectifies it with the camera's factory calibration.
3. Computes depth with OpenCV's `StereoSGBM`.

Depth is noisier and has more holes than the ZED SDK's, especially on blank or shiny surfaces.

Every package includes a CPU-only build, and `run.sh` picks the binary at startup. If the ZED SDK build's libraries (ZED SDK, CUDA) all load, it runs that build, which serves `zed2i`, `zedx` and `zed-cpu`. Otherwise it runs the CPU-only build, which serves only `zed-cpu`. The module log shows which build started and, after a fallback, which libraries were missing.

On first start the model downloads the calibration file for the camera's serial number from `calib.stereolabs.com` and caches it in the module's data directory. The host needs internet access once, or you set `calibration_file`.

```json
{
  "resolution": "vga",
  "frame_rate": 30
}
```

| Attribute | Type | Default | Description |
|---|---|---|---|
| `resolution` | string | `vga` | `vga` (672×376 per eye) or `hd720` (1280×720 per eye). Depth at `hd720` costs about 4× the CPU. |
| `frame_rate` | int | `30` | Capture rate. `vga`: 15, 30, 60 or 100. `hd720`: 15, 30 or 60. |
| `video_path` | string | first `/dev/v4l/by-id/*ZED*video-index0` | V4L2 device. Set it when more than one ZED is connected. |
| `serial_number` | string | read from USB | Camera serial number, used to fetch the calibration. |
| `calibration_file` | string | downloaded | Path to a Stereolabs `SN<serial>.conf` file. |
| `num_disparities` | int | `96` | StereoSGBM disparity search range, a multiple of 16. Raise it to see closer objects; this costs CPU. |
| `block_size` | int | `3` | StereoSGBM matching block size, an odd number. Larger values are smoother but blur edges. |
| `max_depth_mm` | int | `10000` | Depths beyond this are dropped. Distant points come from sub-pixel disparities and are mostly noise. |
| `uniqueness_ratio` | int | `5` | StereoSGBM uniqueness margin in percent. Raise it to drop ambiguous matches. |

Set the camera's log level to `debug` (`"log_configuration": {"level": "debug"}`) to log how long stereo matching takes for each frame. On an 8-core x86 host it takes about 30 ms at `vga` with the default settings.

The camera returns rectified left `color` (JPEG) and `depth` (millimeters, 0 = no data) images, plus a colored point cloud in meters. The intrinsics it reports are for the rectified left image.

## Releases

Publishing a GitHub release runs `.github/workflows/deploy.yml`, which uploads four packages per version:

| Platform | Tags | Contents | Runs on |
|---|---|---|---|
| `linux/amd64` | none | ZED SDK build + CPU-only build | any x86_64 host |
| `linux/arm64` | `jetpack:6` | ZED SDK build (L4T 36.4) + CPU-only build | Jetsons on JetPack 6 |
| `linux/arm64` | `jetpack:7` | ZED SDK 5.3 build (L4T 38.4, CUDA 13) + CPU-only build | Jetson Thor on JetPack 7 |
| `linux/arm64` | none | CPU-only build | other arm64 hosts (Raspberry Pi, etc.) |

viam-server reports `jetpack:<N>` from the installed L4T release, so Jetsons can be told apart reliably. amd64 isn't split by the `cuda:true` tag, because viam-server only reports that tag when `nvcc` is on its `PATH`. Most GPU hosts don't have that, so they would quietly get a CPU-only package. The combined package with runtime selection avoids the problem.

To build a CPU-only package locally (no CUDA or ZED SDK needed), run `ZED_CPU_ONLY=1 make setup && make module.tar.gz`.
