/*
 * Copyright (c) 2026 Luca Machiedo
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include "runara/text.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb-ot.h>
#include <hb.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define STB_DS_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
#include "vendor/stb_ds.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#undef STBDS_ADDRESSOF
#define STBDS_ADDRESSOF(typevar, value) ((__typeof__(typevar)[1]){value})
#endif

struct rn_text_font_slot_t {
  char      *path;
  uint32_t   size, index, raster_size;
  FT_Face    face;
  hb_font_t *hb;
  float      scale;
  bool       attempted;
};

struct rn_text_font_source_t {
  FILE *file;
  struct rn_text_font_table_t {
    uint32_t   key, offset, length;
    hb_blob_t *blob;
  } *tables;
};

struct rn_text_font_manager_t {
  FT_Library                   library;
  struct rn_text_font_slot_t **slots;
  struct {
    char                 *key;
    rn_text_font_handle_t value;
  } *handles;
  struct {
    char      *key;
    hb_face_t *value;
  } *sources;
  struct {
    uint64_t                key;
    struct rn_text_glyph_t *value;
  } *glyphs;
};

static char      *_font_key(const char *path, uint32_t size, uint32_t index);
static uint32_t   _font_u32(const uint8_t *bytes);
static void       _font_source_free(void *data);
static hb_blob_t *_font_table(hb_face_t *face, hb_tag_t tag, void *data);
static hb_face_t *_font_source(struct rn_text_font_manager_t *manager,
                               const char *path, uint32_t index);
static struct rn_text_font_slot_t                    *
_font_open(struct rn_text_font_manager_t *manager,
                              rn_text_font_handle_t          handle);
static uint8_t    *_font_resize(const uint8_t *pixels, uint32_t width,
                                uint32_t height, uint32_t new_width,
                                uint32_t new_height);
static rn_result_t _font_rasterize(struct rn_text_font_slot_t *slot,
                                   uint32_t                    index,
                                   struct rn_text_glyph_t    **out);

static char *_font_key(const char *path, uint32_t size, uint32_t index) {
  size_t length = strlen(path);
  if (length > SIZE_MAX - 32)
    return NULL;

  char *key = malloc(length + 32);
  if (key)
    snprintf(key, length + 32, "%u:%u:%s", size, index, path);

  return key;
}

static uint32_t _font_u32(const uint8_t *bytes) {
  return (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 |
         (uint32_t)bytes[2] << 8 | bytes[3];
}

static void _font_source_free(void *data) {
  struct rn_text_font_source_t *source = data;
  for (ptrdiff_t i = 0; i < hmlen(source->tables); i++) {
    if (source->tables[i].blob)
      hb_blob_destroy(source->tables[i].blob);
  }

  hmfree(source->tables);
  fclose(source->file);
  free(source);
}

static hb_blob_t *_font_table(hb_face_t *face, hb_tag_t tag, void *data) {
  (void)face;
  struct rn_text_font_source_t *source = data;
  ptrdiff_t                     index = hmgeti(source->tables, tag);
  if (index < 0)
    return hb_blob_get_empty();

  struct rn_text_font_table_t *table = &source->tables[index];
  if (table->blob)
    return hb_blob_reference(table->blob);

  /* read tables only when shaping asks for them, especially for emoji fonts */
  char *bytes = malloc(table->length);
  if (!bytes)
    return hb_blob_get_empty();

  if (fseek(source->file, table->offset, SEEK_SET) ||
      fread(bytes, 1, table->length, source->file) != table->length) {
    free(bytes);
    return hb_blob_get_empty();
  }

  table->blob = hb_blob_create(bytes, table->length, HB_MEMORY_MODE_WRITABLE,
                               bytes, free);
  return hb_blob_reference(table->blob);
}

