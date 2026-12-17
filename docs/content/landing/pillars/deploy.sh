# Cross compile from any host
spn build --target x86_64-windows-gnu
spn build --target aarch64-macos
spn build --target aarch64-linux-musl

# Or, use your own toolchain
spn build --toolchain msvc
spn build --toolchain clang
