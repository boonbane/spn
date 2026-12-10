#include "fuzz.h"
#include "hash/sha256/sha256.h"
#include "paths/paths.h"

sp_str_t fz_content(sp_mem_t mem, u64 content) {
  return sp_fmt(mem, "c{}", sp_fmt_uint(content)).value;
}

sp_str_t fz_output_name(sp_mem_t mem, u64 artifact) {
  return sp_fmt(mem, "f{}", sp_fmt_uint(artifact)).value;
}

static void hash_u64(spn_sha256_ctx_t* ctx, u64 value) {
  spn_sha256_update(ctx, (const u8*)&value, sizeof(value));
}

static void hash_str(spn_sha256_ctx_t* ctx, sp_str_t str) {
  hash_u64(ctx, str.len);
  spn_sha256_update(ctx, (const u8*)str.data, str.len);
}

sp_str_t fz_output_content(sp_mem_t mem, u64 identity, const sp_str_t* inputs, u64 count, sp_str_t name) {
  spn_sha256_ctx_t ctx = sp_zero;
  spn_sha256_init(&ctx);
  hash_str(&ctx, sp_str_lit("fz.output.v1"));
  hash_u64(&ctx, identity);
  hash_u64(&ctx, count);
  sp_for(it, count) {
    hash_str(&ctx, inputs[it]);
  }
  hash_str(&ctx, name);

  spn_dag_digest_t digest = sp_zero;
  spn_sha256_final(&ctx, digest.bytes);
  return spn_dag_digest_hex(mem, digest);
}