static hb_face_t *_font_source(struct rn_text_font_manager_t *manager,
                               const char *path, uint32_t index) {
  char *key = _font_key(path, 0, index);
  if (!key)
    return NULL;

  ptrdiff_t found = shgeti(manager->sources, key);
  if (found >= 0) {
    free(key);
    return manager->sources[found].value;
  }

  FILE *file = fopen(path, "rb");
  if (!file) {
    free(key);
    return NULL;
  }

  uint8_t header[16];
  bool    valid = !fseek(file, 0, SEEK_END);
  long    length = valid ? ftell(file) : -1;
  valid = valid && length >= 12 && !fseek(file, 0, SEEK_SET) &&
          fread(header, 1, 12, file) == 12;
  /* collection table offsets still refer to the start of the whole file */
  if (valid && !memcmp(header, "ttcf", 4)) {
    valid = index < _font_u32(header + 8) &&
            !fseek(file, 12L + (long)index * 4, SEEK_SET) &&
            fread(header, 1, 4, file) == 4;
    uint32_t offset = valid ? _font_u32(header) : 0;
    valid = valid && offset <= (uint64_t)length - 12 &&
            !fseek(file, offset, SEEK_SET) && fread(header, 1, 12, file) == 12;
  } else {
    valid = valid && index == 0;
  }

  if (!valid) {
    fclose(file);
    free(key);
    return NULL;
  }

  hb_face_t *face = NULL;
  uint32_t   signature = _font_u32(header);
  if (signature == 0x00010000 || signature == HB_TAG('O', 'T', 'T', 'O') ||
      signature == HB_TAG('t', 'r', 'u', 'e') ||
      signature == HB_TAG('t', 'y', 'p', '1')) {
    struct rn_text_font_source_t *source = calloc(1, sizeof(*source));
    if (!source) {
      fclose(file);
      free(key);
      return NULL;
    }

    source->file = file;
    unsigned count = (unsigned)header[4] << 8 | header[5];
    for (unsigned i = 0; i < count; i++) {
      if (fread(header, 1, 16, file) != 16) {
        valid = false;
        break;
      }

      struct rn_text_font_table_t table = {
          .key = _font_u32(header),
          .offset = _font_u32(header + 8),
          .length = _font_u32(header + 12),
      };
      if ((uint64_t)table.offset + table.length > (uint64_t)length) {
        valid = false;
        break;
      }

      hmputs(source->tables, table);
    }

    if (!valid) {
      _font_source_free(source);
      free(key);
      return NULL;
    }

    face = hb_face_create_for_tables(_font_table, source, _font_source_free);
  } else {
    fclose(file);
    hb_blob_t *blob = hb_blob_create_from_file_or_fail(path);
    if (blob) {
      face = hb_face_create(blob, index);
      hb_blob_destroy(blob);
    }
  }

  if (!face || face == hb_face_get_empty()) {
    if (face)
      hb_face_destroy(face);

    free(key);
    return NULL;
  }

  shput(manager->sources, key, face);
  free(key);
  return face;
}

static struct rn_text_font_slot_t *
_font_open(struct rn_text_font_manager_t *manager,
           rn_text_font_handle_t          handle) {
  if (!manager || handle >= (uint64_t)arrlen(manager->slots))
    return NULL;

  struct rn_text_font_slot_t *slot = manager->slots[handle];
  /* remember failures too, so a bad font is not reopened every frame */
  if (slot->attempted)
    return slot->hb ? slot : NULL;

  slot->attempted = true;
  if (FT_New_Face(manager->library, slot->path, slot->index, &slot->face))
    return NULL;

  FT_Face face = slot->face;
  slot->raster_size = slot->size;
  if (face->num_fixed_sizes > 0) {
    /* prefer the smallest strike above the request, then the largest below */
    int      best = -1;
    uint32_t best_size = 0;
    for (int i = 0; i < face->num_fixed_sizes; i++) {
      uint32_t size = face->available_sizes[i].height > 0
                          ? (uint32_t)face->available_sizes[i].height
                          : (uint32_t)(face->available_sizes[i].y_ppem >> 6);
      if (size &&
          (best < 0 ||
           (size >= slot->size &&
            (best_size < slot->size || size < best_size)) ||
           (size < slot->size && best_size < slot->size && size > best_size))) {
        best = i;
        best_size = size;
      }
    }

    if (best < 0 || FT_Select_Size(face, best))
      return NULL;

    slot->raster_size = best_size;
  } else if (FT_Set_Pixel_Sizes(face, 0, slot->size)) {
    return NULL;
  }

  hb_face_t *source = _font_source(manager, slot->path, slot->index);
  if (!source)
    return NULL;

  slot->hb = hb_font_create(source);
  if (slot->hb == hb_font_get_empty()) {
    slot->hb = NULL;
    return NULL;
  }

  hb_ot_font_set_funcs(slot->hb);
  hb_font_set_scale(slot->hb, (int)slot->raster_size * 64,
                    (int)slot->raster_size * 64);
  slot->scale = (float)slot->size / slot->raster_size;
  return slot;
}

