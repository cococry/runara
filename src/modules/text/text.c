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
#include "src/internal.h"

#include <hb.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unicode/ubidi.h>
#include <unicode/ubrk.h>
#include <unicode/uchar.h>
#include <unicode/utext.h>
#include <unicode/utf8.h>

#include "vendor/stb_ds.h"
#if defined(__GNUC__)
#undef STBDS_ADDRESSOF
#define STBDS_ADDRESSOF(typevar, value) ((__typeof__(typevar)[1]){value})
#endif

#define RN_TEXT_RECENT_GLYPHS 128
#define RN_TEXT_RECENT_LAYOUTS 128

#define RN_TEXT_TRY(expression)                                                \
  do {                                                                         \
    rn_result_t status_ = (expression);                                        \
    if (status_ != RN_OK)                                                      \
      return status_;                                                          \
  } while (0)

struct rn_text_rich_t {
  const struct rn_text_styled_span_t *spans;
  size_t                              count;
  const size_t                       *ends;
  const char                         *runs_key;
};

struct rn_text_token_t {
  size_t start, end;
  float  width;
};

struct rn_text_cache_entry_t {
  char                         *key;
  void                         *value;
  struct rn_text_cache_entry_t *previous, *next;
};

struct rn_text_cache_t {
  struct {
    char                         *key;
    struct rn_text_cache_entry_t *value;
  }                            *map;
  struct rn_text_cache_entry_t *first, *last;
  size_t                        capacity;
  void (*release)(void *);
};

struct rn_text_shape_t {
  size_t                         references, count;
  struct rn_text_shaped_glyph_t *glyphs;
  rn_text_font_handle_t          font, raster;
  float                          scale;
  uint32_t                       size;
  bool                           colored;
};

struct rn_text_cluster_t {
  size_t start, end, first, count;
  float  x, advance;
};

struct rn_text_run_t {
  struct rn_text_shape_t   *shape;
  struct rn_text_cluster_t *clusters;
  size_t                    start, end;
  bool                      rtl;
  float                     width;
};

struct rn_text_runs_t {
  size_t                references, length;
  char                 *value;
  size_t               *graphemes;
  size_t               *words;
  struct rn_text_run_t *runs;
};

struct rn_text_slice_t {
  size_t   run;
  uint32_t first, count, span;
  float    width, inset;
  bool     cut_right;
};

struct rn_text_line_t {
  struct rn_text_slice_t *slices;
  size_t                  start, end;
  float                   width;
  bool                    rtl;
};

struct rn_text_layout_t {
  size_t                          references;
  struct rn_text_layout_metrics_t metrics;
  struct rn_text_runs_t          *runs;
  struct rn_text_line_t          *lines;
};

struct rn_text_preserved_row_t {
  struct rn_text_preserved_line_t info;
  size_t                          hidden_prefix;
  size_t                         *tabs;
  struct rn_text_runs_t          *runs;
};

struct rn_text_preserved_layout_t {
  size_t                          references;
  struct rn_text_layout_metrics_t metrics;
  struct rn_text_preserved_row_t *rows;
  struct rn_rect_t                exact_bounds;
  float                           exact_x, exact_y, exact_scale;
  bool                            exact_valid, wrapped;
  float                           unwrapped_width;
};

struct rn_text_location_t {
  struct rn_image_t             image;
  const struct rn_text_glyph_t *glyph;
  uint64_t                      frame;
};

struct rn_text_t {
  struct rn_atlas_client_t       client;
  struct rn_text_font_manager_t *fonts;
  struct rn_color_t              color;
  float                          scale;
  char                         **fallback_paths;
  rn_text_font_handle_t         *fallback_fonts;
  char                          *emoji;
  char                          *key;
  size_t                         key_capacity;
  char                          *rich_key;
  size_t                         rich_capacity;
  size_t                        *span_ends;
  size_t                         span_capacity;
  struct rn_text_cache_t shapes, runs, tokens, choices, layouts, preserved;
  struct {
    uint64_t                  key;
    struct rn_text_location_t value;
  }                 *locations;
  uint8_t            recent_layouts[RN_TEXT_RECENT_LAYOUTS];
  uint32_t           recent_glyphs[RN_TEXT_RECENT_GLYPHS];
  bool               has_clip;
  struct rn_rect_t   clip;
};

static char *_text_copy(const char *value, size_t length);
static void  _text_cache_unlink(struct rn_text_cache_t       *cache,
                                struct rn_text_cache_entry_t *entry);
static void  _text_cache_front(struct rn_text_cache_t       *cache,
                               struct rn_text_cache_entry_t *entry);
static void *_text_cache_touch(struct rn_text_cache_t *cache, ptrdiff_t index);
static void *_text_cache_get(struct rn_text_cache_t *cache, const char *key);
static void  _text_cache_remove(struct rn_text_cache_t       *cache,
                                struct rn_text_cache_entry_t *entry);
static rn_result_t _text_cache_put(struct rn_text_cache_t *cache,
                                   const char *key, void *value);
static void        _text_cache_clear(struct rn_text_cache_t *cache);
static void        _text_shape_release(void *value);
static void        _text_runs_release(void *value);
static void        _text_layout_release(void *value);
static void        _text_preserved_release(void *value);
static void        _text_array_release(void *value);
static void        _text_invalidate(struct rn_text_t *text);
static size_t      _text_key_number(char *key, uint32_t value);
static rn_result_t _text_key(struct rn_text_t *text, uint32_t font, uint32_t a,
                             uint32_t b, const char *value, size_t length);
static rn_result_t _text_boundaries(const char *value, size_t length,
                                    UBreakIteratorType kind, size_t **out);
static size_t      _text_lower(const size_t *values, size_t count, size_t key);
static rn_result_t _text_shape(struct rn_text_t     *text,
                               rn_text_font_handle_t font, const char *value,
                               size_t length, uint8_t level, hb_script_t script,
                               struct rn_text_shape_t **out);
static bool        _text_supported(const struct rn_text_shape_t *shape);
static rn_result_t _text_fallback(struct rn_text_t     *text,
                                  rn_text_font_handle_t primary,
                                  const char *value, size_t length,
                                  uint8_t level, hb_script_t script,
                                  rn_text_font_handle_t *out);
static rn_result_t _text_append_run(struct rn_text_runs_t  *runs,
                                    struct rn_text_shape_t *shape, size_t start,
                                    size_t end, uint8_t level);
static rn_result_t _text_repair(struct rn_text_t      *text,
                                struct rn_text_runs_t *runs,
                                rn_text_font_handle_t font, size_t start,
                                size_t end, uint8_t level, hb_script_t script);
static bool        _text_emoji(const char *value, size_t start, size_t end);
static rn_result_t _text_itemize(struct rn_text_t      *text,
                                 struct rn_text_runs_t *runs,
                                 rn_text_font_handle_t  font,
                                 const struct rn_text_rich_t *rich);
static rn_result_t _text_runs(struct rn_text_t *text, const char *value,
                              size_t length, rn_text_font_handle_t font,
                              const struct rn_text_rich_t *rich,
                              struct rn_text_runs_t **out);
static bool        _text_finite(float value);
static bool   _text_boundary(const char *value, size_t length, size_t byte);
static size_t _text_trim(const char *value, size_t start, size_t end);
static size_t _text_trim_end(const char *value, size_t start, size_t end);
static bool   _text_forbidden(const char *value, size_t start, size_t end);
static float  _text_range_width(const struct rn_text_runs_t *runs, size_t start,
                                size_t end);
static rn_result_t _text_tokens(struct rn_text_t            *text,
                                const struct rn_text_runs_t *runs,
                                rn_text_font_handle_t        font,
                                const struct rn_text_rich_t *rich,
                                struct rn_text_token_t     **out);
static void _text_split_cluster(const struct rn_text_runs_t *runs,
                                const struct rn_text_rich_t *rich,
                                struct rn_text_line_t *line, size_t run,
                                const struct rn_text_cluster_t *group,
                                size_t first);
static void _text_line(struct rn_text_layout_t *layout, size_t start,
                       size_t end, const struct rn_text_rich_t *rich);
static rn_result_t _text_metrics(struct rn_text_t            *text,
                                 rn_text_font_handle_t        base,
                                 const struct rn_text_runs_t *runs,
                                 float *ascent, float *height);
static rn_result_t _text_layout(struct rn_text_t *text, const char *value,
                                rn_text_font_handle_t font, float width,
                                bool unwrapped,
                                const struct rn_text_rich_t *rich,
                                struct rn_text_layout_t **out);
static rn_result_t _text_rich_layout(
    struct rn_text_t *text, const struct rn_text_styled_span_t *spans,
    size_t count, float width, struct rn_text_layout_t **out);
static float       _text_cluster_caret(const struct rn_text_runs_t    *runs,
                                       const struct rn_text_cluster_t *group,
                                       size_t byte, bool rtl);
static float       _text_caret(const struct rn_text_runs_t *runs, size_t byte);
static size_t      _text_hit(const struct rn_text_runs_t *runs, float target,
                             bool nearest);
static rn_result_t _text_spans(const struct rn_text_runs_t *runs, size_t start,
                               size_t end, struct rn_text_span_t **out);
static rn_result_t _text_expand(const char *value, size_t length, char **out);
static rn_result_t
                        _text_preserved_paragraph(struct rn_text_t                  *text,
                                                  struct rn_text_preserved_layout_t *layout,
                                                  const char *value, size_t length, size_t source_start,
                                                  rn_text_font_handle_t font, float width);
static struct rn_rect_t _text_clip(const struct rn_text_t  *text,
                                   const struct rn_state_t *state);
static void _text_reclaim(struct rn_atlas_client_t *client);
static ptrdiff_t _text_recent_glyph(struct rn_text_t *text, uint64_t key);
static rn_result_t      _text_location(struct rn_text_t     *text,
                                       struct rn_state_t    *state,
                                       rn_text_font_handle_t font, uint32_t index,
                                       struct rn_text_location_t *out);
static struct rn_rect_t
                   _text_glyph_rect(float scale, float x, float pixel_baseline,
                                    const struct rn_text_shaped_glyph_t *shaped,
                                    const struct rn_text_glyph_t        *glyph);
static rn_result_t _text_measure_run_exact(struct rn_text_t *text, float x,
                                           float                       baseline,
                                           const struct rn_text_run_t *run,
                                           struct rn_rect_t           *bounds,
                                           bool *has_bounds);
static rn_result_t
_text_draw_slice(struct rn_text_t *text, struct rn_state_t *state, float x,
                 float baseline, const struct rn_text_run_t *run, size_t first,
                 size_t count, struct rn_rect_t clip,
                 const struct rn_text_styled_span_t *span);
static rn_result_t
_text_draw_line(struct rn_text_t *text, struct rn_state_t *state, float x,
                float baseline, const struct rn_text_layout_t *layout,
                const struct rn_text_line_t *line, struct rn_rect_t clip,
                const struct rn_text_styled_span_t *spans);
static void        _text_visible(const struct rn_text_layout_metrics_t *metrics,
                                 float y, float top, float bottom, bool complete,
                                 size_t *first, size_t *last);
static rn_result_t _text_render_state(struct rn_text_t  *text,
                                      struct rn_state_t *state);
static rn_result_t _text_draw_rect(struct rn_state_t *state,
                                   struct rn_rect_t rect, struct rn_rect_t clip,
                                   struct rn_color_t color);
static rn_result_t _text_draw_layout(
    struct rn_text_t *text, struct rn_state_t *state, float x, float y,
    const struct rn_text_layout_t *layout, float width,
    rn_text_alignment_t alignment, bool auto_rtl,
    const struct rn_text_styled_span_t *spans);
static rn_result_t _text_render_wrapped(
    struct rn_text_t *text, struct rn_state_t *state, float x, float y,
    const char *value, rn_text_font_handle_t font, float width,
    rn_text_alignment_t alignment);

static char *_text_copy(const char *value, size_t length) {
  if (length == SIZE_MAX)
    return NULL;

  char *copy = malloc(length + 1);
  if (copy) {
    memcpy(copy, value, length);
    copy[length] = 0;
  }

  return copy;
}

static void _text_cache_unlink(struct rn_text_cache_t       *cache,
                               struct rn_text_cache_entry_t *entry) {
  if (entry->previous)
    entry->previous->next = entry->next;
  else
    cache->first = entry->next;

  if (entry->next)
    entry->next->previous = entry->previous;
  else
    cache->last = entry->previous;

  entry->previous = entry->next = NULL;
}

static void _text_cache_front(struct rn_text_cache_t       *cache,
                              struct rn_text_cache_entry_t *entry) {
  entry->next = cache->first;
  if (cache->first)
    cache->first->previous = entry;
  else
    cache->last = entry;

  cache->first = entry;
}

static void *_text_cache_touch(struct rn_text_cache_t *cache, ptrdiff_t index) {
  if (index < 0)
    return NULL;

  /* the map finds entries; the linked list makes LRU touches constant-time */
  struct rn_text_cache_entry_t *entry = cache->map[index].value;
  if (entry != cache->first) {
    _text_cache_unlink(cache, entry);
    _text_cache_front(cache, entry);
  }

  return entry->value;
}

static void *_text_cache_get(struct rn_text_cache_t *cache, const char *key) {
  return _text_cache_touch(cache, shgeti(cache->map, key));
}

