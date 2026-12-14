#include "compiler/driver.h"
#include "compiler/occ.h"
#include "compiler/push.h"

#include "enum/enum.h"
#include "spn/core.h"
#include "toolchain/linker.h"
#include "toolchain/sdk.h"
#include "toolchain/toolchain.h"
#include "macro/macro.h"
#include "paths/paths.h"
#include "profile/types.h"
#include "triple/triple.h"

static void push_flag(sp_mem_t mem, si_da(sp_str_t)* flags, sp_str_t flag) {
  if (!sp_str_empty(flag)) {
    si_da_push(mem, *flags, flag);
  }
}

static sp_str_t render_define(sp_mem_t mem, sp_str_t value) {
  return sp_fmt(mem, "-D{}", sp_fmt_str(value)).value;
}

static sp_str_t render_define_c(sp_mem_t mem, const c8* value) {
  return render_define(mem, sp_cstr_as_str(value));
}

static sp_str_t opt_switch(spn_opt_level_t level) {
  switch (level) {
    case SPN_OPT_LEVEL_0: return sp_str_lit("-O0");
    case SPN_OPT_LEVEL_1: return sp_str_lit("-O1");
    case SPN_OPT_LEVEL_2: return sp_str_lit("-O2");
    case SPN_OPT_LEVEL_3: return sp_str_lit("-O3");
    case SPN_OPT_LEVEL_S: return sp_str_lit("-Os");
    case SPN_OPT_LEVEL_Z: return sp_str_lit("-Oz");
    case SPN_OPT_LEVEL_NONE: return sp_str_lit("");
  }
  SP_UNREACHABLE_RETURN(sp_str_lit(""));
}

static sp_str_t c_standard_to_flag(spn_c_standard_t standard) {
  switch (standard) {
    case SPN_C89: return sp_str_lit("-std=c89");
    case SPN_C99: return sp_str_lit("-std=c99");
    case SPN_C11: return sp_str_lit("-std=c11");
    case SPN_GNU89: return sp_str_lit("-std=gnu89");
    case SPN_GNU99: return sp_str_lit("-std=gnu99");
    case SPN_GNU11: return sp_str_lit("-std=gnu11");
    case SPN_C_STANDARD_NONE: return sp_str_lit("-std=c99");
  }
  SP_UNREACHABLE_RETURN(sp_str_lit(""));
}

static sp_str_t cxx_standard_to_flag(spn_cxx_standard_t standard) {
  switch (standard) {
    case SPN_CXX11: return sp_str_lit("-std=c++11");
    case SPN_CXX14: return sp_str_lit("-std=c++14");
    case SPN_CXX17: return sp_str_lit("-std=c++17");
    case SPN_CXX20: return sp_str_lit("-std=c++20");
    case SPN_CXX23: return sp_str_lit("-std=c++23");
    case SPN_CXX_STANDARD_NONE: return sp_str_lit("-std=c++17");
  }
  SP_UNREACHABLE_RETURN(sp_str_lit(""));
}

static bool is_os_version_present(spn_os_version_t version) {
  return version.major || version.minor;
}

// clang writes CodeView for the msvc abi and DWARF for mingw; zig writes
// CodeView for every Windows target. Only CodeView records the command line
// and object name, and only clang 15 and later knows the flag that drops them
static sp_str_t render_target(sp_mem_t mem, const spn_cc_t* toolchain, spn_triple_t triple, spn_os_version_t min_os) {
  switch (triple.os) {
    case SPN_OS_MACOS: {
      triple.abi = SPN_ABI_NONE;
      sp_str_t target = spn_triple_to_str(mem, triple);
      if (spn_cc_has(toolchain, SPN_CC_CAP_TRIPLE_MIN_OS) && is_os_version_present(min_os)) {
        return sp_fmt(mem, "{}.{}.{}", sp_fmt_str(target), sp_fmt_uint(min_os.major), sp_fmt_uint(min_os.minor)).value;
      }
      return target;
    }
    case SPN_OS_WASI: {
      return sp_str_lit("wasm32-wasi");
    }
    case SPN_OS_FREESTANDING: {
      if (!spn_cc_has(toolchain, SPN_CC_CAP_LLVM_TRIPLE)) {
        return spn_triple_to_str(mem, triple);
      }
      if (triple.arch == SPN_ARCH_WASM32) {
        return sp_str_lit("wasm32-unknown-unknown");
      }
      return sp_fmt(mem, "{}-none-elf", sp_fmt_str(spn_arch_to_str(triple.arch))).value;
    }
    case SPN_OS_LINUX:
    case SPN_OS_WINDOWS:
    case SPN_OS_NONE: return spn_triple_to_str(mem, triple);
  }
  SP_UNREACHABLE_RETURN(sp_str_lit(""));
}

