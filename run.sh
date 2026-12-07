#!/bin/sh
# Pick the ZED SDK build when its libraries (ZED SDK, CUDA) resolve on this host;
# otherwise fall back to the CPU-only build, which serves viam:zed:zed-cpu.
cd "$(dirname "$0")"
if [ -x ./viam-camera-zed ] && ! ldd ./viam-camera-zed 2>/dev/null | grep -q "not found"; then
  exec ./viam-camera-zed "$@"
fi
exec ./viam-camera-zed-cpu "$@"
