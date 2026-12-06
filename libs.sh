#!/usr/bin/env bash
# libs.sh — Add external static libraries here (sourced by build.sh)

if [ -n "$PS4_PAYLOAD_SDK" ] && [ -d "$PS4_PAYLOAD_SDK" ]; then
  export SDK="$PS4_PAYLOAD_SDK"
elif [ -d "$(pwd)/ps4-payload-sdk" ]; then
  export SDK="$(pwd)/ps4-payload-sdk"
elif [ -d "$(pwd)/../ps4-payload-sdk" ]; then
  export SDK="$(cd "$(pwd)/../ps4-payload-sdk" && pwd)"
else
  echo "ERROR: ps4-payload-sdk not found!"
  exit 1
fi

export SYSROOT="${SYSROOT:-$SDK/target}"
export SRCDIR="${SRCDIR:-$(pwd)}"

echo "==> Using SDK at: $SDK"

# 1. Fetch and build llama.cpp (b13016) if not already installed
if [ ! -f "$SYSROOT/lib/libllama.a" ]; then
  if [ ! -d "llama.cpp-b13016" ]; then
    echo "==> Fetching llama.cpp b13016..."
    [ -f b13016.tar.gz ] || wget -q https://github.com/ggml-org/llama.cpp/archive/refs/tags/b13016.tar.gz
    tar xf b13016.tar.gz
  fi

  echo "==> Building llama.cpp..."
  rm -rf llama.cpp-b13016/build

  cmake -S llama.cpp-b13016 -B llama.cpp-b13016/build \
    -DCMAKE_SYSTEM_NAME=Generic \
    -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
    -DCMAKE_C_COMPILER="$SDK/bin/orbis-clang" \
    -DCMAKE_CXX_COMPILER="$SDK/bin/orbis-clang++" \
    -DCMAKE_AR="$SDK/bin/orbis-ar" \
    -DCMAKE_RANLIB="$SDK/bin/orbis-ranlib" \
    -DCMAKE_SYSROOT="$SYSROOT" \
    -DCMAKE_C_FLAGS="-O3 -DNDEBUG -fPIC -mavx -mf16c -mno-avx2 -mno-fma -mno-bmi -mno-bmi2 -D__BSD_VISIBLE=1 -I$SYSROOT/include" \
    -DCMAKE_CXX_FLAGS="-O3 -DNDEBUG -fPIC -mavx -mf16c -mno-avx2 -mno-fma -mno-bmi -mno-bmi2 -D__BSD_VISIBLE=1 -I$SYSROOT/include" \
    -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
    -DCMAKE_UNITY_BUILD=OFF \
    -DBUILD_SHARED_LIBS=OFF \
    -DLLAMA_BUILD_COMMON=OFF \
    -DLLAMA_BUILD_APP=OFF \
    -DLLAMA_BUILD_TESTS=OFF \
    -DLLAMA_BUILD_EXAMPLES=OFF \
    -DLLAMA_BUILD_SERVER=OFF \
    -DLLAMA_BUILD_TOOLS=OFF \
    -DLLAMA_CURL=OFF \
    -DGGML_OPENMP=OFF \
    -DGGML_NATIVE=OFF \
    -DGGML_AVX=ON \
    -DGGML_F16C=ON \
    -DGGML_AVX2=OFF \
    -DGGML_AVX512=OFF \
    -DGGML_FMA=OFF \
    -DCMAKE_INSTALL_PREFIX="$SYSROOT"

  cmake --build llama.cpp-b13016/build --target llama -j$(nproc)

  mkdir -p "$SYSROOT/include" "$SYSROOT/lib"
  cp -f llama.cpp-b13016/include/*.h "$SYSROOT/include/"
  cp -f llama.cpp-b13016/ggml/include/*.h "$SYSROOT/include/"
  find llama.cpp-b13016/build -name "*.a" -exec cp -f {} "$SYSROOT/lib/" \;
fi
