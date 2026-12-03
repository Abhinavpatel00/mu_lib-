#pragma once
#ifndef MU_MMAP_STORE_H
#define MU_MMAP_STORE_H

/*
 * mu_mmap_store.h -- cross-platform read-only, read-write, and copy-on-write
 * memory-mapped structured storage with flush, resize, madvise hints, and
 * typed file header validation.
 *
 * Problem & insufficiency of existing components:
 *   - mu_files.h provides read-only private mmap only (mu_files_mmap_read); it
 *     does not support persistent MAP_SHARED writable stores, file growth +
 *     remap, msync durability barriers, OS prefetch/access hints, or typed
 *     checksummed file headers.
 *
 * Memory layout & design:
 *   - Zero-copy view directly backed by OS virtual-memory page cache.
 *   - Supports POSIX (mmap/msync/ftruncate/posix_madvise) & Win32
 *     (CreateFileMapping/MapViewOfFile/FlushViewOfFile).
 *   - Optional 32B mu_mmap_header at byte 0 validated via magic/version and
 *     fast mu_hash_bytes_fast checksum (~70 GB/s).
 */

#include "mu_common.h"
#include "mu_hash_table.h"

#if defined(_WIN32)
#  include <windows.h>
#else
#  include <unistd.h>
#  include <sys/stat.h>
#  include <sys/types.h>
#  include <fcntl.h>
#  include <sys/mman.h>
#endif

MU_BEGIN_EXTERN_C

typedef enum mu_mmap_mode
{
    MU_MMAP_READ_ONLY     = 0,
    MU_MMAP_READ_WRITE    = 1,
    MU_MMAP_COPY_ON_WRITE = 2
} mu_mmap_mode;

typedef enum mu_mmap_hint
{
    MU_MMAP_HINT_NORMAL     = 0,
    MU_MMAP_HINT_SEQUENTIAL = 1,
    MU_MMAP_HINT_RANDOM     = 2,
    MU_MMAP_HINT_WILLNEED   = 3
} mu_mmap_hint;

typedef struct mu_mmap_header
{
    uint32_t magic;
    uint16_t version;
    uint16_t flags;
    uint64_t payload_bytes;
    uint64_t record_count;
    uint64_t checksum;
} mu_mmap_header;

MU_STATIC_ASSERT(sizeof(mu_mmap_header) == 32u, "mu_mmap_header size");

typedef struct mu_mmap_store
{
    void*        data;
    uint64_t     size;
    mu_mmap_mode mode;
#if defined(_WIN32)
    HANDLE       h_file;
    HANDLE       h_map;
#else
    int          fd;
#endif
} mu_mmap_store;

MU_INLINE void mu_mmap_store__reset(mu_mmap_store* s)
{
    MU_MEMSET(s, 0, sizeof(*s));
#if defined(_WIN32)
    s->h_file = INVALID_HANDLE_VALUE;
    s->h_map  = NULL;
#else
    s->fd     = -1;
#endif
}

MU_INLINE bool mu_mmap__map_fd(mu_mmap_store* s, uint64_t size)
{
    s->data = NULL;
    s->size = size;
    if (size == 0u)
        return true;

#if defined(_WIN32)
    if ((uint64_t)(SIZE_T)size != size)
        return false;
    DWORD prot = PAGE_READONLY;
    DWORD acc  = FILE_MAP_READ;
    if (s->mode == MU_MMAP_READ_WRITE)
    {
        prot = PAGE_READWRITE;
        acc  = FILE_MAP_ALL_ACCESS;
    }
    else if (s->mode == MU_MMAP_COPY_ON_WRITE)
    {
        prot = PAGE_WRITECOPY;
        acc  = FILE_MAP_COPY;
    }
    HANDLE m = CreateFileMappingA(s->h_file, NULL, prot, 0, 0, NULL);
    if (!m)
        return false;
    void* view = MapViewOfFile(m, acc, 0, 0, (SIZE_T)size);
    if (!view)
    {
        CloseHandle(m);
        return false;
    }
    s->h_map = m;
    s->data  = view;
    return true;
#else
    if (size > (uint64_t)SIZE_MAX)
        return false;
    int prot  = PROT_READ;
    int flags = MAP_PRIVATE;
    if (s->mode == MU_MMAP_READ_WRITE)
    {
        prot  = PROT_READ | PROT_WRITE;
        flags = MAP_SHARED;
    }
    else if (s->mode == MU_MMAP_COPY_ON_WRITE)
    {
        prot  = PROT_READ | PROT_WRITE;
        flags = MAP_PRIVATE;
    }
    void* view = mmap(NULL, (size_t)size, prot, flags, s->fd, 0);
    if (view == MAP_FAILED)
        return false;
    s->data = view;
    return true;
#endif
}

