/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan unit test for #55 (R1): cshash-timebase-fixup-revalidation.patch
 * 256 B streaming window restore across arbitrary 4-byte boundary offsets for
 * 40 B (tb_abs), 60 B (tb_cont_22g100), and 92 B (tb_cont_24a446) sequences. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static volatile uint32_t ml_timebase_user_fixups = 1u;

static const uint32_t tb_abs_patched[10] = {
    0xd5033fdf, 0xf9400061, 0xd53be040, 0xf9400062, 0xeb02003f,
    0x54ffff81, 0x8b400800, 0x8b010000, 0xd65f03c0, 0xd53be0c0
};
static const uint32_t tb_abs_orig[10] = {
    0xd5033fdf, 0xf9400061, 0xd53be040, 0xf9400062, 0xeb02003f,
    0x54ffff81, 0x8b010000, 0xd65f03c0, 0xf9400061, 0xd53be0c0
};
static const uint32_t tb_cont_22g100_patched[7] = {
    0xd5033fdf, 0xd53be049, 0x8b490929, 0xd503201f, 0xf9400d08,
    0x8b090100, 0xa9417bfd
};
static const uint32_t tb_cont_22g100_orig[7] = {
    0xd53cfac9, 0x14000003, 0xd5033fdf, 0xd53be049, 0xf9400d08,
    0x8b090100, 0xa9417bfd
};
static const uint32_t tb_cont_24a446_patched[6] = {
    0xd5033fdf, 0xd53be049, 0x8b490929, 0xf9400d08, 0x8b090100,
    0xd65f03c0
};
static const uint32_t tb_cont_24a446_orig[7] = {
    0xd53cfac9, 0x14000003, 0xd5033fdf, 0xd53be049, 0xf9400d08,
    0x8b090100, 0xd65f03c0
};

static inline void tb_patch_window_slice(uint8_t *dst, const uint8_t *page, size_t win_off,
                                         size_t win_len, bool *restored, size_t byte_off,
                                         const void *repl, size_t repl_len) {
    const size_t win_end = win_off + win_len;
    const size_t rep_end = byte_off + repl_len;
    if (rep_end <= win_off || byte_off >= win_end) {
        return;
    }
    if (!*restored) {
        memcpy(dst, page + win_off, win_len);
        *restored = true;
    }
    const size_t ov_start = byte_off > win_off ? byte_off : win_off;
    const size_t ov_end = rep_end < win_end ? rep_end : win_end;
    memcpy(dst + (ov_start - win_off),
           (const uint8_t *)repl + (ov_start - byte_off), ov_end - ov_start);
}

static bool ml_timebase_user_restore_window(const void *page, size_t page_size,
                                            size_t win_off, void *dst, size_t win_len) {
    const uint8_t *page_b = page;
    const uint32_t *in_w = page;
    uint8_t *dst_b = dst;
    const size_t nwords = page_size / sizeof(uint32_t);
    const size_t max_seq = 92;
    size_t scan_start_b = win_off > max_seq ? (win_off - max_seq) : 0;
    size_t scan_end_b = win_off + win_len + max_seq;
    bool restored = false;

    if (ml_timebase_user_fixups == 0 || page_size < sizeof(tb_abs_patched) ||
        (page_size & 3) != 0 || win_len == 0 || win_off + win_len > page_size) {
        return false;
    }
    if (scan_end_b > page_size) {
        scan_end_b = page_size;
    }
    const size_t i_start = scan_start_b / sizeof(uint32_t);
    const size_t i_end = scan_end_b / sizeof(uint32_t);
    for (size_t i = i_start; i < i_end && i + 10 <= nwords; i++) {
        if (in_w[i] == tb_abs_patched[0] &&
            memcmp(&in_w[i], tb_abs_patched, sizeof(tb_abs_patched)) == 0) {
            tb_patch_window_slice(dst_b, page_b, win_off, win_len, &restored,
                                  i * 4, tb_abs_orig, sizeof(tb_abs_orig));
        }
    }
    for (size_t i = i_start; i < i_end && i + 15 <= nwords; i++) {
        if (in_w[i] == 0x54000101 &&
            in_w[i + 8] == tb_cont_22g100_patched[0] &&
            memcmp(&in_w[i + 8], tb_cont_22g100_patched, sizeof(tb_cont_22g100_patched)) == 0) {
            const uint32_t orig_br = 0x54000141;
            tb_patch_window_slice(dst_b, page_b, win_off, win_len, &restored,
                                  i * 4, &orig_br, sizeof(orig_br));
            tb_patch_window_slice(dst_b, page_b, win_off, win_len, &restored,
                                  (i + 8) * 4, tb_cont_22g100_orig, sizeof(tb_cont_22g100_orig));
        }
    }
    for (size_t i = i_start; i < i_end && i + 23 <= nwords; i++) {
        if (in_w[i] == 0x54000201 &&
            in_w[i + 16] == tb_cont_24a446_patched[0] &&
            memcmp(&in_w[i + 16], tb_cont_24a446_patched, sizeof(tb_cont_24a446_patched)) == 0) {
            const uint32_t orig_br = 0x54000241;
            tb_patch_window_slice(dst_b, page_b, win_off, win_len, &restored,
                                  i * 4, &orig_br, sizeof(orig_br));
            tb_patch_window_slice(dst_b, page_b, win_off, win_len, &restored,
                                  (i + 16) * 4, tb_cont_24a446_orig, sizeof(tb_cont_24a446_orig));
        }
    }
    return restored;
}

