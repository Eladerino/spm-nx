// curl_mbedtls_shim.c — bridge libcurl's mbed TLS backend to the runtime's
// vendored mbed TLS 3.6.7.
//
// The portlibs switch-curl (7.69.1-6, mbed TLS backend) was compiled against
// the portlibs mbed TLS 2.28 headers, so its backend calls the 2.28 API:
//   mbedtls_md5_starts_ret / update_ret / finish_ret
//   mbedtls_sha256_starts_ret / update_ret / finish_ret / sha256_ret
//   mbedtls_net_send
// The runtime links the vendored mbed TLS 3.6.7 instead, whose API dropped
// the "_ret" suffix (3.0 renamed them: mbedtls_md5_starts() now returns int)
// and whose config disables NET_C (no net_send). Linking the portlibs 2.28
// libs as well is not an option: both archives define mbedtls_md5_starts /
// mbedtls_sha256_starts, so the link would fail on duplicate symbols.
// This file defines exactly the eight symbols curl's backend needs, on top
// of the vendored 3.6.7:
//
//   md5: the 2.28 and 3.6 context structs are field-identical
//   (total[2], state[4], buffer[64]), so the wrappers pass the caller's
//   context straight through to the vendored functions. A _Static_assert
//   pins the size so a layout drift fails the build instead of corrupting
//   a digest at runtime.
//   sha256: 3.6 moved buffer first (2.28: total, state, buffer, is224;
//   3.6: buffer, total, state, is224), same size, so the wrappers
//   translate the context across the call and back. The one-shot
//   sha256_ret takes no context and passes straight through.
//   net_send: mirrors horizon_mbedtls.c's net_recv over libnx's BSD
//   sockets (send instead of recv, WANT_WRITE instead of WANT_READ).
//
// Only the net_send path runs in the updater's use (HTTPS GET); the md5 /
// sha256 wrappers exist for curl's Digest-auth code, which the updater
// never triggers, but they must link and be correct if called.
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>

#include <mbedtls/build_info.h>
#include <mbedtls/md5.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/sha256.h>
#include <mbedtls/ssl.h>

#include <switch.h>

// The 2.28 API names are not declared by the vendored 3.6.7 headers (3.0
// dropped the "_ret" suffix), so they are declared here. The definitions
// below are the only ones in the binary: the portlibs 2.28 libs are never
// linked, so there is nothing for them to collide with.

// --- MD5 (2.28 and 3.6 context structs are field-identical) ----------------

_Static_assert(sizeof(mbedtls_md5_context) == 88,
               "vendored md5 context size changed; re-check the shim");

int mbedtls_md5_starts_ret(mbedtls_md5_context *ctx)
{
    return mbedtls_md5_starts(ctx);
}

int mbedtls_md5_update_ret(mbedtls_md5_context *ctx,
                           const unsigned char *input, size_t ilen)
{
    return mbedtls_md5_update(ctx, input, ilen);
}

int mbedtls_md5_finish_ret(mbedtls_md5_context *ctx,
                           unsigned char output[16])
{
    return mbedtls_md5_finish(ctx, output);
}

// --- SHA-256 (3.6 moved buffer first; translate across the call) -----------

// mbed TLS 2.28's sha256 context layout (what libcurl's backend allocated
// and passes in). 3.6: buffer[64], total[2], state[8], is224.
typedef struct {
    uint32_t total[2];
    uint32_t state[8];
    unsigned char buffer[64];
    int is224;
} sha256_ctx_228;

_Static_assert(sizeof(sha256_ctx_228) == 108,
               "2.28 sha256 context size changed; re-check the shim");
#if defined(MBEDTLS_SHA224_C)
_Static_assert(sizeof(mbedtls_sha256_context) == 108,
               "vendored sha256 context size changed; re-check the shim");
#else
_Static_assert(sizeof(mbedtls_sha256_context) == 104,
               "vendored sha256 context size changed; re-check the shim");
