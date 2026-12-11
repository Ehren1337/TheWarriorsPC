#define COBJMACROS
#include "d3d_shader_cache.h"
/* Adapted from the retained XboxRecomp cache; that console/reference path stays unchanged. */
#include <windows.h>
#include <bcrypt.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stddef.h>

enum { CACHE_VERSION=2, CACHE_ENTRIES=256, BLOB_LIMIT=256*1024,
       CACHE_BUDGET=4*1024*1024-BLOB_LIMIT-128 };
typedef struct { char magic[8];unsigned char key[32],digest[32];uint32_t bytes; } Header;
/* Store binary keys only in the temporary inventory; reconstruct exact names. */
typedef struct { unsigned char key[32];uint64_t bytes,time; } Entry;
static WCHAR directory[MAX_PATH];
static int attempted,enabled;
static int directory_batch_unavailable;
static TempD3DShaderCacheStats profile_shader_cache;
static SRWLOCK cache_lock=SRWLOCK_INIT;
/* When both are needed, always acquire the writer lock before the cache lock. */
static SRWLOCK writer_lock=SRWLOCK_INIT;
static ID3DBlob *load_pending_publication(const unsigned char key[32]);
static unsigned char compiler_key[32];
static int compiler_attempted,compiler_available;

/* Cache operations already hold cache_lock exclusively. A reusable hash
 * resets after a successful digest and never escapes that lock. */
static BCRYPT_ALG_HANDLE reusable_sha256_provider;
static BCRYPT_HASH_HANDLE reusable_sha256;

static void discard_reusable_sha256(void)
{
    if(reusable_sha256)BCryptDestroyHash(reusable_sha256);
    if(reusable_sha256_provider)BCryptCloseAlgorithmProvider(reusable_sha256_provider,0);
    reusable_sha256=NULL;
    reusable_sha256_provider=NULL;
}

static void release_reusable_sha256(void)
{
    AcquireSRWLockExclusive(&cache_lock);
    discard_reusable_sha256();
    ReleaseSRWLockExclusive(&cache_lock);
}

static void prepare_reusable_sha256(void)
{
    if(BCryptOpenAlgorithmProvider(&reusable_sha256_provider,BCRYPT_SHA256_ALGORITHM,NULL,0)<0)return;
    if(BCryptCreateHash(reusable_sha256_provider,&reusable_sha256,NULL,0,NULL,0,BCRYPT_HASH_REUSABLE_FLAG)<0 ||
       atexit(release_reusable_sha256)!=0)
        discard_reusable_sha256();
}

static int finish_parts(BCRYPT_HASH_HANDLE hash,const void **parts,const ULONG *sizes,unsigned count,unsigned char out[32])
{
    for(unsigned i=0;i<count;++i)
        if(BCryptHashData(hash,(PUCHAR)parts[i],sizes[i],0)<0)return 0;
    return BCryptFinishHash(hash,out,32,0)>=0;
}

static int hash_parts(const void **parts,const ULONG *sizes,unsigned count,unsigned char out[32])
{
    if(reusable_sha256){
        if(finish_parts(reusable_sha256,parts,sizes,count,out))return 1;
        // A failed update or finish can leave partial state. Retire it and
        // retry from the first input using the original provider path.
        discard_reusable_sha256();
    }
    BCRYPT_ALG_HANDLE algorithm=NULL;BCRYPT_HASH_HANDLE hash=NULL;int ok=0;
    if(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,NULL,0)<0)goto done;
    if(BCryptCreateHash(algorithm,&hash,NULL,0,NULL,0,0)<0)goto done;
    ok=finish_parts(hash,parts,sizes,count,out);
done:
    if(hash)BCryptDestroyHash(hash);
    if(algorithm)BCryptCloseAlgorithmProvider(algorithm,0);
    return ok;
}
static int digest_blob(ID3DBlob *code,unsigned char out[32])
{
    const void *p=ID3D10Blob_GetBufferPointer(code);SIZE_T bytes=ID3D10Blob_GetBufferSize(code);
    if(bytes>BLOB_LIMIT)return 0;
    ULONG n=(ULONG)bytes;return hash_parts(&p,&n,1,out);
}
/* Salt keys with the actual compiler file; do this only once when opted in. */
static int compiler_digest(void)
{
    WCHAR path[MAX_PATH];HMODULE module=GetModuleHandleW(L"d3dcompiler_47.dll");
    if(!module)return 0;
    DWORD n=GetModuleFileNameW(module,path,MAX_PATH);if(!n || n>=MAX_PATH)return 0;
    HANDLE file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,NULL,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,NULL);
    if(file==INVALID_HANDLE_VALUE)return 0;
    BCRYPT_ALG_HANDLE algorithm=NULL;BCRYPT_HASH_HANDLE hash=NULL;int ok=0;
    if(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,NULL,0)<0)goto done;
    if(BCryptCreateHash(algorithm,&hash,NULL,0,NULL,0,0)<0)goto done;
    unsigned char block[64*1024];DWORD got;uint64_t total=0;
    for(;;){
        if(!ReadFile(file,block,sizeof(block),&got,NULL))goto done;
        if(!got)break;
        total+=got;if(total>32*1024*1024)goto done;
        if(BCryptHashData(hash,block,got,0)<0)goto done;
    }
    ok=total && BCryptFinishHash(hash,compiler_key,32,0)>=0;
