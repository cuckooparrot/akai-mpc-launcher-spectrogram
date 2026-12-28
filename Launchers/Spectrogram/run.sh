#!/bin/sh
# Spectrogram (CuckooParrot & Musey). One tile:
# - add-in not loaded (first time / after power-off): confirm screen,
#   install, MPC restarts once.
# - add-in loaded: open the WAV browser over the MPC UI (MPC keeps running).
DIR="${AZ0X_SCRIPT_SRCDIR:-$(pwd)}"
LOG="$DIR/run.log"
SO=/data/mpc-addins/spectro-overlay/spectro_overlay.so
case "$(uname -m)" in
  aarch64) BIN="$DIR/app-arm64"; HELPER="$DIR/helper-arm64" ;;
  *) BIN="$DIR/app-arm32"; HELPER="$DIR/helper-arm32" ;;
esac
cp "$HELPER" /tmp/spectro-helper 2>/dev/null && chmod +x /tmp/spectro-helper
PID=$(pidof MPC | awk '{print $1}')
LOADED=0
[ -n "$PID" ] && grep -q spectro_overlay /proc/$PID/maps 2>/dev/null && LOADED=1
# reinstall if bundled .so differs from installed one
if [ "$LOADED" = 1 ] && ! cmp -s "$DIR/spectro_overlay.so" "$SO"; then LOADED=0; fi
if [ "$LOADED" = 0 ]; then
  {
  echo "=== auto-install $(date) ==="
  sync; systemctl stop acvs; sleep 1
  if ! /tmp/spectro-helper confirm "Launch Spectrogram?" "First launch: MPC restarts once. Save first."; then
    echo "install cancelled"
    systemctl start acvs
    exit 0
  fi
  /tmp/spectro-helper msg "INITIALIZING... PLEASE WAIT" "Installing Spectrogram..."
  mkdir -p /data/mpc-addins/spectro-overlay
  cp "$DIR/spectro_overlay.so" "$SO"
  CUR=""
  for f in /etc/systemd/system/acvs.service.d/*.conf /run/systemd/system/acvs.service.d/*.conf; do
    [ -f "$f" ] || continue
    V=$(grep '^Environment=LD_PRELOAD=' "$f" | tail -n 1 | sed 's/^Environment=LD_PRELOAD=//')
    [ -n "$V" ] && CUR="$V"
  done
  case ":$CUR:" in
    *":$SO:"*) ;;
    *) CUR="${CUR:+$CUR:}$SO" ;;
  esac
  mkdir -p /run/systemd/system/acvs.service.d
  printf '[Service]\nEnvironment=LD_PRELOAD=%s\n' "$CUR" > /run/systemd/system/acvs.service.d/95-spectro-overlay.conf
  sync
  systemctl daemon-reload
  systemctl start acvs
  echo "installed, MPC restarted"
  # wait for MPC to come back with the add-in, then open the browser
  I=0
  while [ $I -lt 60 ]; do
    PCT=$((I*100/20)); [ $PCT -gt 95 ] && PCT=95
    /tmp/spectro-helper msg "INITIALIZING... PLEASE WAIT" "MPC restarting... ${PCT}% (${I}s)"
    sleep 2; I=$((I+2))
    P=$(pidof MPC | awk '{print $1}')
    if [ -n "$P" ] && grep -q spectro_overlay /proc/$P/maps 2>/dev/null; then
      /tmp/spectro-helper msg "INITIALIZING... PLEASE WAIT" "MPC restarting... 100% (${I}s)"
      sleep 3; break
    fi
  done
  echo "auto-open after install"
  } >> "$LOG" 2>&1
fi
cp "$BIN" /tmp/spectro-app 2>/dev/null && chmod +x /tmp/spectro-app
rm -f /tmp/spectro-uninstall
/tmp/spectro-app "$DIR" >> "$LOG" 2>&1
if [ -f /tmp/spectro-uninstall ]; then
  {
  echo "=== uninstall $(date) ==="
  rm -f /tmp/spectro-uninstall
  sync; systemctl stop acvs; sleep 1
  /tmp/spectro-helper msg "Uninstalling Spectrogram..." "MPC will restart in a moment."
  rm -f /run/systemd/system/acvs.service.d/95-spectro-overlay.conf
  rm -rf /data/mpc-addins/spectro-overlay
  sync
  systemctl daemon-reload
  systemctl start acvs
  echo "uninstalled, MPC restarted"
  } >> "$LOG" 2>&1
fi
