FROM docker.io/library/debian:trixie
RUN apt-get update && apt-get install -y --no-install-recommends g++-arm-linux-gnueabihf libc6-dev-armhf-cross \
    libstdc++-14-dev-armhf-cross make curl ca-certificates bzip2 qemu-user-static gcc libc6-dev
# alsa-lib built static: the box has no 32-bit libraries, and none are installed there for this
RUN curl -fsSL https://www.alsa-project.org/files/pub/lib/alsa-lib-1.2.14.tar.bz2 -o /tmp/alsa.tar.bz2 \
 && tar -C /tmp -xjf /tmp/alsa.tar.bz2 && cd /tmp/alsa-lib-1.2.14 \
 && ./configure --host=arm-linux-gnueabihf --prefix=/opt/alsa --enable-static --disable-shared --disable-python \
    --with-configdir=/usr/share/alsa \
 && make -j"$(nproc)" && make -C src install && make -C include install && rm -rf /tmp/alsa*
