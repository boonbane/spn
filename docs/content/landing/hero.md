---
title: spn — a package manager and build tool for C and C++
description: TOML manifests, build scripts written in C, dependencies pinned to exact commits. One static binary replaces make, cmake, conan, and the glue between them.
---
# The missing everything tool for **C** and **C++**

`spn` is a build system, cache, and package manager in a single zero-dependency static binary. Instead of wrapping other build systems, `spn` runs every compile and link in your build, including those of your dependencies.

Write packages in TOML, and get reproducible, sandboxed builds that cross compile for Windows, macOS, Linux, WebAssembly, or even bare metal, from *any host machine*. Use the bundled toolchain, or bring the one you already have.

Install the latest alpha, then [build an example](https://github.com/boonbane/spn/tree/main/example) to get started. [Sign up for the mailing list](/mail) for updates, [join the Discord server](link:discord.public), or [send me an email](link:email).
