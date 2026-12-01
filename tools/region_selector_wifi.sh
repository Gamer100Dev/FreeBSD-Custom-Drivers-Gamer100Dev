#!/bin/sh
#
# Persist and optionally apply the regulatory country for a FreeBSD wlan
# interface. FreeBSD consumes create_args_wlanN when the VAP is created.
#
set -eu

IFACE=${1:-wlan1}
RC_FILE=/etc/rc.conf

usage()
{
	echo "Usage: $0 [wlan-interface]" >&2
	echo "Example: $0 wlan1" >&2
	exit 2
}

fail()
{
	echo "ERROR: $*" >&2
	exit 1
}

[ "$#" -le 1 ] || usage
[ "$(uname -s)" = "FreeBSD" ] || fail "This tool must run on FreeBSD."
[ "$(id -u)" -eq 0 ] || fail "Run this tool as root (for example: sudo sh $0 wlan1)."
command -v ifconfig >/dev/null 2>&1 || fail "ifconfig was not found."
command -v sysrc >/dev/null 2>&1 || fail "sysrc was not found."
[ -f "$RC_FILE" ] || fail "$RC_FILE does not exist."

case "$IFACE" in
	wlan[0-9]*) ;;
	*) usage ;;
esac
printf '%s\n' "$IFACE" | grep -Eq '^wlan[0-9]+$' || usage
if ! ifconfig "$IFACE" >/dev/null 2>&1; then
	fail "Interface $IFACE does not exist. Load the driver and create its wlan interface first."
fi

CREATE_VAR="create_args_$IFACE"
EXISTING_ARGS=$(sysrc -n "$CREATE_VAR" 2>/dev/null || true)
CURRENT_COUNTRY=$(printf '%s\n' "$EXISTING_ARGS" |
	awk '{ for (i = 1; i < NF; i++) if ($i == "country") { print $(i + 1); exit } }')

COUNTRIES=$(ifconfig "$IFACE" list countries 2>&1) ||
	fail "Could not read the supported country list from $IFACE."
printf '%s\n' "$COUNTRIES"
echo
echo "Choose the country where this computer is physically being used."
echo "Do not select a country based on the router, Wi-Fi name, or phone settings."
if [ -n "$CURRENT_COUNTRY" ]; then
	printf "Country code [%s]: " "$CURRENT_COUNTRY"
else
	printf "Country code (for example, RO): "
fi
IFS= read -r COUNTRY || fail "No country code was entered."
[ -n "$COUNTRY" ] || COUNTRY=$CURRENT_COUNTRY
[ -n "$COUNTRY" ] || fail "A country code is required."
COUNTRY=$(printf '%s' "$COUNTRY" | tr '[:lower:]' '[:upper:]')

case "$COUNTRY" in
	[A-Z0-9][A-Z0-9]) ;;
	*) fail "Country code must be a two-character code shown by ifconfig." ;;
esac
if ! printf '%s\n' "$COUNTRIES" |
	awk -v code="$COUNTRY" '{ for (i = 1; i <= NF; i++) if ($i == code) found = 1 } END { exit !found }'; then
	fail "Country code $COUNTRY is not in $IFACE's supported country list."
fi

echo
printf "Apply $COUNTRY to $IFACE now? This briefly disconnects that interface [Y/n]: "
IFS= read -r APPLY_NOW || APPLY_NOW=
case "$APPLY_NOW" in
	""|y|Y|yes|YES|Yes) APPLY_NOW=YES ;;
	n|N|no|NO|No) APPLY_NOW=NO ;;
	*) fail "Please answer y or n." ;;
esac

if [ "$APPLY_NOW" = "YES" ]; then
	WAS_UP=NO
	if ifconfig "$IFACE" | sed -n '1p' | grep -Eq 'flags=.*<[^>]*UP([,>])'; then
		WAS_UP=YES
		ifconfig "$IFACE" down ||
			fail "Could not bring $IFACE down. No persistent setting was changed."
	fi

	if ! ifconfig "$IFACE" country "$COUNTRY"; then
		if [ "$WAS_UP" = "YES" ]; then
			ifconfig "$IFACE" up || true
		fi
		fail "FreeBSD rejected country $COUNTRY. No persistent setting was changed."
	fi

	if [ "$WAS_UP" = "YES" ]; then
		ifconfig "$IFACE" up ||
			fail "Country was applied, but $IFACE could not be brought back up."
	fi
fi

# Preserve other VAP creation options and replace any older country token.
# create_args_wlanN is a whitespace-separated ifconfig argument list.
NEW_ARGS=$(printf '%s\\n' "$EXISTING_ARGS" |
	sed -E 's/(^|[[:space:]])country[[:space:]]+[[:alnum:]]+/\\1/g' |
	awk '{$1 = $1; print}')
NEW_ARGS="${NEW_ARGS:+$NEW_ARGS }country $COUNTRY"

sysrc "${CREATE_VAR}=${NEW_ARGS}" >/dev/null

echo
echo "Saved: $CREATE_VAR=\"$NEW_ARGS\" in $RC_FILE"
if [ "$APPLY_NOW" = "YES" ]; then
	echo "$IFACE is configured for country $COUNTRY now and at its next creation."
else
	echo "The setting will apply when $IFACE is recreated or the system reboots."
	echo "To apply it now, bring $IFACE down, set its country, and bring it up again."
fi
echo "Verify with: ifconfig $IFACE list chan"
