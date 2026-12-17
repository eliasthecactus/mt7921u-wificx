/*
 * SPDX-License-Identifier: BSD-3-Clause
 * Portable C11 core types, endian helpers, bitfields, and status codes
 * for the MT7921U Windows ARM64 WiFiCx driver and host test suite.
 */

#ifndef MT7921U_TYPES_H
#define MT7921U_TYPES_H

#include <stdbool.h>
#include <stddef.h>

#if defined(_KERNEL_MODE)
/* The WDK has no <stdint.h>, and the one from the compiler clashes with the kernel-mode CRT headers. */
typedef signed char        int8_t;
typedef short              int16_t;
typedef int                int32_t;
typedef long long          int64_t;
typedef unsigned char      uint8_t;
typedef unsigned short     uint16_t;
typedef unsigned int       uint32_t;
typedef unsigned long long uint64_t;
#else
#include <stdint.h>
#endif

#if defined(_MSC_VER)
#define MT7921U_PACKED_BEGIN __pragma(pack(push, 1))
#define MT7921U_PACKED_END   __pragma(pack(pop))
#else
#define MT7921U_PACKED_BEGIN _Pragma("pack(push, 1)")
#define MT7921U_PACKED_END   _Pragma("pack(pop)")
#endif

#if defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 201112L)
#define MT7921U_STATIC_ASSERT(cond, msg) _Static_assert((cond), msg)
#elif defined(_MSC_VER)
#define MT7921U_STATIC_ASSERT(cond, msg) static_assert((cond), msg)
#else
#define MT7921U_STATIC_ASSERT(cond, msg)
#endif

#define MT_ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

#define MT_BIT(n)            (1u << (n))
#define MT_BIT64(n)          (1ull << (n))
#define MT_GENMASK(hi, lo)   (((~0u) - (1u << (lo)) + 1u) & (~0u >> (31u - (hi))))

static inline uint32_t mt_field_shift(uint32_t mask)
{
    uint32_t shift = 0;
    while (mask != 0u && (mask & 1u) == 0u) {
        mask >>= 1u;
        shift++;
    }
    return shift;
}

static inline uint32_t mt_field_prep(uint32_t mask, uint32_t val)
{
    return (val << mt_field_shift(mask)) & mask;
}

static inline uint32_t mt_field_get(uint32_t mask, uint32_t reg)
{
    return (reg & mask) >> mt_field_shift(mask);
}

static inline size_t mt_round_up4(size_t n)
{
    return (n + 3u) & ~(size_t)3u;
}

static inline uint16_t mt_get_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8u));
}

static inline void mt_put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8u) & 0xffu);
}

static inline uint32_t mt_get_le32(const uint8_t *p)
{
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8u) |
           ((uint32_t)p[2] << 16u) |
           ((uint32_t)p[3] << 24u);
}

static inline void mt_put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8u) & 0xffu);
    p[2] = (uint8_t)((v >> 16u) & 0xffu);
    p[3] = (uint8_t)((v >> 24u) & 0xffu);
}

static inline uint64_t mt_get_le64(const uint8_t *p)
{
    return ((uint64_t)mt_get_le32(p)) |
           ((uint64_t)mt_get_le32(p + 4) << 32u);
}

static inline uint16_t mt_get_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8u) | (uint16_t)p[1]);
}

static inline uint32_t mt_get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24u) |
           ((uint32_t)p[1] << 16u) |
           ((uint32_t)p[2] << 8u) |
           ((uint32_t)p[3]);
}

static inline void mt_put_be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8u);
    p[1] = (uint8_t)(v & 0xffu);
}

static inline void mt_put_be32(uint8_t *p, uint32_t v)
{
    mt_put_be16(p, (uint16_t)(v >> 16u));
    mt_put_be16(p + 2, (uint16_t)(v & 0xffffu));
}

static inline bool mt_mac_is_broadcast(const uint8_t mac[6])
{
    return (mac[0] & mac[1] & mac[2] & mac[3] & mac[4] & mac[5]) == 0xffu;
}

static inline bool mt_mac_is_zero(const uint8_t mac[6])
{
    return (mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]) == 0u;
}

static inline bool mt_mac_is_multicast(const uint8_t mac[6])
{
    return (mac[0] & 0x01u) != 0u;
}

static inline bool mt_mac_equal(const uint8_t a[6], const uint8_t b[6])
{
    for (int i = 0; i < 6; i++) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

typedef enum mt_status {
    MT_OK = 0,
    MT_ERR_INVALID_ARG = -1,
    MT_ERR_BUFFER_TOO_SMALL = -2,
    MT_ERR_BAD_FORMAT = -3,
    MT_ERR_SEQ_MISMATCH = -4,
    MT_ERR_FW_REJECTED = -5,
    MT_ERR_UNSUPPORTED = -6,
    MT_ERR_TIMEOUT = -7,
    MT_ERR_IO = -8,
    MT_ERR_NO_MEM = -9
} mt_status_t;

#endif /* MT7921U_TYPES_H */
