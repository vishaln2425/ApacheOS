#!/bin/sh
set -eu

# Runs inside Alpine v3.20 armv7 chroot to build AASDK + OpenAuto for the external system partition.
echo "http://dl-cdn.alpinelinux.org/alpine/v3.20/main" > /etc/apk/repositories
echo "http://dl-cdn.alpinelinux.org/alpine/v3.20/community" >> /etc/apk/repositories

apk update

# Runtime dependencies (kept in apacheos-system.img)
apk add --no-cache \
    libstdc++ libgcc \
    boost1.84-system boost1.84-log boost1.84-filesystem boost1.84-thread boost1.84-date_time boost1.84-regex \
    protobuf libusb openssl \
    qt5-qtbase qt5-qtmultimedia qt5-qtconnectivity \
    gst-plugins-base gst-plugins-good gst-plugins-bad gst-libav \
    alsa-lib alsa-utils \
    eudev libinput ttf-dejavu \
    wpa_supplicant wireless-tools bluez dbus

# Build-time dependencies (removed after install)
apk add --no-cache --virtual .build-deps \
    git cmake make g++ gcc pkgconf python3 \
    boost1.84-dev protobuf-dev protoc libusb-dev openssl-dev \
    qt5-qtbase-dev qt5-qtmultimedia-dev qt5-qtconnectivity-dev \
    alsa-lib-dev eudev-dev

mkdir -p /src
cd /src

# 0. Build & install RtAudio 5.2.0 (ALSA backend, matches OpenAuto API)
git clone --depth=1 --branch 5.2.0 https://github.com/thestk/rtaudio.git /src/rtaudio
mkdir -p /src/rtaudio/build
cd /src/rtaudio/build
cmake -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX=/usr/local \
      -DRTAUDIO_API_ALSA=ON \
      -DRTAUDIO_BUILD_STATIC_LIBS=OFF \
      -DBUILD_TESTING=OFF \
      ..
make -j"$(nproc)"
make install

# 1. Build & install AASDK
git clone --depth=1 https://github.com/f1xpl/aasdk.git /src/aasdk
python3 /src/patch_aasdk_openauto.py /src/aasdk
mkdir -p /src/aasdk/build
cd /src/aasdk/build
cmake -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX=/usr/local \
      -DCMAKE_CXX_STANDARD=17 \
      -DCMAKE_CXX_STANDARD_REQUIRED=ON \
      -DCMAKE_CXX_FLAGS="-std=c++17 -fpermissive" \
      ..
make -j"$(nproc)"
make install || true
mkdir -p /usr/local/lib /usr/local/include
cp -a /src/aasdk/lib/libaasdk*.so* /usr/local/lib/ 2>/dev/null || true
cp -a /src/aasdk/include/* /usr/local/include/ 2>/dev/null || true
mkdir -p /usr/local/include/aasdk_proto
find /src/aasdk/build -name '*.pb.h' -exec cp -a {} /usr/local/include/aasdk_proto/ \;
[ -f /usr/local/include/aasdk_proto/ButtonCodeEnum.pb.h ] || { echo "aasdk_proto headers missing"; exit 1; }

# 2. Build & install OpenAuto (standard Linux/QtMultimedia build, NOPI=ON)
git clone --depth=1 https://github.com/f1xpl/openauto.git /src/openauto
python3 /src/patch_aasdk_openauto.py /src/openauto
mkdir -p /src/openauto/build
cd /src/openauto/build
cmake -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX=/usr/local \
      -DCMAKE_PREFIX_PATH=/usr/local \
      -DCMAKE_CXX_STANDARD=17 \
      -DCMAKE_CXX_STANDARD_REQUIRED=ON \
      -DCMAKE_CXX_FLAGS="-std=c++17 -fpermissive" \
      -DNOPI=ON \
      -DAASDK_INCLUDE_DIRS=/usr/local/include \
      -DAASDK_LIBRARIES=/usr/local/lib/libaasdk.so \
      -DAASDK_PROTO_INCLUDE_DIRS=/usr/local/include \
      -DAASDK_PROTO_LIBRARIES=/usr/local/lib/libaasdk_proto.so \
      ..
make -j"$(nproc)"
make install

# Ensure autoapp binary is in /usr/local/bin/autoapp
if [ ! -x /usr/local/bin/autoapp ] && [ -x /src/openauto/bin/autoapp ]; then
    cp /src/openauto/bin/autoapp /usr/local/bin/autoapp
fi
strip /usr/local/bin/autoapp /usr/local/lib/libaasdk*.so 2>/dev/null || true

# Clean up build dependencies and temporary sources
apk del .build-deps
rm -rf /var/cache/apk/* /src
echo "OpenAuto + AASDK build complete."
