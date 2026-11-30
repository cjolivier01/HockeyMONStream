# syntax=docker/dockerfile:1
ARG TARGET_UBUNTU=24.04
FROM ubuntu:${TARGET_UBUNTU}

ARG TARGET_UBUNTU
ARG CUDA_REPOSITORY=ubuntu2404
ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get -o Acquire::Retries=5 update \
    && apt-get -o Acquire::Retries=5 install -y --no-install-recommends \
      ca-certificates \
      curl \
      gnupg

RUN find /etc/apt -type f \( -name '*.list' -o -name '*.sources' \) \
      -exec sed -i \
        -e 's|http://archive.ubuntu.com/ubuntu|https://archive.ubuntu.com/ubuntu|g' \
        -e 's|http://security.ubuntu.com/ubuntu|https://security.ubuntu.com/ubuntu|g' {} + \
    && printf '%s\n' \
      'Acquire::Retries "5";' \
      'Acquire::http::Timeout "30";' \
      'Acquire::https::Timeout "30";' \
      >/etc/apt/apt.conf.d/80hstream-network \
    && curl -fsSLo /tmp/cuda-keyring.deb \
      "https://developer.download.nvidia.com/compute/cuda/repos/${CUDA_REPOSITORY}/x86_64/cuda-keyring_1.1-1_all.deb" \
    && dpkg -i /tmp/cuda-keyring.deb \
    && rm -f /tmp/cuda-keyring.deb \
    && if [ "${TARGET_UBUNTU}" = "26.04" ]; then \
      curl -fsSLo /tmp/cuda-keyring-ubuntu2404.deb \
        "https://developer.download.nvidia.com/compute/cuda/repos/ubuntu2404/x86_64/cuda-keyring_1.1-1_all.deb"; \
      dpkg-deb -x /tmp/cuda-keyring-ubuntu2404.deb /tmp/cuda-keyring-ubuntu2404; \
      cp /tmp/cuda-keyring-ubuntu2404/usr/share/keyrings/cuda-archive-keyring.gpg \
        /usr/share/keyrings/cuda-archive-keyring-ubuntu2404.gpg; \
      printf '%s\n' \
        'deb [signed-by=/usr/share/keyrings/cuda-archive-keyring-ubuntu2404.gpg] https://developer.download.nvidia.com/compute/cuda/repos/ubuntu2404/x86_64/ /' \
        >/etc/apt/sources.list.d/cuda-ubuntu2404-x86_64.list; \
      rm -rf /tmp/cuda-keyring-ubuntu2404 /tmp/cuda-keyring-ubuntu2404.deb; \
    fi \
    && apt-get update \
    && apt-get install -y --no-install-recommends \
      autoconf \
      automake \
      binutils \
      bison \
      build-essential \
      cuda-libraries-13-2 \
      libcudnn9-cuda-13 \
      dpkg-dev \
      file \
      flex \
      git \
      libabsl-dev \
      libavcodec-dev \
      libavformat-dev \
      libavutil-dev \
      libbluetooth-dev \
      libboost-all-dev \
      libcurl4-openssl-dev \
      libdbus-1-dev \
      libfftw3-dev \
      libgl-dev \
      libglew-dev \
      libglfw3-dev \
      libglib2.0-dev \
      libglu1-mesa-dev \
      libgstreamer-plugins-bad1.0-dev \
      libgstreamer-plugins-base1.0-dev \
      libgstreamer1.0-dev \
      libgstrtspserver-1.0-dev \
      libgtk-3-dev \
      libjson-glib-dev \
      libjsoncpp-dev \
      liblapack-dev \
      libmosquitto-dev \
      libopencv-dev \
      libpano13-dev \
      libpng-dev \
      libsoup-3.0-dev \
      libssl-dev \
      libswresample-dev \
      libswscale-dev \
      libsystemd-dev \
      libtiff-dev \
      libudev-dev \
      libv4l-dev \
      libva-dev \
      libvigraimpex-dev \
      libyaml-cpp-dev \
      libx11-dev \
      ninja-build \
      openssh-client \
      patchelf \
      pkg-config \
      protobuf-compiler \
      python3 \
      python3-yaml \
      qt6-base-dev \
      qt6-base-dev-tools \
      qt6-qpa-plugins \
      rsync \
      unzip \
      wget \
      zip

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
      libcusparselt0 \
      libnvshmem3-cuda-13 \
    && rm -rf /var/lib/apt/lists/*

RUN apt-get update \
    && trt_version="$(apt-cache madison libnvinfer10 | awk '$3 ~ /^10\./ && $3 ~ /[+]cuda13[.]2$/ { print $3; exit }')" \
    && test -n "${trt_version}" \
    && apt-get install -y --no-install-recommends \
      "libnvinfer-headers-dev=${trt_version}" \
      "libnvinfer-safe-headers-dev=${trt_version}" \
      "libnvinfer-headers-plugin-dev=${trt_version}" \
      "libnvinfer10=${trt_version}" \
      "libnvinfer-plugin10=${trt_version}" \
      "libnvonnxparsers10=${trt_version}" \
      "libnvinfer-dev=${trt_version}" \
      "libnvinfer-plugin-dev=${trt_version}" \
      "libnvonnxparsers-dev=${trt_version}" \
    && dpkg-query -W -f='${binary:Package} ${Version}\n' \
      | awk '$1 ~ /^(tensorrt|libnvinfer|libnvonnxparsers)/ && $2 !~ /^10\./ { bad = 1; print "Unexpected TensorRT package: " $0 > "/dev/stderr" } END { exit bad }' \
    && curl -fsSLo /usr/local/bin/bazelisk \
      https://github.com/bazelbuild/bazelisk/releases/download/v1.27.0/bazelisk-linux-amd64 \
    && chmod 0755 /usr/local/bin/bazelisk \
    && rm -rf /var/lib/apt/lists/*

ENV LD_LIBRARY_PATH=/usr/lib/x86_64-linux-gnu/nvshmem/13

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
      cuda-compiler-13-2 \
      cuda-libraries-dev-13-2 \
      cuda-nvtx-13-2 \
    && rm -rf /var/lib/apt/lists/*

RUN apt-get update \
    && apt-get install -y --no-install-recommends enblend ffmpeg hugin-tools perl \
    && rm -rf /var/lib/apt/lists/*

# DeepStream is a build dependency NVIDIA publishes only behind a login, so it
# is not in this directory. make_deb_docker.sh stages the artifact it resolved
# as the one file in its private deepstream-artifact build context, under the
# DEEPSTREAM_DEB_NAME. That prevents a .dockerignore beside the original
# artifact from hiding it. The bind mount keeps the package itself out of the
# image: only what it installs becomes a layer. BuildKit sends that one file
# and keys this step on its content, so the install runs when the artifact
# changes rather than on every package build. Everything above this step is
# independent of the artifact and stays cached when it does change.
#
# DEEPSTREAM_RELAX says which of the artifact's own dependency pins
# remove_deb_dependencies.py rewrites first, for a target they do not install
# on: none, cuda-minor, or ubuntu24-and-cuda-minor. Two rewrites of one package
# differ byte for byte, so the rewritten copy is made here, where the step is
# keyed on the artifact and the script instead of on that copy.
ARG DEEPSTREAM_DEB_NAME
ARG DEEPSTREAM_RELAX=none
RUN --mount=type=bind,from=deepstream-artifact,source=${DEEPSTREAM_DEB_NAME},target=/inputs/deepstream.deb \
    --mount=type=bind,from=hstream-scripts,source=remove_deb_dependencies.py,target=/inputs/remove_deb_dependencies.py \
    set -eu; \
    package=/inputs/deepstream.deb; \
    relax_options=; \
    case "${DEEPSTREAM_RELAX}" in \
      none) ;; \
      cuda-minor) relax_options=--keep-distribution-pins ;; \
      ubuntu24-and-cuda-minor) ;; \
      *) echo "ERROR: unknown DEEPSTREAM_RELAX: ${DEEPSTREAM_RELAX}" >&2; exit 1 ;; \
    esac; \
    if [ "${DEEPSTREAM_RELAX}" != none ]; then \
      package=/tmp/deepstream-relaxed.deb; \
      python3 /inputs/remove_deb_dependencies.py ${relax_options} --output "${package}" /inputs/deepstream.deb; \
    fi; \
    apt-get update; \
    apt-get install -y --no-install-recommends "${package}"; \
    rm -rf /tmp/deepstream-relaxed.deb /var/lib/apt/lists/*

COPY build-hstream-deb.sh /usr/local/bin/build-hstream-deb
RUN chmod 0755 /usr/local/bin/build-hstream-deb

ENTRYPOINT ["/usr/local/bin/build-hstream-deb"]