static uint8_t *_font_resize(const uint8_t *pixels, uint32_t width,
                             uint32_t height, uint32_t new_width,
                             uint32_t new_height) {
  if ((uint64_t)new_width * new_height > SIZE_MAX / 4)
    return NULL;

  uint8_t *out = malloc((size_t)new_width * new_height * 4);
  if (!out)
    return NULL;

  /* a widened triangle filter keeps downscaled bitmap strikes from aliasing */
  float sx = (float)width / new_width, sy = (float)height / new_height;
  float rx = fmaxf(sx, 1), ry = fmaxf(sy, 1);
  for (uint32_t y = 0; y < new_height; y++) {
    float cy = (y + 0.5f) * sy - 0.5f;
    int   first_y = (int)ceilf(cy - ry), last_y = (int)floorf(cy + ry);
    for (uint32_t x = 0; x < new_width; x++) {
      float cx = (x + 0.5f) * sx - 0.5f;
      int   first_x = (int)ceilf(cx - rx), last_x = (int)floorf(cx + rx);
      float sum[4] = {0}, weight = 0;
      for (int iy = first_y; iy <= last_y; iy++) {
        if (iy < 0 || (uint32_t)iy >= height)
          continue;

        float wy = fmaxf(0, 1 - fabsf(iy - cy) / ry);
        for (int ix = first_x; ix <= last_x; ix++) {
          if (ix < 0 || (uint32_t)ix >= width)
            continue;

          float          w = wy * fmaxf(0, 1 - fabsf(ix - cx) / rx);
          const uint8_t *pixel = pixels + ((size_t)iy * width + ix) * 4;
          for (int c = 0; c < 4; c++) {
            sum[c] += pixel[c] * w;
          }

          weight += w;
        }
      }

      for (int c = 0; c < 4; c++) {
        out[((size_t)y * new_width + x) * 4 + c] =
            weight > 0 ? (uint8_t)fminf(255, roundf(sum[c] / weight)) : 0;
      }
    }
  }

  return out;
}

static rn_result_t _font_rasterize(struct rn_text_font_slot_t *slot,
                                   uint32_t                    index,
                                   struct rn_text_glyph_t    **out) {
  FT_Int32 flags = FT_LOAD_RENDER;
  if (slot->face->num_fixed_sizes > 0)
    flags |= FT_LOAD_COLOR;

  if (FT_Load_Glyph(slot->face, index, flags))
    return RN_ERROR_BACKEND;

  FT_GlyphSlot glyph = slot->face->glyph;
  FT_Bitmap   *bitmap = &glyph->bitmap;
  uint32_t     width = bitmap->width, height = bitmap->rows;
  if ((uint64_t)width * height > SIZE_MAX / 4)
    return RN_ERROR_OVERFLOW;

  struct rn_text_glyph_t *result = calloc(1, sizeof(*result));
  if (!result)
    return RN_ERROR_OUT_OF_MEMORY;

  uint8_t *pixels = width && height ? malloc((size_t)width * height * 4) : NULL;
  if (width && height && !pixels) {
    free(result);
    return RN_ERROR_OUT_OF_MEMORY;
  }

  for (uint32_t y = 0; y < height; y++) {
    const uint8_t *row = bitmap->buffer + (ptrdiff_t)y * bitmap->pitch;
    for (uint32_t x = 0; x < width; x++) {
      uint8_t *pixel = pixels + ((size_t)y * width + x) * 4;
      if (bitmap->pixel_mode == FT_PIXEL_MODE_BGRA) {
        /* FreeType gives us premultiplied BGRA; Runara expects straight RGBA */
        unsigned alpha = row[x * 4 + 3];
        for (unsigned c = 0; c < 3; c++) {
          unsigned value =
              alpha ? (row[x * 4 + 2 - c] * 255u + alpha / 2) / alpha : 0;
          pixel[c] = (uint8_t)(value > 255 ? 255 : value);
        }

        pixel[3] = (uint8_t)alpha;
      } else {
        unsigned alpha;
        if (bitmap->pixel_mode == FT_PIXEL_MODE_GRAY) {
          alpha = bitmap->num_grays > 1
                      ? row[x] * 255u / (bitmap->num_grays - 1)
                      : 0;
        } else if (bitmap->pixel_mode == FT_PIXEL_MODE_MONO) {
          alpha = row[x / 8] & (0x80u >> (x % 8)) ? 255 : 0;
        } else {
          free(pixels);
          free(result);
          return RN_ERROR_BACKEND;
        }

        pixel[0] = pixel[1] = pixel[2] = 255;
        pixel[3] = (uint8_t)alpha;
      }
    }
  }

  result->bearing_x = glyph->bitmap_left;
  result->bearing_y = glyph->bitmap_top;
  if (width && height && slot->scale != 1) {
    uint32_t new_width = (uint32_t)fmaxf(1, roundf(width * slot->scale));
    uint32_t new_height = (uint32_t)fmaxf(1, roundf(height * slot->scale));
    uint8_t *resized =
        _font_resize(pixels, width, height, new_width, new_height);
    free(pixels);
    if (!resized) {
      free(result);
      return RN_ERROR_OUT_OF_MEMORY;
    }

    pixels = resized;
    width = new_width;
    height = new_height;
    result->bearing_x = (int32_t)roundf(result->bearing_x * slot->scale);
    result->bearing_y = (int32_t)roundf(result->bearing_y * slot->scale);
  }

  result->width = width;
  result->height = height;
  result->pixels = pixels;
  *out = result;
  return RN_OK;
}

