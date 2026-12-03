# Debian 13 build environment for Undercut's Linux releases. build-linux.sh builds this image once per
# architecture (linux/amd64 and linux/arm64) and reuses it.
FROM debian:13-slim
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
      ca-certificates git g++ cmake ninja-build pkg-config file \
      libasound2-dev libjack-jackd2-dev libcurl4-openssl-dev libssl-dev libicu-dev libsecret-1-dev \
      libfontconfig1-dev libfreetype-dev libx11-dev libxcomposite-dev libxcursor-dev libxext-dev \
      libxinerama-dev libxrandr-dev libxrender-dev xvfb xauth \
 && rm -rf /var/lib/apt/lists/*
