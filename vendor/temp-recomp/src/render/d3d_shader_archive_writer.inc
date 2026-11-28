/* Included by d3d_shader_cache.c after the loose-file inventory. */

static int path_for_leaf(WCHAR path[MAX_PATH], const WCHAR *leaf)
{
    return swprintf(path, MAX_PATH, L"%ls\\%ls", directory, leaf) > 0;
}

static int normal_file(HANDLE file)
{
    BY_HANDLE_FILE_INFORMATION info;
    return GetFileInformationByHandle(file, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY));
}

static int seek_shader_file(HANDLE file, uint64_t location)
{
    LARGE_INTEGER position;
    position.QuadPart = (LONGLONG)location;
    return SetFilePointerEx(file, position, NULL, FILE_BEGIN);
}

static int discard_shader_pack_file(const WCHAR *path)
{
    HANDLE file = CreateFileW(path, DELETE | FILE_READ_ATTRIBUTES, 0, NULL, OPEN_EXISTING,
                              FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    FILE_DISPOSITION_INFO disposition = {TRUE};
    const int ok = normal_file(file) &&
        SetFileInformationByHandle(file, FileDispositionInfo, &disposition, sizeof(disposition));
    CloseHandle(file);
    return ok;
}

static int retire_exact_shader_files(unsigned *removed)
{
    if (!open_shader_pack()) return 0;
    // Validate every packed payload before retiring the first old file.
    for (unsigned i = 0; i < shader_pack.count; ++i) {
        ID3DBlob *code = load_packed_shader(shader_pack.records[i].key);
        if (!code) return 0;
        ID3D10Blob_Release(code);
    }
    for (unsigned i = 0; i < shader_pack.count; ++i) {
        const PackedShaderRecord *row = &shader_pack.records[i];
        WCHAR path[MAX_PATH];
        unsigned char digest[32];
        if (!path_from_key(row->key, path)) continue;
        ID3DBlob *old = load_legacy_shader(path, row->key);
        if (!old) continue;
        const int equal = ID3D10Blob_GetBufferSize(old) == row->bytes &&
            digest_blob(old, digest) && !memcmp(digest, row->digest, sizeof(digest));
        ID3D10Blob_Release(old);
        if (equal) {
            if (!DeleteFileW(path)) return 0;
            ++*removed;
        }
    }
    return 1;
}

/* Bounded archive and loose-cache lifecycle. The existing pending.tmp lease
 * protects every disk mutation. Readers prevent replacement while using an
 * archive and never wait for compaction. */

enum { PACKED_ENTRY_LIMIT = CACHE_ENTRIES - 8 };

static int shader_storage_size(const WCHAR *leaf, uint64_t *size)
{
    WCHAR path[MAX_PATH];
    if (!path_for_leaf(path, leaf)) return 0;
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &data)) {
        *size = 0;
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    }
    if (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) return 0;
    *size = (uint64_t)data.nFileSizeHigh << 32 | data.nFileSizeLow;
    return 1;
}

static int shader_archive_usage(unsigned *count, uint64_t *bytes)
{
    uint64_t archive, temporary;
    if (!shader_storage_size(L"shaders.pack", &archive) ||
        !shader_storage_size(L"shaders.pack.pending", &temporary) ||
        archive > CACHE_BUDGET || temporary > CACHE_BUDGET || archive + temporary > CACHE_BUDGET)
        return 0;
    if (archive && !shader_pack.count) {
        reset_shader_pack();
        if (!open_shader_pack() && !shader_pack.foreign) {
            // Only discard this SDK's recognized format with a damaged index,
            // under pending.tmp. Transient I/O failures leave it in place.
            WCHAR path[MAX_PATH];
            if (!shader_pack.damaged || !path_for_leaf(path, L"shaders.pack") ||
                !discard_shader_pack_file(path)) return 0;
            reset_shader_pack();
            shader_pack.attempted = 1;
            archive = 0;
        }
    }
    *count = archive ? shader_pack.count : 0;
    *bytes = archive + temporary;
    return 1;
}

typedef struct {
    Entry file;
    unsigned from_archive;
} GenerationSource;

static int newer_generation_source(const void *left, const void *right)
{
    const GenerationSource *a = left, *b = right;
    if (a->file.time != b->file.time) return a->file.time > b->file.time ? -1 : 1;
    return memcmp(a->file.key, b->file.key, sizeof(a->file.key));
}

static int ordered_generation_source(const void *left, const void *right)
{
    const GenerationSource *a = left, *b = right;
    return memcmp(a->file.key, b->file.key, sizeof(a->file.key));
}

static unsigned choose_generation(GenerationSource out[CACHE_ENTRIES * 2],
                                  const Entry *loose, unsigned count,
                                  uint64_t available_bytes)
{
    unsigned consider = 0;
    // Loose entries retain their current last-write order. Existing packed
    // entries rank below newly published loose entries.
    for (unsigned i = 0; i < shader_pack.count; ++i) {
        const PackedShaderRecord *record = &shader_pack.records[i];
        out[consider] = (GenerationSource){.file = {.bytes = record->bytes + sizeof(Header)},
                                          .from_archive = 1};
        memcpy(out[consider++].file.key, record->key, sizeof(record->key));
    }
    for (unsigned i = 0; i < count; ++i) {
        unsigned at = 0;
        while (at < shader_pack.count && memcmp(out[at].file.key, loose[i].key, 32)) ++at;
        if (at == shader_pack.count) at = consider++;
        out[at] = (GenerationSource){.file = loose[i]};
    }
    qsort(out, consider, sizeof(out[0]), newer_generation_source);
    uint64_t bytes = sizeof(PackedShaderHeader);
    unsigned chosen = 0;
    for (unsigned i = 0; i < consider && chosen < PACKED_ENTRY_LIMIT; ++i) {
        const uint64_t original = out[i].file.bytes;
        if (original < sizeof(Header) + 32 || original > sizeof(Header) + BLOB_LIMIT) continue;
        const uint64_t packed = original - sizeof(Header) + sizeof(PackedShaderRecord);
        if (packed > available_bytes || bytes > available_bytes - packed) continue;
        bytes += packed;
        out[chosen++] = out[i];
    }
    qsort(out, chosen, sizeof(out[0]), ordered_generation_source);
    return chosen;
}