static void stream_restore_page(const uint8_t *page, size_t size, uint8_t *out) {
    uint8_t window[256];
    size_t off = 0;
    while (off < size) {
        size_t chunk = size - off;
        if (chunk > sizeof(window)) chunk = sizeof(window);
        if (ml_timebase_user_restore_window(page, size, off, window, chunk)) {
            memcpy(out + off, window, chunk);
        } else {
            memcpy(out + off, page + off, chunk);
        }
        off += chunk;
    }
}

static void fill_pattern(uint8_t *buf, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        buf[i] = (uint8_t)((i * 37u + 13u) & 0xffu);
    }
}

int main(void) {
    enum { kPage = 16384 };
    uint8_t patched[kPage];
    uint8_t expected[kPage];
    uint8_t actual[kPage];

    /* 1. 40 B tb_abs across every 4-byte offset straddling 256 B boundary */
    for (size_t off = 216; off <= 256; off += 4) {
        fill_pattern(patched, kPage);
        fill_pattern(expected, kPage);
        memcpy(patched + off, tb_abs_patched, sizeof(tb_abs_patched));
        memcpy(expected + off, tb_abs_orig, sizeof(tb_abs_orig));
        stream_restore_page(patched, kPage, actual);
        assert(memcmp(actual, expected, kPage) == 0);
    }

    /* 2. 60 B tb_cont_22g100 across every 4-byte offset straddling 256 B boundary */
    for (size_t off = 196; off <= 256; off += 4) {
        fill_pattern(patched, kPage);
        fill_pattern(expected, kPage);
        const uint32_t p_br = 0x54000101u;
        const uint32_t o_br = 0x54000141u;
        memcpy(patched + off, &p_br, 4);
        memcpy(patched + off + 32, tb_cont_22g100_patched, sizeof(tb_cont_22g100_patched));
        memcpy(expected + off, &o_br, 4);
        memcpy(expected + off + 32, tb_cont_22g100_orig, sizeof(tb_cont_22g100_orig));
        stream_restore_page(patched, kPage, actual);
        assert(memcmp(actual, expected, kPage) == 0);
    }

    /* 3. 92 B tb_cont_24a446 across every 4-byte offset straddling 256 B boundary */
    for (size_t off = 164; off <= 256; off += 4) {
        fill_pattern(patched, kPage);
        fill_pattern(expected, kPage);
        const uint32_t p_br = 0x54000201u;
        const uint32_t o_br = 0x54000241u;
        memcpy(patched + off, &p_br, 4);
        memcpy(patched + off + 64, tb_cont_24a446_patched, sizeof(tb_cont_24a446_patched));
        memcpy(expected + off, &o_br, 4);
        memcpy(expected + off + 64, tb_cont_24a446_orig, sizeof(tb_cont_24a446_orig));
        stream_restore_page(patched, kPage, actual);
        assert(memcmp(actual, expected, kPage) == 0);
    }

    /* 4. Back-to-back cross-boundary sequences + tail of 16 KiB page */
    fill_pattern(patched, kPage);
    fill_pattern(expected, kPage);
    const uint32_t p22 = 0x54000101u, o22 = 0x54000141u;
    const uint32_t p24 = 0x54000201u, o24 = 0x54000241u;
    memcpy(patched + 240, tb_abs_patched, sizeof(tb_abs_patched));
    memcpy(expected + 240, tb_abs_orig, sizeof(tb_abs_orig));
    memcpy(patched + 492, &p22, 4);
    memcpy(patched + 492 + 32, tb_cont_22g100_patched, sizeof(tb_cont_22g100_patched));
    memcpy(expected + 492, &o22, 4);
    memcpy(expected + 492 + 32, tb_cont_22g100_orig, sizeof(tb_cont_22g100_orig));
    memcpy(patched + kPage - 92, &p24, 4);
    memcpy(patched + kPage - 92 + 64, tb_cont_24a446_patched, sizeof(tb_cont_24a446_patched));
    memcpy(expected + kPage - 92, &o24, 4);
    memcpy(expected + kPage - 92 + 64, tb_cont_24a446_orig, sizeof(tb_cont_24a446_orig));
    stream_restore_page(patched, kPage, actual);
    assert(memcmp(actual, expected, kPage) == 0);

    printf("PASS: test_nuwa_cshash_overlap_host\n");
    return 0;
}
