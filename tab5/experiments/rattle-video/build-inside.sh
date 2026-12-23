#!/bin/sh
set -eu

cd /work
mkdir -p build
cc -O3 -c jpeg_encoder.c -o build/jpeg_encoder.o
swiftc -O bench.swift build/jpeg_encoder.o -ljpeg -o build/bench-swift

R=/opt/rattle/bin/rattle
B=/opt/rattle/toolchain/root/bazel-out/k8-fastbuild/bin/library
name=bench
stem=build/$name
interfaces="--interface $B/core/core.rti --interface $B/access/access.rti --interface $B/alloc/alloc.rti --interface $B/os/os.rti --interface $B/std/std.rti"
layouts="--codegen-interface $B/core/core.rtc --codegen-interface $B/access/access.rtc --codegen-interface $B/alloc/alloc.rtc --codegen-interface $B/os/os.rtc --codegen-interface $B/std/std.rtc"
exports="$B/core/core.rtg $B/access/access.rtg $B/alloc/alloc.rtg $B/os/os.rtg $B/std/std.rtg $B/heap/heap.rtg $B/global/global.rtg"
objects="$B/core/core.rto $B/os/os.rto $B/access/access.rto $B/heap/heap.rto $B/global/global.rto $B/alloc/alloc.rto $B/std/std.rto $stem.rto"

$R bodies --crate-name $name --output $stem.rtb $interfaces $layouts --export-output $stem.rtg main.rt
$R object -O3 --crate-name $name --output $stem.rto $interfaces $layouts $stem.rtb $exports
$R imports --crate-name $name --output build/imports.o $objects
cc build/imports.o build/jpeg_encoder.o -o build/image -ljpeg
$R link --unproved --crate-name $name --output build/bench-rattle --image build/image $objects
chmod +x build/bench-rattle
