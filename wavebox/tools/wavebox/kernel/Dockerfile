# the compiler the running kernel was built with: Ubuntu 24.04's GCC 13
FROM docker.io/library/ubuntu:24.04
RUN apt-get update && apt-get install -y --no-install-recommends build-essential bc bison flex libssl-dev libelf-dev \
    kmod cpio rsync python3 dwarves gcc-aarch64-linux-gnu gcc-arm-linux-gnueabihf libc6-dev-arm64-cross