static void _text_cache_remove(struct rn_text_cache_t       *cache,
                               struct rn_text_cache_entry_t *entry) {
  _text_cache_unlink(cache, entry);
  (void)shdel(cache->map, entry->key);
  cache->release(entry->value);
  free(entry->key);
  free(entry);
}

static rn_result_t _text_cache_put(struct rn_text_cache_t *cache,
                                   const char *key, void *value) {
  struct rn_text_cache_entry_t *entry = calloc(1, sizeof(*entry));
  char                         *copy = _text_copy(key, strlen(key));
  if (!entry || !copy) {
    free(entry);
    free(copy);
    return RN_ERROR_OUT_OF_MEMORY;
  }

  entry->key = copy;
  entry->value = value;
  shput(cache->map, copy, entry);
  _text_cache_front(cache, entry);
  if ((size_t)shlen(cache->map) > cache->capacity)
    _text_cache_remove(cache, cache->last);

  return RN_OK;
}

static void _text_cache_clear(struct rn_text_cache_t *cache) {
  while (cache->last) {
    _text_cache_remove(cache, cache->last);
  }

  shfree(cache->map);
}

static void _text_shape_release(void *value) {
  struct rn_text_shape_t *shape = value;
  shape->references--;
  if (shape->references)
    return;

  rn_text_font_shaped_glyphs_free(shape->glyphs);
  free(shape);
}

static void _text_runs_release(void *value) {
  struct rn_text_runs_t *runs = value;
  runs->references--;
  if (runs->references)
    return;

  for (ptrdiff_t i = 0; i < arrlen(runs->runs); i++) {
    _text_shape_release(runs->runs[i].shape);
    arrfree(runs->runs[i].clusters);
  }

  arrfree(runs->runs);
  arrfree(runs->graphemes);
  arrfree(runs->words);
  free(runs->value);
  free(runs);
}

static void _text_layout_release(void *value) {
  struct rn_text_layout_t *layout = value;
  layout->references--;
  if (layout->references)
    return;

  for (ptrdiff_t i = 0; i < arrlen(layout->lines); i++) {
    arrfree(layout->lines[i].slices);
  }

  arrfree(layout->lines);
  _text_runs_release(layout->runs);
  free(layout);
}

static void _text_preserved_release(void *value) {
  struct rn_text_preserved_layout_t *layout = value;
  layout->references--;
  if (layout->references)
    return;

  for (ptrdiff_t i = 0; i < arrlen(layout->rows); i++) {
    struct rn_text_preserved_row_t *row = &layout->rows[i];
    arrfree(row->tabs);
    _text_runs_release(row->runs);
  }

  arrfree(layout->rows);
  free(layout);
}

static void _text_array_release(void *value) { stbds_arrfreef(value); }

static void _text_invalidate(struct rn_text_t *text) {
  _text_cache_clear(&text->layouts);
  _text_cache_clear(&text->preserved);
  _text_cache_clear(&text->runs);
  _text_cache_clear(&text->shapes);
  _text_cache_clear(&text->tokens);
  _text_cache_clear(&text->choices);
}

static size_t _text_key_number(char *key, uint32_t value) {
  /* the digits can go backwards since we only compare keys for equality */
  size_t i = 0;
  do {
    key[i++] = (char)('0' + value % 10);
    value /= 10;
  } while (value);

  key[i++] = ':';
  return i;
}

static rn_result_t _text_key(struct rn_text_t *text, uint32_t font, uint32_t a,
                             uint32_t b, const char *value, size_t length) {
  if (length > INT_MAX || length > SIZE_MAX - 64)
    return RN_ERROR_OVERFLOW;

  size_t capacity = length + 64;
  if (text->key_capacity < capacity) {
    char *key = realloc(text->key, capacity);
    if (!key)
      return RN_ERROR_OUT_OF_MEMORY;

    text->key = key;
    text->key_capacity = capacity;
  }

  size_t prefix = _text_key_number(text->key, font);
  prefix += _text_key_number(text->key + prefix, a);
  prefix += _text_key_number(text->key + prefix, b);
  memcpy(text->key + prefix, value, length);
  text->key[prefix + length] = 0;
  return RN_OK;
}

static rn_result_t _text_boundaries(const char *value, size_t length,
                                    UBreakIteratorType kind, size_t **out) {
  UErrorCode error = U_ZERO_ERROR;
  UText      native = UTEXT_INITIALIZER;
  utext_openUTF8(&native, value, (int64_t)length, &error);
  UBreakIterator *iterator = ubrk_open(kind, "root", NULL, 0, &error);
  if (U_SUCCESS(error))
    ubrk_setUText(iterator, &native, &error);

  if (U_FAILURE(error)) {
    if (iterator)
      ubrk_close(iterator);

    utext_close(&native);
    return RN_ERROR_OUT_OF_MEMORY;
  }

  for (int32_t boundary = ubrk_first(iterator); boundary != UBRK_DONE;
       boundary = ubrk_next(iterator)) {
    arrput(*out, (size_t)boundary);
  }

  ubrk_close(iterator);
  utext_close(&native);
  return RN_OK;
}

static size_t _text_lower(const size_t *values, size_t count, size_t key) {
  size_t first = 0;
  while (first < count) {
    size_t middle = first + (count - first) / 2;
    if (values[middle] < key)
      first = middle + 1;
    else
      count = middle;
  }

  return first;
}

static rn_result_t _text_shape(struct rn_text_t     *text,
                               rn_text_font_handle_t font, const char *value,
                               size_t length, uint8_t level, hb_script_t script,
                               struct rn_text_shape_t **out) {
  RN_TEXT_TRY(_text_key(text, font, level, script, value, length));
  struct rn_text_shape_t *shape = _text_cache_get(&text->shapes, text->key);
  if (shape) {
    shape->references++;
    *out = shape;
    return RN_OK;
  }

  uint32_t size;
  RN_TEXT_TRY(rn_text_font_requested_size(text->fonts, font, &size));
  double scaled = round((double)size * text->scale);
  if (scaled > INT_MAX / 64)
    return RN_ERROR_OVERFLOW;

  rn_text_font_handle_t raster;
  RN_TEXT_TRY(rn_text_font_at_size(text->fonts, font, (uint32_t)fmax(1, scaled),
                                   &raster));
  struct rn_text_font_metrics_t metrics;
  RN_TEXT_TRY(rn_text_font_metrics(text->fonts, raster, &metrics));
  shape = calloc(1, sizeof(*shape));
  if (!shape)
    return RN_ERROR_OUT_OF_MEMORY;

  shape->references = 1;
  shape->font = font;
  shape->raster = raster;
  shape->scale = text->scale;
  shape->size = size;
  shape->colored = metrics.colored;
  rn_result_t result = rn_text_font_shape_text_with_props(
      text->fonts, value, length, level, hb_script_to_iso15924_tag(script),
      raster, &shape->glyphs, &shape->count);
  if (result != RN_OK) {
    _text_shape_release(shape);
    return result;
  }

  /* cache positions in logical units even when raster sizes need rounding */
  float factor = metrics.scale / text->scale;
  for (size_t i = 0; i < shape->count; i++) {
    shape->glyphs[i].x_adv *= factor;
    shape->glyphs[i].y_adv *= factor;
    shape->glyphs[i].x_off *= factor;
    shape->glyphs[i].y_off *= factor;
  }

  RN_TEXT_TRY(_text_key(text, font, level, script, value, length));
  result = _text_cache_put(&text->shapes, text->key, shape);
  if (result != RN_OK) {
    _text_shape_release(shape);
    return result;
  }

  shape->references++;
  *out = shape;
  return RN_OK;
}

static bool _text_supported(const struct rn_text_shape_t *shape) {
  for (size_t i = 0; i < shape->count; i++) {
    if (!shape->glyphs[i].glyph_idx)
      return false;
  }

  return true;
}

static rn_result_t _text_fallback(struct rn_text_t     *text,
                                  rn_text_font_handle_t primary,
                                  const char *value, size_t length,
                                  uint8_t level, hb_script_t script,
                                  rn_text_font_handle_t *out) {
  RN_TEXT_TRY(_text_key(text, primary, level, script, value, length));
  rn_text_font_handle_t *cached = _text_cache_get(&text->choices, text->key);
  if (cached) {
    *out = *cached;
    return RN_OK;
  }

  *out = UINT32_MAX;
  uint32_t size;
  RN_TEXT_TRY(rn_text_font_requested_size(text->fonts, primary, &size));
  size_t fonts = (size_t)arrlen(text->fallback_fonts);
  size_t count = fonts + (size_t)arrlen(text->fallback_paths);
  for (size_t i = 0; i < count; i++) {
    rn_text_font_handle_t candidate;
    rn_result_t           result =
        i < fonts
                      ? rn_text_font_at_size(text->fonts, text->fallback_fonts[i], size,
                                             &candidate)
                      : rn_text_font_load(text->fonts, text->fallback_paths[i - fonts],
                                          size, 0, &candidate);
    if (result != RN_OK || candidate == primary)
      continue;

    bool covered;
    result =
        rn_text_font_supports_text(text->fonts, candidate, value, length, level,
                                   hb_script_to_iso15924_tag(script), &covered);
    if (result != RN_OK || !covered)
      continue;

    struct rn_text_shape_t *shape;
    result = _text_shape(text, candidate, value, length, level, script, &shape);
    if (result != RN_OK)
      continue;

    bool supported = _text_supported(shape);
    _text_shape_release(shape);
    if (supported) {
      *out = candidate;
      break;
    }
  }

  cached = malloc(sizeof(*cached));
  if (!cached)
    return RN_ERROR_OUT_OF_MEMORY;

  *cached = *out;
  rn_result_t result = _text_key(text, primary, level, script, value, length);
  if (result == RN_OK)
    result = _text_cache_put(&text->choices, text->key, cached);

  if (result != RN_OK)
    free(cached);

  return result;
}

static rn_result_t _text_append_run(struct rn_text_runs_t  *runs,
                                    struct rn_text_shape_t *shape, size_t start,
                                    size_t end, uint8_t level) {
  struct rn_text_run_t run = {
      .shape = shape,
      .start = start,
      .end = end,
      .rtl = (level & 1) != 0,
  };
  size_t *starts = NULL;
  for (size_t i = 0; i < shape->count; i++) {
    size_t cluster = start + shape->glyphs[i].cluster;
    arrput(starts, cluster);
  }

  /* HarfBuzz keeps clusters monotonic, but RTL glyphs walk them backwards */
  if (run.rtl) {
    for (ptrdiff_t i = arrlen(starts) - 1; i >= 0; i--) {
      size_t cluster = starts[i];
      if (i == arrlen(starts) - 1 || cluster != starts[i + 1]) {
        struct rn_text_cluster_t group = {.start = cluster};
        arrput(run.clusters, group);
      }
    }
  } else {
    for (ptrdiff_t i = 0; i < arrlen(starts); i++) {
      if (!i || starts[i] != starts[i - 1]) {
        struct rn_text_cluster_t group = {.start = starts[i]};
        arrput(run.clusters, group);
      }
    }
  }

  for (ptrdiff_t i = 0; i < arrlen(run.clusters); i++) {
    run.clusters[i].end =
        i + 1 < arrlen(run.clusters) ? run.clusters[i + 1].start : end;
  }

  struct rn_text_cluster_t *visual = NULL;
  for (size_t i = 0; i < shape->count;) {
    size_t last = i + 1;
    while (last < shape->count && starts[last] == starts[i]) {
      last++;
    }

    size_t logical =
        run.rtl ? (size_t)arrlen(run.clusters) - (size_t)arrlen(visual) - 1
                : (size_t)arrlen(visual);
    struct rn_text_cluster_t group = run.clusters[logical];
    group.first = i;
    group.count = last - i;
    group.x = run.width;
    for (size_t j = i; j < last; j++) {
      group.advance += shape->glyphs[j].x_adv;
    }

    run.width += group.advance;
    arrput(visual, group);
    i = last;
  }

  arrfree(starts);
  arrfree(run.clusters);
  run.clusters = visual;
  shape->references++;
  arrput(runs->runs, run);
  return RN_OK;
}