rn_result_t rn_text_font_manager_init(struct rn_text_font_manager_t **manager) {
  if (!manager)
    return RN_ERROR_INVALID_ARGUMENT;

  *manager = NULL;
  struct rn_text_font_manager_t *result = calloc(1, sizeof(*result));
  if (!result)
    return RN_ERROR_OUT_OF_MEMORY;

  if (FT_Init_FreeType(&result->library)) {
    free(result);
    return RN_ERROR_BACKEND;
  }

  sh_new_strdup(result->handles);
  sh_new_strdup(result->sources);
  *manager = result;
  return RN_OK;
}

void rn_text_font_manager_fini(struct rn_text_font_manager_t *manager) {
  if (!manager)
    return;

  for (ptrdiff_t i = 0; i < hmlen(manager->glyphs); i++) {
    free((void *)manager->glyphs[i].value->pixels);
    free(manager->glyphs[i].value);
  }

  for (ptrdiff_t i = 0; i < arrlen(manager->slots); i++) {
    struct rn_text_font_slot_t *slot = manager->slots[i];
    if (slot->hb)
      hb_font_destroy(slot->hb);

    if (slot->face)
      FT_Done_Face(slot->face);

    free(slot->path);
    free(slot);
  }

  for (ptrdiff_t i = 0; i < shlen(manager->sources); i++) {
    hb_face_destroy(manager->sources[i].value);
  }

  hmfree(manager->glyphs);
  shfree(manager->handles);
  shfree(manager->sources);
  arrfree(manager->slots);
  FT_Done_FreeType(manager->library);
  free(manager);
}

rn_result_t rn_text_font_load(struct rn_text_font_manager_t *manager,
                              const char *path, uint32_t size,
                              uint32_t               face_index,
                              rn_text_font_handle_t *font) {
  if (!manager || !path || !*path || !font || !size || size > INT_MAX / 64 ||
      face_index > INT_MAX)
    return RN_ERROR_INVALID_ARGUMENT;

  char *key = _font_key(path, size, face_index);
  if (!key)
    return RN_ERROR_OUT_OF_MEMORY;

  ptrdiff_t found = shgeti(manager->handles, key);
  if (found >= 0) {
    *font = manager->handles[found].value;
    free(key);
    return RN_OK;
  }

  if ((uint64_t)arrlen(manager->slots) >= UINT32_MAX) {
    free(key);
    return RN_ERROR_OVERFLOW;
  }

  /* registration stays lazy; rasterization opens the face on first use */
  struct rn_text_font_slot_t *slot = calloc(1, sizeof(*slot));
  char                       *copy = malloc(strlen(path) + 1);
  if (!slot || !copy) {
    free(slot);
    free(copy);
    free(key);
    return RN_ERROR_OUT_OF_MEMORY;
  }

  strcpy(copy, path);
  slot->path = copy;
  slot->size = size;
  slot->index = face_index;
  *font = (rn_text_font_handle_t)arrlen(manager->slots);
  arrput(manager->slots, slot);
  shput(manager->handles, key, *font);
  free(key);
  return RN_OK;
}

rn_result_t rn_text_font_at_size(struct rn_text_font_manager_t *manager,
                                 rn_text_font_handle_t font, uint32_t size,
                                 rn_text_font_handle_t *resized) {
  if (!manager || font >= (uint64_t)arrlen(manager->slots))
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_text_font_slot_t *slot = manager->slots[font];
  return rn_text_font_load(manager, slot->path, size, slot->index, resized);
}

