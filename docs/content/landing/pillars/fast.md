---
title: "Demo: Cross-compile cURL"
head: spn.toml
code: fast.toml
docs: building
order: 1
---

This manifest defines a program which makes an HTTP request using cURL and a TLS backend; you can read the [cURL package on GitHub](https://github.com/boonbane/spam/blob/main/curl/spn.toml), along with ~70 of the most common C and C++ libraries.

***

Build everything from source like this:

```sh
spn build
```

Or, cross compile a release build for Linux on ARM:

```sh
spn build --target aarch64-linux-musl --mode release
```

That's it! No CMake, no autoconf, no sysroot, no toolchain files. You don't even need a *compiler* installed. A cold release build takes [just under 2 seconds](https://spader.zone/spn/#bring-your-own-toolchain) for 303 compile and link steps.

Set `tls = false`, build again, and `spn` recompiles libcurl without mbedTLS. Turn TLS back on, and enjoy a fully cached build which finishes in a handful of milliseconds!