static rn_result_t _text_repair(struct rn_text_t      *text,
                                struct rn_text_runs_t *runs,
                                rn_text_font_handle_t font, size_t start,
                                size_t end, uint8_t level, hb_script_t script) {
  /* repair only missing graphemes so the primary face keeps its own text */
  struct rn_text_shape_t *shape;
  RN_TEXT_TRY(_text_shape(text, font, runs->value + start, end - start, level,
                          script, &shape));
  if (_text_supported(shape)) {
    rn_result_t result = _text_append_run(runs, shape, start, end, level);
    _text_shape_release(shape);
    return result;
  }

  struct {
    size_t start, end;
  } *missing = NULL;
  for (size_t i = 0; i < shape->count; i++) {
    if (shape->glyphs[i].glyph_idx)
      continue;

    size_t byte = start + shape->glyphs[i].cluster;
    size_t next = _text_lower(runs->graphemes, arrlen(runs->graphemes), byte);
    if (next == (size_t)arrlen(runs->graphemes) || runs->graphemes[next] > byte)
      next--;

    size_t a = runs->graphemes[next], b = runs->graphemes[next + 1];
    /* missing clusters can arrive backwards, so merge them in logical order */
    size_t position = 0;
    while (position < (size_t)arrlen(missing) && missing[position].end < a) {
      position++;
    }

    if (position < (size_t)arrlen(missing) && missing[position].start <= b) {
      if (a < missing[position].start)
        missing[position].start = a;

      if (b > missing[position].end)
        missing[position].end = b;

      while (position + 1 < (size_t)arrlen(missing) &&
             missing[position + 1].start <= missing[position].end) {
        if (missing[position + 1].end > missing[position].end)
          missing[position].end = missing[position + 1].end;

        arrdel(missing, position + 1);
      }
    } else {
      size_t old_count = (size_t)arrlen(missing);
      arrsetlen(missing, old_count + 1);
      memmove(missing + position + 1, missing + position,
              (old_count - position) * sizeof(*missing));
      missing[position].start = a;
      missing[position].end = b;
    }
  }

  _text_shape_release(shape);
  size_t      first_run = arrlen(runs->runs), cursor = start;
  rn_result_t result = RN_OK;
  for (size_t i = 0; i <= (size_t)arrlen(missing); i++) {
    size_t stop = i < (size_t)arrlen(missing) ? missing[i].start : end;
    if (cursor < stop) {
      result = _text_shape(text, font, runs->value + cursor, stop - cursor,
                           level, script, &shape);
      if (result != RN_OK)
        break;

      _text_append_run(runs, shape, cursor, stop, level);
      _text_shape_release(shape);
    }

    if (i == (size_t)arrlen(missing))
      break;

    rn_text_font_handle_t fallback;
    result = _text_fallback(text, font, runs->value + missing[i].start,
                            missing[i].end - missing[i].start, level, script,
                            &fallback);
    if (result != RN_OK)
      break;

    if (fallback != UINT32_MAX) {
      result =
          _text_shape(text, fallback, runs->value + missing[i].start,
                      missing[i].end - missing[i].start, level, script, &shape);
      if (result != RN_OK)
        break;

      _text_append_run(runs, shape, missing[i].start, missing[i].end, level);
      _text_shape_release(shape);
    }

    cursor = missing[i].end;
  }

  if (level & 1) {
    size_t left = first_run, right = arrlen(runs->runs);
    while (left < right) {
      right--;
      if (left >= right)
        break;

      struct rn_text_run_t swap = runs->runs[left];
      runs->runs[left] = runs->runs[right];
      runs->runs[right] = swap;
      left++;
    }
  }

  arrfree(missing);
  return result;
}

static bool _text_emoji(const char *value, size_t start, size_t end) {
  bool    hint = false;
  int32_t i = (int32_t)start;
  while (i < (int32_t)end) {
    UChar32 ch;
    U8_NEXT(value, i, (int32_t)end, ch);
    if (ch == 0xfe0e)
      return false;

    if ((ch >= 0x1f000 && ch <= 0x1faff) || ch == 0xfe0f || ch == 0x20e3)
      hint = true;
  }

  return hint;
}

static rn_result_t _text_itemize(struct rn_text_t      *text,
                                 struct rn_text_runs_t *runs,
                                 rn_text_font_handle_t  font,
                                 const struct rn_text_rich_t *rich) {
  if (rich) {
    /* a style boundary can't split a combining sequence or an emoji */
    size_t count = (size_t)arrlen(runs->graphemes);
    for (size_t span = 0; span < rich->count; span++) {
      size_t end = rich->ends[span];
      size_t g = _text_lower(runs->graphemes, count, end);
      if (g == count || runs->graphemes[g] != end)
        return RN_ERROR_INVALID_ARGUMENT;
    }
  }

  if (runs->length + 1 > SIZE_MAX / sizeof(size_t))
    return RN_ERROR_OVERFLOW;

  UChar  *utf16 = malloc((runs->length + 1) * sizeof(*utf16));
  size_t *bytes = malloc((runs->length + 1) * sizeof(*bytes));
  if (!utf16 || !bytes) {
    free(utf16);
    free(bytes);
    return RN_ERROR_OUT_OF_MEMORY;
  }

  int32_t i = 0, count = 0;
  while (i < (int32_t)runs->length) {
    int32_t start = i;
    UChar32 ch;
    U8_NEXT(runs->value, i, (int32_t)runs->length, ch);
    if (ch < 0) {
      free(utf16);
      free(bytes);
      return RN_ERROR_INVALID_ARGUMENT;
    }

    bytes[count] = (size_t)start;
    if (ch > 0xffff) {
      utf16[count++] = U16_LEAD(ch);
      bytes[count] = (size_t)start;
      utf16[count++] = U16_TRAIL(ch);
    } else {
      utf16[count++] = (UChar)ch;
    }
  }

  /* ICU uses UTF-16 offsets; the rest of the API keeps UTF-8 byte offsets */
  bytes[count] = runs->length;
  UErrorCode error = U_ZERO_ERROR;
  UBiDi     *bidi = ubidi_openSized(count, 0, &error);
  if (U_SUCCESS(error))
    ubidi_setPara(bidi, utf16, count, UBIDI_DEFAULT_LTR, NULL, &error);

  int32_t visual_count = U_SUCCESS(error) ? ubidi_countRuns(bidi, &error) : 0;
  rn_result_t result = U_SUCCESS(error) ? RN_OK : RN_ERROR_OUT_OF_MEMORY;
  for (int32_t visual = 0; visual < visual_count && result == RN_OK; visual++) {
    int32_t        logical_start, logical_length;
    UBiDiDirection direction =
        ubidi_getVisualRun(bidi, visual, &logical_start, &logical_length);
    size_t start = bytes[logical_start],
           end = bytes[logical_start + logical_length];
    uint8_t level = ubidi_getLevelAt(bidi, logical_start);
    struct {
      size_t                start, end;
      hb_script_t           script;
      rn_text_font_handle_t font;
    }     *items = NULL;
    size_t g = _text_lower(runs->graphemes, arrlen(runs->graphemes), start);
    size_t span = rich ? _text_lower(rich->ends, rich->count, start + 1) : 0;
    hb_script_t script = HB_SCRIPT_UNKNOWN;
    for (; g + 1 < (size_t)arrlen(runs->graphemes) && runs->graphemes[g] < end;
         g++) {
      size_t a = runs->graphemes[g], b = runs->graphemes[g + 1];
      if (b > end)
        b = end;

      int32_t offset = (int32_t)a;
      UChar32 ch;
      U8_NEXT(runs->value, offset, (int32_t)b, ch);
      hb_script_t current =
          hb_unicode_script(hb_unicode_funcs_get_default(), ch);
      if (current != HB_SCRIPT_COMMON && current != HB_SCRIPT_INHERITED &&
          current != HB_SCRIPT_UNKNOWN)
        script = current;

      if (rich) {
        while (a >= rich->ends[span]) {
          span++;
        }

        font = rich->spans[span].font;
      }

      rn_text_font_handle_t selected = font;
      if (text->emoji && _text_emoji(runs->value, a, b)) {
        uint32_t              size;
        rn_text_font_handle_t emoji;
        if (rn_text_font_requested_size(text->fonts, font, &size) == RN_OK &&
            rn_text_font_load(text->fonts, text->emoji, size, 0, &emoji) ==
                RN_OK) {
          struct rn_text_shape_t *shape;
          if (_text_shape(text, emoji, runs->value + a, b - a, level,
                          HB_SCRIPT_COMMON, &shape) == RN_OK) {
            if (shape->count && _text_supported(shape))
              selected = emoji;

            _text_shape_release(shape);
          }
        }
      }

      hb_script_t selected_script =
          selected == font ? script : HB_SCRIPT_COMMON;
      ptrdiff_t last = arrlen(items) - 1;
      if (last >= 0 && items[last].end == a && items[last].font == selected &&
          (items[last].script == selected_script ||
           items[last].script == HB_SCRIPT_UNKNOWN)) {
        items[last].end = b;
        items[last].script = selected_script;
      } else {
        (void)arraddnptr(items, 1);
        last++;
        items[last].start = a;
        items[last].end = b;
        items[last].script = selected_script;
        items[last].font = selected;
      }
    }

    /* script pieces inside an RTL visual run need reversing too */
    for (ptrdiff_t j = 0; j < arrlen(items); j++) {
      ptrdiff_t index = direction == UBIDI_RTL ? arrlen(items) - j - 1 : j;
      result = _text_repair(text, runs, items[index].font, items[index].start,
                            items[index].end, level, items[index].script);
      if (result != RN_OK)
        break;
    }

    arrfree(items);
  }

  if (bidi)
    ubidi_close(bidi);

  free(utf16);
  free(bytes);
  return result;
}

static rn_result_t _text_runs(struct rn_text_t *text, const char *value,
                              size_t length, rn_text_font_handle_t font,
                              const struct rn_text_rich_t *rich,
                              struct rn_text_runs_t **out) {
  if (!rich)
    RN_TEXT_TRY(_text_key(text, font, 0, 0, value, length));

  uint32_t requested_size;
  RN_TEXT_TRY(rn_text_font_requested_size(text->fonts, font, &requested_size));
  struct rn_text_runs_t *runs =
      _text_cache_get(&text->runs, rich ? rich->runs_key : text->key);
  if (runs) {
    runs->references++;
    *out = runs;
    return RN_OK;
  }

  runs = calloc(1, sizeof(*runs));
  if (!runs)
    return RN_ERROR_OUT_OF_MEMORY;

  runs->references = 1;
  runs->length = length;
  runs->value = _text_copy(value, length);
  if (!runs->value) {
    _text_runs_release(runs);
    return RN_ERROR_OUT_OF_MEMORY;
  }

  rn_result_t result =
      _text_boundaries(value, length, UBRK_CHARACTER, &runs->graphemes);
  if (result == RN_OK)
    result = _text_boundaries(value, length, UBRK_WORD, &runs->words);

  if (result == RN_OK && length)
    result = _text_itemize(text, runs, font, rich);

  if (result == RN_OK && !rich)
    result = _text_key(text, font, 0, 0, value, length);

  if (result == RN_OK)
    result = _text_cache_put(&text->runs, rich ? rich->runs_key : text->key,
                             runs);

  if (result != RN_OK) {
    _text_runs_release(runs);
    return result;
  }

  runs->references++;
  *out = runs;
  return RN_OK;
}

static bool _text_finite(float value) {
  uint32_t bits;
  memcpy(&bits, &value, sizeof(bits));
  return (bits & 0x7f800000u) != 0x7f800000u;
}

static bool _text_boundary(const char *value, size_t length, size_t byte) {
  return byte <= length &&
         (byte == length || ((uint8_t)value[byte] & 0xc0) != 0x80);
}

static size_t _text_trim(const char *value, size_t start, size_t end) {
  int32_t i = (int32_t)start;
  while (i < (int32_t)end) {
    int32_t next = i;
    UChar32 ch;
    U8_NEXT(value, next, (int32_t)end, ch);
    if (!u_isUWhiteSpace(ch))
      break;

    i = next;
  }

  return (size_t)i;
}

static size_t _text_trim_end(const char *value, size_t start, size_t end) {
  int32_t i = (int32_t)end;
  while (i > (int32_t)start) {
    int32_t previous = i;
    UChar32 ch;
    U8_PREV(value, (int32_t)start, previous, ch);
    if (!u_isWhitespace(ch))
      break;

    i = previous;
  }

  return (size_t)i;
}

static bool _text_forbidden(const char *value, size_t start, size_t end) {
  int32_t i = (int32_t)start;
  while (i < (int32_t)end) {
    UChar32 ch;
    U8_NEXT(value, i, (int32_t)end, ch);
    switch (ch) {
    case '.':
    case ',':
    case ';':
    case ':':
    case '!':
    case '?':
    case ')':
    case ']':
    case '}':
    case 0xbb:
    case 0x201d:
    case 0x2019:
    case 0x60c:
    case 0x61b:
    case 0x61f:
      break;
    default:
      return false;
    }
  }

  return start < end;
}

static float _text_range_width(const struct rn_text_runs_t *runs, size_t start,
                               size_t end) {
  float width = 0;
  for (ptrdiff_t r = 0; r < arrlen(runs->runs); r++) {
    const struct rn_text_run_t *run = &runs->runs[r];
    if (run->end <= start || run->start >= end)
      continue;

    for (ptrdiff_t c = 0; c < arrlen(run->clusters); c++) {
      const struct rn_text_cluster_t *group = &run->clusters[c];
      if (group->start < end && group->end > start)
        width += group->advance;
    }
  }

  return width;
}

static rn_result_t _text_tokens(struct rn_text_t            *text,
                                const struct rn_text_runs_t *runs,
                                rn_text_font_handle_t        font,
                                const struct rn_text_rich_t *rich,
                                struct rn_text_token_t     **out) {
  if (!rich)
    RN_TEXT_TRY(_text_key(text, font, 0, 0, runs->value, runs->length));

  const char *key = rich ? rich->runs_key : text->key;
  struct rn_text_token_t *tokens = _text_cache_get(&text->tokens, key);
  if (tokens) {
    *out = tokens;
    return RN_OK;
  }

  for (ptrdiff_t i = 1; i < arrlen(runs->words); i++) {
    size_t start = runs->words[i - 1], end = runs->words[i];
    if (arrlen(tokens) && _text_forbidden(runs->value, start, end)) {
      tokens[arrlen(tokens) - 1].end = end;
    } else {
      struct rn_text_token_t token = {.start = start, .end = end};
      arrput(tokens, token);
    }
  }

  for (ptrdiff_t i = 0; i < arrlen(tokens); i++) {
    tokens[i].width = _text_range_width(runs, tokens[i].start, tokens[i].end);
  }

  /* keep a real allocation for an empty token list so cache misses stay
   * distinct */
  if (!tokens)
    arrsetcap(tokens, 1);

  rn_result_t result = _text_cache_put(&text->tokens, key, tokens);
  if (result != RN_OK) {
    arrfree(tokens);
    return result;
  }

  *out = tokens;
  return RN_OK;
}

