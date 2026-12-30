#!/bin/sh
# Copies the XS images from build/xs into the panel, which offers them on its
# "XS firmware" page. Run after `make xs`, then rebuild the panel.
set -e
cd "$(dirname "$0")/.."
OUT=web/public/xs
NRF=seriouspuck-nrf52840-xiao.uf2
RP=seriouspuck-rp2040-bridge.uf2
mkdir -p "$OUT"
cp "build/xs/$NRF" "build/xs/$RP" "$OUT/"
entry() {
	stamp=$(./tools/xs-stamp.py show "$OUT/$1")
	printf '{ "file": "%s", "id": "%s", "time": %s }' "$1" "${stamp% *}" "${stamp#* }"
}
cat > "$OUT/builds.json" <<EOF
{
	"nrf52840": $(entry $NRF),
	"rp2040": $(entry $RP)
}
EOF
cat "$OUT/builds.json"
