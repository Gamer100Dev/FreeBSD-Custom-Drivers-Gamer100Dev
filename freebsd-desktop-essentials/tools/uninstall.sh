#!/bin/sh
set -eu
case "${1:-}" in fbsdprofiles|aquanet) ;; *) exit 2;;esac
name=$1
[ "$name" != aquanet ] || name=aquanetd
if service "$name" onestatus;then service "$name" onestop;fi
pkg delete "$1"
