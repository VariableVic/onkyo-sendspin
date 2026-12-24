#!/bin/bash
# Puts the start script and an installer that knows all checksums next to the two programs in dist/.
cd "$(dirname "$0")" || exit 1
for f in avrshim.so sendspin-onkyo; do [ -f ../dist/$f ] || { echo "dist/$f is missing: build it first"; exit 1; }; done
cp sendspin.init ../dist/ && cd ../dist || exit 1
sum() { if command -v md5sum >/dev/null; then md5sum "$1" | cut -d' ' -f1; else md5 -q "$1"; fi; }
{ sed '/^@SUMS@$/,$d' ../install/install.in
  for f in avrshim.so sendspin-onkyo sendspin.init; do echo "$(sum $f)  $f"; done
  sed '1,/^@SUMS@$/d' ../install/install.in; } > install.sh
sh -n install.sh && echo "dist/install.sh ready"