done:
    if(hash)BCryptDestroyHash(hash);
    if(algorithm)BCryptCloseAlgorithmProvider(algorithm,0);
    CloseHandle(file);return ok;
}
static int initialize(void)
{
    if(attempted)return enabled;
    attempted=1;const WCHAR *path=_wgetenv(L"TEMP_RECOMP_SHADER_CACHE_DIR");
    if(!path || !*path)return 0;
    if(wcslen(path)>=MAX_PATH-90)return 0;
    wcscpy(directory,path);
    if(!CreateDirectoryW(directory,NULL) && GetLastError()!=ERROR_ALREADY_EXISTS)return 0;
    DWORD attrs=GetFileAttributesW(directory);
    if(attrs==INVALID_FILE_ATTRIBUTES || !(attrs&FILE_ATTRIBUTE_DIRECTORY) || (attrs&FILE_ATTRIBUTE_REPARSE_POINT))return 0;
    prepare_reusable_sha256();
    enabled=1;return 1;
}
static int path_from_key(const unsigned char key[32],WCHAR path[MAX_PATH])
{
    static const WCHAR digits[]=L"0123456789abcdef";
    static const WCHAR extension[]=L".dxbc";
    const size_t length=wcslen(directory);
    if(length+1+64+sizeof(extension)/sizeof(*extension)>MAX_PATH)return 0;

    memcpy(path,directory,length*sizeof(*path));
    WCHAR *suffix=path+length;
    *suffix++=L'\\';
    for(unsigned i=0;i<32;++i){
        *suffix++=digits[key[i]>>4];
        *suffix++=digits[key[i]&15];
    }
    memcpy(suffix,extension,sizeof(extension));
    return 1;
}
static int key_path(const void *source,SIZE_T length,const char *name,
                    const char *entry,const char *profile,UINT flags1,UINT flags2,
                    unsigned char key[32],WCHAR path[MAX_PATH])
{
    if(!source || !entry || !profile)return 0;
    if(!compiler_attempted){compiler_attempted=1;compiler_available=compiler_digest();}
    if(!compiler_available)return 0;
    size_t n=name?strlen(name):0,e=strlen(entry),p=strlen(profile);
    if(length>256*1024 || n>64 || e>64 || p>32)return 0;
    uint32_t fields[]={CACHE_VERSION,flags1,flags2,(uint32_t)length,(uint32_t)n,(uint32_t)e,(uint32_t)p,name?1u:0u};
    const void *parts[]={fields,compiler_key,source,name?name:"",entry,profile};
    ULONG sizes[]={sizeof(fields),sizeof(compiler_key),(ULONG)length,(ULONG)n,(ULONG)e,(ULONG)p};
    if(!hash_parts(parts,sizes,6,key))return 0;
    return path_from_key(key,path);
}
/* A file identity changes across replacement, an in-place update or a
 * validator change. Holding only attribute handles avoids reading compiler
 * images into memory to resolve a warm shader key. */