static void render_flags(sp_mem_t mem, const spn_cc_t* toolchain, const spn_profile_info_t* profile, spn_cc_flags_t* flags) {
  if (profile->target.abi == SPN_ABI_MSVC && spn_cc_has(toolchain, SPN_CC_CAP_CLANG_FRONTEND)) {
    switch (profile->linking.runtime) {
      case SPN_RUNTIME_SHARED: {
        si_da_push(mem, flags->compile, sp_str_lit("-fms-runtime-lib=dll"));
        si_da_push(mem, flags->link, sp_str_lit("-fms-runtime-lib=dll"));
        if (spn_cc_has(toolchain, SPN_CC_CAP_LINK_MODE_CRT)) {
          si_da_push(mem, flags->link, sp_str_lit("-dynamic"));
        }
        break;
      }
      case SPN_RUNTIME_STATIC: {
        si_da_push(mem, flags->compile, sp_str_lit("-fms-runtime-lib=static"));
        si_da_push(mem, flags->link, sp_str_lit("-fms-runtime-lib=static"));
        break;
      }
      case SPN_RUNTIME_NONE: {
        sp_unreachable_case();
      }
    }
    si_da_push(mem, flags->compile, sp_str_lit("-mno-incremental-linker-compatible"));
  }
  if (profile->mode == SPN_MODE_DEBUG) {
    si_da_push(mem, flags->compile, sp_str_lit("-g"));
    if (spn_cc_has(toolchain, SPN_CC_CAP_CLANG_FRONTEND)) {
      si_da_push(mem, flags->compile, sp_str_lit("-ffile-compilation-dir=."));
    } else {
      si_da_push(mem, flags->compile, sp_str_lit("-gno-record-gcc-switches"));
    }
  }
  push_flag(mem, &flags->compile, opt_switch(profile->opt));
  if (profile->mode == SPN_MODE_RELEASE) {
    si_da_push(mem, flags->compile, render_define_c(mem, "NDEBUG"));
  }
  if (profile->sanitizers) {
    sp_str_t sanitizer = sp_fmt(mem, "-fsanitize={}", sp_fmt_str(spn_sanitizer_set_to_str(mem, profile->sanitizers))).value;
    si_da_push(mem, flags->compile, sanitizer);
    si_da_push(mem, flags->link, sanitizer);
    si_da_push(mem, flags->compile, sp_str_lit("-fno-sanitize-recover=all"));
    si_da_push(mem, flags->compile, sp_str_lit("-fno-omit-frame-pointer"));
  }
  if (profile->target.abi == SPN_ABI_BARE) {
    si_da_push(mem, flags->compile, sp_str_lit("-ffreestanding"));
    si_da_push(mem, flags->compile, sp_str_lit("-fno-stack-protector"));
    if (spn_cc_has(toolchain, SPN_CC_CAP_DEFAULT_UBSAN)) {
      si_da_push(mem, flags->compile, sp_str_lit("-fno-sanitize=undefined"));
    }
    if (spn_triple_object_format(profile->target) == SPN_OBJ_WASM) {
      si_da_push(mem, flags->link, sp_str_lit("-nostdlib"));
    }
    else if (spn_cc_has(toolchain, SPN_CC_CAP_NOLIBC)) {
      si_da_push(mem, flags->link, sp_str_lit("-nostartfiles"));
      si_da_push(mem, flags->link, sp_str_lit("-nolibc"));
    }
    else {
      si_da_push(mem, flags->link, sp_str_lit("-nostdlib"));
      si_da_push(mem, flags->libs, sp_str_lit("-lgcc"));
    }
  }
}

static void add_sdk_root(sp_mem_t mem, const spn_sdk_t* sdk, spn_invocation_t* invocation) {
  switch (sdk->kind) {
    case SPN_SDK_NONE:
    case SPN_SDK_HOST:
    case SPN_SDK_MSVC: {
      break;
    }
    case SPN_SDK_SYSROOT: {
      spn_cc_push_glued(mem, invocation, "--sysroot=", sdk->root);
      break;
    }
    case SPN_SDK_MACOS: {
      spn_cc_push_c(mem, invocation, "-isysroot");
      spn_cc_push_path(mem, invocation, sdk->macos.root);
      break;
    }
  }
}

