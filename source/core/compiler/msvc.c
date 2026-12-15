#include "compiler/driver.h"
#include "compiler/push.h"

#include "enum/enum.h"
#include "paths/paths.h"
#include "reflect/reflect.h"
#include "toolchain/sdk.h"
#include "source_deps.gen.h"
#include "macro/macro.h"

static sp_str_t opt_switch(spn_opt_level_t level) {
  switch (level) {
    case SPN_OPT_LEVEL_0: return sp_str_lit("/Od");
    case SPN_OPT_LEVEL_1: return sp_str_lit("/O1");
    case SPN_OPT_LEVEL_2:
    case SPN_OPT_LEVEL_3: return sp_str_lit("/O2");
    case SPN_OPT_LEVEL_S:
    case SPN_OPT_LEVEL_Z: return sp_str_lit("/O1");
    case SPN_OPT_LEVEL_NONE: return sp_str_lit("");
  }
  SP_UNREACHABLE_RETURN(sp_str_lit(""));
}

static sp_str_t c_standard_switch(spn_c_standard_t standard) {
  switch (standard) {
    // cl has no c89/c99 modes; its default is the closest it gets
    case SPN_C89:
    case SPN_C99:
    case SPN_GNU89:
    case SPN_GNU99:
    case SPN_C_STANDARD_NONE: return sp_str_lit("");
    case SPN_C11:
    case SPN_GNU11: return sp_str_lit("/std:c11");
  }
  SP_UNREACHABLE_RETURN(sp_str_lit(""));
}

static sp_str_t cxx_standard_switch(spn_cxx_standard_t standard) {
  switch (standard) {
    case SPN_CXX11:
    case SPN_CXX14: return sp_str_lit("/std:c++14");
    case SPN_CXX17: return sp_str_lit("/std:c++17");
    case SPN_CXX20: return sp_str_lit("/std:c++20");
    case SPN_CXX23: return sp_str_lit("/std:c++latest");
    case SPN_CXX_STANDARD_NONE: return sp_str_lit("/std:c++17");
  }
  SP_UNREACHABLE_RETURN(sp_str_lit(""));
}

static sp_str_t crt_switch(spn_runtime_t runtime) {
  switch (runtime) {
    case SPN_RUNTIME_SHARED: return sp_str_lit("/MD");
    case SPN_RUNTIME_STATIC: return sp_str_lit("/MT");
    case SPN_RUNTIME_NONE: sp_unreachable_case();
  }
  SP_UNREACHABLE_RETURN(sp_str_lit(""));
}

static void render_flags(sp_mem_t mem, const spn_profile_info_t* profile, spn_cc_flags_t* flags) {
  si_da_push(mem, flags->compile, crt_switch(profile->linking.runtime));
  if (profile->mode == SPN_MODE_DEBUG) {
    // /Z7 embeds debug info in the object; /Zi would funnel every parallel
    // cl in a package's work directory into one vc140.pdb (C1041)
    si_da_push(mem, flags->compile, sp_str_lit("/Z7"));
  }
  sp_str_t opt = opt_switch(profile->opt);
  if (!sp_str_empty(opt)) {
    si_da_push(mem, flags->compile, opt);
  }
  if (profile->mode == SPN_MODE_RELEASE) {
    si_da_push(mem, flags->compile, sp_str_lit("/DNDEBUG"));
  }
  if (profile->sanitizers) {
    sp_str_t sanitizer = sp_fmt(mem, "/fsanitize={}", sp_fmt_str(spn_sanitizer_set_to_str(mem, profile->sanitizers))).value;
    si_da_push(mem, flags->compile, sanitizer);
    si_da_push(mem, flags->link, sanitizer);
  }
}

static spn_path_t sdk_bin(const spn_profile_info_t* profile) {
  return profile->sdk.kind == SPN_SDK_MSVC ? profile->sdk.msvc.bin : sp_zero_struct(spn_path_t);
}

