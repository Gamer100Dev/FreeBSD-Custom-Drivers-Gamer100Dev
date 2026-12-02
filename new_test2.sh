
cat > /root/mocktail-x11-launch.sh <<'EOF'
#!/bin/sh
set -eu

CHROOT="/compat/linux"
CHROOT_USER="gamer"
CHROOT_UID="1001"
CHROOT_GID="0"
MOCKTAIL="/mocktail/build/mocktail"

# X11 host environment
DISPLAY_VALUE="${DISPLAY:-:1}"
XAUTHORITY_VALUE="${XAUTHORITY:-/home/gamer/.Xauthority}"

# Linuxulator runtime directory
RUNTIME_DIR="/var/run/xdg/gamer"

echo "[Mocktail] Preparing X11 Linuxulator environment..."

# Ensure runtime directory exists on host
mkdir -p "$RUNTIME_DIR"
chown "$CHROOT_UID:$CHROOT_GID" "$RUNTIME_DIR"
chmod 700 "$RUNTIME_DIR"

# Verify X11 socket
if [ ! -S "/tmp/.X11-unix/X${DISPLAY_VALUE##*:}" ]; then
    echo "[Warning] X11 socket not found for display $DISPLAY_VALUE"
fi

# Launch inside Fedora chroot
exec chroot "$CHROOT" /usr/sbin/chroot --userspec="${CHROOT_UID}:${CHROOT_GID}" / "$CHROOT_USER" /bin/bash -c '
    export DISPLAY="'"$DISPLAY_VALUE"'"
    export XAUTHORITY="'"$XAUTHORITY_VALUE"'"
    export XDG_RUNTIME_DIR="/var/run/xdg/gamer"
    export XDG_SESSION_TYPE="x11"
    export XDG_CURRENT_DESKTOP="KDE"
    export XDG_SESSION_DESKTOP="KDE"

    mkdir -p "$XDG_RUNTIME_DIR"

    echo "[XDG] Runtime: $XDG_RUNTIME_DIR"
    echo "[X11] Display: $DISPLAY"
    echo "[X11] Session: $XDG_SESSION_TYPE"

    exec "'"$MOCKTAIL"'"
'
EOF

chmod +x /root/mocktail-x11-launch.sh