static void add_sdk_compile(sp_mem_t mem, const spn_profile_info_t* profile, spn_invocation_t* invocation) {
  if (profile->libc.some) {
    spn_cc_push_search(mem, invocation, "-isystem", profile->libc.value.search.include);
    return;
  }
  const spn_sdk_t* sdk = &profile->sdk;
  add_sdk_root(mem, sdk, invocation);
  if (sdk->kind == SPN_SDK_MSVC) {
    spn_cc_push_c(mem, invocation, "-nostdlibinc");
    spn_cc_push_search(mem, invocation, "-idirafter", spn_msvc_include_dirs(&sdk->msvc));
  }
}

static void add_sdk_link(sp_mem_t mem, const spn_profile_info_t* profile, spn_invocation_t* base, spn_invocation_t* tail) {
  if (profile->libc.some) {
    const spn_libc_t* libc = &profile->libc.value;
    spn_cc_push_search(mem, tail, "-L", libc->search.lib);
    if (!spn_path_empty(libc->frameworks)) {
      spn_cc_push_c(mem, tail, "-F");
      spn_cc_push_path(mem, tail, libc->frameworks);
    }
    return;
  }
  const spn_sdk_t* sdk = &profile->sdk;
  add_sdk_root(mem, sdk, tail);
  if (sdk->kind == SPN_SDK_MSVC) {
    spn_dir_list_t lib = spn_msvc_lib_dirs(&sdk->msvc);
    spn_cc_push_env_paths(mem, base, SPN_ENV_LIB, lib.items, lib.count);
  }
}

static void add_cache(sp_mem_t mem, const spn_cc_t* toolchain, spn_invocation_t* invocation) {
  if (spn_path_empty(toolchain->cache)) {
    return;
  }
  spn_cc_push_env(mem, invocation, SPN_ENV_ZIG_GLOBAL_CACHE_DIR, spn_arg_path(toolchain->cache));
  spn_cc_push_env(mem, invocation, SPN_ENV_ZIG_LOCAL_CACHE_DIR, spn_arg_path(toolchain->cache));
}

static void add_launcher(sp_mem_t mem, const spn_cc_t* toolchain, const spn_profile_info_t* profile, spn_lang_t lang, spn_os_version_t min_os, spn_invocation_t* invocation) {
  add_cache(mem, toolchain, invocation);
  spn_toolchain_launcher_t launcher = spn_cc_launcher(mem, toolchain, profile, lang);
  invocation->program = launcher.program;
  spn_cc_push_strs(mem, invocation, launcher.args);
  if (!spn_cc_has(toolchain, SPN_CC_CAP_TARGET_TRIPLE)) {
    return;
  }
  if (profile->sdk.kind == SPN_SDK_HOST && sp_str_empty(profile->spelling)) {
    return;
  }
  sp_str_t target = sp_str_empty(profile->spelling) ? render_target(mem, toolchain, profile->target, min_os) : profile->spelling;
  if (!sp_str_empty(target)) {
    spn_cc_push_fmt(mem, invocation, "--target={}", sp_fmt_str(target));
  }
}

static void add_min_os(sp_mem_t mem, const spn_cc_t* toolchain, spn_os_version_t min_os, spn_invocation_t* invocation) {
  if (!is_os_version_present(min_os) || spn_cc_has(toolchain, SPN_CC_CAP_TRIPLE_MIN_OS)) {
    return;
  }
  spn_cc_push_fmt(mem, invocation, "-mmacosx-version-min={}.{}", sp_fmt_uint(min_os.major), sp_fmt_uint(min_os.minor));
}

static bool is_codeview(const spn_cc_t* toolchain, spn_triple_t target) {
  return target.os == SPN_OS_WINDOWS && spn_cc_has(toolchain, SPN_CC_CAP_CLANG_FRONTEND) && (target.abi == SPN_ABI_MSVC || spn_cc_has(toolchain, SPN_CC_CAP_CODEVIEW));
}

