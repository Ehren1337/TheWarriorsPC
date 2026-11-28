/* Included by d3d_shader_cache.c. The cache lock serializes access to the
 * retained archive handle and the reusable hash state. */

typedef struct {
    unsigned char key[32];
    unsigned char digest[32];
    uint32_t bytes;
} PackedShaderRecord;

typedef struct {
    char magic[8];
    uint32_t count;
    unsigned char digest[32];
} PackedShaderHeader;

_Static_assert(sizeof(PackedShaderRecord) == 68 && sizeof(PackedShaderHeader) == 44, "Packed shader ABI");

static struct {
    int attempted, damaged, foreign;
    HANDLE file;
    unsigned count;
    PackedShaderRecord records[CACHE_ENTRIES];
    uint32_t offsets[CACHE_ENTRIES];
} shader_pack;

static void reset_shader_pack(void)
{
    if (shader_pack.file) CloseHandle(shader_pack.file);
    shader_pack.file = NULL;
    shader_pack.attempted = 0;
    shader_pack.damaged = 0;
    shader_pack.foreign = 0;
    shader_pack.count = 0;
}

static void close_shader_pack_at_exit(void)
{
    AcquireSRWLockExclusive(&cache_lock);
    reset_shader_pack();
    ReleaseSRWLockExclusive(&cache_lock);
}

static int open_shader_pack(void)
{
    if (shader_pack.attempted) return shader_pack.count != 0;
    shader_pack.attempted = 1;

    WCHAR path[MAX_PATH];
    if (swprintf(path, MAX_PATH, L"%ls\\shaders.pack", directory) < 0) return 0;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                             OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;

    BY_HANDLE_FILE_INFORMATION info;
    PackedShaderHeader header;
    unsigned char digest[32];
    if (!GetFileInformationByHandle(file, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        goto unavailable;
    if (info.nFileSizeHigh == 0 && info.nFileSizeLow < sizeof(header.magic)) {
        shader_pack.foreign = 1;
        goto unavailable;
    }
    const int short_file = !info.nFileSizeHigh && info.nFileSizeLow < sizeof(header);
    if (!transfer(file, &header, short_file ? sizeof(header.magic) : sizeof(header), 0))
        goto unavailable;
    if (memcmp(header.magic, "TRSDPK01", 8)) {
        shader_pack.foreign = 1;
        goto unavailable;
    }
    if (info.nFileSizeHigh || short_file || info.nFileSizeLow > CACHE_BUDGET) goto invalid;
    if (!header.count || header.count > CACHE_ENTRIES) goto invalid;

    ULONG index_bytes = header.count * sizeof(PackedShaderRecord);
    if (sizeof(header) + index_bytes > info.nFileSizeLow) goto invalid;
    if (!transfer(file, shader_pack.records, index_bytes, 0)) goto unavailable;
    const void *index = shader_pack.records;
    if (!hash_parts(&index, &index_bytes, 1, digest)) goto unavailable;
    if (memcmp(digest, header.digest, sizeof(digest))) goto invalid;

    uint64_t offset = sizeof(header) + index_bytes;
    for (unsigned i = 0; i < header.count; ++i) {
        const PackedShaderRecord *row = &shader_pack.records[i];
        if ((i && memcmp(shader_pack.records[i - 1].key, row->key, sizeof(row->key)) >= 0) ||
            row->bytes < 32 || row->bytes > BLOB_LIMIT || offset + row->bytes > info.nFileSizeLow)
            goto invalid;
        shader_pack.offsets[i] = (uint32_t)offset;
        offset += row->bytes;
    }
    static int cleanup_registered;
    if (offset != info.nFileSizeLow) goto invalid;
    if (!cleanup_registered) {
        if (atexit(close_shader_pack_at_exit) != 0) goto unavailable;
        cleanup_registered = 1;
    }

    shader_pack.file = file;
    shader_pack.count = header.count;
    return 1;
invalid:
    shader_pack.damaged = 1;
    ++profile_shader_cache.invalid;
unavailable:
    CloseHandle(file);
    return 0;
}

static ID3DBlob *load_packed_shader(const unsigned char key[32])
{
    if (!open_shader_pack()) return NULL;
    unsigned low = 0, high = shader_pack.count;
    while (low < high) {
        unsigned middle = low + (high - low) / 2;
        if (memcmp(shader_pack.records[middle].key, key, 32) < 0) low = middle + 1;
        else high = middle;
    }
    if (low == shader_pack.count || memcmp(shader_pack.records[low].key, key, 32)) return NULL;

    const PackedShaderRecord *row = &shader_pack.records[low];
    ID3DBlob *code = NULL;
    // The archive handle is synchronous and protected by the cache lock.
    // Pass the verified offset directly to ReadFile and require the full blob.
    OVERLAPPED position = {0};
    position.Offset = shader_pack.offsets[low];
    DWORD received = 0;
    if (FAILED(D3DCreateBlob(row->bytes, &code))) return NULL;
    void *data = ID3D10Blob_GetBufferPointer(code);
    if (!ReadFile(shader_pack.file, data, row->bytes, &received, &position) || received != row->bytes ||
        !valid_cached_bytecode(code, row->digest, row->bytes)) {
        ID3D10Blob_Release(code);
        ++profile_shader_cache.invalid;
        return NULL;
    }
    ++profile_shader_cache.hits;
    return code;
}