static int hash_shader_compiler_file(const WCHAR *path, BCRYPT_HASH_HANDLE hash, int optional)
{
    HANDLE file=CreateFileW(path,FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                           NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    const ULONG present=file!=INVALID_HANDLE_VALUE;
    const DWORD error=present?ERROR_SUCCESS:GetLastError();
    if(!present && (!optional || (error!=ERROR_FILE_NOT_FOUND && error!=ERROR_PATH_NOT_FOUND)))return 0;
    int result=BCryptHashData(hash,(PUCHAR)&present,sizeof(present),0)>=0;
    if(present){
        FILE_ID_INFO id={0};
        FILE_BASIC_INFO basic={0};
        FILE_STANDARD_INFO standard={0};
        result=result &&
            GetFileInformationByHandleEx(file,FileIdInfo,&id,sizeof(id)) &&
            GetFileInformationByHandleEx(file,FileBasicInfo,&basic,sizeof(basic)) &&
            GetFileInformationByHandleEx(file,FileStandardInfo,&standard,sizeof(standard)) &&
            !standard.Directory &&
            BCryptHashData(hash,(PUCHAR)&id,sizeof(id),0)>=0 &&
            BCryptHashData(hash,(PUCHAR)&basic.LastWriteTime,sizeof(basic.LastWriteTime),0)>=0 &&
            BCryptHashData(hash,(PUCHAR)&basic.ChangeTime,sizeof(basic.ChangeTime),0)>=0 &&
            BCryptHashData(hash,(PUCHAR)&standard.EndOfFile,sizeof(standard.EndOfFile),0)>=0;
        CloseHandle(file);
    }
    return result;
}

int temp_d3d_shader_cache_dxc_identity(const WCHAR *compiler,TempDxilCacheIdentity *identity)
{
    if(!compiler || !identity)return 0;
    const WCHAR *leaf=wcsrchr(compiler,L'\\');
    const WCHAR *slash=wcsrchr(compiler,L'/');
    if(slash && (!leaf || slash>leaf))leaf=slash;
    if(!leaf || leaf-compiler>=MAX_PATH-16)return 0;
    WCHAR sibling[MAX_PATH],system[MAX_PATH];
    const size_t parent=(size_t)(leaf-compiler+1);
    memcpy(sibling,compiler,parent*sizeof(WCHAR));wcscpy(sibling+parent,L"dxil.dll");
    const UINT count=GetSystemDirectoryW(system,MAX_PATH);
    if(!count || count>=MAX_PATH-10)return 0;
    wcscpy(system+count,L"\\dxil.dll");
    BCRYPT_ALG_HANDLE algorithm=NULL;
    BCRYPT_HASH_HANDLE hash=NULL;
    int ok=0;
    if(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,NULL,0)<0)goto done;
    if(BCryptCreateHash(algorithm,&hash,NULL,0,NULL,0,0)<0)goto done;
    ok=hash_shader_compiler_file(compiler,hash,0) &&
       hash_shader_compiler_file(sibling,hash,1) &&
       hash_shader_compiler_file(system,hash,1) &&
       BCryptFinishHash(hash,identity->digest,sizeof(identity->digest),0)>=0;
done:
    if(hash)BCryptDestroyHash(hash);
    if(algorithm)BCryptCloseAlgorithmProvider(algorithm,0);
    return ok;
}

static uint32_t read_shader_u32(const unsigned char *data)
{
    uint32_t value;
    memcpy(&value,data,sizeof(value));
    return value;
}

int temp_d3d_shader_cache_read_dxil(ID3DBlob *record,TempDxilCacheHeader *header)
{
    if(!record || !header)return 0;
    const SIZE_T total=ID3D10Blob_GetBufferSize(record);
    const unsigned char *data=ID3D10Blob_GetBufferPointer(record);
    if(total<sizeof(*header)+32 || total>BLOB_LIMIT)return 0;
    TempDxilCacheHeader value;
    memcpy(&value,data,sizeof(value));
    if(memcmp(value.magic,"TRDXIL01",8) || value.size!=total-sizeof(value) || (value.flags & ~31u))return 0;
    data+=sizeof(value);
    if(memcmp(data,"DXBC",4) || read_shader_u32(data+24)!=value.size)return 0;
    const uint32_t chunks=read_shader_u32(data+28);
    if(!chunks || chunks>(value.size-32)/4)return 0;
    int dxil=0;
    for(uint32_t i=0;i<chunks;++i){
        const uint32_t part=read_shader_u32(data+32+i*4);
        if(part<32+chunks*4 || part>value.size-8 ||
           read_shader_u32(data+part+4)>value.size-part-8)return 0;
        if(!memcmp(data+part,"DXIL",4)){
            if(dxil || !read_shader_u32(data+part+4))return 0;
            dxil=1;
        }
    }
    if(!dxil)return 0;
    *header=value;
    return 1;
}

