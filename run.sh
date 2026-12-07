#!/bin/sh
# Pick the ZED SDK build when its libraries (ZED SDK, CUDA) resolve on this host;
# otherwise fall back to the CPU-only build, which serves only viam:zed:zed-cpu.
cd "$(dirname "$0")"
if [ -x ./viam-camera-zed ]; then
  missing=$(ldd ./viam-camera-zed 2>/dev/null | grep "not found" | awk '{print $1}' | tr '\n' ' ')
  if [ -z "$missing" ]; then
    echo "run.sh: starting ZED SDK build"
    exec ./viam-camera-zed "$@"
  fi
  echo "run.sh: ZED SDK build can't load (missing: ${missing}); starting CPU-only build"
else
  echo "run.sh: no ZED SDK build in this package; starting CPU-only build"
fi
exec ./viam-camera-zed-cpu "$@"