#endif

static void sha256_228_to_367(const sha256_ctx_228 *in,
                              mbedtls_sha256_context *out)
{
    memcpy(out->MBEDTLS_PRIVATE(buffer), in->buffer,
           sizeof(out->MBEDTLS_PRIVATE(buffer)));
    memcpy(out->MBEDTLS_PRIVATE(total), in->total,
           sizeof(out->MBEDTLS_PRIVATE(total)));
    memcpy(out->MBEDTLS_PRIVATE(state), in->state,
           sizeof(out->MBEDTLS_PRIVATE(state)));
#if defined(MBEDTLS_SHA224_C)
    out->MBEDTLS_PRIVATE(is224) = in->is224;
#else
    (void) in->is224; // vendored build has no SHA-224; curl only uses SHA-256
#endif
}

static void sha256_367_to_228(const mbedtls_sha256_context *in,
                              sha256_ctx_228 *out)
{
    memcpy(out->buffer, in->MBEDTLS_PRIVATE(buffer), sizeof(out->buffer));
    memcpy(out->total, in->MBEDTLS_PRIVATE(total), sizeof(out->total));
    memcpy(out->state, in->MBEDTLS_PRIVATE(state), sizeof(out->state));
#if defined(MBEDTLS_SHA224_C)
    out->is224 = in->MBEDTLS_PRIVATE(is224);
#endif
}

int mbedtls_sha256_starts_ret(mbedtls_sha256_context *ctx, int is224)
{
    // ctx arrives in the 2.28 layout; translate, call, translate back.
    sha256_ctx_228 *caller = (sha256_ctx_228 *) (void *) ctx;
    mbedtls_sha256_context local;
    sha256_228_to_367(caller, &local);
    const int ret = mbedtls_sha256_starts(&local, is224);
    sha256_367_to_228(&local, caller);
    return ret;
}

int mbedtls_sha256_update_ret(mbedtls_sha256_context *ctx,
                              const unsigned char *input, size_t ilen)
{
    sha256_ctx_228 *caller = (sha256_ctx_228 *) (void *) ctx;
    mbedtls_sha256_context local;
    sha256_228_to_367(caller, &local);
    const int ret = mbedtls_sha256_update(&local, input, ilen);
    sha256_367_to_228(&local, caller);
    return ret;
}

int mbedtls_sha256_finish_ret(mbedtls_sha256_context *ctx,
                              unsigned char output[32])
{
    sha256_ctx_228 *caller = (sha256_ctx_228 *) (void *) ctx;
    mbedtls_sha256_context local;
    sha256_228_to_367(caller, &local);
    const int ret = mbedtls_sha256_finish(&local, output);
    sha256_367_to_228(&local, caller);
    return ret;
}

int mbedtls_sha256_ret(const unsigned char *input, size_t ilen,
                       unsigned char output[32], int is224)
{
    // One-shot: no context, so no layout to translate.
    return mbedtls_sha256(input, ilen, output, is224);
}

// --- net_send (mirrors horizon_mbedtls.c's net_recv, for send) -------------

// Same contract as net_sockets.c's version: bytes written, or an mbed TLS
// error. The runtime's config disables NET_C, so the vendored library does
// not provide this; libcurl's backend needs it to write TLS records.
int mbedtls_net_send(void *ctx, const unsigned char *buf, size_t len)
{
    const int fd = ((mbedtls_net_context *) ctx)->fd;
    if (fd < 0) {
        return MBEDTLS_ERR_NET_INVALID_CONTEXT;
    }
    const ssize_t ret = send(fd, buf, len, 0);
    if (ret >= 0) {
        return (int) ret;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        return MBEDTLS_ERR_SSL_WANT_WRITE;
    }
    if (errno == EPIPE || errno == ECONNRESET) {
        return MBEDTLS_ERR_NET_CONN_RESET;
    }
    return MBEDTLS_ERR_NET_SEND_FAILED;
}
