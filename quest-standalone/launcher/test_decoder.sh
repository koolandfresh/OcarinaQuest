#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
work=/root/oq-standalone-lab
testdir="$work/decoder-tests"
mkdir -p "$testdir"
jdk=/usr/lib/jvm/java-17-openjdk-amd64
g++ -std=c++17 -O2 -shared -fPIC -I"$jdk/include" -I"$jdk/include/linux" \
    -I/root/triaevum-android-build/dep-cache/zstd-src/lib seed_decoder.cpp \
    -l:libzstd.so.1 -o "$testdir/liboqseed.so"
"$jdk/bin/javac" -d "$testdir" ShaderStream.java ShaderStreamTest.java
python3 -c 'from compression import zstd; import sys; open(sys.argv[1],"wb").write(zstd.compress(b"shader"*65536))' "$work/stream-test.zst"
"$jdk/bin/java" -Djava.library.path="$testdir" -cp "$testdir" org.triaevum.android.ShaderStreamTest "$work"