rn_result_t rn_text_font_is_scalable(struct rn_text_font_manager_t *manager,
                                     rn_text_font_handle_t          font) {
  struct rn_text_font_slot_t *slot = _font_open(manager, font);
  if (!slot)
    return RN_ERROR_INVALID_ARGUMENT;

  return FT_IS_SCALABLE(slot->face) ? RN_OK : RN_ERROR_INVALID_ARGUMENT;
}

rn_result_t rn_text_font_metrics(struct rn_text_font_manager_t *manager,
                                 rn_text_font_handle_t          font,
                                 struct rn_text_font_metrics_t *metrics) {
  if (!metrics)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_text_font_slot_t *slot = _font_open(manager, font);
  if (!slot)
    return RN_ERROR_INVALID_ARGUMENT;

  FT_Size_Metrics m = slot->face->size->metrics;
  FT_Pos          height =
      m.height > m.ascender - m.descender ? m.height : m.ascender - m.descender;
  *metrics = (struct rn_text_font_metrics_t){
      .requested_size = slot->size,
      .raster_size = slot->raster_size,
      .ascender = (int32_t)(m.ascender >> 6),
      .descender = (int32_t)((-m.descender + 63) >> 6),
      .line_height = (int32_t)((height + 63) >> 6),
      .scale = slot->scale,
      .colored = slot->face->num_fixed_sizes > 0,
  };
  return RN_OK;
}

rn_result_t rn_text_font_requested_size(struct rn_text_font_manager_t *manager,
                                        rn_text_font_handle_t          font,
                                        uint32_t                      *size) {
  if (!manager || !size || font >= (uint64_t)arrlen(manager->slots))
    return RN_ERROR_INVALID_ARGUMENT;

  *size = manager->slots[font]->size;
  return RN_OK;
}

rn_result_t rn_text_font_ascender(struct rn_text_font_manager_t *manager,
                                  rn_text_font_handle_t          font,
                                  int32_t                       *ascender) {
  if (!ascender)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_text_font_metrics_t metrics;
  rn_result_t result = rn_text_font_metrics(manager, font, &metrics);
  if (result == RN_OK)
    *ascender = metrics.ascender;

  return result;
}

rn_result_t rn_text_font_descender(struct rn_text_font_manager_t *manager,
                                   rn_text_font_handle_t          font,
                                   int32_t                       *descender) {
  if (!descender)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_text_font_metrics_t metrics;
  rn_result_t result = rn_text_font_metrics(manager, font, &metrics);
  if (result == RN_OK)
    *descender = metrics.descender;

  return result;
}

rn_result_t rn_text_font_line_height(struct rn_text_font_manager_t *manager,
                                     rn_text_font_handle_t          font,
                                     int32_t                       *height) {
  if (!height)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_text_font_metrics_t metrics;
  rn_result_t result = rn_text_font_metrics(manager, font, &metrics);
  if (result == RN_OK)
    *height = metrics.line_height;

  return result;
}

rn_result_t rn_text_font_scale(struct rn_text_font_manager_t *manager,
                               rn_text_font_handle_t font, float *scale) {
  if (!scale)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_text_font_metrics_t metrics;
  rn_result_t result = rn_text_font_metrics(manager, font, &metrics);
  if (result == RN_OK)
    *scale = metrics.scale;

  return result;
}

rn_result_t rn_text_font_is_colored(struct rn_text_font_manager_t *manager,
                                    rn_text_font_handle_t font, bool *colored) {
  if (!colored)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_text_font_metrics_t metrics;
  rn_result_t result = rn_text_font_metrics(manager, font, &metrics);
  if (result == RN_OK)
    *colored = metrics.colored;

  return result;
}

rn_result_t
rn_text_font_get_or_load_glyph(struct rn_text_font_manager_t *manager,
                               rn_text_font_handle_t font, uint32_t glyph_index,
                               const struct rn_text_glyph_t **glyph) {
  if (!glyph)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_text_font_slot_t *slot = _font_open(manager, font);
  if (!slot)
    return RN_ERROR_INVALID_ARGUMENT;

  uint64_t  key = (uint64_t)font << 32 | glyph_index;
  ptrdiff_t found = hmgeti(manager->glyphs, key);
  if (found >= 0) {
    *glyph = manager->glyphs[found].value;
    return RN_OK;
  }

  struct rn_text_glyph_t *loaded;
  rn_result_t             result = _font_rasterize(slot, glyph_index, &loaded);
  if (result != RN_OK)
    return result;

  hmput(manager->glyphs, key, loaded);
  *glyph = loaded;
  return RN_OK;
}