spn_cc_compile_plan_t si_gnu_render_compile(sp_mem_t mem, const spn_cc_t* toolchain, const spn_profile_info_t* profile, spn_lang_t lang, const spn_cc_compile_t* compile) {
  spn_cc_compile_plan_t plan = {
    .driver = toolchain->driver,
    .depfile = lang == SPN_LANG_ASM ? SPN_CC_DEPFILE_OPTIONAL : SPN_CC_DEPFILE_REQUIRED,
    .codeview = is_codeview(toolchain, profile->target),
    .prefix_map = profile->mode == SPN_MODE_DEBUG && !spn_cc_has(toolchain, SPN_CC_CAP_CLANG_FRONTEND),
  };
  spn_invocation_t* invocation = &plan.base;
  add_launcher(mem, toolchain, profile, lang, compile->min_os, invocation);
  plan.launcher_argc = (u32)sp_da_size(invocation->args);
  spn_cc_flags_t flags = sp_zero;
  render_flags(mem, toolchain, profile, &flags);
  if (lang == SPN_LANG_C) {
    spn_cc_push_str(mem, invocation, c_standard_to_flag(profile->standard));
  } else if (lang == SPN_LANG_CXX) {
    spn_cc_push_str(mem, invocation, cxx_standard_to_flag(compile->cxx.standard));
  }
  si_da_for(flags.compile, it) {
    spn_cc_push_str(mem, invocation, flags.compile[it]);
  }
  spn_cc_push_c(mem, invocation, "-c");
  si_da_for(compile->include, it) {
    spn_cc_push_glued(mem, invocation, "-I", compile->include[it]);
  }
  si_da_for(compile->define, it) {
    spn_cc_push_str(mem, invocation, render_define(mem, compile->define[it]));
  }
  if (lang == SPN_LANG_CXX) {
    if (compile->cxx.exceptions) {
      spn_cc_push_strs(mem, invocation, profile->exceptions.flags);
    }
    else {
      spn_cc_push_c(mem, invocation, "-fno-exceptions");
    }
    if (compile->cxx.no_rtti) {
      spn_cc_push_c(mem, invocation, "-fno-rtti");
    }
  }
  if (compile->pic) {
    spn_cc_push_c(mem, invocation, "-fPIC");
  }
  add_sdk_compile(mem, profile, invocation);
  if (profile->target.os == SPN_OS_MACOS) {
    add_min_os(mem, toolchain, compile->min_os, invocation);
  }
  if (plan.codeview) {
    spn_cc_push_c(mem, invocation, "-gno-codeview-command-line");
  }
  si_da_for(compile->args, it) {
    spn_cc_push_str(mem, invocation, compile->args[it]);
  }
  spn_cc_push_c(mem, invocation, "-Werror=return-type");
  return plan;
}

spn_invocation_t si_gnu_render_stdinc_query(sp_mem_t mem, const spn_cc_t* toolchain, const spn_profile_info_t* profile, spn_lang_t lang) {
  spn_invocation_t invocation = sp_zero;
  add_launcher(mem, toolchain, profile, lang, sp_zero_s(spn_os_version_t), &invocation);
  if (!profile->libc.some) {
    add_sdk_root(mem, &profile->sdk, &invocation);
  }
  spn_cc_push_c(mem, &invocation, "-E");
  spn_cc_push_c(mem, &invocation, "-v");
  spn_cc_push_c(mem, &invocation, "-x");
  spn_cc_push_c(mem, &invocation, lang == SPN_LANG_CXX ? "c++" : "c");
  spn_cc_push_c(mem, &invocation, "-");
  return invocation;
}

spn_invocation_t si_gnu_render_builtin_query(sp_mem_t mem, const spn_cc_t* toolchain, const spn_profile_info_t* profile, spn_lang_t lang) {
  spn_invocation_t invocation = sp_zero;
  add_launcher(mem, toolchain, profile, lang, sp_zero_s(spn_os_version_t), &invocation);
  spn_cc_push_c(mem, &invocation, "-print-file-name=include");
  return invocation;
}

void si_gnu_render_stdinc_locations(sp_mem_t mem, const spn_cc_stdinc_files_t* files, spn_invocation_t* invocation) {
  if (!spn_path_empty(files->fragment)) {
    spn_cc_push_c(mem, invocation, "-MJ");
    spn_cc_push_path(mem, invocation, files->fragment);
  }
  if (!spn_path_empty(files->libc)) {
    spn_cc_push_env(mem, invocation, SPN_ENV_ZIG_LIBC, spn_arg_path(files->libc));
  }
}