static int transfer(HANDLE file,void *data,DWORD bytes,int writing)
{
    DWORD got=0;
    return (writing?WriteFile(file,data,bytes,&got,NULL):ReadFile(file,data,bytes,&got,NULL)) && got==bytes;
}
static int valid_cached_bytecode(ID3DBlob *code,const unsigned char expected[32],uint32_t bytes)
{
    unsigned char digest[32];
    if(!digest_blob(code,digest) || memcmp(digest,expected,32))return 0;
    const unsigned char *raw=ID3D10Blob_GetBufferPointer(code);
    uint32_t container_size;
    memcpy(&container_size,raw+24,4);
    if(!memcmp(raw,"DXBC",4))return container_size==bytes;
    TempDxilCacheHeader header;
    return temp_d3d_shader_cache_read_dxil(code,&header);
}
#include "d3d_shader_archive_reader.inc"
static ID3DBlob *load_legacy_shader(const WCHAR *path,const unsigned char key[32])
{
    HANDLE file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,NULL,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,NULL);
    if(file==INVALID_HANDLE_VALUE)return NULL;
    Header h;ID3DBlob *code=NULL;int valid=0;
    unsigned char small_entry[8192];
    DWORD received=0;
    if(!ReadFile(file,small_entry,sizeof(small_entry),&received,NULL) ||
       received<sizeof(h)+32)goto done;
    memcpy(&h,small_entry,sizeof(h));
    if(memcmp(h.magic,"TRSHDC2",8) || memcmp(h.key,key,32) || h.bytes<32 || h.bytes>BLOB_LIMIT)goto done;

    const DWORD expected=(DWORD)sizeof(h)+h.bytes;
    if(received<sizeof(small_entry)){
        // A short synchronous file read reaches EOF. This also rejects
        // truncated entries or bytes trailing a complete small entry.
        if(received!=expected)goto done;
    }else{
        // A full buffer can end at EOF or precede more data. Check the exact
        // length before allocating for a large entry or trusting its prefix.
        LARGE_INTEGER size;
        if(!GetFileSizeEx(file,&size) || size.QuadPart!=expected || received>expected)goto done;
    }
    if(FAILED(D3DCreateBlob(h.bytes,&code)))goto done;
    unsigned char *payload=ID3D10Blob_GetBufferPointer(code);
    const DWORD prefix=received-(DWORD)sizeof(h);
    memcpy(payload,small_entry+sizeof(h),prefix);
    if(prefix<h.bytes && !transfer(file,payload+prefix,h.bytes-prefix,0))goto done;
    if(!valid_cached_bytecode(code,h.digest,h.bytes))goto done;
    valid=1;
done:
    CloseHandle(file);
    if(!valid){++profile_shader_cache.invalid;if(code)ID3D10Blob_Release(code);return NULL;}
    ++profile_shader_cache.hits;return code;
}
static ID3DBlob *load_disk(const WCHAR *path,const unsigned char key[32])
{
    ID3DBlob *packed=load_packed_shader(key);
    if (packed) return packed;
    ID3DBlob *loose=load_legacy_shader(path,key);
    if (loose || shader_pack.count) return loose;
    // A different process may have published and retired loose entries after
    // our initial open attempt. Retry only after missing the original path.
    shader_pack.attempted=0;
    return load_packed_shader(key);
}
static ID3DBlob *load(const WCHAR *path,const unsigned char key[32])
{
    ID3DBlob *pending=load_pending_publication(key);
    return pending?pending:load_disk(path,key);
}

static ID3DBlob *checked_dxbc(ID3DBlob *code)
{
    if(code && memcmp(ID3D10Blob_GetBufferPointer(code),"DXBC",4)){
        ID3D10Blob_Release(code);
        return NULL;
    }
    return code;
}
static ID3DBlob *load_dxbc(const WCHAR *path,const unsigned char key[32])
{
    return checked_dxbc(load(path,key));
}

static int owned_name(const WCHAR *name)
{
    if(wcslen(name)!=69 || wcscmp(name+64,L".dxbc"))return 0;
    for(unsigned i=0;i<64;++i)if(!((name[i]>=L'0' && name[i]<=L'9') || (name[i]>=L'a' && name[i]<=L'f')))return 0;
    return 1;
}
/* Caller must first validate the exact lowercase SHA256 filename. */
static void key_from_owned_name(const WCHAR *name,unsigned char key[32])
{
    for(unsigned i=0;i<32;++i){
        WCHAR a=name[2*i],b=name[2*i+1];
        unsigned high=a<=L'9'?(unsigned)(a-L'0'):(unsigned)(a-L'a'+10);
        unsigned low=b<=L'9'?(unsigned)(b-L'0'):(unsigned)(b-L'a'+10);
        key[i]=(unsigned char)((high<<4)|low);
    }
}
/* Trim only our exact SHA256 filenames. Fixed stack inventory, bounded scan;
 * no growing cache/index and no access to ordinary Xbox asset-cache files. */
/* Included after the existing cache inventory and filename helpers. */