spn_arg_t spn_msvc_program(sp_mem_t mem, const spn_profile_info_t* profile, spn_toolchain_launcher_t launcher, sp_str_t name) {
  sp_assert(!spn_arg_empty(launcher.program));
  spn_path_t bin = sdk_bin(profile);
  return spn_path_empty(bin) ? launcher.program : spn_arg_path(spn_path_join(mem, bin, name));
}

static void add_launcher(sp_mem_t mem, const spn_cc_t* toolchain, const spn_profile_info_t* profile, spn_lang_t lang, spn_invocation_t* invocation) {
  spn_toolchain_launcher_t launcher = spn_cc_launcher(mem, toolchain, profile, lang);
  invocation->program = launcher.program;
  spn_cc_push_strs(mem, invocation, launcher.args);
  spn_cc_push_c(mem, invocation, "/nologo");
}

static sp_str_t assembler_name(spn_arch_t arch) {
  switch (arch) {
    case SPN_ARCH_X64: return sp_str_lit("ml64.exe");
    case SPN_ARCH_ARM64: return sp_str_lit("armasm64.exe");
    case SPN_ARCH_WASM32:
    case SPN_ARCH_NONE: {
      sp_unreachable_case();
    }
  }
  sp_unreachable_return(sp_str_lit(""));
}

static spn_arg_t assembler(sp_mem_t mem, const spn_cc_t* toolchain, const spn_profile_info_t* profile) {
  spn_path_t bin = sdk_bin(profile);
  if (spn_path_empty(bin)) {
    spn_path_t compiler = toolchain->compiler.program.path;
    sp_assert(!spn_path_empty(compiler));
    bin = spn_path_parent(compiler);
  }
  return spn_arg_path(spn_path_join(mem, bin, assembler_name(profile->target.arch)));
}

spn_cc_compile_plan_t spn_msvc_render_compile(sp_mem_t mem, const spn_cc_t* toolchain, const spn_profile_info_t* profile, spn_lang_t lang, const spn_cc_compile_t* compile) {
  spn_cc_compile_plan_t plan = {
    .driver = toolchain->driver,
    .depfile = lang == SPN_LANG_ASM ? SPN_CC_DEPFILE_NONE : SPN_CC_DEPFILE_REQUIRED,
    .prefix_map = lang != SPN_LANG_ASM,
  };
  spn_invocation_t* invocation = &plan.base;
  if (lang == SPN_LANG_ASM) {
    invocation->program = assembler(mem, toolchain, profile);
    sp_opt_set(invocation->echo, sp_str_lit(" Assembling: "));
    spn_cc_push_c(mem, invocation, "/nologo");
    spn_cc_push_c(mem, invocation, "/c");
    return plan;
  }
  add_launcher(mem, toolchain, profile, lang, invocation);
  sp_opt_set(invocation->echo, sp_str_lit(""));
  spn_cc_push_c(mem, invocation, "/utf-8");
  spn_cc_push_c(mem, invocation, "/Brepro");
  spn_cc_push_c(mem, invocation, "/experimental:deterministic");
  spn_cc_flags_t flags = sp_zero;
  render_flags(mem, profile, &flags);
  sp_str_t standard = lang == SPN_LANG_CXX ?
    cxx_standard_switch(compile->cxx.standard) :
    c_standard_switch(profile->standard);
  if (!sp_str_empty(standard)) {
    spn_cc_push_str(mem, invocation, standard);
  }
  si_da_for(flags.compile, it) {
    spn_cc_push_str(mem, invocation, flags.compile[it]);
  }
  spn_cc_push_c(mem, invocation, "/c");
  si_da_for(compile->include, it) {
    spn_cc_push_glued(mem, invocation, "/I", compile->include[it]);
  }
  if (profile->sdk.kind == SPN_SDK_MSVC) {
    spn_dir_list_t include = spn_msvc_include_dirs(&profile->sdk.msvc);
    spn_cc_push_search(mem, invocation, "/I", include);
    spn_cc_push_env_paths(mem, invocation, SPN_ENV_INCLUDE, include.items, include.count);
  }
  si_da_for(compile->define, it) {
    spn_cc_push_fmt(mem, invocation, "/D{}", sp_fmt_str(compile->define[it]));
  }
  if (lang == SPN_LANG_CXX) {
    if (compile->cxx.exceptions) {
      spn_cc_push_c(mem, invocation, "/EHsc");
    }
    if (compile->cxx.no_rtti) {
      spn_cc_push_c(mem, invocation, "/GR-");
    }
  }
  si_da_for(compile->args, it) {
    spn_cc_push_str(mem, invocation, compile->args[it]);
  }
  // Parity with -Werror=return-type: C4715 is "not all control paths
  // return a value"
  spn_cc_push_c(mem, invocation, "/we4715");
  return plan;
}

