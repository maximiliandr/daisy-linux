/* SPDX-License-Identifier: LGPL-2.1-or-later */
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define DS_WIDTH 78
#define DS_HEIGHT 62
#define DS_PROFILE "daisy-sigfm-multiscale-78x62-v1"
#define DS_MAX_POINTS 512
#define DS_MAX_BLOB (20 + DS_MAX_POINTS * 132 * 4)
int ds_extract(const uint8_t *pixels, size_t length, uint8_t **out, size_t *out_length);
int ds_validate(const uint8_t *data, size_t length);
int ds_match(const uint8_t *a, size_t na, const uint8_t *b, size_t nb);
#ifdef __cplusplus
}
#endif