static void _text_split_cluster(const struct rn_text_runs_t *runs,
                                const struct rn_text_rich_t *rich,
                                struct rn_text_line_t *line, size_t run,
                                const struct rn_text_cluster_t *group,
                                size_t first) {
  /* keep a ligature intact and clip each color to its part of the glyph */
  size_t last = _text_lower(rich->ends, rich->count, group->end);
  bool   rtl = runs->runs[run].rtl;
  for (size_t i = first; i <= last; i++) {
    size_t span = rtl ? last - (i - first) : i;
    size_t start = span == first ? group->start : rich->ends[span - 1];
    size_t end = span == last ? group->end : rich->ends[span];
    if (start == end)
      continue;

    float left = _text_cluster_caret(runs, group, rtl ? end : start, rtl);
    float right = _text_cluster_caret(runs, group, rtl ? start : end, rtl);
    struct rn_text_slice_t slice = {
        .run = run,
        .first = group->first,
        .count = group->count,
        .span = (uint32_t)span,
        .width = right - left,
        .inset = left,
        .cut_right = i != last,
    };
    arrput(line->slices, slice);
  }

  line->width += group->advance;
}

static void _text_line(struct rn_text_layout_t *layout, size_t start,
                       size_t end, const struct rn_text_rich_t *rich) {
  /* lines borrow glyph slices from the paragraph instead of reshaping words */
  struct rn_text_line_t line = {.start = start, .end = end};
  for (ptrdiff_t r = 0; r < arrlen(layout->runs->runs); r++) {
    const struct rn_text_run_t *run = &layout->runs->runs[r];
    if (run->end <= start || run->start >= end)
      continue;

    struct rn_text_slice_t slice = {.run = (size_t)r};
    for (ptrdiff_t c = 0; c < arrlen(run->clusters); c++) {
      const struct rn_text_cluster_t *group = &run->clusters[c];
      if (group->start < end && group->end > start) {
        line.rtl |= run->rtl;
        if (rich) {
          size_t span = _text_lower(rich->ends, rich->count, group->start + 1);
          bool   split = group->end > rich->ends[span];
          if (slice.count && (slice.span != span || split)) {
            arrput(line.slices, slice);
            line.width += slice.width;
            slice = (struct rn_text_slice_t){.run = (size_t)r};
          }

          if (split) {
            _text_split_cluster(layout->runs, rich, &line, (size_t)r, group,
                                span);
            continue;
          }

          slice.span = (uint32_t)span;
        }

        if (!slice.count)
          slice.first = group->first;

        slice.count += group->count;
        slice.width += group->advance;
      } else if (slice.count) {
        arrput(line.slices, slice);
        line.width += slice.width;
        slice = (struct rn_text_slice_t){.run = (size_t)r};
      }
    }

    if (slice.count) {
      arrput(line.slices, slice);
      line.width += slice.width;
    }
  }

  arrput(layout->lines, line);
  layout->metrics.width = fmaxf(layout->metrics.width, line.width);
}

static rn_result_t _text_metrics(struct rn_text_t            *text,
                                 rn_text_font_handle_t        base,
                                 const struct rn_text_runs_t *runs,
                                 float *ascent, float *height) {
  uint32_t size;
  RN_TEXT_TRY(rn_text_font_requested_size(text->fonts, base, &size));
  double scaled = round((double)size * text->scale);
  if (scaled > INT_MAX / 64)
    return RN_ERROR_OVERFLOW;

  rn_text_font_handle_t raster;
  RN_TEXT_TRY(rn_text_font_at_size(text->fonts, base, (uint32_t)fmax(1, scaled),
                                   &raster));
  struct rn_text_font_metrics_t metrics;
  RN_TEXT_TRY(rn_text_font_metrics(text->fonts, raster, &metrics));
  float above = metrics.ascender * metrics.scale;
  float below = metrics.descender * metrics.scale;
  if (runs) {
    for (ptrdiff_t r = 0; r < arrlen(runs->runs); r++) {
      const struct rn_text_shape_t *shape = runs->runs[r].shape;
      for (size_t g = 0; g < shape->count; g++) {
        const struct rn_text_glyph_t *glyph;
        RN_TEXT_TRY(rn_text_font_get_or_load_glyph(
            text->fonts, shape->raster, shape->glyphs[g].glyph_idx, &glyph));
        float top =
            glyph->bearing_y + roundf(shape->glyphs[g].y_off * text->scale);
        above = fmaxf(above, top);
        below = fmaxf(below, glyph->height - top);
      }
    }
  }

  /* a device pixel of leading on each side leaves room for baseline snapping */
  *ascent = (above + 1) / text->scale;
  *height = fmaxf(metrics.line_height * metrics.scale, above + below + 2) /
            text->scale;
  return RN_OK;
}

static rn_result_t _text_layout(struct rn_text_t *text, const char *value,
                                rn_text_font_handle_t font, float width,
                                bool unwrapped,
                                const struct rn_text_rich_t *rich,
                                struct rn_text_layout_t **out) {
  if (!text || !value || !out || !_text_finite(width) || width < 0)
    return RN_ERROR_INVALID_ARGUMENT;

  size_t   length = rich ? rich->ends[rich->count - 1] : strlen(value);
  uint32_t bits;
  memcpy(&bits, &width, sizeof(bits));
  if (!rich)
    RN_TEXT_TRY(_text_key(text, font, bits, unwrapped, value, length));

  struct rn_text_layout_t *layout =
      _text_cache_get(&text->layouts, rich ? text->rich_key : text->key);
  if (layout) {
    layout->references++;
    *out = layout;
    return RN_OK;
  }

  if (rich) {
    /* use the largest face for line spacing even if it only draws spaces */
    uint32_t largest = 0;
    for (size_t i = 0; i < rich->count; i++) {
      uint32_t              size;
      rn_text_font_handle_t face = rich->spans[i].font;
      RN_TEXT_TRY(rn_text_font_requested_size(text->fonts, face, &size));
      size_t start = i ? rich->ends[i - 1] : 0;
      if (size > largest && rich->ends[i] > start) {
        largest = size;
        font = face;
      }
    }
  }

  struct rn_text_runs_t *runs;
  RN_TEXT_TRY(_text_runs(text, value, length, font, rich, &runs));
  layout = calloc(1, sizeof(*layout));
  if (!layout) {
    _text_runs_release(runs);
    return RN_ERROR_OUT_OF_MEMORY;
  }

  layout->references = 1;
  layout->runs = runs;
  rn_result_t result =
      _text_metrics(text, font, runs, &layout->metrics.ascender,
                    &layout->metrics.line_height);
  if (result != RN_OK) {
    _text_layout_release(layout);
    return result;
  }

  if (unwrapped) {
    size_t start = 0;
    for (size_t end = 0; end <= length; end++) {
      if (end == length || value[end] == '\n') {
        _text_line(layout, start, end, rich);
        start = end + 1;
      }
    }
  } else {
    struct rn_text_token_t *tokens;
    result = _text_tokens(text, runs, font, rich, &tokens);
    if (result != RN_OK) {
      _text_layout_release(layout);
      return result;
    }

    size_t start = SIZE_MAX, end = 0;
    float  used = 0;
    for (ptrdiff_t i = 0; i < arrlen(tokens); i++) {
      const struct rn_text_token_t *token = &tokens[i];
      if ((token->end - token->start == 1 &&
           (value[token->start] == '\n' || value[token->start] == '\r')) ||
          (token->end - token->start == 2 && value[token->start] == '\r' &&
           value[token->start + 1] == '\n')) {
        _text_line(layout, start == SIZE_MAX ? token->start : start,
                   token->start, rich);
        start = SIZE_MAX;
        used = 0;
        end = token->end;
        continue;
      }

      if (start == SIZE_MAX || (used != 0 && used + token->width >= width)) {
        /* a space at a soft break would push the visible text to the left */
        if (start != SIZE_MAX)
          _text_line(layout, start, _text_trim_end(value, start, end), rich);

        start = _text_trim(value, token->start, token->end);
        end = token->end;
        used = _text_range_width(runs, start, end);
      } else {
        used += token->width;
        end = token->end;
      }
    }

    if (start != SIZE_MAX && start < end)
      _text_line(layout, start, end, rich);

    if (length && (value[length - 1] == '\n' || value[length - 1] == '\r'))
      _text_line(layout, length, length, rich);
  }

  layout->metrics.line_count = (size_t)arrlen(layout->lines);
  layout->metrics.height =
      layout->metrics.line_count * layout->metrics.line_height;
  if (!rich)
    result = _text_key(text, font, bits, unwrapped, value, length);

  if (result == RN_OK)
    result = _text_cache_put(&text->layouts, rich ? text->rich_key : text->key,
                             layout);

  if (result != RN_OK) {
    _text_layout_release(layout);
    return result;
  }

  /* callers keep a reference even after the cache evicts this layout */
  layout->references++;
  *out = layout;
  return RN_OK;
}

static rn_result_t _text_rich_layout(
    struct rn_text_t *text, const struct rn_text_styled_span_t *spans,
    size_t count, float width, struct rn_text_layout_t **out) {
  if (!text || (!spans && count) || !_text_finite(width) || width < 0)
    return RN_ERROR_INVALID_ARGUMENT;

  *out = NULL;
  if (!count)
    return RN_OK;

  /* leave room for the width and count, then two numbers per span.
   * each number needs at most ten digits and a separator. */
  if (count > UINT32_MAX || count > (SIZE_MAX - 32) / 22)
    return RN_ERROR_OVERFLOW;

  if (count > text->span_capacity) {
    size_t *ends = realloc(text->span_ends, count * sizeof(*ends));
    if (!ends)
      return RN_ERROR_OUT_OF_MEMORY;

    text->span_ends = ends;
    text->span_capacity = count;
  }

  size_t length = 0;
  for (size_t i = 0; i < count; i++) {
    const struct rn_text_styled_span_t *span = &spans[i];
    if (!span->value)
      return RN_ERROR_INVALID_ARGUMENT;

    size_t bytes = span->length ? span->length : strlen(span->value);
    if (bytes > INT_MAX - length)
      return RN_ERROR_OVERFLOW;

    if (span->length && memchr(span->value, 0, bytes))
      return RN_ERROR_INVALID_ARGUMENT;

    length += bytes;
    text->span_ends[i] = length;
  }

  if (length > SIZE_MAX - 32 - count * 22)
    return RN_ERROR_OVERFLOW;

  size_t capacity = length + 32 + count * 22;
  if (capacity > text->rich_capacity) {
    char *key = realloc(text->rich_key, capacity);
    if (!key)
      return RN_ERROR_OUT_OF_MEMORY;

    text->rich_key = key;
    text->rich_capacity = capacity;
  }

  /* plain keys start with digits. only the layout needs the width, and
   * colors and decorations can change without touching any cache. */
  uint32_t bits;
  memcpy(&bits, &width, sizeof(bits));
  char *key = text->rich_key;
  *key++ = 'r';
  key += _text_key_number(key, bits);
  const struct rn_text_rich_t rich = {
      .spans = spans,
      .count = count,
      .ends = text->span_ends,
      .runs_key = key,
  };

  *key++ = 'r';
  key += _text_key_number(key, (uint32_t)count);
  for (size_t i = 0; i < count; i++) {
    key += _text_key_number(key, spans[i].font);
    key += _text_key_number(key, (uint32_t)text->span_ends[i]);
  }

  /* ICU sees one paragraph, including words split across style boundaries */
  size_t start = 0;
  for (size_t i = 0; i < count; i++) {
    memcpy(key + start, spans[i].value, text->span_ends[i] - start);
    start = text->span_ends[i];
  }

  key[length] = 0;
  return _text_layout(text, key, spans[0].font, width, false, &rich, out);
}

static float _text_cluster_caret(const struct rn_text_runs_t    *runs,
                                 const struct rn_text_cluster_t *group,
                                 size_t byte, bool rtl) {
  size_t first =
      _text_lower(runs->graphemes, arrlen(runs->graphemes), group->start);
  size_t last =
      _text_lower(runs->graphemes, arrlen(runs->graphemes), group->end);
  size_t before = _text_lower(runs->graphemes, arrlen(runs->graphemes), byte);
  /* ligatures can contain several editable graphemes */
  size_t count = last > first ? last - first : 1;
  size_t step = before > first ? before - first : 0;
  if (step > count)
    step = count;

  if (rtl)
    step = count - step;

  return group->advance * (float)step / count;
}

static float _text_caret(const struct rn_text_runs_t *runs, size_t byte) {
  float x = 0;
  for (ptrdiff_t r = 0; r < arrlen(runs->runs); r++) {
    const struct rn_text_run_t *run = &runs->runs[r];
    for (ptrdiff_t c = 0; c < arrlen(run->clusters); c++) {
      const struct rn_text_cluster_t *group = &run->clusters[c];
      if (byte >= group->start && byte <= group->end)
        return x + _text_cluster_caret(runs, group, byte, run->rtl);

      x += group->advance;
    }
  }

  return x;
}

