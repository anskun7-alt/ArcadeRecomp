/* SPDX-License-Identifier: GPL-3.0-only */
/* An empty language data library for ICU, in place of its own of 33 MB. Qt loads ICU, and the Nintendo 64's picture part loads
   Qt for a settings window that we never open: nothing asks for any language. ICU itself can be built with such an empty one
   ("stubdata"): whoever asks is told that there is no data. The form: a header, and a table of contents with nothing in it. */
#include <stdint.h>
__declspec(dllexport) const struct {
    uint16_t size; uint8_t magic[2];
    uint16_t info_size, reserved; uint8_t big_endian, charset, char_size, reserved2, format[4], format_version[4], data_version[4];
    uint8_t pad[8];
    uint32_t count, reserved3; uint64_t none;
} __attribute__((aligned(16))) ICU_DATA = { 32, { 0xda, 0x27 }, 20, 0, 0, 0, 2, 0, { 'T', 'o', 'C', 'P' }, { 1, 0, 0, 0 }, { 0 }, { 0 }, 0, 0, 0 };