static int inventory_directory_batch(Entry*entries,unsigned*count_out,uint64_t*bytes_out)
{
    const HANDLE folder=CreateFileW(directory,FILE_LIST_DIRECTORY,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        NULL,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    if(folder==INVALID_HANDLE_VALUE)return 0;
    _Alignas(8) unsigned char buffer[32*1024];
    const size_t header=offsetof(FILE_FULL_DIR_INFO,FileName);
    unsigned count=0;
    uint64_t total=0;
    int complete=0;
    for(;;){
        if(!GetFileInformationByHandleEx(folder,FileFullDirectoryInfo,buffer,sizeof(buffer))){
            complete=GetLastError()==ERROR_NO_MORE_FILES;
            break;
        }
        size_t offset=0;
        for(;;){
            const size_t available=sizeof(buffer)-offset;
            if(available<header)goto done;
            const FILE_FULL_DIR_INFO*item=(const FILE_FULL_DIR_INFO*)(buffer+offset);
            const size_t length=item->FileNameLength;
            if(length>available-header || length%sizeof(WCHAR))goto done;
            const size_t chars=length/sizeof(WCHAR);
            const WCHAR*name=item->FileName;
            if(chars==69 && !(item->FileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))){
                WCHAR owned[70];
                memcpy(owned,name,length);owned[69]=0;
                if(!owned_name(owned) || item->EndOfFile.QuadPart<0 || count==CACHE_ENTRIES+1)goto done;
                Entry*e=&entries[count++];
                key_from_owned_name(owned,e->key);
                e->bytes=(uint64_t)item->EndOfFile.QuadPart;
                e->time=(uint64_t)item->LastWriteTime.QuadPart;
                total+=e->bytes;
            }else if(!(chars==1 && name[0]==L'.') &&
                     !(chars==2 && name[0]==L'.' && name[1]==L'.') &&
                     !(chars==11 && !wmemcmp(name,L"pending.tmp",11)) &&
                     !(chars==12 && !wmemcmp(name,L"shaders.pack",12))){
                // Preserve the existing *.dxbc filter and its scan budget on
                // directories containing any other kinds of entries.
                goto done;
            }
            const ULONG next=item->NextEntryOffset;
            if(!next)break;
            if(next%8 || next<header+length || next>available-header)goto done;
            offset+=next;
        }
    }
done:
    CloseHandle(folder);
    if(!complete)return 0;
    *count_out=count;
    *bytes_out=total;
    return 1;
}

#include "d3d_shader_archive_writer.inc"
static int make_room(uint64_t needed,unsigned *evictions)
{
    unsigned archived_count;
    uint64_t archive_usage;
    AcquireSRWLockExclusive(&cache_lock);
    const int known=shader_archive_usage(&archived_count,&archive_usage);
    ReleaseSRWLockExclusive(&cache_lock);
    if(!known)return 0;
    Entry entries[CACHE_ENTRIES+1];unsigned count=0,scanned=0;uint64_t total=0;
    if(!directory_batch_unavailable){
        if(inventory_directory_batch(entries,&count,&total))goto evict;
        // The cache directory is fixed for this process. Avoid probing twice
        // on subsequent writes in mixed directories or unsupported filesystems.
        directory_batch_unavailable=1;
    }
    WCHAR pattern[MAX_PATH],path[MAX_PATH];WIN32_FIND_DATAW data;
    swprintf(pattern,MAX_PATH,L"%ls\\*.dxbc",directory);
    HANDLE find=FindFirstFileW(pattern,&data);
    if(find==INVALID_HANDLE_VALUE)return GetLastError()==ERROR_FILE_NOT_FOUND;
    int ok=1;
    do {
        if(++scanned>1024){ok=0;break;}
        if((data.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) || !owned_name(data.cFileName))continue;
        if(count==CACHE_ENTRIES+1){ok=0;break;}
        Entry *e=&entries[count++];key_from_owned_name(data.cFileName,e->key);
        e->bytes=((uint64_t)data.nFileSizeHigh<<32)|data.nFileSizeLow;
        e->time=((uint64_t)data.ftLastWriteTime.dwHighDateTime<<32)|data.ftLastWriteTime.dwLowDateTime;
        total+=e->bytes;
    }while(FindNextFileW(find,&data));
    DWORD error=GetLastError();FindClose(find);
    if(!ok || error!=ERROR_NO_MORE_FILES)return 0;
evict:
    const uint64_t disk_for_loose = CACHE_BUDGET - archive_usage;
    while(count + archived_count >= CACHE_ENTRIES || total > disk_for_loose ||
          needed > disk_for_loose - total){
        if(!count)return 0;
        unsigned oldest=0;for(unsigned i=1;i<count;++i)if(entries[i].time<entries[oldest].time)oldest=i;
        if(!path_from_key(entries[oldest].key,path))return 0;
        if(!DeleteFileW(path))return 0;
        total-=entries[oldest].bytes;entries[oldest]=entries[--count];++*evictions;
    }
    return 1;
}
/* Disk mutations use the writer lock and the existing interprocess file lease.
 * The cache lock is held briefly for archive metadata, digest and counters. */
