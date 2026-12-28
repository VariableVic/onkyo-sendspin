#!/bin/bash
# Builds dist/sendspin-onkyo: one static program for the receiver. Needs git, cmake, ninja and zig.
set -e; cd "$(dirname "$0")/.."; ROOT=$PWD; T=$ROOT/toolchain; S=$ROOT/build/sendspin-cpp; B=$ROOT/build/arm; D=$B/_deps
REV=b919bd4453e412822a684ea9dadd7f11a7eb1244
mkdir -p build dist
[ -d $S ] || git clone -q https://github.com/Sendspin/sendspin-cpp $S
git -C $S checkout -q -f $REV; git -C $S apply $ROOT/player/free-running.patch
$T/zcc -O2 -fno-builtin -c $T/kuser_atomics.c -o build/kuser_atomics.o
cmake -G Ninja -S $S -B $B -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=armv5te -DCMAKE_C_COMPILER=$T/zcc -DCMAKE_CXX_COMPILER=$T/zcxx \
  -DCMAKE_AR=$T/zar -DCMAKE_RANLIB=$T/zranlib -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY -DCMAKE_BUILD_TYPE=MinSizeRel -DBUILD_EXAMPLES=OFF \
  -DIXWEBSOCKET_HAVE_BUILTIN_ATOMICS=ON "-DCMAKE_EXE_LINKER_FLAGS=-static $ROOT/build/kuser_atomics.o" -DSENDSPIN_USE_CCACHE=OFF \
  -DSENDSPIN_ENABLE_OPUS=OFF -DSENDSPIN_ENABLE_COLOR=OFF -DSENDSPIN_ENABLE_ARTWORK=OFF -DSENDSPIN_ENABLE_VISUALIZER=OFF -DSENDSPIN_ENABLE_SOURCE=OFF > build/cmake.log
ninja -C $B > build/ninja.log || { tail -30 build/ninja.log; exit 1; }
flags=$(grep -m1 -A12 'build CMakeFiles/sendspin.dir/src/client.cpp' $B/build.ninja | grep -E '^ *(DEFINES|INCLUDES|FLAGS) =' | sed 's/^[^=]*= //' | tr '\n' ' ')
$T/zcxx $flags -std=c++20 -Os -Wall -Wextra -I$S/include -I$S/examples/common -o dist/sendspin-onkyo player/main.cpp $S/examples/common/file_persistence_provider.cpp \
  $B/libsendspin.a $D/ixwebsocket-build/libixwebsocket.a $B/libnoise_c.a $D/micro_flac-build/libmicro_flac.a $D/micro_flac-build/micro-ogg-demuxer/libmicro_ogg_demuxer.a build/kuser_atomics.o -static -s
ls -l dist/sendspin-onkyo
