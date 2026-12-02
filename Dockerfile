FROM --platform=linux/arm64 debian:trixie-slim

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    cmake \
    git \
    ca-certificates \
    pkg-config \
    python3 \
    libsdl2-dev \
    libgles2-mesa-dev \
    libegl1-mesa-dev \
    libwpewebkit-2.0-dev \
    libwpebackend-fdo-1.0-dev \
    libgdk-pixbuf-2.0-dev \
    libsoup-3.0-dev \
    && rm -rf /var/lib/apt/lists/*

# Pre-clone Dear ImGui so source edits recompile in seconds
RUN git clone --depth 1 --branch v1.91.5 https://github.com/ocornut/imgui.git /opt/imgui

# GStreamer audio/video/GL codec plugins + Mesa Panfrost/swrast DRI drivers
RUN apt-get update && apt-get install -y --no-install-recommends \
    gstreamer1.0-plugins-base \
    gstreamer1.0-plugins-good \
    gstreamer1.0-plugins-bad \
    gstreamer1.0-libav \
    gstreamer1.0-alsa \
    gstreamer1.0-pulseaudio \
    gstreamer1.0-gl \
    gstreamer1.0-tools \
    libgl1-mesa-dri \
    libegl-mesa0 \
    libgbm1 \
    fonts-dejavu-core \
    && rm -rf /var/lib/apt/lists/*
