#!/bin/sh
# Links the AppImage runtime from runtime.o and the static libraries in the
# current folder, with the link flags of the type2-runtime Makefile. Needs
# Alpine Linux 3.21 with clang, musl-dev and binutils. CI links the runtime of
# each AppImage with this script.
set -eu

clang -static -static-pie -T data_sections.ld -Wl,--gc-sections \
  runtime.o -L. -lsquashfuse -lsquashfuse_ll -lzstd -lz -lfuse3 -lmimalloc \
  -o runtime
strip --strip-debug --strip-unneeded runtime

# The type 2 AppImage magic sits in the ELF identification padding, which
# strip rewrites, so it goes in last.
printf 'AI\002' | dd of=runtime bs=1 count=3 seek=8 conv=notrunc
