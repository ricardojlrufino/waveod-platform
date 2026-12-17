FROM docker.io/library/debian:trixie
RUN apt-get update && apt-get install -y --no-install-recommends gcc-aarch64-linux-gnu g++-aarch64-linux-gnu libc6-dev-arm64-cross \
    libstdc++-14-dev-arm64-cross \
    make curl ca-certificates bzip2 gcc libc6-dev
RUN curl -fsSL https://www.alsa-project.org/files/pub/lib/alsa-lib-1.2.14.tar.bz2 -o /tmp/alsa.tar.bz2 \
 && tar -C /tmp -xjf /tmp/alsa.tar.bz2 && cd /tmp/alsa-lib-1.2.14 \
 && ./configure --host=aarch64-linux-gnu --prefix=/opt/alsa --enable-static --disable-shared --disable-python \
    --with-configdir=/usr/share/alsa \
 && make -j"$(nproc)" && make -C src install && make -C include install && rm -rf /tmp/alsa*
