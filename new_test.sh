
cat > /usr/local/bin/mocktail-xdg-fix.sh <<'EOF'
#!/usr/bin/env bash
set -Eeuo pipefail

# User runtime configuration
USER_NAME="${USER:-$(id -un)}"
USER_ID="$(id -u)"

# Preserve existing KDE/Wayland configuration
export XDG_RUNTIME_DIR="/var/run/xdg/${USER_NAME}"

# Create runtime directory
mkdir -p "$XDG_RUNTIME_DIR"

# Set permissions
chmod 700 "$XDG_RUNTIME_DIR"

# Verify ownership
if [[ "$(stat -c '%u' "$XDG_RUNTIME_DIR")" != "$USER_ID" ]]; then
    echo "[XDG] Runtime directory is not owned by UID $USER_ID."
    echo "[XDG] Run this script as the intended desktop user."
    exit 1
fi

# Export desktop environment paths
export XDG_SESSION_TYPE="${XDG_SESSION_TYPE:-wayland}"
export XDG_CURRENT_DESKTOP="${XDG_CURRENT_DESKTOP:-KDE}"
export XDG_SESSION_DESKTOP="${XDG_SESSION_DESKTOP:-KDE}"

# Preserve existing display variables
export DISPLAY="${DISPLAY:-:1}"
export WAYLAND_DISPLAY="${WAYLAND_DISPLAY:-wayland-0}"

echo "[XDG] Runtime directory: $XDG_RUNTIME_DIR"
echo "[XDG] UID: $USER_ID"
echo "[XDG] Display: $DISPLAY"
echo "[XDG] Wayland: $WAYLAND_DISPLAY"

# Launch Mocktail
if [[ $# -eq 0 ]]; then
    echo "Usage: mocktail-xdg-fix.sh /path/to/mocktail [arguments...]"
    exit 1
fi

exec "$@"
EOF

chmod +x /usr/local/bin/mocktail-xdg-fix.sh