static int write_shader_generation(const WCHAR *temporary, const GenerationSource *sources,
                                   unsigned count, uint64_t available_bytes)
{
    PackedShaderHeader header = {"TRSDPK01", count, {0}};
    PackedShaderRecord records[PACKED_ENTRY_LIMIT];
    ULONG index_bytes = count * sizeof(records[0]);
    uint64_t end = sizeof(header) + index_bytes;
    HANDLE file = CreateFileW(temporary, GENERIC_WRITE | FILE_READ_ATTRIBUTES, 0, NULL,
                              CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    int ok = normal_file(file) && seek_shader_file(file, end);
    for (unsigned i = 0; i < count && ok; ++i) {
        const GenerationSource *source = &sources[i];
        const unsigned char *key = source->file.key;
        WCHAR path[MAX_PATH];
        ID3DBlob *code = source->from_archive ? load_packed_shader(key) :
            (path_from_key(key, path) ? load_legacy_shader(path, key) : NULL);
        if (!code) {ok = 0; break;}
        PackedShaderRecord *row = &records[i];
        row->bytes = (uint32_t)ID3D10Blob_GetBufferSize(code);
        memcpy(row->key, key, sizeof(row->key));
        end += row->bytes;
        ok = end <= available_bytes && row->bytes + sizeof(Header) == source->file.bytes &&
            digest_blob(code, row->digest) &&
            transfer(file, ID3D10Blob_GetBufferPointer(code), row->bytes, 1);
        ID3D10Blob_Release(code);
    }
    const void *index = records;
    ok = ok && hash_parts(&index, &index_bytes, 1, header.digest) &&
        seek_shader_file(file, 0) && transfer(file, &header, sizeof(header), 1) &&
        transfer(file, records, index_bytes, 1) && FlushFileBuffers(file);
    CloseHandle(file);
    return ok;
}

/* The caller runs maintenance away from frame work. A busy writer or any peer
 * with the old archive open defers publication without invalidating its reads. */
static unsigned maintain_shader_generation(void)
{
    WCHAR lease_path[MAX_PATH], archive[MAX_PATH], pending[MAX_PATH];
    if (!path_for_leaf(lease_path, L"pending.tmp") || !path_for_leaf(archive, L"shaders.pack") ||
        !path_for_leaf(pending, L"shaders.pack.pending")) return 0;
    HANDLE lease = CreateFileW(lease_path, GENERIC_WRITE | FILE_READ_ATTRIBUTES, 0, NULL,
                               OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (lease == INVALID_HANDLE_VALUE) return 0;

    unsigned result = 0;
    if (!normal_file(lease) || !discard_shader_pack_file(pending)) goto done;
    uint64_t archive_bytes;
    if (!shader_storage_size(L"shaders.pack", &archive_bytes) || archive_bytes > CACHE_BUDGET ||
        (archive_bytes && !open_shader_pack())) goto done;
    Entry files[CACHE_ENTRIES + 1];
    unsigned count;
    uint64_t loose_bytes;
    if (!inventory_directory_batch(files, &count, &loose_bytes) || count > CACHE_ENTRIES ||
        loose_bytes > CACHE_BUDGET - archive_bytes || (!archive_bytes && count < 6)) goto done;
    if (archive_bytes && count) {
        int overlap = 0;
        for (unsigned i = 0; i < count && !overlap; ++i) {
            for (unsigned j = 0; j < shader_pack.count; ++j)
                if (!memcmp(files[i].key, shader_pack.records[j].key, 32)) {overlap = 1; break;}
        }
        if (overlap) {
            // A damaged payload can be replaced by valid loose bytecode for
            // the same key. The retirement check removes no files if archive
            // validation fails. Recount before preparing another generation.
            retire_exact_shader_files(&result);
            if (!inventory_directory_batch(files, &count, &loose_bytes) ||
                count > CACHE_ENTRIES || loose_bytes > CACHE_BUDGET - archive_bytes) goto done;
        }
    }
    if (!count) goto done;
    uint64_t limit = CACHE_BUDGET - archive_bytes - loose_bytes;
    if (limit > CACHE_BUDGET / 2) limit = CACHE_BUDGET / 2;
    GenerationSource sources[CACHE_ENTRIES * 2];
    unsigned chosen = choose_generation(sources, files, count, limit);
    if (chosen < 6 || chosen < shader_pack.count) goto done;
    unsigned new_count = 0;
    for (unsigned i = 0; i < chosen; ++i) new_count += !sources[i].from_archive;
    if (!new_count || !write_shader_generation(pending, sources, chosen, limit)) goto done;

    // Allow the same process to publish and reopen its own next generation.
    reset_shader_pack();
    if (!MoveFileExW(pending, archive, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) goto done;
    unsigned removed = 0;
    if (!retire_exact_shader_files(&removed)) goto done;
    result += removed;
done:
    discard_shader_pack_file(pending);
    CloseHandle(lease);
    return result;
}
