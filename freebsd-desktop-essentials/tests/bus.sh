set -eu
[ "$(id -u)" != 0 ] || { echo 'Run tests as an unprivileged user'; exit 1; }
./fbsdprofiles --mock &
p=$!
trap 'kill "$p" 2>/dev/null || true' EXIT
sleep .3
./fbsd-powerctl --mock list | grep -q performance
for n in org.freedesktop.UPower.PowerProfiles net.hadess.PowerProfiles;do
 gdbus introspect --session -d "$n" -o "/$(echo "$n"|tr . /)" |grep -q 'aa{sv} Profiles'
done
./checks integration
if ./fbsdprofiles --mock; then exit 1; fi
./fbsd-powerctl --mock restore-defaults
test "$(./fbsd-powerctl --mock get)" = balanced