void spn_msvc_render_compile_include(sp_mem_t mem, const spn_cc_compile_files_t* files, spn_invocation_t* invocation) {
  if (!spn_path_empty(files->include)) {
    spn_cc_push_glued(mem, invocation, "/I", files->include);
  }
}

void spn_msvc_render_compile_locations(sp_mem_t mem, const spn_cc_compile_plan_t* plan, const spn_cc_compile_files_t* files, spn_invocation_t* invocation) {
  spn_msvc_render_compile_include(mem, files, invocation);
  if (!spn_path_empty(files->depfile)) {
    spn_cc_push_c(mem, invocation, "/sourceDependencies");
    spn_cc_push_path(mem, invocation, files->depfile);
  }
  if (plan->prefix_map && !spn_path_empty(files->cwd)) {
    spn_cc_push(mem, invocation, (spn_arg_t) {
      .prefix = sp_str_lit("/pathmap:"),
      .path = files->cwd,
      .suffix = sp_str_lit("=."),
      .kind = SP_FS_PATH_WINDOWS,
    });
  }
  spn_cc_push_glued(mem, invocation, "/Fo", files->output);
  spn_cc_push_path(mem, invocation, files->source);
}

spn_err_t si_msvc_parse_depfile(sp_mem_t mem, sp_str_t content, si_da(sp_str_t)* prereqs) {
  spn_cg_source_deps_t deps = sp_zero;
  if (spn_reflect_json_read(content, &spn_reflect_source_deps, &deps, mem)) {
    return SPN_ERROR;
  }
  if (sp_str_empty(deps.version) || sp_str_empty(deps.data.source)) {
    return SPN_ERROR;
  }
  sp_da_for(deps.data.includes, it) {
    si_da_push(mem, *prereqs, deps.data.includes[it]);
  }
  return SPN_OK;
}