rn_result_t rn_text_font_shape_text_with_props(
    struct rn_text_font_manager_t *manager, const char *text, size_t length,
    uint8_t bidi_level, uint32_t script_tag, rn_text_font_handle_t font,
    struct rn_text_shaped_glyph_t **glyphs, size_t *count) {
  if (!text || length > INT_MAX || !glyphs || !count)
    return RN_ERROR_INVALID_ARGUMENT;

  *glyphs = NULL;
  *count = 0;
  struct rn_text_font_slot_t *slot = _font_open(manager, font);
  if (!slot)
    return RN_ERROR_INVALID_ARGUMENT;

  hb_buffer_t *buffer = hb_buffer_create();
  hb_buffer_add_utf8(buffer, text, (int)length, 0, (int)length);
  hb_buffer_set_direction(buffer,
                          bidi_level & 1 ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
  hb_buffer_set_script(buffer, hb_script_from_iso15924_tag(script_tag));
  hb_buffer_guess_segment_properties(buffer);
  hb_shape(slot->hb, buffer, NULL, 0);
  if (!hb_buffer_allocation_successful(buffer)) {
    hb_buffer_destroy(buffer);
    return RN_ERROR_OUT_OF_MEMORY;
  }

  unsigned             length_out;
  hb_glyph_info_t     *infos = hb_buffer_get_glyph_infos(buffer, &length_out);
  hb_glyph_position_t *positions = hb_buffer_get_glyph_positions(buffer, NULL);
  struct rn_text_shaped_glyph_t *out =
      length_out ? malloc((size_t)length_out * sizeof(*out)) : NULL;
  if (length_out && !out) {
    hb_buffer_destroy(buffer);
    return RN_ERROR_OUT_OF_MEMORY;
  }

  for (unsigned i = 0; i < length_out; i++) {
    out[i] = (struct rn_text_shaped_glyph_t){
        .glyph_idx = infos[i].codepoint,
        .cluster = infos[i].cluster,
        .x_adv = positions[i].x_advance / 64.0f,
        .y_adv = positions[i].y_advance / 64.0f,
        .x_off = positions[i].x_offset / 64.0f,
        .y_off = positions[i].y_offset / 64.0f,
    };
  }

  hb_buffer_destroy(buffer);
  *glyphs = out;
  *count = length_out;
  return RN_OK;
}

void rn_text_font_shaped_glyphs_free(struct rn_text_shaped_glyph_t *glyphs) {
  free(glyphs);
}

rn_result_t rn_text_font_supports_text(struct rn_text_font_manager_t *manager,
                                       rn_text_font_handle_t          font,
                                       const char *text, size_t length,
                                       uint8_t bidi_level, uint32_t script_tag,
                                       bool *supported) {
  if (!manager || !supported || !text || length > INT_MAX ||
      font >= (uint64_t)arrlen(manager->slots))
    return RN_ERROR_INVALID_ARGUMENT;

  /* fallback probes need shaping tables, not a fully opened raster face */
  struct rn_text_font_slot_t *slot = manager->slots[font];
  hb_face_t *source = _font_source(manager, slot->path, slot->index);
  if (!source)
    return RN_ERROR_INVALID_ARGUMENT;

  hb_font_t   *probe = hb_font_create(source);
  hb_buffer_t *buffer = hb_buffer_create();
  if (probe == hb_font_get_empty()) {
    hb_font_destroy(probe);
    hb_buffer_destroy(buffer);
    return RN_ERROR_OUT_OF_MEMORY;
  }

  hb_ot_font_set_funcs(probe);
  hb_font_set_scale(probe, (int)slot->size * 64, (int)slot->size * 64);
  hb_buffer_add_utf8(buffer, text, (int)length, 0, (int)length);
  hb_buffer_set_direction(buffer,
                          bidi_level & 1 ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
  hb_buffer_set_script(buffer, hb_script_from_iso15924_tag(script_tag));
  hb_buffer_guess_segment_properties(buffer);
  hb_shape(probe, buffer, NULL, 0);
  rn_result_t result =
      hb_buffer_allocation_successful(buffer) ? RN_OK : RN_ERROR_OUT_OF_MEMORY;
  unsigned         count;
  hb_glyph_info_t *glyphs = hb_buffer_get_glyph_infos(buffer, &count);
  *supported = result == RN_OK;
  for (unsigned i = 0; i < count; i++) {
    if (!glyphs[i].codepoint) {
      *supported = false;
      break;
    }
  }

  hb_buffer_destroy(buffer);
  hb_font_destroy(probe);
  return result;
}
