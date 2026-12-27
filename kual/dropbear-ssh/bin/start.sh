#!/bin/sh
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
export TZ="${TZ:-CST-8}"

cleanup() {
    rm -f /tmp/dropbear_ui
    killall -CONT awesome cvm pillowd kb 2>/dev/null || true
    lipc-set-prop com.lab126.powerd preventScreenSaver 0 2>/dev/null || true
}
trap cleanup EXIT INT TERM

lipc-set-prop com.lab126.powerd preventScreenSaver 1 2>/dev/null &
killall -STOP cvm awesome pillowd kb 2>/dev/null || true

cp -f "${SCRIPT_DIR}/dropbear_ui" /tmp/dropbear_ui
chmod +x /tmp/dropbear_ui
/tmp/dropbear_ui >/tmp/dropbear_ui.log 2>&1
exit $?
