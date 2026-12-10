set(SPN_CORE_SOURCES
  core/api/core.c
  core/core/core.c
  util/cpu/cpu.c
  core/api/node/node.c
  core/project/project.c
  core/host/host.c
  core/codegen/codegen.c
  core/toml/loader.c
  core/codegen/json.c
  core/codegen/lower.c
  core/codegen/toolchain.c
  core/codegen/options.c
  core/codegen/when.c
  core/compiler/coff.c
  core/compiler/driver.c
  core/compiler/exports.c
  core/compiler/gnu.c
  core/compiler/msvc.c
  core/compiler/occ.c
  core/compiler/rsp.c
  core/compiler/stdinc.c
  core/compiler/toc.c
  core/ctx/ctx.c
  core/ctx/init.c
  core/dag/dag.c
  core/dag/store.c
  core/dag/run.c
  core/dag/glob.c
  core/dag/stamp.c
  core/dag/sweep.c
  core/external/wasm/wasi.c
  core/enum/enum.c
  core/error/error.c
  core/error/json.c
  core/event/event.c
  core/external/cc.c
  core/external/git.c
  core/external/git_cli.c
  core/external/http.c
  core/external/gzip.c
  core/external/net.c
  core/external/obj.c
  core/external/tom.c
  core/external/toml.c
  core/external/xz.c
  core/external/zig.c
  core/external/zip.c
  core/external/wasm/abi.c
  core/external/wasm/guest.c
  core/external/wasm/wasm.c
  core/git/cache.c
  core/git/key.c
  core/git/url.c
  core/git/patch.c
  core/git/remote.c
  core/index/cache.c
  core/index/dir.c
  core/index/release.c
  core/index/index.c
  core/index/jsonl.c
  core/index/marker.c
  core/index/json.c
  core/index/publish.c
  core/index/tip.c
  core/intern/context.c
  core/intern/intern.c
  core/lock/lock.c
  util/lazy/lazy.c
  core/graph/build.c
  core/graph/compile_commands.c
  core/graph/dag.c
  core/graph/nodes/announce.c
  core/graph/nodes/archive.c
  core/graph/nodes/embed.c
  core/graph/nodes/exports.c
  core/graph/nodes/libc.c
  core/graph/nodes/link.c
  core/graph/nodes/object.c
  core/graph/nodes/rsp.c
  core/graph/nodes/stdinc.c
  core/graph/nodes/publish.c
  core/graph/nodes/user.c
  core/graph/nodes/warm.c
  core/model/resolve.c
  core/model/sync.c
  core/op/add.c
  core/op/build.c
  core/op/clean.c
  core/op/env.c
  core/op/index.c
  core/op/op.c
  core/op/path.c
  core/op/update.c
  core/op/test.c
  core/op/scaffold.c
  core/op/publish.c
  core/paths/paths.c
  core/options/options.c
  core/pkg/pkg.c
  core/profile/profile.c
  core/reflect/json.c
  core/resolve/resolve.c
  core/semver/compare.c
  core/semver/convert.c
  core/semver/parser.c
  core/graph/invocation.c
  core/session/options.c
  core/stage/stage.c
  core/session/session.c
  core/hash/digest/digest.c
  core/hash/sha256/sha256.c
  util/coff/coff.c
  util/fs/fs.c
  util/glob/glob.c
  util/io/io.c
  util/macho/macho.c
  util/os/os.c
  util/queue/queue.c
  util/sp/sp.c
  util/sp/sp_cli.c
  util/sp_elf/sp_elf.c
  util/sp_wasm/sp_wasm.c
  util/sp/sp_glob.c
  util/sp/sp_msvc.c
  util/sp/sp_math.c
  util/sp_template/sp_template.c
  util/str/str.c
  util/tar/tar.c
  util/array/array.c
  util/mem/mem.c
  util/hash_table/hash_table.c
  core/target/mutate.c
  core/target/select.c
  util/thread_pool/thread_pool.c
  core/toml/edit.c
  core/pkg/load.c
  core/toolchain/catalog.c
  core/toolchain/linker.c
  core/toolchain/msvc.c
  core/toolchain/probe.c
  core/toolchain/search.c
  core/toolchain/provision.c
  core/toolchain/select.c
  core/toolchain/toolchain.c
  core/toolchain/unpack.c
  core/toolchain/sdk.c
  core/toolchain/libc.c
  core/triple/triple.c
  core/elf/elf.c
  core/unit/fingerprint.c
  core/unit/closure/closure.c
  core/unit/pkg.c
  core/unit/plan.c
  core/when/when.c
)

set(SPN_CLI_SOURCES
  cli/commands/add.c
  cli/commands/build.c
  cli/commands/clean.c
  cli/commands/env.c
  cli/commands/commands.c
  cli/commands/docs.c
  cli/commands/index.c
  cli/commands/init.c
  cli/commands/path.c
  cli/commands/profile.c
  cli/commands/publish.c
  cli/commands/self.c
  cli/commands/test.c
  cli/commands/update.c
  cli/host/host.c
  cli/main.c
  cli/install/install.c
  cli/install/plan.c
  cli/sp/prompt.c
  cli/tui/tui.c
)

add_library(spn_version STATIC util/version/version.c)
target_include_directories(spn_version PRIVATE ${UTIL} ${STORE}/include)
add_dependencies(spn_version headers)
if(SPN_STAMP_DEFS)
  target_compile_definitions(spn_version PRIVATE ${SPN_STAMP_DEFS})
endif()

# Everything but the CLI. Test binaries link this instead of recompiling the
# sources they need; the archive only pulls in the objects they reference.
add_library(spn_core STATIC ${SPN_CORE_SOURCES}
  ${GEN_DIR}/cdb_fragment.gen.c
  ${GEN_DIR}/config.gen.c
  ${GEN_DIR}/errors.gen.c
  ${GEN_DIR}/events.gen.c
  ${GEN_DIR}/index_marker.gen.c
  ${GEN_DIR}/lock.gen.c
  ${GEN_DIR}/manifest.gen.c
  ${GEN_DIR}/release.gen.c
  ${GEN_DIR}/source_deps.gen.c
  ${GEN_DIR}/abi.gen.c
)
target_include_directories(spn_core PUBLIC
  ${SRC}
  ${UTIL}
  ${SRC}/external
  ${CMAKE_SOURCE_DIR}/include
  ${GEN_INCLUDE}
  ${GEN_DIR}
  ${STORE}/include
)
target_link_libraries(spn_core PUBLIC m vmlib yyjson blake3 git2 curl lzma z minizip spn_version)
add_dependencies(spn_core headers spn_embed spn_codegen_gen)

add_executable(spn ${SPN_CLI_SOURCES})
target_include_directories(spn PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/cli)
target_link_libraries(spn PRIVATE spn_core)
if(WIN32)
  # cli/install/install.c touches HKCU\Environment and WM_SETTINGCHANGE
  target_link_libraries(spn PRIVATE advapi32 user32 shell32)
endif()
# vmlib carries C++ objects (WAMR Fast JIT: asmjit + x86_64 codegen). spn's own
# sources are all C, so CMake would link with the C driver and miss the C++
# runtime; force the C++ driver (zig c++) to pull it in.
set_target_properties(spn PROPERTIES LINKER_LANGUAGE CXX)
add_dependencies(spn spn_embed)

set_source_files_properties(${EMBED_OBJ} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
target_sources(spn PRIVATE ${EMBED_OBJ})
