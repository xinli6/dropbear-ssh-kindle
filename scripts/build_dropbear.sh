#!/bin/sh
set -e
export PATH="/opt/arm-linux-musleabi-cross/bin:$PATH"
CC=arm-linux-musleabi-gcc
STRIP=arm-linux-musleabi-strip

mkdir -p /tmp/dbbuild && cd /tmp/dbbuild

# 1. Build static Dropbear 2024.86 with custom -Y <password> support (no /etc/shadow modification needed on Kindle!)
curl -fsSL https://matt.ucc.asn.au/dropbear/releases/dropbear-2024.86.tar.bz2 -o dropbear.tar.bz2
tar xjf dropbear.tar.bz2
cd dropbear-2024.86

# Configure default SFTP server path to our Kindle extension bin
cat > localoptions.h << 'LOPT'
#define SFTPSERVER_PATH "/mnt/us/extensions/dropbear-ssh/bin/sftp-server"
#define DROPBEAR_SVR_PASSWORD_AUTH 1
#define DROPBEAR_SVR_PUBKEY_AUTH 1
#define DROPBEAR_ENABLE_GCM_MODE 1
LOPT

# Allow fixed password via DROPBEAR_KINDLE_PASS env var (so read-only /etc/shadow on Kindle is never modified)
python3 -c '
p = "src/svr-authpasswd.c"
s = open(p).read()
needle = "void svr_auth_password(int valid_user) {"
inject = """void svr_auth_password(int valid_user) {
    const char *env_pw = getenv("DROPBEAR_KINDLE_PASS");
    if (env_pw && env_pw[0] != 0) {
        unsigned int pwlen = 0;
        char *pw = NULL;
        int changepw = buf_getbool(ses.payload);
        if (changepw) { send_msg_userauth_failure(0, 1); return; }
        pw = buf_getstring(ses.payload, &pwlen);
        if (pwlen == strlen(env_pw) && constant_time_memcmp(pw, env_pw, pwlen) == 0) {
            m_burn(pw, pwlen); m_free(pw);
            dropbear_log(LOG_NOTICE, "Kindle password auth succeeded for %s", ses.authstate.pw_name);
            send_msg_userauth_success();
            return;
        }
        m_burn(pw, pwlen); m_free(pw);
        send_msg_userauth_failure(0, 1);
        return;
    }"""
assert needle in s, "needle not found in svr-authpasswd.c"
open(p, "w").write(s.replace(needle, inject, 1))
'

./configure --host=arm-linux-musleabi --disable-zlib --disable-lastlog --disable-utmp --disable-utmpx --disable-wtmp --disable-wtmpx --disable-harden \
    CC="$CC" CFLAGS="-Os -static" LDFLAGS="-static"
make -j4 PROGRAMS="dropbear dropbearkey scp" MULTI=1 STATIC=1
"$STRIP" dropbearmulti
cp dropbearmulti /out/dropbearmulti

# 2. Build tiny static SFTP server (OpenSSH sftp-server or standalone C sftp-server)
cd /tmp/dbbuild
curl -fsSL https://github.com/ewxrjk/sftpserver/archive/refs/heads/master.tar.gz -o gesftp.tar.gz || true
if [ -s gesftp.tar.gz ]; then
    tar xzf gesftp.tar.gz
    cd sftpserver-master
    # Compile minimal C sources directly (no autotools needed)
    cat > config.h << 'CH'
#define PACKAGE "gesftpserver"
#define VERSION "1.0"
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
    "$CC" -Os -static -DHAVE_CONFIG_H -I. \
        sftpserver.c sftpcommon.c v3.c v4.c v5.c v6.c \
        handle.c alloc.c debug.c parse.c send.c status.c \
        stat.c queue.c serialize.c types.c utils.c xfns.c \
        realpath.c users.c globals.c \
        -o /out/sftp-server && "$STRIP" /out/sftp-server || echo "SFTP_BUILD_SKIPPED"
fi
ls -lh /out/