spn_cc_link_plan_t si_msvc_render_link(sp_mem_t mem, const spn_cc_t* toolchain, const spn_profile_info_t* profile, const spn_cc_link_t* link) {
  spn_cc_link_plan_t plan = {
    .driver = toolchain->driver,
    .dialect = SPN_LD_DIALECT_LINK,
  };
  spn_invocation_t* base = &plan.base;
  spn_invocation_t tail = sp_zero;

  add_launcher(mem, toolchain, profile, link->lang, base);
  spn_cc_flags_t flags = sp_zero;
  render_flags(mem, profile, &flags);
  si_da_for(flags.link, it) {
    spn_cc_push_str(mem, base, flags.link[it]);
  }
  switch (link->kind) {
    case SPN_CC_OUTPUT_SHARED_LIB: {
      spn_cc_push_c(mem, base, "/LD");
      sp_opt_set(base->echo, sp_str_lit("   Creating library "));
      plan.exports = spn_cc_exports_format(link->kind, SPN_OBJ_COFF);
      break;
    }
    case SPN_CC_OUTPUT_EXE: {
      break;
    }
    case SPN_CC_OUTPUT_REACTOR: {
      sp_unreachable_case();
    }
  }
  if (profile->sdk.kind == SPN_SDK_MSVC) {
    spn_dir_list_t lib = spn_msvc_lib_dirs(&profile->sdk.msvc);
    spn_cc_push_env_paths(mem, base, SPN_ENV_LIB, lib.items, lib.count);
  }

  si_da_for(link->system_libs, it) {
    spn_cc_push_fmt(mem, &tail, "{}.lib", sp_fmt_str(link->system_libs[it]));
  }
  spn_cc_push_c(mem, &tail, "/link");
  plan.pdb = profile->mode == SPN_MODE_DEBUG;
  if (plan.pdb) {
    spn_cc_push_c(mem, &tail, "/DEBUG");
    spn_cc_push_c(mem, &tail, "/PDBALTPATH:%_PDB%");
    spn_cc_push_c(mem, &tail, "/INCREMENTAL:NO");
  }
  if (link->kind == SPN_CC_OUTPUT_EXE && link->subsystem == SPN_WIN_SUBSYSTEM_WINDOWS) {
    spn_cc_push_c(mem, &tail, "/SUBSYSTEM:WINDOWS");
    spn_cc_push_c(mem, &tail, "/ENTRY:mainCRTStartup");
  }
  spn_cc_push_strs(mem, &tail, toolchain->link_args);
  si_da_for(link->args, it) {
    spn_cc_push_str(mem, &tail, link->args[it]);
  }
  if (link->kind == SPN_CC_OUTPUT_EXE) {
    spn_cc_push_c(mem, &tail, "/NOIMPLIB");
    spn_cc_push_c(mem, &tail, "/NOEXP");
  }
  plan.tail = tail.args;
  return plan;
}

void si_msvc_render_link_locations(sp_mem_t mem, const spn_cc_link_plan_t* plan, const spn_cc_link_files_t* files, spn_invocation_t* invocation) {
  if (!spn_path_empty(files->rsp)) {
    spn_cc_push_glued(mem, invocation, "@", files->rsp);
  }
  si_da_for(files->objects, it) {
    spn_cc_push_path(mem, invocation, files->objects[it]);
  }
  si_da_for(files->archives, it) {
    spn_cc_push_path(mem, invocation, files->archives[it]);
  }
  si_da_for(files->shared, it) {
    spn_cc_push_path(mem, invocation, files->shared[it]);
  }
  spn_cc_push_glued(mem, invocation, "/Fe", files->output);
  spn_cc_push_args(mem, invocation, plan->tail);
  if (!spn_path_empty(files->exports)) {
    spn_cc_push_glued(mem, invocation, "/DEF:", files->exports);
  }
  if (!spn_path_empty(files->implib)) {
    spn_cc_push_glued(mem, invocation, "/IMPLIB:", files->implib);
  }
  if (!spn_path_empty(files->pdb)) {
    spn_cc_push_glued(mem, invocation, "/PDB:", files->pdb);
  }
  si_da_for(files->whole_archives, it) {
    spn_cc_push_glued(mem, invocation, "/WHOLEARCHIVE:", files->whole_archives[it]);
  }
}

spn_cc_archive_plan_t spn_msvc_render_archive(sp_mem_t mem, const spn_cc_t* toolchain, const spn_profile_info_t* profile) {
  spn_cc_archive_plan_t plan = {
    .driver = SPN_AR_DRIVER_MSVC,
  };
  spn_invocation_t* base = &plan.base;
  base->program = spn_msvc_program(mem, profile, toolchain->archiver, sp_str_lit("lib.exe"));
  spn_cc_push_strs(mem, base, toolchain->archiver.args);
  spn_cc_push_c(mem, base, "/nologo");
  return plan;
}

void spn_msvc_render_archive_locations(sp_mem_t mem, const spn_cc_archive_plan_t* plan, const spn_cc_archive_files_t* files, spn_invocation_t* invocation) {
  spn_cc_push_glued(mem, invocation, "/OUT:", files->output);
  if (!spn_path_empty(files->rsp)) {
    spn_cc_push_glued(mem, invocation, "@", files->rsp);
  }
  si_da_for(files->objects, it) {
    spn_cc_push_path(mem, invocation, files->objects[it]);
  }
}

