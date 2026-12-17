---
title: Zero dependency, single file binary
head: sh
code: deploy.sh
docs: toolchains
order: 2
---
`spn` is a single file static executable with zero dependencies. It can cross compile binaries for Windows, macOS, Linux, WebAssembly, or even bare metal from *any host machine*.

You don't even need a compiler installed! `spn` bundles the excellent Zig toolchain, which supports all of these targets out of the box, and works with the toolchains you already have installed, like MSVC, GCC, Clang, Xcode, MinGW, wasi-sdk, ARM GNU, and more.
