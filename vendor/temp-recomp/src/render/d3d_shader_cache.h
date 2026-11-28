#ifndef TEMP_D3D_SHADER_CACHE_H
#define TEMP_D3D_SHADER_CACHE_H
#include <d3dcompiler.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Optional flat-HLSL DXBC cache. No defines/includes. Exact source bytes,
 * entry point, nullable source name, profile, both flags and compiler DLL hash
 * identify an entry. Warning-bearing results are not cached.
 * A packed generation keeps a bounded metadata index and one file handle.
 * One compiler call still happens on a miss/corrupt entry/I/O failure.
 * TEMP_RECOMP_SHADER_CACHE_DIR selects an explicit, dedicated folder at first use.
 * Logical disk bound4MiB including one temporary;256 entries,256KiB blobs.
 */
typedef struct TempD3DShaderCacheStats {
    uint64_t hits,misses,compiles,writes,invalid,io_errors,evictions;
} TempD3DShaderCacheStats;
HRESULT temp_d3d_shader_compile_cached(const void *source,SIZE_T length,
    const char *source_name,const char *entry,const char *profile,
    UINT flags1,UINT flags2,ID3DBlob **code,ID3DBlob **errors,int *compiled);
/* Draw compilation can publish small pixel shaders on the bounded writer.
 * Cache lookups still return independent blobs. Unsupported/full queues
 * publish synchronously using the same cache key, budget and file format. */
HRESULT temp_d3d_shader_compile_cached_background(const void *source,SIZE_T length,
    const char *source_name,const char *entry,const char *profile,
    UINT flags1,UINT flags2,ID3DBlob **code,ID3DBlob **errors,int *compiled);
/* Lookup only: S_OK with owned blob, S_FALSE on miss/unavailable. No compile.
 * Deferred preparation may read/compile but never publishes speculative misses.
 * Publish only successful warning-free output from this compiler/configuration,
 * when actually consumed. It retains the same integrity/storage bounds. */
HRESULT temp_d3d_shader_cache_lookup(const void *source,SIZE_T length,
    const char *source_name,const char *entry,const char *profile,
    UINT flags1,UINT flags2,ID3DBlob **code);
HRESULT temp_d3d_shader_compile_deferred(const void *source,SIZE_T length,
    const char *source_name,const char *entry,const char *profile,
    UINT flags1,UINT flags2,ID3DBlob **code,ID3DBlob **errors,int *compiled);
void temp_d3d_shader_cache_publish(const void *source,SIZE_T length,
    const char *source_name,const char *entry,const char *profile,
    UINT flags1,UINT flags2,ID3DBlob *code,int has_diagnostics);
/* For renderer-owned bytecode that remains immutable until its final
 * release. The bounded publisher retains a reference or writes synchronously. */
void temp_d3d_shader_cache_publish_prepared_background(const void *source,SIZE_T length,
    const char *source_name,const char *entry,const char *profile,
    UINT flags1,UINT flags2,ID3DBlob *code,int has_diagnostics);
/* Typed DXIL entries share the existing bounded storage, writer and archive.
 * The caller supplies the renderer binding layout and arithmetic policy in
 * options. Compiler file identity is sampled without loading the DLL. */
typedef struct TempDxilCacheIdentity { unsigned char digest[32]; } TempDxilCacheIdentity;
typedef struct TempDxilCacheKey { unsigned char digest[32]; int valid; } TempDxilCacheKey;
enum {
    TEMP_DXIL_STRIP_STABLE=1, TEMP_DXIL_TEXTURE_TABLES=2, TEMP_DXIL_VERTEX_CONSTANTS=4,
    TEMP_DXIL_DRAW_CONSTANTS_KNOWN=8, TEMP_DXIL_READS_PIXEL_CONSTANTS=16
};
typedef struct TempDxilCacheHeader {
    char magic[8];
    uint32_t size;
    uint32_t constant_bytes;
    uint32_t flags;
} TempDxilCacheHeader;
int temp_d3d_shader_cache_dxc_identity(const wchar_t *compiler, TempDxilCacheIdentity *identity);
HRESULT temp_d3d_shader_cache_lookup_dxil(const void *source,SIZE_T length,const char *entry,
    const char *profile,const TempDxilCacheIdentity *identity,const uint32_t *options,
    unsigned option_count,TempDxilCacheKey *key,ID3DBlob **record);
int temp_d3d_shader_cache_read_dxil(ID3DBlob *record,TempDxilCacheHeader *header);
void temp_d3d_shader_cache_publish_dxil(const TempDxilCacheKey *key,ID3DBlob *record);
void temp_d3d_shader_cache_stats(TempD3DShaderCacheStats *out);
/* Fold validated loose entries after frame work has stopped. A concurrent
 * writer or archive reader may defer publication until another shutdown. */
unsigned temp_d3d_shader_cache_maintain(void);
#ifdef __cplusplus
}
#endif
#endif