static size_t _text_hit(const struct rn_text_runs_t *runs, float target,
                        bool nearest) {
  float  x = 0;
  size_t end = 0;
  for (ptrdiff_t r = 0; r < arrlen(runs->runs); r++) {
    const struct rn_text_run_t *run = &runs->runs[r];
    for (ptrdiff_t c = 0; c < arrlen(run->clusters); c++) {
      const struct rn_text_cluster_t *group = &run->clusters[c];
      end = run->rtl ? group->start : group->end;
      if (group->advance > 0 && target < x + group->advance) {
        size_t first =
            _text_lower(runs->graphemes, arrlen(runs->graphemes), group->start);
        size_t last =
            _text_lower(runs->graphemes, arrlen(runs->graphemes), group->end);
        size_t count = last > first ? last - first : 1;
        float  fraction = fminf(1, fmaxf(0, (target - x) / group->advance));
        size_t index = nearest ? (size_t)roundf(fraction * count)
                               : (size_t)(fraction * count);
        if (!nearest && index >= count)
          index = count - 1;

        size_t logical = run->rtl ? count - index - (nearest ? 0 : 1) : index;
        return first + logical < (size_t)arrlen(runs->graphemes)
                   ? runs->graphemes[first + logical]
                   : group->end;
      }

      x += group->advance;
    }
  }

  return end;
}

static rn_result_t _text_spans(const struct rn_text_runs_t *runs, size_t start,
                               size_t end, struct rn_text_span_t **out) {
  float x = 0;
  for (ptrdiff_t r = 0; r < arrlen(runs->runs); r++) {
    const struct rn_text_run_t *run = &runs->runs[r];
    for (ptrdiff_t c = 0; c < arrlen(run->clusters); c++) {
      const struct rn_text_cluster_t *group = &run->clusters[c];
      size_t a = start > group->start ? start : group->start;
      size_t b = end < group->end ? end : group->end;
      if (a < b) {
        float left = x + _text_cluster_caret(runs, group, a, run->rtl);
        float right = x + _text_cluster_caret(runs, group, b, run->rtl);
        if (left > right) {
          float swap = left;
          left = right;
          right = swap;
        }

        ptrdiff_t last = arrlen(*out) - 1;
        if (last >= 0 && (*out)[last].right >= left) {
          (*out)[last].right = fmaxf((*out)[last].right, right);
        } else {
          struct rn_text_span_t span = {left, right};
          arrput(*out, span);
        }
      }

      x += group->advance;
    }
  }

  return RN_OK;
}

static rn_result_t _text_expand(const char *value, size_t length, char **out) {
  size_t tabs = 0;
  for (size_t i = 0; i < length; i++) {
    tabs += value[i] == '\t';
  }

  if (tabs > (SIZE_MAX - length - 1) / 3)
    return RN_ERROR_OVERFLOW;

  char *display = malloc(length + tabs * 3 + 1);
  if (!display)
    return RN_ERROR_OUT_OF_MEMORY;

  size_t cursor = 0;
  for (size_t i = 0; i < length; i++) {
    if (value[i] == '\t') {
      memset(display + cursor, ' ', 4);
      cursor += 4;
    } else {
      display[cursor++] = value[i];
    }
  }

  display[cursor] = 0;
  *out = display;
  return RN_OK;
}

static rn_result_t
_text_preserved_paragraph(struct rn_text_t                  *text,
                          struct rn_text_preserved_layout_t *layout,
                          const char *value, size_t length, size_t source_start,
                          rn_text_font_handle_t font, float width) {
  char *display;
  RN_TEXT_TRY(_text_expand(value, length, &display));
  struct rn_text_runs_t *runs;
  rn_result_t result =
      _text_runs(text, display, strlen(display), font, NULL, &runs);
  free(display);
  if (result != RN_OK)
    return result;

  float ascent, height;
  result = _text_metrics(text, font, runs, &ascent, &height);
  if (result != RN_OK) {
    _text_runs_release(runs);
    return result;
  }

  float below = fmaxf(layout->metrics.line_height - layout->metrics.ascender,
                      height - ascent);
  layout->metrics.ascender = fmaxf(layout->metrics.ascender, ascent);
  layout->metrics.line_height = layout->metrics.ascender + below;
  size_t *graphemes = NULL, *words = NULL;
  result = _text_boundaries(value, length, UBRK_CHARACTER, &graphemes);
  if (result == RN_OK)
    result = _text_boundaries(value, length, UBRK_WORD, &words);

  float *advances = NULL, *stops = NULL;
  if (result == RN_OK) {
    arrsetlen(advances, runs->length + 1);
    memset(advances, 0, (runs->length + 1) * sizeof(*advances));
    for (ptrdiff_t r = 0; r < arrlen(runs->runs); r++) {
      const struct rn_text_run_t *run = &runs->runs[r];
      for (ptrdiff_t c = 0; c < arrlen(run->clusters); c++) {
        const struct rn_text_cluster_t *group = &run->clusters[c];
        size_t                          first =
            _text_lower(runs->graphemes, arrlen(runs->graphemes), group->start);
        size_t last =
            _text_lower(runs->graphemes, arrlen(runs->graphemes), group->end);
        size_t count = last > first ? last - first : 1;
        for (size_t g = first; g < last; g++) {
          advances[runs->graphemes[g]] += group->advance / count;
        }
      }
    }

    float  x = 0;
    size_t offset = 0;
    arrput(stops, x);
    for (ptrdiff_t g = 1; g < arrlen(graphemes); g++) {
      size_t byte = graphemes[g - 1];
      size_t count = value[byte] == '\t' ? 4 : graphemes[g] - byte;
      for (size_t i = 0; i < count; i++) {
        x += advances[offset + i];
      }

      offset += count;
      arrput(stops, x);
      /* the first grapheme always fits, even in a zero-width row */
      if (g > 1)
        layout->unwrapped_width = fmaxf(layout->unwrapped_width, x);
    }
  }

  size_t first = 0;
  while (result == RN_OK) {
    size_t visible = first;
    if (first) {
      /* hide soft-wrap indentation without dropping it from the source range */
      while (visible + 1 < (size_t)arrlen(graphemes) &&
             graphemes[visible + 1] - graphemes[visible] == 1 &&
             (value[graphemes[visible]] == ' ' ||
              value[graphemes[visible]] == '\t')) {
        visible++;
      }

      if (visible + 1 == (size_t)arrlen(graphemes)) {
        layout->rows[arrlen(layout->rows) - 1].info.source_end =
            source_start + length;
        break;
      }
    }

    size_t last = visible, word_break = visible;
    while (last + 1 < (size_t)arrlen(graphemes)) {
      if (last > visible && stops[last + 1] - stops[visible] > width) {
        if (word_break > visible)
          last = word_break;

        break;
      }

      last++;
      size_t word = _text_lower(words, arrlen(words), graphemes[last]);
      if (word < (size_t)arrlen(words) && words[word] == graphemes[last])
        word_break = last;
    }

    for (;;) {
      size_t start = graphemes[visible], end = graphemes[last];
      char  *line;
      result = _text_expand(value + start, end - start, &line);
      if (result != RN_OK)
        break;

      struct rn_text_runs_t *line_runs;
      result = _text_runs(text, line, strlen(line), font, NULL, &line_runs);
      free(line);
      if (result != RN_OK)
        break;

      float advance = _text_range_width(line_runs, 0, line_runs->length);
      /* shaping the row alone can change kerning around the wrap */
      if (advance > width && last > visible + 1) {
        _text_runs_release(line_runs);
        last--;
        continue;
      }

      struct rn_text_preserved_row_t row = {
          .info = {.source_start = source_start + graphemes[first],
                   .source_end = source_start + end,
                   .display = line_runs->value,
                   .display_length = line_runs->length,
                   .width = advance},
          .hidden_prefix = start - graphemes[first],
          .runs = line_runs,
      };
      for (size_t byte = start; byte < end; byte++) {
        if (value[byte] == '\t')
          arrput(row.tabs, byte - start);
      }

      if (last > visible + 1)
        layout->unwrapped_width = fmaxf(layout->unwrapped_width, advance);

      arrput(layout->rows, row);
      layout->metrics.width = fmaxf(layout->metrics.width, advance);
      break;
    }

    if (result != RN_OK || last + 1 == (size_t)arrlen(graphemes))
      break;

    /* a soft wrap makes the layout specific to this width */
    layout->wrapped = true;
    first = last;
  }

  arrfree(graphemes);
  arrfree(words);
  arrfree(advances);
  arrfree(stops);
  _text_runs_release(runs);
  return result;
}

static struct rn_rect_t _text_clip(const struct rn_text_t  *text,
                                   const struct rn_state_t *state) {
  struct rn_rect_t clip = {0, 0, (float)state->renderer.canvas.width,
                           (float)state->renderer.canvas.height};
  if (text->has_clip) {
    float right = fminf(clip.width, text->clip.x + text->clip.width);
    float bottom = fminf(clip.height, text->clip.y + text->clip.height);
    clip.x = fmaxf(0, text->clip.x);
    clip.y = fmaxf(0, text->clip.y);
    clip.width = fmaxf(0, right - clip.x);
    clip.height = fmaxf(0, bottom - clip.y);
  }

  if (state->damage && state->damage->partial) {
    const struct rn_damage_box_t *bounds = &state->damage->repair.bounds;
    float right = fminf(clip.x + clip.width, (float)bounds->x2);
    float bottom = fminf(clip.y + clip.height, (float)bounds->y2);
    clip.x = fmaxf(clip.x, (float)bounds->x1);
    clip.y = fmaxf(clip.y, (float)bounds->y1);
    clip.width = fmaxf(0, right - clip.x);
    clip.height = fmaxf(0, bottom - clip.y);
  }

  return clip;
}

static void _text_reclaim(struct rn_atlas_client_t *client) {
  struct rn_text_t *text = (void *)client;
  struct rn_renderer_t *renderer = &client->state->renderer;

  /* only glyphs touched this frame can still be in the draw queue */
  for (ptrdiff_t i = hmlen(text->locations); i > 0; i--) {
    struct rn_text_location_t *old = &text->locations[i - 1].value;
    if (renderer->frame_active && old->frame == renderer->frame_number)
      continue;

    if (old->image.width)
      rn_atlas_release(client->state, &old->image, false);

    uint64_t old_key = text->locations[i - 1].key;
    (void)hmdel(text->locations, old_key);
  }
}

/* remember a few common glyphs. atlas reclamation can move or evict an
 * entry, so always check its index and full font/glyph key before reuse. */
static ptrdiff_t _text_recent_glyph(struct rn_text_t *text, uint64_t key) {
  uint32_t i = text->recent_glyphs[key % RN_TEXT_RECENT_GLYPHS];
  if (i < (size_t)hmlen(text->locations) && text->locations[i].key == key)
    return (ptrdiff_t)i;

  return -1;
}

static rn_result_t _text_location(struct rn_text_t     *text,
                                  struct rn_state_t    *state,
                                  rn_text_font_handle_t font, uint32_t index,
                                  struct rn_text_location_t *out) {
  uint64_t  key = (uint64_t)font << 32 | index;
  ptrdiff_t found = _text_recent_glyph(text, key);
  if (found < 0) {
    found = hmgeti(text->locations, key);
    if (found >= 0)
      text->recent_glyphs[key % RN_TEXT_RECENT_GLYPHS] = (uint32_t)found;
  }

  if (found >= 0) {
    text->locations[found].value.frame = state->renderer.frame_number;
    *out = text->locations[found].value;
    return RN_OK;
  }

  const struct rn_text_glyph_t *glyph;
  RN_TEXT_TRY(rn_text_font_get_or_load_glyph(text->fonts, font, index, &glyph));
  struct rn_text_location_t location = {
      .glyph = glyph,
      .frame = state->renderer.frame_number,
  };
  if (glyph->width && glyph->height) {
    uint32_t width = glyph->width + 2, height = glyph->height + 2;
    if (width < glyph->width || height < glyph->height ||
        (uint64_t)width * height > SIZE_MAX / 4)
      return RN_ERROR_OVERFLOW;

    uint8_t *pixels = calloc((size_t)width * height, 4);
    if (!pixels)
      return RN_ERROR_OUT_OF_MEMORY;

    /* transparent padding keeps the atlas neighbours out of filtered edges */
    for (uint32_t y = 0; y < height; y++) {
      uint32_t source_y = y ? y - 1 : 0;
      if (source_y >= glyph->height)
        source_y = glyph->height - 1;

      for (uint32_t x = 0; x < width; x++) {
        uint32_t source_x = x ? x - 1 : 0;
        if (source_x >= glyph->width)
          source_x = glyph->width - 1;

        const uint8_t *source =
            glyph->pixels + ((size_t)source_y * glyph->width + source_x) * 4;
        uint8_t *target = pixels + ((size_t)y * width + x) * 4;
        memcpy(target, source, 3);
        if (x && x + 1 < width && y && y + 1 < height)
          target[3] = source[3];
      }
    }

    rn_result_t result =
        rn_image_atlas(state, width, height, pixels, (size_t)width * height * 4,
                       &location.image);
    free(pixels);
    if (result != RN_OK)
      return result;
  }

  hmput(text->locations, key, location);
  *out = location;
  return RN_OK;
}

