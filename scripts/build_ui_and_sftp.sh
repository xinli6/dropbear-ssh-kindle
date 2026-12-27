#!/bin/sh
set -e
export PATH="/opt/arm-linux-musleabi-cross/bin:$PATH"
CC=arm-linux-musleabi-gcc
CXX=arm-linux-musleabi-g++
STRIP=arm-linux-musleabi-strip

# 1. Build static E-Ink GUI (dropbear_ui) using container's ${SYSROOT}
"$CXX" -std=c++17 -Os -static -DTARGET_KINDLE=1 -DHAVE_FREETYPE=1 \
    -I/src/src -I${SYSROOT}/include -I${SYSROOT}/include/freetype2 \
    /ui/dropbear_ui.cpp \
    /src/src/core/log.cpp \
    /src/src/render/canvas.cpp \
    /src/src/render/font_engine.cpp \
    /src/src/render/qrcode.cpp \
    /src/src/hal/kindle_display.cpp \
    /src/src/hal/kindle_input.cpp \
    -L${SYSROOT}/lib -lfreetype -lz -lpthread \
    -Wl,--gc-sections -s -o /out/dropbear_ui
echo "BUILT dropbear_ui"

# 2. Build static sftp-server (gesftpserver)
mkdir -p /tmp/sftp && cd /tmp/sftp
curl -fsSL https://github.com/ewxrjk/sftpserver/archive/refs/heads/master.tar.gz -o gesftp.tar.gz
tar xzf gesftp.tar.gz && cd sftpserver-master
cat > config.h << 'CH'
#define PACKAGE "gesftpserver"
#define VERSION "1.0"
#define ETCDIR "/etc"
#define attribute(x) __attribute__(x)
#define HAVE_INTTYPES_H 1
#define HAVE_STDINT_H 1
#define HAVE_UNISTD_H 1
#define HAVE_STATVFS 1
#define HAVE_FUTIMES 1
#define HAVE_UTIMES 1
#define HAVE_STRERROR_R 1
#define HAVE_LCHOWN 1
#define HAVE_FCHOWN 1
#define HAVE_FCHMOD 1
#define HAVE_READLINK 1
#define HAVE_SYMLINK 1
#define HAVE_LINK 1
#define HAVE_GETOPT_H 1
CH
SRCS=""
for f in sftpserver.c v3.c v4.c v5.c v6.c handle.c alloc.c debug.c parse.c send.c status.c stat.c queue.c serialize.c utils.c xfns.c realpath.c users.c globals.c; do
    [ -f "$f" ] && SRCS="$SRCS $f"
done
"$CC" -Os -static -DHAVE_CONFIG_H -I. $SRCS -lpthread -o /out/sftp-server && "$STRIP" /out/sftp-server && echo "BUILT sftp-server" || echo "SFTP_WARN"

ls -lh /out/
