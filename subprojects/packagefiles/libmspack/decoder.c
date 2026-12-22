#include <limits.h>
#include <string.h>
#include <sys/types.h>

#include "lzx.h"
#include "system.h"

#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#else
#define EXPORT __attribute__((visibility("default")))
#endif

struct buffer {
    struct mspack_file file;
    unsigned char* data;
    size_t size;
    size_t pos;
};

static int read_buffer(struct mspack_file* file, void* dst, int bytes) {
    struct buffer* buf = (struct buffer*)file;
    size_t count = (size_t)bytes;

    if (count > buf->size - buf->pos) count = buf->size - buf->pos;

    memcpy(dst, buf->data + buf->pos, count);
    buf->pos += count;
    return (int)count;
}

static int write_buffer(struct mspack_file* file, void* src, int bytes) {
    struct buffer* buf = (struct buffer*)file;
    size_t count = (size_t)bytes;

    if (count > buf->size - buf->pos) return -1;

    memcpy(buf->data + buf->pos, src, count);
    buf->pos += count;
    return bytes;
}

EXPORT int decode_lzx(const void* src, size_t src_size, void* dst,
                      size_t dst_size) {
    if (!src || !dst || !src_size || !dst_size || dst_size > INT_MAX)
        return MSPACK_ERR_ARGS;

    struct buffer input = {{0}, (unsigned char*)src, src_size, 0};
    struct buffer output = {{0}, dst, dst_size, 0};

    struct mspack_system system = *mspack_default_system;
    system.read = read_buffer;
    system.write = write_buffer;

    struct lzxd_stream* stream = lzxd_init(&system, &input.file, &output.file,
                                           17, 0, 4096, (off_t)dst_size, 0);

    if (!stream) return MSPACK_ERR_NOMEMORY;

    int result = lzxd_decompress(stream, (off_t)dst_size);
    lzxd_free(stream);

    if (result == MSPACK_ERR_OK && output.pos != dst_size)
        return MSPACK_ERR_WRITE;

    return result;
}