static struct rn_rect_t
_text_glyph_rect(float scale, float x, float pixel_baseline,
                 const struct rn_text_shaped_glyph_t *shaped,
                 const struct rn_text_glyph_t        *glyph) {
  return (struct rn_rect_t){
      (roundf((x + shaped->x_off) * scale) + glyph->bearing_x) / scale,
      (pixel_baseline - roundf(shaped->y_off * scale) - glyph->bearing_y) /
          scale,
      glyph->width / scale,
      glyph->height / scale,
  };
}

static rn_result_t _text_measure_run_exact(struct rn_text_t *text, float x,
                                           float                       baseline,
                                           const struct rn_text_run_t *run,
                                           struct rn_rect_t           *bounds,
                                           bool *has_bounds) {
  const struct rn_text_shape_t *shape = run->shape;
  uint32_t                      size;
  RN_TEXT_TRY(rn_text_font_requested_size(text->fonts, shape->font, &size));
  double scaled = round((double)size * text->scale);
  if (scaled > INT_MAX / 64)
    return RN_ERROR_OVERFLOW;

  rn_text_font_handle_t raster;
  RN_TEXT_TRY(rn_text_font_at_size(text->fonts, shape->font,
                                   (uint32_t)fmax(1, scaled), &raster));

  float pixel_baseline = roundf(baseline * text->scale);
  for (size_t i = 0; i < shape->count; i++) {
    const struct rn_text_shaped_glyph_t *shaped = &shape->glyphs[i];
    const struct rn_text_glyph_t        *glyph;
    uint64_t  key = (uint64_t)raster << 32 | shaped->glyph_idx;
    ptrdiff_t found = _text_recent_glyph(text, key);
    if (found >= 0)
      glyph = text->locations[found].value.glyph;
    else
      RN_TEXT_TRY(rn_text_font_get_or_load_glyph(text->fonts, raster,
                                                 shaped->glyph_idx, &glyph));

    if (glyph->width && glyph->height) {
      struct rn_rect_t rect =
          _text_glyph_rect(text->scale, x, pixel_baseline, shaped, glyph);
      float right = rect.x + rect.width, bottom = rect.y + rect.height;
      if (!_text_finite(rect.x) || !_text_finite(rect.y) ||
          !_text_finite(right) || !_text_finite(bottom))
        return RN_ERROR_OVERFLOW;

      if (*has_bounds) {
        /* both boxes are finite, so just compare their edges */
        float x2 = bounds->x + bounds->width;
        float y2 = bounds->y + bounds->height;
        right = right > x2 ? right : x2;
        bottom = bottom > y2 ? bottom : y2;
        rect.x = rect.x < bounds->x ? rect.x : bounds->x;
        rect.y = rect.y < bounds->y ? rect.y : bounds->y;
        rect.width = right - rect.x;
        rect.height = bottom - rect.y;
        if (!_text_finite(rect.width) || !_text_finite(rect.height))
          return RN_ERROR_OVERFLOW;
      }

      *bounds = rect;
      *has_bounds = true;
    }

    x += shaped->x_adv;
  }

  return RN_OK;
}

static rn_result_t
_text_draw_slice(struct rn_text_t *text, struct rn_state_t *state, float x,
                 float baseline, const struct rn_text_run_t *run, size_t first,
                 size_t count, struct rn_rect_t clip,
                 const struct rn_text_styled_span_t *span) {
  if (clip.width <= 0 || clip.height <= 0)
    return RN_OK;

  const struct rn_text_shape_t *shape = run->shape;
  uint32_t                      size = shape->size;

  /* only retained layouts can outlive a change in device scale */
  rn_text_font_handle_t raster = shape->raster;
  if (shape->scale != text->scale) {
    double scaled = round((double)size * text->scale);
    if (scaled > INT_MAX / 64)
      return RN_ERROR_OVERFLOW;

    RN_TEXT_TRY(rn_text_font_at_size(text->fonts, shape->font,
                                     (uint32_t)fmax(1, scaled), &raster));
  }

  float             pixel_baseline = roundf(baseline * text->scale);
  float             margin = size * 2.0f;
  struct rn_color_t color = span ? span->color : text->color;
  if (shape->colored)
    color = (struct rn_color_t){1, 1, 1, span ? span->color.a : 1};

  for (size_t i = first; i < first + count; i++) {
    const struct rn_text_shaped_glyph_t *shaped = &shape->glyphs[i];
    float                                glyph_x = x + shaped->x_off;
    if (glyph_x + fabsf(shaped->x_adv) + margin < clip.x ||
        glyph_x - margin > clip.x + clip.width) {
      x += shaped->x_adv;
      continue;
    }

    struct rn_text_location_t location;
    RN_TEXT_TRY(
        _text_location(text, state, raster, shaped->glyph_idx, &location));
    const struct rn_text_glyph_t *glyph = location.glyph;
    if (glyph->width && glyph->height) {
      struct rn_rect_t rect =
          _text_glyph_rect(text->scale, x, pixel_baseline, shaped, glyph);
      /* crop the UVs with the quad so partially visible glyphs stay aligned */
      float left = rect.x > clip.x ? rect.x : clip.x;
      float top = rect.y > clip.y ? rect.y : clip.y;
      float right = rect.x + rect.width, bottom = rect.y + rect.height;
      if (right > clip.x + clip.width)
        right = clip.x + clip.width;
      if (bottom > clip.y + clip.height)
        bottom = clip.y + clip.height;

      if (left < right && top < bottom) {
        /* keep the original padded region in the cache so we can free it */
        struct rn_image_t image = location.image;
        image.uv[0] += 1.0f / RN_RENDERER_ATLAS_WIDTH;
        image.uv[1] += 1.0f / RN_RENDERER_ATLAS_HEIGHT;
        image.uv[2] -= 1.0f / RN_RENDERER_ATLAS_WIDTH;
        image.uv[3] -= 1.0f / RN_RENDERER_ATLAS_HEIGHT;
        float du = image.uv[2] - image.uv[0], dv = image.uv[3] - image.uv[1];
        image.uv[2] = image.uv[0] + du * (right - rect.x) / rect.width;
        image.uv[3] = image.uv[1] + dv * (bottom - rect.y) / rect.height;
        image.uv[0] += du * (left - rect.x) / rect.width;
        image.uv[1] += dv * (top - rect.y) / rect.height;
        rect = (struct rn_rect_t){left, top, right - left, bottom - top};
        RN_TEXT_TRY(rn_draw_texture(state, &image, rect, color));
      }
    }

    x += shaped->x_adv;
  }

  return RN_OK;
}

static rn_result_t
_text_draw_line(struct rn_text_t *text, struct rn_state_t *state, float x,
                float baseline, const struct rn_text_layout_t *layout,
                const struct rn_text_line_t *line, struct rn_rect_t clip,
                const struct rn_text_styled_span_t *spans) {
  for (ptrdiff_t s = 0; s < arrlen(line->slices); s++) {
    const struct rn_text_slice_t *slice = &line->slices[s];
    const struct rn_text_run_t   *run = &layout->runs->runs[slice->run];
    const struct rn_text_styled_span_t *span =
        spans ? &spans[slice->span] : NULL;
    struct rn_rect_t region = clip;
    if (slice->inset || slice->cut_right) {
      float right = clip.x + clip.width;
      if (slice->inset)
        region.x = fmaxf(clip.x, x);

      if (slice->cut_right)
        right = fminf(right, x + slice->width);

      region.width = right - region.x;
    }

    RN_TEXT_TRY(_text_draw_slice(text, state, x - slice->inset, baseline, run,
                                 slice->first, slice->count, region, span));
    if (span && (span->underline || span->strikethrough)) {
      float            scale = text->scale;
      float            size = run->shape->size;
      float            thickness = fmaxf(1, roundf(size * scale / 16)) / scale;
      struct rn_rect_t rect = {x, 0, slice->width, thickness};
      if (span->underline) {
        rect.y = roundf((baseline + size * 0.1f) * scale) / scale;
        RN_TEXT_TRY(_text_draw_rect(state, rect, clip, span->color));
      }

      if (span->strikethrough) {
        rect.y = roundf((baseline - size * 0.3f) * scale) / scale;
        RN_TEXT_TRY(_text_draw_rect(state, rect, clip, span->color));
      }
    }

    x += slice->width;
  }

  return RN_OK;
}

static void _text_visible(const struct rn_text_layout_metrics_t *metrics,
                          float y, float top, float bottom, bool complete,
                          size_t *first, size_t *last) {
  if (bottom <= top) {
    *first = *last = 0;
    return;
  }

  /* jump straight to visible rows when a long document is scrolled */
  double a = ((double)top - y) / metrics->line_height;
  double b = ((double)bottom - y) / metrics->line_height;
  a = fmax(0, complete ? ceil(a) : floor(a));
  b = fmax(0, complete ? floor(b) : ceil(b));
  *first = a >= metrics->line_count ? metrics->line_count : (size_t)a;
  *last = b >= metrics->line_count ? metrics->line_count : (size_t)b;
}

static rn_result_t _text_render_state(struct rn_text_t  *text,
                                      struct rn_state_t *state) {
  if (!text || !state)
    return RN_ERROR_INVALID_ARGUMENT;

  if (!state->renderer.initialized || !state->renderer.frame_active)
    return RN_ERROR_BAD_STATE;

  /* glyph locations belong to the renderer atlas that received their upload */
  if (text->client.state && text->client.state != state)
    return RN_ERROR_BAD_STATE;

  if (!text->client.state) {
    hmfree(text->locations);
    text->client.state = state;
    text->client.reclaim = _text_reclaim;
    text->client.next = state->renderer.atlas_clients;
    state->renderer.atlas_clients = &text->client;
  }

  return RN_OK;
}

static rn_result_t _text_draw_rect(struct rn_state_t *state,
                                   struct rn_rect_t rect, struct rn_rect_t clip,
                                   struct rn_color_t color) {
  float right = fminf(rect.x + rect.width, clip.x + clip.width);
  float bottom = fminf(rect.y + rect.height, clip.y + clip.height);
  rect.x = fmaxf(rect.x, clip.x);
  rect.y = fmaxf(rect.y, clip.y);
  rect.width = right - rect.x;
  rect.height = bottom - rect.y;
  if (rect.width <= 0 || rect.height <= 0)
    return RN_OK;

  return rn_draw_rect(state, rect, color);
}

static rn_result_t _text_draw_layout(
    struct rn_text_t *text, struct rn_state_t *state, float x, float y,
    const struct rn_text_layout_t *layout, float width,
    rn_text_alignment_t alignment, bool auto_rtl,
    const struct rn_text_styled_span_t *spans) {
  struct rn_rect_t clip = _text_clip(text, state);
  float            height = layout->metrics.line_height;
  size_t           first, last;
  _text_visible(&layout->metrics, y, clip.y, clip.y + clip.height, false,
                &first, &last);
  for (size_t i = first; i < last; i++) {
    const struct rn_text_line_t *line = &layout->lines[i];
    float                        offset = 0;
    if (alignment == RN_TEXT_ALIGNMENT_CENTER)
      offset = (width - line->width) * 0.5f;
    else if (alignment == RN_TEXT_ALIGNMENT_RIGHT || (auto_rtl && line->rtl))
      offset = width - line->width;

    RN_TEXT_TRY(_text_draw_line(text, state, x + offset,
                                y + layout->metrics.ascender + i * height,
                                layout, line, clip, spans));
  }

  return RN_OK;
}

static rn_result_t _text_render_wrapped(
    struct rn_text_t *text, struct rn_state_t *state, float x, float y,
    const char *value, rn_text_font_handle_t font, float width,
    rn_text_alignment_t alignment) {
  if (!_text_finite(x) || !_text_finite(y))
    return RN_ERROR_INVALID_ARGUMENT;

  RN_TEXT_TRY(_text_render_state(text, state));
  struct rn_text_layout_t *layout;
  RN_TEXT_TRY(_text_layout(text, value, font, width, false, NULL, &layout));

  /* alignment only moves the lines, so all three helpers share the layout */
  bool        auto_rtl = alignment == RN_TEXT_ALIGNMENT_LEFT;
  rn_result_t result =
      _text_draw_layout(text, state, x, y, layout, width, alignment, auto_rtl,
                        NULL);
  _text_layout_release(layout);
  return result;
}

rn_result_t rn_text_init(struct rn_text_t **text) {
  if (!text)
    return RN_ERROR_INVALID_ARGUMENT;

  *text = NULL;
  struct rn_text_t *result = calloc(1, sizeof(*result));
  if (!result)
    return RN_ERROR_OUT_OF_MEMORY;

  rn_result_t status = rn_text_font_manager_init(&result->fonts);
  if (status != RN_OK) {
    free(result);
    return status;
  }

  result->scale = 1;
  result->color = (struct rn_color_t){0, 0, 0, 1};
  result->shapes = (struct rn_text_cache_t){.capacity = 8192,
                                            .release = _text_shape_release};
  result->runs =
      (struct rn_text_cache_t){.capacity = 2048, .release = _text_runs_release};
  result->tokens = (struct rn_text_cache_t){.capacity = 2048,
                                            .release = _text_array_release};
  result->choices = (struct rn_text_cache_t){.capacity = 4096, .release = free};
  result->layouts = (struct rn_text_cache_t){.capacity = 1024,
                                             .release = _text_layout_release};
  result->preserved = (struct rn_text_cache_t){
      .capacity = 256, .release = _text_preserved_release};
  *text = result;
  return RN_OK;
}