MU_INLINE void mu_mmap_store_close(mu_mmap_store* s)
{
    if (!s)
        return;
#if defined(_WIN32)
    if (s->data && s->size > 0u)
        UnmapViewOfFile(s->data);
    if (s->h_map)
        CloseHandle(s->h_map);
    if (s->h_file != INVALID_HANDLE_VALUE)
        CloseHandle(s->h_file);
#else
    if (s->data && s->size > 0u)
        munmap(s->data, (size_t)s->size);
    if (s->fd >= 0)
        close(s->fd);
#endif
    mu_mmap_store__reset(s);
}

MU_INLINE bool mu_mmap_store_open(
    mu_mmap_store* s, const char* path, mu_mmap_mode mode, uint64_t min_bytes_if_rw)
{
    MU_ASSERT(s);
    mu_mmap_store__reset(s);
    if (!path)
        return false;

    s->mode = mode;

#if defined(_WIN32)
    DWORD access = (mode == MU_MMAP_READ_WRITE) ? (GENERIC_READ | GENERIC_WRITE) : GENERIC_READ;
    DWORD disp   = (mode == MU_MMAP_READ_WRITE) ? OPEN_ALWAYS : OPEN_EXISTING;
    HANDLE hf    = CreateFileA(path, access, FILE_SHARE_READ, NULL, disp, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE)
        return false;
    s->h_file = hf;

    LARGE_INTEGER cur;
    if (!GetFileSizeEx(hf, &cur))
    {
        mu_mmap_store_close(s);
        return false;
    }
    uint64_t size = (uint64_t)cur.QuadPart;
    if (mode == MU_MMAP_READ_WRITE && min_bytes_if_rw > size)
    {
        LARGE_INTEGER target;
        target.QuadPart = (LONGLONG)min_bytes_if_rw;
        if (!SetFilePointerEx(hf, target, NULL, FILE_BEGIN) || !SetEndOfFile(hf))
        {
            mu_mmap_store_close(s);
            return false;
        }
        size = min_bytes_if_rw;
    }
    if (!mu_mmap__map_fd(s, size))
    {
        mu_mmap_store_close(s);
        return false;
    }
    return true;
#else
    int oflags = (mode == MU_MMAP_READ_WRITE) ? (O_RDWR | O_CREAT) : O_RDONLY;
    int fd     = open(path, oflags, 0644);
    if (fd < 0)
        return false;
    s->fd = fd;

    struct stat st;
    if (fstat(fd, &st) != 0)
    {
        mu_mmap_store_close(s);
        return false;
    }
    uint64_t size = (uint64_t)st.st_size;
    if (mode == MU_MMAP_READ_WRITE && min_bytes_if_rw > size)
    {
        if (ftruncate(fd, (off_t)min_bytes_if_rw) != 0)
        {
            mu_mmap_store_close(s);
            return false;
        }
        size = min_bytes_if_rw;
    }
    if (!mu_mmap__map_fd(s, size))
    {
        mu_mmap_store_close(s);
        return false;
    }
    return true;
#endif
}

MU_INLINE bool mu_mmap_store_resize(mu_mmap_store* s, uint64_t new_size)
{
    if (!s || s->mode != MU_MMAP_READ_WRITE)
        return false;

#if defined(_WIN32)
    if (s->h_file == INVALID_HANDLE_VALUE)
        return false;
    if (s->data && s->size > 0u)
    {
        UnmapViewOfFile(s->data);
        s->data = NULL;
    }
    if (s->h_map)
    {
        CloseHandle(s->h_map);
        s->h_map = NULL;
    }
    LARGE_INTEGER target;
    target.QuadPart = (LONGLONG)new_size;
    if (!SetFilePointerEx(s->h_file, target, NULL, FILE_BEGIN) || !SetEndOfFile(s->h_file))
        return false;
    return mu_mmap__map_fd(s, new_size);
#else
    if (s->fd < 0)
        return false;
    if (s->data && s->size > 0u)
    {
        munmap(s->data, (size_t)s->size);
        s->data = NULL;
    }
    if (ftruncate(s->fd, (off_t)new_size) != 0)
        return false;
    return mu_mmap__map_fd(s, new_size);
#endif
}