static void add_output(sp_mem_t mem, spn_path_t output, spn_invocation_t* invocation) {
  spn_cc_push_c(mem, invocation, "-o");
  spn_cc_push_path(mem, invocation, output);
}

void spn_gnu_render_compile_include(sp_mem_t mem, const spn_cc_compile_files_t* files, spn_invocation_t* invocation) {
  if (!spn_path_empty(files->include)) {
    spn_cc_push_glued(mem, invocation, "-I", files->include);
  }
}

void spn_gnu_render_compile_locations(sp_mem_t mem, const spn_cc_compile_plan_t* plan, const spn_cc_compile_files_t* files, spn_invocation_t* invocation) {
  spn_gnu_render_compile_include(mem, files, invocation);
  spn_cc_push_path(mem, invocation, files->source);
  if (!spn_path_empty(files->depfile)) {
    spn_cc_push_c(mem, invocation, "-MD");
    spn_cc_push_c(mem, invocation, "-MF");
    spn_cc_push_path(mem, invocation, files->depfile);
  }
  if (plan->codeview) {
    spn_cc_push_c(mem, invocation, "-Xclang");
    spn_cc_push_fmt(mem, invocation, "-object-file-name={}", sp_fmt_str(sp_fs_get_name(files->output.sub)));
  }
  if (plan->prefix_map && !spn_path_empty(files->cwd)) {
    spn_cc_push_wrapped(mem, invocation, "-fdebug-prefix-map=", files->cwd, "=.");
  }
  add_output(mem, files->output, invocation);
  if (!spn_path_empty(files->libc)) {
    spn_cc_push_env(mem, invocation, SPN_ENV_ZIG_LIBC, spn_arg_path(files->libc));
  }
}

spn_err_t spn_gnu_parse_depfile(sp_mem_t mem, sp_str_t content, sp_da(sp_str_t)* prereqs) {
  occ_parser_t parser = sp_zero;
  if (occ_init(&parser, content)) {
    return SPN_ERROR;
  }
  sp_str_t prereq = sp_zero;
  while (occ_next(&parser, &prereq)) {
    sp_da_push(*prereqs, sp_str_copy(mem, prereq));
  }
  return parser.err ? SPN_ERROR : SPN_OK;
}

static void add_rpath(sp_mem_t mem, spn_os_t os, spn_invocation_t* invocation) {
  switch (os) {
    case SPN_OS_LINUX: {
      spn_cc_push_c(mem, invocation, "-Wl,-rpath,$ORIGIN");
      break;
    }
    case SPN_OS_MACOS: {
      spn_cc_push_c(mem, invocation, "-Wl,-rpath,@loader_path");
      break;
    }
    case SPN_OS_WINDOWS: {
      break;
    }
    case SPN_OS_WASI:
    case SPN_OS_FREESTANDING:
    case SPN_OS_NONE: {
      sp_unreachable_case();
    }
  }
}

static void add_static_runtime(sp_mem_t mem, spn_lang_t lang, spn_os_t os, spn_invocation_t* invocation) {
  if (lang == SPN_LANG_CXX) {
    spn_cc_push_c(mem, invocation, "-static-libstdc++");
  }
  spn_cc_push_c(mem, invocation, "-static-libgcc");
  if (os == SPN_OS_WINDOWS) {
    spn_cc_push_c(mem, invocation, "-Wl,-Bstatic,--whole-archive");
    spn_cc_push_c(mem, invocation, "-lwinpthread");
    spn_cc_push_c(mem, invocation, "-Wl,--no-whole-archive,-Bdynamic");
  }
}

// zig only builds a static libc when the executable asks for one; the stub that
// warms its cache has to make the same call
bool spn_gnu_link_static(const spn_profile_info_t* profile, spn_cc_output_kind_t kind) {
  return kind == SPN_CC_OUTPUT_EXE && profile->linking.libc == SPN_RUNTIME_STATIC && spn_triple_object_format(profile->target) == SPN_OBJ_ELF;
}

