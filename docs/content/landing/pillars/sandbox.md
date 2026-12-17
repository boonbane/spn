---
title: Reproducible, sandboxed builds
head: build.c
code: sandbox.c
docs: metaprograms
order: 3
---
Build scripts are plain C, not a DSL, and use the same packages your project already uses. `spn` compiles them to WebAssembly and runs them in a sandbox inside your build.

The sandbox sees every file a script reads, so `spn` automatically detects when build scripts need to re-run and caches them just like compilation.

And when you just need to run a Python script so you can build your damn code, it helps with that, too, by compiling native tool executables. Or, compile Python to WASM as a build dependency and make it call your Python script. Yes, you can really do this.