void rn_text_fini(struct rn_text_t *text) {
  if (!text)
    return;

  _text_invalidate(text);
  rn_text_detach_renderer(text);
  for (ptrdiff_t i = 0; i < arrlen(text->fallback_paths); i++) {
    free(text->fallback_paths[i]);
  }

  arrfree(text->fallback_paths);
  arrfree(text->fallback_fonts);
  free(text->emoji);
  free(text->key);
  free(text->rich_key);
  free(text->span_ends);
  rn_text_font_manager_fini(text->fonts);
  free(text);
}

struct rn_text_font_manager_t *rn_text_font_manager(struct rn_text_t *text) {
  return text ? text->fonts : NULL;
}

rn_result_t rn_text_set_scale(struct rn_text_t *text, float scale) {
  if (!text || !_text_finite(scale) || scale <= 0)
    return RN_ERROR_INVALID_ARGUMENT;

  if (text->scale != scale) {
    _text_invalidate(text);
    text->scale = scale;
  }

  return RN_OK;
}

void rn_text_set_color(struct rn_text_t *text, struct rn_color_t color) {
  if (text)
    text->color = color;
}

struct rn_color_t rn_text_color(const struct rn_text_t *text) {
  return text ? text->color : (struct rn_color_t){0, 0, 0, 1};
}

rn_result_t rn_text_set_clip(struct rn_text_t       *text,
                             const struct rn_rect_t *clip) {
  if (!text ||
      (clip && (!_text_finite(clip->x) || !_text_finite(clip->y) ||
                !_text_finite(clip->width) || !_text_finite(clip->height) ||
                clip->width < 0 || clip->height < 0)))
    return RN_ERROR_INVALID_ARGUMENT;

  text->has_clip = clip != NULL;
  if (clip)
    text->clip = *clip;

  return RN_OK;
}

void rn_text_detach_renderer(struct rn_text_t *text) {
  if (!text)
    return;

  struct rn_state_t *state = text->client.state;
  if (state) {
    for (ptrdiff_t i = 0; i < hmlen(text->locations); i++) {
      struct rn_image_t *image = &text->locations[i].value.image;
      if (image->width)
        rn_atlas_release(state, image, state->renderer.frame_active);
    }

    struct rn_atlas_client_t **link = &state->renderer.atlas_clients;
    while (*link != &text->client)
      link = &(*link)->next;

    *link = text->client.next;
    text->client.state = NULL;
  }

  hmfree(text->locations);
}

rn_result_t rn_text_set_fallback_fonts(struct rn_text_t  *text,
                                       const char *const *paths, size_t count,
                                       const char *preferred_emoji) {
  if (!text || (count && !paths) || count > PTRDIFF_MAX)
    return RN_ERROR_INVALID_ARGUMENT;

  for (size_t i = 0; i < count; i++) {
    if (!paths[i] || !*paths[i])
      return RN_ERROR_INVALID_ARGUMENT;
  }

  char **copies = NULL;
  for (size_t i = 0; i < count; i++) {
    char *copy = _text_copy(paths[i], strlen(paths[i]));
    if (!copy) {
      for (ptrdiff_t j = 0; j < arrlen(copies); j++) {
        free(copies[j]);
      }

      arrfree(copies);
      return RN_ERROR_OUT_OF_MEMORY;
    }

    arrput(copies, copy);
  }

  char *emoji = preferred_emoji
                    ? _text_copy(preferred_emoji, strlen(preferred_emoji))
                    : NULL;
  if (preferred_emoji && !emoji) {
    for (ptrdiff_t i = 0; i < arrlen(copies); i++) {
      free(copies[i]);
    }

    arrfree(copies);
    return RN_ERROR_OUT_OF_MEMORY;
  }

  for (ptrdiff_t i = 0; i < arrlen(text->fallback_paths); i++) {
    free(text->fallback_paths[i]);
  }

  arrfree(text->fallback_paths);
  free(text->emoji);
  text->fallback_paths = copies;
  text->emoji = emoji;
  _text_invalidate(text);
  return RN_OK;
}

rn_result_t rn_text_load_primary_font(struct rn_text_t *text, const char *path,
                                      uint32_t size, uint32_t index,
                                      rn_text_font_handle_t *font) {
  if (!text)
    return RN_ERROR_INVALID_ARGUMENT;

  return rn_text_font_load(text->fonts, path, size, index, font);
}

rn_result_t rn_text_validate_primary_font(struct rn_text_t *text,
                                          const char *path, uint32_t index) {
  if (!text)
    return RN_ERROR_INVALID_ARGUMENT;

  rn_text_font_handle_t font;
  RN_TEXT_TRY(rn_text_font_load(text->fonts, path, 16, index, &font));
  return rn_text_font_is_scalable(text->fonts, font);
}

rn_result_t rn_text_load_font(struct rn_text_t *text, const char *path,
                              uint32_t size, rn_text_font_handle_t *font) {
  if (!text)
    return RN_ERROR_INVALID_ARGUMENT;

  RN_TEXT_TRY(rn_text_font_load(text->fonts, path, size, 0, font));
  for (ptrdiff_t i = 0; i < arrlen(text->fallback_fonts); i++) {
    if (text->fallback_fonts[i] == *font)
      return RN_OK;
  }

  arrput(text->fallback_fonts, *font);
  _text_invalidate(text);
  return RN_OK;
}

rn_result_t rn_text_measure_rich(struct rn_text_t *text,
                                 const struct rn_text_styled_span_t *spans,
                                 size_t count, float width,
                                 struct rn_text_layout_metrics_t *metrics) {
  if (!metrics)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_text_layout_t *layout;
  RN_TEXT_TRY(_text_rich_layout(text, spans, count, width, &layout));
  *metrics = layout ? layout->metrics : (struct rn_text_layout_metrics_t){0};
  rn_text_layout_release(layout);
  return RN_OK;
}

rn_result_t rn_text_measure_exact(struct rn_text_t *text, float x, float y,
                                  const char *value, rn_text_font_handle_t font,
                                  float width, struct rn_rect_t *bounds) {
  if (!text || !bounds || !_text_finite(x) || !_text_finite(y))
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_text_preserved_layout_t *layout;
  RN_TEXT_TRY(
      rn_text_preserved_layout_create(text, value, font, width, &layout));
  if (layout->exact_valid && layout->exact_x == x && layout->exact_y == y &&
      layout->exact_scale == text->scale) {
    *bounds = layout->exact_bounds;
    rn_text_preserved_layout_release(layout);
    return RN_OK;
  }

  struct rn_rect_t measured = {x, y, 0, 0};
  bool             has_bounds = false;
  rn_result_t      result = RN_OK;
  for (size_t i = 0; i < (size_t)arrlen(layout->rows) && result == RN_OK; i++) {
    const struct rn_text_runs_t *runs = layout->rows[i].runs;
    float cursor = x, top = y + i * layout->metrics.line_height;
    for (ptrdiff_t r = 0; r < arrlen(runs->runs); r++) {
      const struct rn_text_run_t *run = &runs->runs[r];
      result =
          _text_measure_run_exact(text, cursor, top + layout->metrics.ascender,
                                  run, &measured, &has_bounds);
      if (result != RN_OK)
        break;

      cursor += run->width;
    }
  }

  if (result == RN_OK) {
    layout->exact_bounds = measured;
    layout->exact_x = x;
    layout->exact_y = y;
    layout->exact_scale = text->scale;
    layout->exact_valid = true;
    *bounds = measured;
  }

  rn_text_preserved_layout_release(layout);
  return result;
}

rn_result_t rn_text_layout_create(struct rn_text_t *text, const char *value,
                                  rn_text_font_handle_t font,
                                  struct rn_text_layout_t **layout) {
  return _text_layout(text, value, font, 0x1.fffffep127f, false, NULL, layout);
}

rn_result_t rn_text_layout_create_with_options(
    struct rn_text_t *text, const char *value, rn_text_font_handle_t font,
    struct rn_text_layout_options_t options, struct rn_text_layout_t **layout) {
  return _text_layout(text, value, font, options.max_width, false, NULL,
                      layout);
}

void rn_text_layout_retain(struct rn_text_layout_t *layout) {
  if (layout)
    layout->references++;
}

void rn_text_layout_release(struct rn_text_layout_t *layout) {
  if (layout)
    _text_layout_release(layout);
}

rn_result_t rn_text_layout_metrics(const struct rn_text_layout_t   *layout,
                                   struct rn_text_layout_metrics_t *metrics) {
  if (!layout || !metrics)
    return RN_ERROR_INVALID_ARGUMENT;

  *metrics = layout->metrics;
  return RN_OK;
}

rn_result_t rn_text_preserved_layout_create(
    struct rn_text_t *text, const char *value, rn_text_font_handle_t font,
    float width, struct rn_text_preserved_layout_t **out) {
  if (!text || !value || !out || !_text_finite(width) || width < 0)
    return RN_ERROR_INVALID_ARGUMENT;

  size_t   length = strlen(value);
  uint32_t bits;
  memcpy(&bits, &width, sizeof(bits));
  /* a changing container width often leaves every line intact. keep one
   * entry for all widths that fit both the prefix advances and final rows. */
  RN_TEXT_TRY(_text_key(text, font, 0, 1, value, length));

  /* repeated labels often differ only at the end. use a few bytes to
   * predict the map slot, then check the whole key in case it moved. */
  uint32_t suffix = 0;
  if (length >= sizeof(suffix))
    memcpy(&suffix, value + length - sizeof(suffix), sizeof(suffix));

  size_t slot =
      ((suffix * 2654435761u) >> 24) ^ length ^ font ^ (uint8_t)value[0];
  uint8_t *hint = &text->recent_layouts[slot % RN_TEXT_RECENT_LAYOUTS];
  struct rn_text_cache_t *cache = &text->preserved;
  ptrdiff_t index = *hint;
  if (index >= shlen(cache->map) || strcmp(cache->map[index].key, text->key)) {
    index = shgeti(cache->map, text->key);
    if (index >= 0)
      *hint = (uint8_t)index;
  }

  struct rn_text_preserved_layout_t *layout = _text_cache_touch(cache, index);
  if (!layout || width < layout->unwrapped_width) {
    RN_TEXT_TRY(_text_key(text, font, bits, 0, value, length));
    layout = _text_cache_get(cache, text->key);
  }

  if (layout) {
    layout->references++;
    *out = layout;
    return RN_OK;
  }

  layout = calloc(1, sizeof(*layout));
  if (!layout)
    return RN_ERROR_OUT_OF_MEMORY;

  layout->references = 1;
  rn_result_t result =
      _text_metrics(text, font, NULL, &layout->metrics.ascender,
                    &layout->metrics.line_height);
  size_t start = 0;
  for (size_t end = 0; result == RN_OK && end <= length; end++) {
    if (end == length || value[end] == '\r' || value[end] == '\n') {
      result = _text_preserved_paragraph(text, layout, value + start,
                                         end - start, start, font, width);
      if (end < length && value[end] == '\r' && value[end + 1] == '\n')
        end++;

      start = end + 1;
    }
  }

  layout->metrics.line_count = (size_t)arrlen(layout->rows);
  layout->metrics.height =
      layout->metrics.line_count * layout->metrics.line_height;
  if (result == RN_OK) {
    result = layout->wrapped ? _text_key(text, font, bits, 0, value, length)
                             : _text_key(text, font, 0, 1, value, length);
  }

  if (result == RN_OK)
    result = _text_cache_put(&text->preserved, text->key, layout);

  if (result != RN_OK) {
    _text_preserved_release(layout);
    return result;
  }

  /* callers keep a reference even after the cache evicts this layout */
  layout->references++;
  *out = layout;
  return RN_OK;
}

void rn_text_preserved_layout_retain(
    struct rn_text_preserved_layout_t *layout) {
  if (layout)
    layout->references++;
}

void rn_text_preserved_layout_release(
    struct rn_text_preserved_layout_t *layout) {
  if (layout)
    _text_preserved_release(layout);
}

rn_result_t rn_text_preserved_layout_metrics(
    const struct rn_text_preserved_layout_t *layout,
    struct rn_text_layout_metrics_t         *metrics) {
  if (!layout || !metrics)
    return RN_ERROR_INVALID_ARGUMENT;

  *metrics = layout->metrics;
  return RN_OK;
}

rn_result_t
rn_text_preserved_line(const struct rn_text_preserved_layout_t *layout,
                       size_t row, struct rn_text_preserved_line_t *line) {
  if (!layout || !line || row >= (size_t)arrlen(layout->rows))
    return RN_ERROR_INVALID_ARGUMENT;

  *line = layout->rows[row].info;
  return RN_OK;
}

size_t rn_text_preserved_row_at(const struct rn_text_preserved_layout_t *layout,
                                size_t                                   byte) {
  if (!layout)
    return 0;

  size_t first = 0, count = (size_t)arrlen(layout->rows);
  while (first < count) {
    size_t middle = first + (count - first) / 2;
    if (layout->rows[middle].info.source_start <= byte)
      first = middle + 1;
    else
      count = middle;
  }

  return first ? first - 1 : 0;
}