static void store_under_writer_lock(const WCHAR *path,const unsigned char key[32],ID3DBlob *code)
{
    Header h={"TRSHDC2"};SIZE_T bytes=ID3D10Blob_GetBufferSize(code);
    if(bytes<32 || bytes>BLOB_LIMIT)return;
    AcquireSRWLockExclusive(&cache_lock);
    const int hashed=digest_blob(code,h.digest);
    ReleaseSRWLockExclusive(&cache_lock);
    if(!hashed)return;
    memcpy(h.key,key,32);h.bytes=(uint32_t)bytes;
    WCHAR temporary[MAX_PATH];swprintf(temporary,MAX_PATH,L"%ls\\pending.tmp",directory);
    HANDLE file=CreateFileW(temporary,GENERIC_WRITE,FILE_SHARE_DELETE,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
    unsigned evictions=0;
    int written=0;
    if(file!=INVALID_HANDLE_VALUE) {
        const int ok=make_room(sizeof(h)+bytes,&evictions) && transfer(file,&h,sizeof(h),1) &&
            transfer(file,ID3D10Blob_GetBufferPointer(code),(DWORD)bytes,1);
        written=ok && MoveFileExW(temporary,path,MOVEFILE_REPLACE_EXISTING);
        if(!written)DeleteFileW(temporary);
        CloseHandle(file);
    }
    AcquireSRWLockExclusive(&cache_lock);
    profile_shader_cache.evictions+=evictions;
    if(written)++profile_shader_cache.writes;else ++profile_shader_cache.io_errors;
    ReleaseSRWLockExclusive(&cache_lock);
}

/* Caller holds writer_lock. Once queued, a prepared entry is visible
 * in memory, so its writer checks only already-persisted copies. */
static void store_prepared_under_writer_lock(const WCHAR *path,const unsigned char key[32],
                                             ID3DBlob *code,int writer_has_pending_entry)
{
    AcquireSRWLockExclusive(&cache_lock);
    ID3DBlob *existing=writer_has_pending_entry?checked_dxbc(load_disk(path,key)):load_dxbc(path,key);
    ReleaseSRWLockExclusive(&cache_lock);
    if(existing)ID3D10Blob_Release(existing);
    else store_under_writer_lock(path,key,code);
}

enum { PUBLICATION_SLOTS=8, PUBLICATION_BYTES=64*1024 };
typedef struct PendingShaderPublication {
    unsigned char key[32];
    ID3DBlob *code;
    size_t bytes;
    int prepared;
} PendingShaderPublication;
static PendingShaderPublication pending[PUBLICATION_SLOTS];
static unsigned pending_count,pending_active,pending_closed,pending_exit_registered;
static size_t pending_bytes;
static CONDITION_VARIABLE publication_done=CONDITION_VARIABLE_INIT;

static ID3DBlob *copy_shader_blob(ID3DBlob *code,size_t bytes)
{
    ID3DBlob *owned=NULL;
    if(FAILED(D3DCreateBlob(bytes,&owned)))return NULL;
    memcpy(ID3D10Blob_GetBufferPointer(owned),ID3D10Blob_GetBufferPointer(code),bytes);
    return owned;
}

static ID3DBlob *load_pending_publication(const unsigned char key[32])
{
    for(unsigned i=0;i<pending_count;++i) {
        if(memcmp(pending[i].key,key,32))continue;
        ID3DBlob *owned=copy_shader_blob(pending[i].code,pending[i].bytes);
        if(owned)++profile_shader_cache.hits;
        return owned;
    }
    return NULL;
}

static DWORD WINAPI run_publication(void *unused)
{
    (void)unused;
    AcquireSRWLockExclusive(&cache_lock);
    while(pending_count){
        const PendingShaderPublication work=pending[0];
        ReleaseSRWLockExclusive(&cache_lock);
        AcquireSRWLockExclusive(&writer_lock);
        WCHAR path[MAX_PATH];
        if(path_from_key(work.key,path)){
            if(work.prepared)store_prepared_under_writer_lock(path,work.key,work.code,1);
            else store_under_writer_lock(path,work.key,work.code);
        }
        ReleaseSRWLockExclusive(&writer_lock);
        AcquireSRWLockExclusive(&cache_lock);
        pending_bytes-=work.bytes;
        --pending_count;
        memmove(pending,pending+1,pending_count*sizeof(pending[0]));
        pending[pending_count]=(PendingShaderPublication){0};
        ID3D10Blob_Release(work.code);
    }
    pending_active=0;
    WakeAllConditionVariable(&publication_done);
    ReleaseSRWLockExclusive(&cache_lock);
    return 0;
}

static void wait_publication(void)
{
    while(pending_active)SleepConditionVariableSRW(&publication_done,&cache_lock,INFINITE,0);
}

static void stop_publication(void)
{
    AcquireSRWLockExclusive(&cache_lock);
    pending_closed=1;
    wait_publication();
    ReleaseSRWLockExclusive(&cache_lock);
}

static int queue_publication(const unsigned char key[32],ID3DBlob *code,const char *profile,int prepared)
{
    if(pending_closed || (!prepared && profile && strcmp(profile,"ps_5_0")))return 0;
    const size_t bytes=ID3D10Blob_GetBufferSize(code);
    if(bytes<32)return 0;
    for(unsigned i=0;i<pending_count;++i)if(!memcmp(pending[i].key,key,32))return 1;
    if(pending_count==PUBLICATION_SLOTS || bytes>PUBLICATION_BYTES-pending_bytes)return 0;
    if(!pending_exit_registered){
        if(atexit(stop_publication)!=0)return 0;
        pending_exit_registered=1;
    }
    // Prepared renderer bytecode is immutable. Existing cache clients can
    // mutate returned blobs, so their background writes still use a copy.
    ID3DBlob *owned=code;
    if(prepared)ID3D10Blob_AddRef(owned);
    else owned=copy_shader_blob(code,bytes);
    if(!owned)return 0;
    if(!pending_active){
        if(!QueueUserWorkItem(run_publication,NULL,WT_EXECUTEDEFAULT)){
            ID3D10Blob_Release(owned);
            return 0;
        }
        pending_active=1;
    }
    PendingShaderPublication *next=pending+pending_count++;
    memcpy(next->key,key,32);
    next->code=owned;
    next->bytes=bytes;
    next->prepared=prepared;
    pending_bytes+=bytes;
    return 1;
}

static HRESULT compile_policy(const void *source,SIZE_T length,
    const char *name,const char *entry,const char *profile,UINT flags1,UINT flags2,
    ID3DBlob **code,ID3DBlob **errors,int *compiled,int publish)
{
    WCHAR path[MAX_PATH];unsigned char key[32];int cache;
    if(code)*code=NULL;if(errors)*errors=NULL;if(compiled)*compiled=0;
    AcquireSRWLockExclusive(&cache_lock);
    cache=code && initialize() && key_path(source,length,name,entry,profile,flags1,flags2,key,path);
    if(cache && (*code=load_dxbc(path,key))){ReleaseSRWLockExclusive(&cache_lock);return S_OK;}
    if(cache)++profile_shader_cache.misses;
    ++profile_shader_cache.compiles;
    ReleaseSRWLockExclusive(&cache_lock);
    if(compiled)*compiled=1;
    ID3DBlob *diagnostics=NULL;
    /* Compile outside the lock so independent worker compiles can run together. */
    HRESULT result=D3DCompile(source,length,name,NULL,NULL,entry,profile,flags1,flags2,code,errors?errors:&diagnostics);
    if(publish && cache && result==S_OK && code && *code && !(errors?*errors:diagnostics)){
        int queued=0;
        if(publish==2){
            AcquireSRWLockExclusive(&cache_lock);
            queued=queue_publication(key,*code,profile,0);
            ReleaseSRWLockExclusive(&cache_lock);
        }
        if(!queued){
            AcquireSRWLockExclusive(&writer_lock);
            store_under_writer_lock(path,key,*code);
            ReleaseSRWLockExclusive(&writer_lock);
        }
    }
    if(diagnostics)ID3D10Blob_Release(diagnostics);
    return result;
}
HRESULT temp_d3d_shader_compile_cached(const void *source,SIZE_T length,
    const char *name,const char *entry,const char *profile,UINT flags1,UINT flags2,
    ID3DBlob **code,ID3DBlob **errors,int *compiled)
{
    return compile_policy(source,length,name,entry,profile,flags1,flags2,code,errors,compiled,1);
}
HRESULT temp_d3d_shader_compile_cached_background(const void *source,SIZE_T length,
    const char *name,const char *entry,const char *profile,UINT flags1,UINT flags2,
    ID3DBlob **code,ID3DBlob **errors,int *compiled)
{
    return compile_policy(source,length,name,entry,profile,flags1,flags2,code,errors,compiled,2);
}
HRESULT temp_d3d_shader_compile_deferred(const void *source,SIZE_T length,
    const char *name,const char *entry,const char *profile,UINT flags1,UINT flags2,
    ID3DBlob **code,ID3DBlob **errors,int *compiled)
{
    return compile_policy(source,length,name,entry,profile,flags1,flags2,code,errors,compiled,0);
}
HRESULT temp_d3d_shader_cache_lookup(const void *source,SIZE_T length,
    const char *name,const char *entry,const char *profile,UINT flags1,UINT flags2,ID3DBlob **code)
{
    WCHAR path[MAX_PATH];unsigned char key[32];
    if(!code)return E_POINTER;*code=NULL;
    AcquireSRWLockExclusive(&cache_lock);
    int cache=initialize() && key_path(source,length,name,entry,profile,flags1,flags2,key,path);
    if(cache)*code=load_dxbc(path,key);
    if(cache && !*code)++profile_shader_cache.misses;
    ReleaseSRWLockExclusive(&cache_lock);return *code?S_OK:S_FALSE;
}
static void publish_prepared(const void *source,SIZE_T length,const char *name,const char *entry,
    const char *profile,UINT flags1,UINT flags2,ID3DBlob *code,int has_diagnostics,int background)
{
    if(!code || has_diagnostics)return;
    SIZE_T bytes=ID3D10Blob_GetBufferSize(code);if(bytes<32 || bytes>BLOB_LIMIT)return;
    const unsigned char *raw=ID3D10Blob_GetBufferPointer(code);uint32_t container_size;memcpy(&container_size,raw+24,4);
    if(memcmp(raw,"DXBC",4) || container_size!=bytes)return;
    WCHAR path[MAX_PATH];unsigned char key[32];
    AcquireSRWLockExclusive(&cache_lock);
    const int cache=initialize() && key_path(source,length,name,entry,profile,flags1,flags2,key,path);
    const int queued=cache && background && queue_publication(key,code,profile,1);
    ReleaseSRWLockExclusive(&cache_lock);
    if(!cache || queued)return;
    AcquireSRWLockExclusive(&writer_lock);
    store_prepared_under_writer_lock(path,key,code,0);
    ReleaseSRWLockExclusive(&writer_lock);
}

void temp_d3d_shader_cache_publish(const void *source,SIZE_T length,
    const char *name,const char *entry,const char *profile,UINT flags1,UINT flags2,ID3DBlob *code,int has_diagnostics)
{
    publish_prepared(source,length,name,entry,profile,flags1,flags2,code,has_diagnostics,0);
}

void temp_d3d_shader_cache_publish_prepared_background(const void *source,SIZE_T length,
    const char *name,const char *entry,const char *profile,UINT flags1,UINT flags2,ID3DBlob *code,int has_diagnostics)
{
    publish_prepared(source,length,name,entry,profile,flags1,flags2,code,has_diagnostics,1);
}

HRESULT temp_d3d_shader_cache_lookup_dxil(const void *source,SIZE_T length,const char *entry,
    const char *profile,const TempDxilCacheIdentity *identity,const uint32_t *options,
    unsigned option_count,TempDxilCacheKey *key,ID3DBlob **record)
{
    if(!key || !record)return E_POINTER;
    *record=NULL;
    key->valid=0;
    if(!source || !length || length>BLOB_LIMIT || !entry || !profile || !identity ||
       !options || !option_count || option_count>16)return S_FALSE;
    const size_t entry_bytes=strlen(entry),profile_bytes=strlen(profile);
    if(entry_bytes>64 || profile_bytes>32)return S_FALSE;
    const uint32_t fields[]={1u,(uint32_t)length,(uint32_t)entry_bytes,(uint32_t)profile_bytes,option_count};
    const void *parts[]={"TRDXIL01",fields,identity->digest,source,entry,profile,options};
    const ULONG sizes[]={8,sizeof(fields),sizeof(identity->digest),(ULONG)length,(ULONG)entry_bytes,
                         (ULONG)profile_bytes,option_count*sizeof(*options)};
    WCHAR path[MAX_PATH];
    AcquireSRWLockExclusive(&cache_lock);
    key->valid=initialize() && hash_parts(parts,sizes,7,key->digest) && path_from_key(key->digest,path);
    if(key->valid){
        *record=load(path,key->digest);
        TempDxilCacheHeader header;
        if(*record && !temp_d3d_shader_cache_read_dxil(*record,&header)){
            ID3D10Blob_Release(*record);
            *record=NULL;
            ++profile_shader_cache.invalid;
        }
        if(!*record)++profile_shader_cache.misses;
    }
    ReleaseSRWLockExclusive(&cache_lock);
    return *record?S_OK:S_FALSE;
}

void temp_d3d_shader_cache_publish_dxil(const TempDxilCacheKey *key,ID3DBlob *record)
{
    TempDxilCacheHeader header;
    if(!key || !key->valid || !temp_d3d_shader_cache_read_dxil(record,&header))return;
    AcquireSRWLockExclusive(&cache_lock);
    const int queued=queue_publication(key->digest,record,NULL,0);
    ReleaseSRWLockExclusive(&cache_lock);
    if(!queued){
        WCHAR path[MAX_PATH];
        AcquireSRWLockExclusive(&writer_lock);
        if(path_from_key(key->digest,path))store_under_writer_lock(path,key->digest,record);
        ReleaseSRWLockExclusive(&writer_lock);
    }
}

void temp_d3d_shader_cache_stats(TempD3DShaderCacheStats *out)
{
    if(!out)return;
    AcquireSRWLockShared(&cache_lock);*out=profile_shader_cache;ReleaseSRWLockShared(&cache_lock);
}

unsigned temp_d3d_shader_cache_maintain(void)
{
    AcquireSRWLockExclusive(&cache_lock);
    wait_publication();
    ReleaseSRWLockExclusive(&cache_lock);
    AcquireSRWLockExclusive(&writer_lock);
    AcquireSRWLockExclusive(&cache_lock);
    const unsigned retired = enabled ? maintain_shader_generation() : 0;
    ReleaseSRWLockExclusive(&cache_lock);
    ReleaseSRWLockExclusive(&writer_lock);
    return retired;
}
