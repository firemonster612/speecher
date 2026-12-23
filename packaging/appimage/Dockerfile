# Debian testing on a day it had glibc 2.43, as Fedora 44 does. What is built on
# a newer glibc doesn't start there.
FROM debian:forky-20261218

ARG USER_ID=1000

# The packages of the same day, whose address the image has in a comment. That
# day's index has expired since.
RUN sed -i -e '/^URIs:/d' -e 's|^# \(http://snapshot.debian.org/\)|URIs: \1|' /etc/apt/sources.list.d/debian.sources \
    && printf 'Acquire::Check-Valid-Until "false";\nAcquire::Retries "5";\n' > /etc/apt/apt.conf.d/snapshot

RUN apt-get update \
    && DEBIAN_FRONTEND=noninteractive apt-get install --yes --no-install-recommends \
        adwaita-qt6 \
        breeze \
        breeze-icon-theme \
        ca-certificates \
        ccache \
        cmake \
        curl \
        at-spi2-core \
        dbus-x11 \
        file \
        g++ \
        git \
        glslc \
        kwin-wayland \
        libcap2-bin \
        libatspi2.0-dev \
        libdbus-1-dev \
        libegl1 \
        libgl1-mesa-dev \
        libglib2.0-dev \
        libkf6config-dev \
        libkf6globalaccel-dev \
        liblayershellqtinterface-dev \
        libpipewire-0.3-dev \
        libpulse-dev \
        libsecret-1-dev \
        libvulkan-dev \
        libwayland-dev \
        libwebrtc-audio-processing-dev \
        libxkbcommon-dev \
        libxkbcommon-x11-0 \
        libxcb-cursor0 \
        ninja-build \
        patchelf \
        plasma-integration \
        pulseaudio \
        python3 \
        libqt6sql6-sqlite \
        qt6-base-dev \
        qt6-base-private-dev \
        qt6-declarative-dev \
        qt6-gtk-platformtheme \
        qt6-multimedia-dev \
        qt6-shadertools-dev \
        qt6-style-kvantum \
        qt6-svg-plugins \
        qt6-wayland \
        qt6-websockets-dev \
        qt6-xdgdesktopportal-platformtheme \
        spirv-headers \
        tesseract-ocr tesseract-ocr-eng \
        wayland-protocols \
        wl-clipboard \
        xauth \
        xvfb \
    && setcap -r /usr/bin/kwin_wayland \
    && curl --fail --location --retry 3 \
        --output /tmp/qtkeychain.tar.gz \
        "https://github.com/frankosterfeld/qtkeychain/archive/refs/tags/0.15.0.tar.gz" \
    && echo "f4254dc8f0933b06d90672d683eab08ef770acd8336e44dfa030ce041dc2ca22  /tmp/qtkeychain.tar.gz" | sha256sum --check \
    && tar --extract --gzip --file /tmp/qtkeychain.tar.gz --directory /tmp \
    && cmake -S /tmp/qtkeychain-0.15.0 -B /tmp/qtkeychain-build -G Ninja \
        -DBUILD_TRANSLATIONS=OFF \
        -DBUILD_WITH_QT6=ON \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX=/usr/local \
    && cmake --build /tmp/qtkeychain-build \
    && cmake --install /tmp/qtkeychain-build \
    && rm -rf /tmp/qtkeychain-build /tmp/qtkeychain-0.15.0 /tmp/qtkeychain.tar.gz \
    && curl --fail --location --retry 3 \
        --output /tmp/appimagetool.AppImage \
        "https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage" \
    && echo "ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0  /tmp/appimagetool.AppImage" | sha256sum --check \
    && install -m 755 /tmp/appimagetool.AppImage /usr/local/bin/appimagetool \
    && rm /tmp/appimagetool.AppImage \
    && ldconfig \
    && rm -rf /var/lib/apt/lists/* \
    && groupadd --gid "$USER_ID" builder \
    && useradd --create-home --uid "$USER_ID" --gid "$USER_ID" builder

# The workspace mount keeps compiler results across the separate CI containers
# and shares them with the AppImage build. Compiler contents detect compiler updates.
ENV APPIMAGE_EXTRACT_AND_RUN=1 \
    CCACHE_DIR=/workspace/.ccache \
    CCACHE_MAXSIZE=500M \
    CCACHE_COMPILERCHECK=content \
    CMAKE_C_COMPILER_LAUNCHER=ccache \
    CMAKE_CXX_COMPILER_LAUNCHER=ccache \
    LANG=C.UTF-8
USER builder
ARG RUST_TOOLCHAIN
ENV PATH="/home/builder/.cargo/bin:${PATH}"
RUN test -n "$RUST_TOOLCHAIN" \
    && curl --fail --location --retry 3 https://sh.rustup.rs --output /tmp/rustup-init.sh \
    && sh /tmp/rustup-init.sh -y --profile minimal --default-toolchain "$RUST_TOOLCHAIN" --no-modify-path \
    && rm /tmp/rustup-init.sh
WORKDIR /workspace
