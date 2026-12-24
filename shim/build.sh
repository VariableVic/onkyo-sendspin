#!/bin/bash
# usage: shim/build.sh <folder with the receiver's own /lib: uClibc 0.9.29, libgcc_s, libstdc++>
# Needs an arm-linux-gnueabi g++ (CXX). Only links against Onkyo's libraries, nothing of them ends up in avrshim.so.
set -e; U=$(cd "$1" && pwd); cd "$(dirname "$0")"; CXX=${CXX:-arm-linux-gnueabi-g++}; OUT=${OUT:-../dist/avrshim.so}; SRC=${SRC:-avrshim.cpp}
mkdir -p "$(dirname "$OUT")"
$CXX -march=armv5te -mtune=arm926ej-s -mfloat-abi=soft -marm -Os -fPIC -shared -nostdlib -std=gnu++11 -Wall -Wextra \
  -fno-stack-protector -U_FORTIFY_SOURCE -fno-threadsafe-statics -fno-rtti -Wl,--hash-style=sysv -Wl,-z,norelro -Wl,-soname,"$(basename "$OUT")" \
  -o "$OUT" "$SRC" -Wl,--unresolved-symbols=ignore-all $U/libpthread-0.9.29.so $U/libdl-0.9.29.so $U/libuClibc-0.9.29.so $U/libgcc_s.so.1 $U/libstdc++.so.6.0.9