size_t rn_text_preserved_display_offset(
    const struct rn_text_preserved_layout_t *layout, size_t row_index,
    size_t source) {
  if (!layout || row_index >= (size_t)arrlen(layout->rows))
    return 0;

  const struct rn_text_preserved_row_t *row = &layout->rows[row_index];
  size_t start = row->info.source_start + row->hidden_prefix;
  size_t offset = source > start ? source - start : 0;
  size_t tabs = _text_lower(row->tabs, arrlen(row->tabs), offset);
  if (offset > row->info.display_length || tabs > (SIZE_MAX - offset) / 3)
    return row->info.display_length;

  size_t display = offset + tabs * 3;
  return display < row->info.display_length ? display
                                            : row->info.display_length;
}

size_t
rn_text_preserved_source_offset(const struct rn_text_preserved_layout_t *layout,
                                size_t row_index, size_t display) {
  if (!layout || row_index >= (size_t)arrlen(layout->rows))
    return 0;

  const struct rn_text_preserved_row_t *row = &layout->rows[row_index];
  if (display > row->info.display_length)
    display = row->info.display_length;

  for (ptrdiff_t i = 0; i < arrlen(row->tabs); i++) {
    size_t tab = row->tabs[i];
    if (display <= tab)
      break;

    if (display < tab + 4) {
      display = tab + (display >= tab + 2 ? 1 : 0);
      break;
    }

    display -= 3;
  }

  return row->info.source_start + row->hidden_prefix + display;
}

rn_result_t rn_text_caret_x(struct rn_text_t *text, const char *value,
                            rn_text_font_handle_t font, size_t byte, float *x) {
  if (!text || !value || !x || !_text_boundary(value, strlen(value), byte))
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_text_runs_t *runs;
  RN_TEXT_TRY(_text_runs(text, value, strlen(value), font, NULL, &runs));
  *x = _text_caret(runs, byte);
  _text_runs_release(runs);
  return RN_OK;
}

rn_result_t rn_text_caret_at_x(struct rn_text_t *text, const char *value,
                               rn_text_font_handle_t font, float x,
                               bool nearest, size_t *byte) {
  if (!text || !value || !byte || !_text_finite(x))
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_text_runs_t *runs;
  RN_TEXT_TRY(_text_runs(text, value, strlen(value), font, NULL, &runs));
  *byte = _text_hit(runs, x, nearest);
  _text_runs_release(runs);
  return RN_OK;
}

rn_result_t rn_text_selection_spans(struct rn_text_t *text, const char *value,
                                    rn_text_font_handle_t font, size_t start,
                                    size_t end, struct rn_text_span_t **spans,
                                    size_t *count) {
  if (!text || !value || !spans || !count || start > end)
    return RN_ERROR_INVALID_ARGUMENT;

  size_t length = strlen(value);
  if (!_text_boundary(value, length, start) ||
      !_text_boundary(value, length, end))
    return RN_ERROR_INVALID_ARGUMENT;

  *spans = NULL;
  *count = 0;
  struct rn_text_runs_t *runs;
  RN_TEXT_TRY(_text_runs(text, value, length, font, NULL, &runs));
  _text_spans(runs, start, end, spans);
  *count = (size_t)arrlen(*spans);
  _text_runs_release(runs);
  return RN_OK;
}

void rn_text_selection_spans_free(struct rn_text_span_t *spans) {
  arrfree(spans);
}

rn_result_t
rn_text_preserved_caret_at(struct rn_text_t                        *text,
                           const struct rn_text_preserved_layout_t *layout,
                           rn_text_font_handle_t font, float x, float y,
                           bool nearest, size_t *byte, size_t *row) {
  (void)font;
  if (!text || !layout || !byte || !row || !_text_finite(x) ||
      !_text_finite(y) || !layout->metrics.line_count)
    return RN_ERROR_INVALID_ARGUMENT;

  double index = floor(fmax(0, y) / layout->metrics.line_height);
  *row = index >= layout->metrics.line_count ? layout->metrics.line_count - 1
                                             : (size_t)index;
  size_t display = _text_hit(layout->rows[*row].runs, x, nearest);
  *byte = rn_text_preserved_source_offset(layout, *row, display);
  return RN_OK;
}

rn_result_t rn_text_render_layout(struct rn_text_t  *text,
                                  struct rn_state_t *state, float x, float y,
                                  const struct rn_text_layout_t *layout,
                                  float width, rn_text_alignment_t alignment) {
  if (!layout || !_text_finite(x) || !_text_finite(y) || !_text_finite(width) ||
      width < 0 || (unsigned)alignment > RN_TEXT_ALIGNMENT_RIGHT)
    return RN_ERROR_INVALID_ARGUMENT;

  RN_TEXT_TRY(_text_render_state(text, state));
  return _text_draw_layout(text, state, x, y, layout, width, alignment, false,
                           NULL);
}

rn_result_t rn_text_render(struct rn_text_t *text, struct rn_state_t *state,
                           float x, float y, const char *value,
                           rn_text_font_handle_t font) {
  if (!_text_finite(x) || !_text_finite(y))
    return RN_ERROR_INVALID_ARGUMENT;

  RN_TEXT_TRY(_text_render_state(text, state));
  struct rn_text_layout_t *layout;
  RN_TEXT_TRY(
      _text_layout(text, value, font, 0x1.fffffep127f, true, NULL, &layout));
  struct rn_rect_t clip = _text_clip(text, state);
  rn_result_t      result = RN_OK;
  size_t           first, last;
  _text_visible(&layout->metrics, y, clip.y, clip.y + clip.height, false,
                &first, &last);
  for (size_t i = first; i < last; i++) {
    float top = y + i * layout->metrics.line_height;
    if (top + layout->metrics.line_height <= clip.y)
      continue;

    if (top >= clip.y + clip.height)
      break;

    result = _text_draw_line(text, state, x, top + layout->metrics.ascender,
                             layout, &layout->lines[i], clip, NULL);
    if (result != RN_OK)
      break;
  }

  _text_layout_release(layout);
  return result;
}

rn_result_t rn_text_render_wrapped(struct rn_text_t  *text,
                                   struct rn_state_t *state, float x, float y,
                                   const char           *value,
                                   rn_text_font_handle_t font, float width) {
  return _text_render_wrapped(text, state, x, y, value, font, width,
                              RN_TEXT_ALIGNMENT_LEFT);
}

rn_result_t rn_text_render_centered(struct rn_text_t  *text,
                                    struct rn_state_t *state, float x, float y,
                                    const char           *value,
                                    rn_text_font_handle_t font, float width) {
  return _text_render_wrapped(text, state, x, y, value, font, width,
                              RN_TEXT_ALIGNMENT_CENTER);
}

rn_result_t rn_text_render_right_aligned(
    struct rn_text_t *text, struct rn_state_t *state, float x, float y,
    const char *value, rn_text_font_handle_t font, float width) {
  return _text_render_wrapped(text, state, x, y, value, font, width,
                              RN_TEXT_ALIGNMENT_RIGHT);
}

rn_result_t rn_text_render_rich(
    struct rn_text_t *text, struct rn_state_t *state, float x, float y,
    const struct rn_text_styled_span_t *spans, size_t count, float width,
    rn_text_alignment_t alignment) {
  if (!_text_finite(x) || !_text_finite(y) ||
      (unsigned)alignment > RN_TEXT_ALIGNMENT_RIGHT)
    return RN_ERROR_INVALID_ARGUMENT;

  RN_TEXT_TRY(_text_render_state(text, state));
  struct rn_text_layout_t *layout;
  RN_TEXT_TRY(_text_rich_layout(text, spans, count, width, &layout));
  if (!layout)
    return RN_OK;

  rn_result_t result = _text_draw_layout(text, state, x, y, layout, width,
                                         alignment, false, spans);
  _text_layout_release(layout);
  return result;
}

rn_result_t rn_text_render_viewport(struct rn_text_t  *text,
                                    struct rn_state_t *state, float x, float y,
                                    float clip_top, float clip_bottom,
                                    float width, const char *value,
                                    rn_text_font_handle_t font) {
  if (!_text_finite(x) || !_text_finite(y) || !_text_finite(clip_top) ||
      !_text_finite(clip_bottom) || clip_bottom < clip_top)
    return RN_ERROR_INVALID_ARGUMENT;

  RN_TEXT_TRY(_text_render_state(text, state));
  struct rn_text_layout_t *layout;
  RN_TEXT_TRY(_text_layout(text, value, font, width, false, NULL, &layout));
  struct rn_rect_t clip = _text_clip(text, state);
  rn_result_t      result = RN_OK;
  size_t           first, last;
  _text_visible(&layout->metrics, y, clip_top, clip_bottom, true, &first,
                &last);
  for (size_t i = first; i < last; i++) {
    float top = y + i * layout->metrics.line_height;
    if (top < clip_top)
      continue;

    if (top + layout->metrics.line_height > clip_bottom)
      break;

    const struct rn_text_line_t *line = &layout->lines[i];
    float                        offset = line->rtl ? width - line->width : 0;
    result =
        _text_draw_line(text, state, x + offset, top + layout->metrics.ascender,
                        layout, line, clip, NULL);
    if (result != RN_OK)
      break;
  }

  _text_layout_release(layout);
  return result;
}

rn_result_t
rn_text_render_preserved(struct rn_text_t *text, struct rn_state_t *state,
                         float x, float y,
                         const struct rn_text_preserved_layout_t *layout) {
  if (!layout || !_text_finite(x) || !_text_finite(y))
    return RN_ERROR_INVALID_ARGUMENT;

  RN_TEXT_TRY(_text_render_state(text, state));
  struct rn_rect_t clip = _text_clip(text, state);
  /* the bounding box of disjoint repairs can span many untouched labels */
  if (state->damage && state->damage->partial &&
      !rn_damage_intersects(state, clip))
    return RN_OK;

  float  height = layout->metrics.line_height;
  size_t first, last;
  _text_visible(&layout->metrics, y, clip.y, clip.y + clip.height, false,
                &first, &last);
  for (size_t i = first; i < last; i++) {
    float top = y + i * height;
    if (top + height <= clip.y)
      continue;

    if (top >= clip.y + clip.height)
      break;

    const struct rn_text_runs_t *runs = layout->rows[i].runs;
    float                        cursor = x;
    for (ptrdiff_t r = 0; r < arrlen(runs->runs); r++) {
      const struct rn_text_run_t *run = &runs->runs[r];
      RN_TEXT_TRY(_text_draw_slice(text, state, cursor,
                                   top + layout->metrics.ascender, run, 0,
                                   run->shape->count, clip, NULL));
      cursor += run->width;
    }
  }

  return RN_OK;
}

rn_result_t rn_text_render_preformatted(struct rn_text_t *text,
                                        struct rn_state_t *state,
                                        float x, float y, const char *value,
                                        rn_text_font_handle_t font,
                                        float width) {
  if (!_text_finite(x) || !_text_finite(y))
    return RN_ERROR_INVALID_ARGUMENT;

  RN_TEXT_TRY(_text_render_state(text, state));
  struct rn_text_preserved_layout_t *layout;
  RN_TEXT_TRY(
      rn_text_preserved_layout_create(text, value, font, width, &layout));
  rn_result_t result = rn_text_render_preserved(text, state, x, y, layout);
  rn_text_preserved_layout_release(layout);
  return result;
}

rn_result_t rn_text_render_preserved_selection(
    struct rn_text_t *text, struct rn_state_t *state, float x, float y,
    const struct rn_text_preserved_layout_t *layout, rn_text_font_handle_t font,
    size_t start, size_t end, struct rn_color_t color) {
  (void)font;
  if (!layout || !_text_finite(x) || !_text_finite(y) || start > end)
    return RN_ERROR_INVALID_ARGUMENT;

  RN_TEXT_TRY(_text_render_state(text, state));
  struct rn_rect_t clip = _text_clip(text, state);
  size_t           first, last;
  _text_visible(&layout->metrics, y, clip.y, clip.y + clip.height, false,
                &first, &last);
  for (size_t i = first; i < last; i++) {
    const struct rn_text_preserved_row_t *row = &layout->rows[i];
    float top = y + i * layout->metrics.line_height;
    if (top + layout->metrics.line_height <= clip.y)
      continue;

    if (top >= clip.y + clip.height)
      break;

    size_t a = start > row->info.source_start ? start : row->info.source_start;
    size_t b = end < row->info.source_end ? end : row->info.source_end;
    if (a < b) {
      size_t display_a = rn_text_preserved_display_offset(layout, i, a);
      size_t display_b = rn_text_preserved_display_offset(layout, i, b);
      struct rn_text_span_t *spans = NULL;
      _text_spans(row->runs, display_a, display_b, &spans);
      rn_result_t result = RN_OK;
      for (ptrdiff_t s = 0; s < arrlen(spans); s++) {
        struct rn_rect_t rect = {x + spans[s].left, top,
                                 spans[s].right - spans[s].left,
                                 layout->metrics.line_height};
        result = _text_draw_rect(state, rect, clip, color);
        if (result != RN_OK)
          break;
      }

      arrfree(spans);
      if (result != RN_OK)
        return result;
    }

    if (start <= row->info.source_end && end > row->info.source_end &&
        i + 1 < layout->metrics.line_count &&
        layout->rows[i + 1].info.source_start > row->info.source_end) {
      float            eol = _text_caret(row->runs, row->runs->length);
      struct rn_rect_t rect = {x + eol, top, 3, layout->metrics.line_height};
      RN_TEXT_TRY(_text_draw_rect(state, rect, clip, color));
    }
  }

  return RN_OK;
}
