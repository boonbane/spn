if(SPN_HOST_TOOLS)
  add_executable(embed IMPORTED GLOBAL)
  set_target_properties(embed PROPERTIES IMPORTED_LOCATION ${SPN_HOST_TOOLS}/embed)
  add_executable(jtd_gen IMPORTED GLOBAL)
  set_target_properties(jtd_gen PROPERTIES IMPORTED_LOCATION ${SPN_HOST_TOOLS}/jtd_gen)
else()
  add_executable(embed embed.c)
  set_target_properties(embed PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
  target_include_directories(embed PRIVATE ${STORE}/include ${UTIL})
  target_link_libraries(embed PRIVATE m)
  add_dependencies(embed headers)

  add_executable(jtd_gen gen/main.c gen/run.c gen/lower.c gen/bind.c gen/union.c gen/abi.c gen/data.c jtd.c)
  set_target_properties(jtd_gen PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
  target_include_directories(jtd_gen PRIVATE
    ${STORE}/include
    ${UTIL}
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/gen
  )
  target_link_libraries(jtd_gen PRIVATE yyjson m)
  add_dependencies(jtd_gen headers)

  add_executable(installer_render install/main.c install/render.c)
  set_target_properties(installer_render PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${STORE}/bin)
  target_include_directories(installer_render PRIVATE
    ${STORE}/include
    ${UTIL}
    ${CMAKE_CURRENT_SOURCE_DIR}/install
  )
  target_link_libraries(installer_render PRIVATE m)
  add_dependencies(installer_render headers)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
  set(EMBED_FORMAT coff)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
  set(EMBED_FORMAT macho)
else()
  set(EMBED_FORMAT elf)
endif()
string(REGEX MATCH "^[^-]+" EMBED_ARCH ${TRIPLE})

file(GLOB SPN_INIT_TEMPLATES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/assets/init/*)
file(GLOB SPN_DOCS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/docs/content/*)
file(GLOB_RECURSE SPN_EXAMPLES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/example/*)
add_custom_command(
  OUTPUT ${EMBED_OBJ} ${EMBED_HDR}
  COMMAND $<TARGET_FILE:embed>
    --header ${EMBED_HDR}
    --format ${EMBED_FORMAT}
    --arch ${EMBED_ARCH}
    --exclude "examples/**/{build,.cache,generated,spn.lock,compile_commands.json,imgui.ini,*.png}"
    ${EMBED_OBJ}
    ${CMAKE_SOURCE_DIR}/include/spn.h=include/spn.h
    ${CMAKE_SOURCE_DIR}/include/spn/guest.h=include/spn/guest.h
    ${GEN_DIR}/errors.guest.h=include/spn/err.h
    ${CMAKE_SOURCE_DIR}/source/core/toolchain/toolchains.toml=toolchains.toml
    ${CMAKE_SOURCE_DIR}/assets/zig/stub.c=zig/stub.c
    ${CMAKE_SOURCE_DIR}/assets/init=init
    ${CMAKE_SOURCE_DIR}/docs/content=docs
    ${CMAKE_SOURCE_DIR}/example=examples
  DEPENDS embed ${CMAKE_SOURCE_DIR}/include/spn.h ${CMAKE_SOURCE_DIR}/include/spn/guest.h ${GEN_DIR}/errors.guest.h ${CMAKE_SOURCE_DIR}/source/core/toolchain/toolchains.toml ${CMAKE_SOURCE_DIR}/assets/zig/stub.c ${SPN_INIT_TEMPLATES} ${SPN_DOCS} ${SPN_EXAMPLES}
  COMMENT "spn.embed.o"
  VERBATIM)
add_custom_target(spn_embed ALL DEPENDS ${EMBED_OBJ} ${EMBED_HDR})

add_executable(toolchain toolchain.c)
set_target_properties(toolchain PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${STORE}/bin)
target_include_directories(toolchain PRIVATE ${STORE}/include ${UTIL})
target_link_libraries(toolchain PRIVATE m)
add_dependencies(toolchain headers)

set(SCHEMA_DIR ${CMAKE_SOURCE_DIR}/source/core/codegen/schema)
set(INCLUDE_DIR ${GEN_INCLUDE}/spn)
set(GEN_FILES
  ${GEN_DIR}/cdb_fragment.gen.h
  ${GEN_DIR}/cdb_fragment.gen.c
  ${GEN_DIR}/cdb_fragment.jtd.json
  ${GEN_DIR}/common.gen.h
  ${GEN_DIR}/config.gen.h
  ${GEN_DIR}/config.gen.c
  ${GEN_DIR}/config.jtd.json
  ${GEN_DIR}/index_marker.gen.h
  ${GEN_DIR}/index_marker.gen.c
  ${GEN_DIR}/index_marker.jtd.json
  ${GEN_DIR}/lock.gen.h
  ${GEN_DIR}/lock.gen.c
  ${GEN_DIR}/lock.jtd.json
  ${GEN_DIR}/manifest.gen.h
  ${GEN_DIR}/manifest.gen.c
  ${GEN_DIR}/manifest.jtd.json
  ${GEN_DIR}/release.gen.h
  ${GEN_DIR}/release.gen.c
  ${GEN_DIR}/release.jtd.json
  ${GEN_DIR}/source_deps.gen.h
  ${GEN_DIR}/source_deps.gen.c
  ${GEN_DIR}/source_deps.jtd.json
  ${GEN_DIR}/abi.gen.c
  ${INCLUDE_DIR}/err.h
  ${INCLUDE_DIR}/errors.h
  ${GEN_DIR}/errors.gen.c
  ${GEN_DIR}/errors.guest.h
  ${INCLUDE_DIR}/events.h
  ${GEN_DIR}/events.gen.c)
file(GLOB JTD_GEN_SCHEMAS CONFIGURE_DEPENDS ${SCHEMA_DIR}/*.json)
file(GLOB_RECURSE JTD_GEN_TEMPLATES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/gen/templates/*.tmpl)
add_custom_command(
  OUTPUT ${GEN_FILES}
  COMMAND ${CMAKE_COMMAND} -E make_directory ${GEN_DIR} ${INCLUDE_DIR}
  COMMAND $<TARGET_FILE:jtd_gen>
    ${SCHEMA_DIR}
    ${GEN_DIR}
    ${INCLUDE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/gen/templates
  DEPENDS jtd_gen ${JTD_GEN_SCHEMAS} ${JTD_GEN_TEMPLATES}
  COMMENT "codegen: gen/core/*.gen.{h,c}, gen/include/spn/{err,errors,events}.h"
  VERBATIM)
add_custom_target(spn_codegen_gen ALL DEPENDS ${GEN_FILES})
add_dependencies(spn_embed spn_codegen_gen)

file(GLOB_RECURSE TEST_CORE_FILES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/test/core/* ${CMAKE_SOURCE_DIR}/tools/install/*)
add_custom_command(
  OUTPUT ${CORE_EMBED_OBJ} ${CORE_EMBED_HDR}
  COMMAND $<TARGET_FILE:embed>
    --header ${CORE_EMBED_HDR}
    --format ${EMBED_FORMAT}
    --arch ${EMBED_ARCH}
    ${CORE_EMBED_OBJ}
    ${GEN_DIR}/config.jtd.json=schema/config.jtd.json
    ${GEN_DIR}/manifest.jtd.json=schema/manifest.jtd.json
    ${GEN_DIR}/release.jtd.json=schema/release.jtd.json
    ${CMAKE_SOURCE_DIR}/test/core=test/core
    ${CMAKE_SOURCE_DIR}/tools/install=tools/install
    ${CMAKE_SOURCE_DIR}/source/core/toolchain/toolchains.toml=source/core/toolchain/toolchains.toml
    ${CMAKE_SOURCE_DIR}/spn.toml=spn.toml
  DEPENDS embed ${GEN_DIR}/config.jtd.json ${GEN_DIR}/manifest.jtd.json ${GEN_DIR}/release.jtd.json ${TEST_CORE_FILES} ${CMAKE_SOURCE_DIR}/spn.toml
  COMMENT "core.embed.o"
  VERBATIM)
add_custom_target(core_embed ALL DEPENDS ${CORE_EMBED_OBJ} ${CORE_EMBED_HDR})
add_dependencies(core_embed spn_codegen_gen)

function(spn_test_embed name)
  cmake_parse_arguments(PARSE_ARGV 1 embed "" "EXCLUDE" "")
  set(exclude "")
  if(embed_EXCLUDE)
    set(exclude --exclude ${embed_EXCLUDE})
  endif()
  set(args "")
  set(deps "")
  foreach(path ${embed_UNPARSED_ARGUMENTS})
    list(APPEND args ${CMAKE_SOURCE_DIR}/${path}=${path})
    if(IS_DIRECTORY ${CMAKE_SOURCE_DIR}/${path})
      file(GLOB_RECURSE files CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/${path}/*)
      list(APPEND deps ${files})
    else()
      list(APPEND deps ${CMAKE_SOURCE_DIR}/${path})
    endif()
  endforeach()
  add_custom_command(
    OUTPUT ${TEST_GEN_DIR}/${name}.embed.o ${TEST_GEN_DIR}/${name}.embed.h
    COMMAND $<TARGET_FILE:embed>
      --header ${TEST_GEN_DIR}/${name}.embed.h
      --format ${EMBED_FORMAT}
      --arch ${EMBED_ARCH}
      ${exclude}
      ${TEST_GEN_DIR}/${name}.embed.o
      ${args}
    DEPENDS embed ${deps}
    COMMENT "${name}.embed.o"
    VERBATIM)
  add_custom_target(${name}_embed ALL DEPENDS ${TEST_GEN_DIR}/${name}.embed.o ${TEST_GEN_DIR}/${name}.embed.h)
endfunction()

spn_test_embed(resolver
  test/core/resolver/fixtures
  test/core/resolver/goldens)
spn_test_embed(integration
  EXCLUDE "example/**/{build,spn.lock,compile_commands.json}"
  test/integration/fixtures
  example/kernel
  example/nolibc
  include/spn.h
  include/spn/core.h
  test/tools/lanes.toml
  source/core/toolchain/toolchains.toml)
spn_test_embed(render
  test/render/fixtures
  include/spn.h
  include/spn/core.h
  test/tools/lanes.toml
  source/core/toolchain/toolchains.toml)

set(TEST_SCHEMA_DIR ${CMAKE_SOURCE_DIR}/test/tools/schema)
set(TEST_GEN_FILES
  ${TEST_GEN_DIR}/fuzz.gen.h
  ${TEST_GEN_DIR}/fuzz.gen.c
  ${TEST_GEN_DIR}/fuzz.jtd.json
  ${TEST_GEN_DIR}/probe.gen.h
  ${TEST_GEN_DIR}/probe.gen.c
  ${TEST_GEN_DIR}/probe.jtd.json
  ${TEST_GEN_DIR}/resolve.gen.h
  ${TEST_GEN_DIR}/resolve.gen.c
  ${TEST_GEN_DIR}/resolve.jtd.json)
file(GLOB JTD_TEST_GEN_SCHEMAS CONFIGURE_DEPENDS ${TEST_SCHEMA_DIR}/*.json)
add_custom_command(
  OUTPUT ${TEST_GEN_FILES}
  COMMAND ${CMAKE_COMMAND} -E make_directory ${TEST_GEN_DIR} ${INCLUDE_DIR}
  COMMAND $<TARGET_FILE:jtd_gen>
    --common ${SCHEMA_DIR}
    ${TEST_SCHEMA_DIR}
    ${TEST_GEN_DIR}
    ${INCLUDE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/gen/templates
  DEPENDS jtd_gen ${SCHEMA_DIR}/common.jtd.json ${JTD_TEST_GEN_SCHEMAS} ${JTD_GEN_TEMPLATES}
  COMMENT "codegen: gen/test/*.gen.{h,c}"
  VERBATIM)
add_custom_target(spn_codegen_test_gen ALL DEPENDS ${TEST_GEN_FILES})