spn_cc_link_plan_t si_gnu_render_link(sp_mem_t mem, const spn_cc_t* toolchain, const spn_profile_info_t* profile, const spn_cc_link_t* link) {
  spn_triple_t triple = profile->target;
  spn_obj_format_t format = spn_triple_object_format(profile->target);
  bool is_gnu_runtime_static = profile->linking.runtime == SPN_RUNTIME_STATIC && triple.abi != SPN_ABI_MSVC && format != SPN_OBJ_WASM && spn_cc_has(toolchain, SPN_CC_CAP_GNU_RUNTIME);

  spn_cc_link_plan_t plan = {
    .driver = toolchain->driver,
    .dialect = si_ld_dialect(triple),
    .pdb = is_codeview(toolchain, triple) && profile->strip == SPN_STRIP_NONE,
  };
  if (plan.dialect == SPN_LD_DIALECT_LINK && spn_cc_has(toolchain, SPN_CC_CAP_GNU_LINK_ARGS)) {
    plan.dialect = SPN_LD_DIALECT_GNU;
  }
  spn_invocation_t* base = &plan.base;
  spn_invocation_t tail = sp_zero;

  add_launcher(mem, toolchain, profile, link->lang, link->min_os, base);
  spn_cc_push_strs(mem, base, toolchain->link_args);
  spn_cc_flags_t flags = sp_zero;
  render_flags(mem, toolchain, profile, &flags);
  si_da_for(flags.link, it) {
    spn_cc_push_str(mem, base, flags.link[it]);
  }
  if (link->lang == SPN_LANG_CXX && triple.os == SPN_OS_LINUX && spn_ld_dynamic(triple) && spn_cc_has(toolchain, SPN_CC_CAP_GNU_RUNTIME)) {
    spn_cc_push_c(mem, base, "-pthread");
  }
  if (link->exceptions) {
    spn_cc_push_strs(mem, base, profile->exceptions.link_flags);
  }
  if (profile->strip == SPN_STRIP_DEBUGINFO || profile->strip == SPN_STRIP_SYMBOLS) {
    if (spn_cc_has(toolchain, SPN_CC_CAP_STRIP_ALL)) {
      spn_cc_push_c(mem, base, "-s");
    }
    else {
      bool symbols = profile->strip == SPN_STRIP_SYMBOLS;
      switch (plan.dialect) {
        case SPN_LD_DIALECT_GNU:
        case SPN_LD_DIALECT_WASM: {
          spn_cc_push_c(mem, base, symbols ? "-s" : "-Wl,-S");
          break;
        }
        case SPN_LD_DIALECT_DARWIN: {
          spn_cc_push_c(mem, base, symbols ? "-Wl,-S,-x" : "-Wl,-S");
          break;
        }
        case SPN_LD_DIALECT_LINK: {
          break;
        }
        case SPN_LD_DIALECT_COUNT: {
          sp_unreachable_case();
        }
      }
    }
  }
  if (plan.pdb) {
    switch (plan.dialect) {
      case SPN_LD_DIALECT_LINK: {
        spn_cc_push_c(mem, base, "-g");
        spn_cc_push_c(mem, base, "-Wl,/pdbaltpath:%_PDB%");
        spn_cc_push_c(mem, base, "-Wl,/incremental:no");
        break;
      }
      case SPN_LD_DIALECT_GNU: {
        break;
      }
      case SPN_LD_DIALECT_DARWIN:
      case SPN_LD_DIALECT_WASM:
      case SPN_LD_DIALECT_COUNT: {
        sp_unreachable_case();
      }
    }
  }
  switch (link->kind) {
    case SPN_CC_OUTPUT_REACTOR: {
      if (triple.os == SPN_OS_WASI) {
        spn_cc_push_c(mem, base, "-mexec-model=reactor");
      }
      spn_cc_push_c(mem, base, "-Wl,--no-entry");
      if (link->import_undefined) {
        spn_cc_push_c(mem, base, spn_cc_has(toolchain, SPN_CC_CAP_IMPORT_SYMBOLS) ? "-Wl,--import-symbols" : "-Wl,--import-undefined");
      }
      plan.exports = spn_cc_exports_format(link->kind, format);
      break;
    }
    case SPN_CC_OUTPUT_SHARED_LIB: {
      spn_cc_push_c(mem, base, "-shared");
      plan.exports = spn_cc_exports_format(link->kind, format);
      switch (format) {
        case SPN_OBJ_ELF: {
          plan.soname = SPN_CC_SONAME_ELF;
          break;
        }
        case SPN_OBJ_MACHO: {
          plan.soname = SPN_CC_SONAME_MACHO;
          break;
        }
        case SPN_OBJ_COFF: {
          break;
        }
        case SPN_OBJ_WASM: {
          sp_unreachable_case();
        }
      }
      if (is_gnu_runtime_static) {
        add_static_runtime(mem, link->lang, profile->target.os, base);
      }
      break;
    }
    case SPN_CC_OUTPUT_EXE: {
      if (spn_gnu_link_static(profile, link->kind)) {
        spn_cc_push_c(mem, base, "-static");
      }
      else if (is_gnu_runtime_static) {
        add_static_runtime(mem, link->lang, profile->target.os, base);
      }
      if (link->subsystem == SPN_WIN_SUBSYSTEM_WINDOWS && format == SPN_OBJ_COFF) {
        switch (plan.dialect) {
          case SPN_LD_DIALECT_GNU: {
            spn_cc_push_c(mem, base, "-Wl,--subsystem,windows");
            if (triple.abi == SPN_ABI_MSVC) {
              spn_cc_push_c(mem, base, "-Wl,-e,mainCRTStartup");
            }
            break;
          }
          case SPN_LD_DIALECT_LINK: {
            spn_cc_push_c(mem, base, "-Wl,/SUBSYSTEM:WINDOWS");
            spn_cc_push_c(mem, base, "-Wl,/ENTRY:mainCRTStartup");
            break;
          }
          case SPN_LD_DIALECT_DARWIN:
          case SPN_LD_DIALECT_WASM:
          case SPN_LD_DIALECT_COUNT: {
            sp_unreachable_case();
          }
        }
      }
      break;
    }
  }
  si_da_for(link->args, it) {
    spn_cc_push_str(mem, base, link->args[it]);
  }

  si_da_for(link->system_libs, it) {
    spn_cc_push_fmt(mem, &tail, "-l{}", sp_fmt_str(link->system_libs[it]));
  }
  si_da_for(flags.libs, it) {
    spn_cc_push_str(mem, &tail, flags.libs[it]);
  }
  add_sdk_link(mem, profile, base, &tail);
  if (profile->target.os == SPN_OS_MACOS) {
    add_min_os(mem, toolchain, link->min_os, &tail);
    si_da_for(link->frameworks, it) {
      spn_cc_push_c(mem, &tail, "-framework");
      spn_cc_push_str(mem, &tail, link->frameworks[it]);
    }
  }
  if (spn_ld_dynamic(triple)) {
    add_rpath(mem, profile->target.os, &tail);
  }
  plan.tail = tail.args;
  return plan;
}

