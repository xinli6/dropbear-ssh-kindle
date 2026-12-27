#!/bin/sh
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
export TZ="${TZ:-CST-8}"

BUNDLED_CA="${SCRIPT_DIR}/../data/cacert.pem"
if [ -f "${BUNDLED_CA}" ]; then
    export SSL_CERT_FILE="${BUNDLED_CA}"
    export CURL_CA_BUNDLE="${BUNDLED_CA}"
elif [ -f /mnt/us/extensions/weread4kindle/data/cacert.pem ]; then
    export SSL_CERT_FILE=/mnt/us/extensions/weread4kindle/data/cacert.pem
    export CURL_CA_BUNDLE=/mnt/us/extensions/weread4kindle/data/cacert.pem
fi

cleanup() {
    killall -CONT awesome cvm pillowd kb 2>/dev/null || true
    lipc-set-prop com.lab126.powerd preventScreenSaver 0 2>/dev/null || true
}
trap cleanup EXIT INT TERM

lipc-set-prop com.lab126.powerd preventScreenSaver 1 2>/dev/null &
killall -STOP cvm awesome pillowd kb 2>/dev/null || true

RUN_BIN="/tmp/dropbear_ui"
if [ ! -x "${RUN_BIN}" ] || [ "${SCRIPT_DIR}/dropbear_ui" -nt "${RUN_BIN}" ]; then
    cp -f "${SCRIPT_DIR}/dropbear_ui" "${RUN_BIN}"
    chmod +x "${RUN_BIN}"
fi
"${RUN_BIN}" >/tmp/dropbear_ui.log 2>&1
exit $?
