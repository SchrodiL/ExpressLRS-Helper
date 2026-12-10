#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "v2_assets.h"

#define V2_IMAGE_MAX_PALETTE 256

bool v2_image_decode(const v2_asset_entry_t *e, uint8_t *dst, size_t dst_len);
bool v2_image_decode_frame(const v2_asset_entry_t *e, uint16_t frame,
                           uint8_t *dst, size_t dst_len);
/* Valid only after a successful decode; points to palette_count entries. */
const uint16_t *v2_image_palette(const v2_asset_entry_t *e);
void v2_image_blit(const uint8_t *indices, uint16_t w, uint16_t h,
                   const uint16_t *palette, int x, int y);
void v2_image_blit_dim(const uint8_t *indices, uint16_t w, uint16_t h,
                       const uint16_t *palette, int x, int y, uint8_t dim);