void si_gnu_render_link_locations(sp_mem_t mem, const spn_cc_link_plan_t* plan, const spn_cc_link_files_t* files, spn_invocation_t* invocation) {
  if (!spn_path_empty(files->exports)) {
    switch (plan->exports) {
      case SPN_CC_EXPORTS_VERSION_SCRIPT: {
        spn_cc_push_glued(mem, invocation, "-Wl,--version-script,", files->exports);
        break;
      }
      case SPN_CC_EXPORTS_DEF: {
        switch (plan->dialect) {
          case SPN_LD_DIALECT_GNU: {
            spn_cc_push_path(mem, invocation, files->exports);
            break;
          }
          case SPN_LD_DIALECT_LINK: {
            spn_cc_push_glued(mem, invocation, "-Wl,/DEF:", files->exports);
            break;
          }
          case SPN_LD_DIALECT_DARWIN:
          case SPN_LD_DIALECT_WASM:
          case SPN_LD_DIALECT_COUNT: {
            sp_unreachable_case();
          }
        }
        break;
      }
      case SPN_CC_EXPORTS_SYMBOL_LIST: {
        spn_cc_push_glued(mem, invocation, "-Wl,-exported_symbols_list,", files->exports);
        break;
      }
      case SPN_CC_EXPORTS_WASM: {
        spn_cc_push_glued(mem, invocation, "@", files->exports);
        break;
      }
    }
  }
  if (!spn_path_empty(files->implib)) {
    switch (plan->dialect) {
      case SPN_LD_DIALECT_GNU: {
        spn_cc_push_glued(mem, invocation, "-Wl,--out-implib,", files->implib);
        break;
      }
      case SPN_LD_DIALECT_LINK: {
        spn_cc_push_glued(mem, invocation, "-Wl,/IMPLIB:", files->implib);
        break;
      }
      case SPN_LD_DIALECT_DARWIN:
      case SPN_LD_DIALECT_WASM:
      case SPN_LD_DIALECT_COUNT: {
        sp_unreachable_case();
      }
    }
  }
  if (!spn_path_empty(files->pdb)) {
    spn_cc_push_glued(mem, invocation, "-Wl,/pdb:", files->pdb);
  }
  switch (plan->soname) {
    case SPN_CC_SONAME_NONE: {
      break;
    }
    case SPN_CC_SONAME_ELF: {
      spn_cc_push_fmt(mem, invocation, "-Wl,-soname,{}", sp_fmt_str(sp_fs_get_name(files->output.sub)));
      break;
    }
    case SPN_CC_SONAME_MACHO: {
      spn_cc_push_fmt(mem, invocation, "-Wl,-install_name,@rpath/{}", sp_fmt_str(sp_fs_get_name(files->output.sub)));
      break;
    }
  }
  si_da_for(files->scripts, it) {
    spn_cc_push_glued(mem, invocation, "-Wl,-T,", files->scripts[it]);
  }
  if (!spn_path_empty(files->rsp)) {
    spn_cc_push_glued(mem, invocation, "@", files->rsp);
  }
  si_da_for(files->objects, it) {
    spn_cc_push_path(mem, invocation, files->objects[it]);
  }
  if (!si_da_empty(files->whole_archives)) {
    switch (plan->dialect) {
      case SPN_LD_DIALECT_GNU:
      case SPN_LD_DIALECT_WASM: {
        spn_cc_push_c(mem, invocation, "-Wl,--whole-archive");
        si_da_for(files->whole_archives, it) {
          spn_cc_push_path(mem, invocation, files->whole_archives[it]);
        }
        spn_cc_push_c(mem, invocation, "-Wl,--no-whole-archive");
        break;
      }
      case SPN_LD_DIALECT_LINK: {
        si_da_for(files->whole_archives, it) {
          spn_cc_push_glued(mem, invocation, "-Wl,/WHOLEARCHIVE:", files->whole_archives[it]);
        }
        break;
      }
      case SPN_LD_DIALECT_DARWIN: {
        si_da_for(files->whole_archives, it) {
          spn_cc_push_glued(mem, invocation, "-Wl,-force_load,", files->whole_archives[it]);
        }
        break;
      }
      case SPN_LD_DIALECT_COUNT: {
        sp_unreachable_case();
      }
    }
  }
  si_da_for(files->archives, it) {
    spn_cc_push_path(mem, invocation, files->archives[it]);
  }
  si_da_for(files->shared, it) {
    spn_cc_push_path(mem, invocation, files->shared[it]);
  }
  spn_cc_push_args(mem, invocation, plan->tail);
  if (!spn_path_empty(files->libc)) {
    spn_cc_push_env(mem, invocation, SPN_ENV_ZIG_LIBC, spn_arg_path(files->libc));
  }
  add_output(mem, files->output, invocation);
}