MU_INLINE bool mu_mmap_store_flush(
    const mu_mmap_store* s, uint64_t offset, uint64_t bytes, bool synchronous)
{
    if (!s || !s->data || s->mode != MU_MMAP_READ_WRITE)
        return false;
    if (offset > s->size)
        return false;
    uint64_t avail = s->size - offset;
    uint64_t len   = (bytes == 0u || bytes > avail) ? avail : bytes;
    if (len == 0u)
        return true;

#if defined(_WIN32)
    if (!FlushViewOfFile((const uint8_t*)s->data + offset, (SIZE_T)len))
        return false;
    if (synchronous && !FlushFileBuffers(s->h_file))
        return false;
    return true;
#else
    if (msync((uint8_t*)s->data + offset, (size_t)len, synchronous ? MS_SYNC : MS_ASYNC) != 0)
        return false;
    if (synchronous && fsync(s->fd) != 0)
        return false;
    return true;
#endif
}

MU_INLINE bool mu_mmap_store_advise(
    const mu_mmap_store* s, uint64_t offset, uint64_t bytes, mu_mmap_hint hint)
{
    if (!s || !s->data || offset > s->size)
        return false;
    uint64_t avail = s->size - offset;
    uint64_t len   = (bytes == 0u || bytes > avail) ? avail : bytes;
    if (len == 0u)
        return true;

#if !defined(_WIN32) && defined(POSIX_MADV_NORMAL)
    int advice = POSIX_MADV_NORMAL;
    switch (hint)
    {
        case MU_MMAP_HINT_SEQUENTIAL: advice = POSIX_MADV_SEQUENTIAL; break;
        case MU_MMAP_HINT_RANDOM:     advice = POSIX_MADV_RANDOM; break;
        case MU_MMAP_HINT_WILLNEED:   advice = POSIX_MADV_WILLNEED; break;
        default:                      advice = POSIX_MADV_NORMAL; break;
    }
    return posix_madvise((uint8_t*)s->data + offset, (size_t)len, advice) == 0;
#else
    MU_UNUSED(hint);
    return true;
#endif
}

MU_INLINE void* mu_mmap_store_payload_mut(mu_mmap_store* s, uint64_t header_offset)
{
    if (!s || !s->data || s->mode == MU_MMAP_READ_ONLY || header_offset > s->size)
        return NULL;
    return (uint8_t*)s->data + header_offset;
}

MU_INLINE const void* mu_mmap_store_payload_const(const mu_mmap_store* s, uint64_t header_offset)
{
    if (!s || !s->data || header_offset > s->size)
        return NULL;
    return (const uint8_t*)s->data + header_offset;
}

MU_INLINE bool mu_mmap_store_write_header(
    mu_mmap_store* s, uint32_t magic, uint16_t version, uint64_t payload_bytes, uint64_t record_count)
{
    if (!s || !s->data || s->mode != MU_MMAP_READ_WRITE)
        return false;
    if (payload_bytes > UINT64_MAX - sizeof(mu_mmap_header))
        return false;
    if (sizeof(mu_mmap_header) + payload_bytes > s->size)
        return false;

    mu_mmap_header hdr;
    hdr.magic         = magic;
    hdr.version       = version;
    hdr.flags         = 0u;
    hdr.payload_bytes = payload_bytes;
    hdr.record_count  = record_count;
    hdr.checksum      = mu_hash_bytes(
        (const uint8_t*)s->data + sizeof(mu_mmap_header), (size_t)payload_bytes, 0x9E3779B97F4A7C15ull);
    MU_MEMCPY(s->data, &hdr, sizeof(hdr));
    return true;
}

MU_INLINE bool mu_mmap_store_validate_header(
    const mu_mmap_store* s, uint32_t expected_magic, uint16_t expected_version,
    bool verify_checksum, mu_mmap_header* out_hdr)
{
    if (!s || !s->data || s->size < sizeof(mu_mmap_header))
        return false;

    mu_mmap_header hdr;
    MU_MEMCPY(&hdr, s->data, sizeof(hdr));
    if (hdr.magic != expected_magic || hdr.version != expected_version)
        return false;
    if (hdr.payload_bytes > s->size - sizeof(mu_mmap_header))
        return false;
    if (verify_checksum)
    {
        uint64_t h = mu_hash_bytes(
            (const uint8_t*)s->data + sizeof(mu_mmap_header),
            (size_t)hdr.payload_bytes, 0x9E3779B97F4A7C15ull);
        if (h != hdr.checksum)
            return false;
    }
    if (out_hdr)
        *out_hdr = hdr;
    return true;
}

MU_END_EXTERN_C

#endif /* MU_MMAP_STORE_H */
