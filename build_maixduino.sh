#!/bin/bash
#
# Build the Maixduino K210 FMP3 image.
#
# Prerequisites (WSL Ubuntu):
#   - riscv64-unknown-elf-gcc at $HOME/opt/riscv/usr/bin
#   - make, ruby (the cfg generator)
#
# The output is fmp3_k210/build_k210/fmp.bin.
#
set -e

export PATH="$HOME/opt/riscv/usr/bin:$PATH"
export LD_LIBRARY_PATH="$HOME/opt/riscv/usr/lib/x86_64-linux-gnu:$HOME/opt/riscv/usr/lib:$LD_LIBRARY_PATH"
export RUBYLIB="$HOME/opt/riscv/usr/lib/ruby/3.2.0:$HOME/opt/riscv/usr/lib/x86_64-linux-gnu/ruby/3.2.0"

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
cd "$SCRIPT_DIR/fmp3_k210/build_k210"
mkdir -p objs

make -j4
make fmp.bin
sha256sum fmp.bin
ls -l fmp.bin