sp_da(spn_arg_t) spn_gnu_render_exports(sp_mem_t mem, si_da(spn_cc_export_t) symbols) {
  sp_da(spn_arg_t) args = sp_da_new(mem, spn_arg_t);
  si_da_for(symbols, it) {
    sp_da_push(args, spn_arg_lit(sp_fmt(mem, "-Wl,--export={}", sp_fmt_str(symbols[it].name)).value));
  }
  return args;
}

spn_cc_archive_plan_t spn_gnu_render_archive(sp_mem_t mem, const spn_cc_t* toolchain) {
  spn_cc_archive_plan_t plan = {
    .driver = SPN_AR_DRIVER_GNU,
  };
  spn_invocation_t* base = &plan.base;
  add_cache(mem, toolchain, base);
  base->program = toolchain->archiver.program;
  spn_cc_push_strs(mem, base, toolchain->archiver.args);
  spn_cc_push_c(mem, base, "rcs");
  return plan;
}

void spn_gnu_render_archive_locations(sp_mem_t mem, const spn_cc_archive_plan_t* plan, const spn_cc_archive_files_t* files, spn_invocation_t* invocation) {
  spn_cc_push_path(mem, invocation, files->output);
  if (!spn_path_empty(files->rsp)) {
    spn_cc_push_glued(mem, invocation, "@", files->rsp);
  }
  si_da_for(files->objects, it) {
    spn_cc_push_path(mem, invocation, files->objects[it]);
  }
}
