#pragma once

#include <runara/runara.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Identifies a font face and pixel size within a font manager. */
typedef uint32_t rn_text_font_handle_t;

/* Opaque handle to a font manager. */
struct rn_text_font_manager_t;
/* Opaque handle to a text renderer. */
struct rn_text_t;
/* Opaque handle to a text layout. */
struct rn_text_layout_t;
/* A text layout that preserves indentation, blank lines, explicit line
 * breaks and tabs, along with their offsets in the original text. */
struct rn_text_preserved_layout_t;

/* A rasterized glyph and its position relative to the baseline. */
struct rn_text_glyph_t {
  /* The width of the glyph in pixels. */
  uint32_t width;
  /* The height of the glyph in pixels. */
  uint32_t height;
  /* The horizontal distance from the pen to the bitmap's left edge. */
  int32_t bearing_x;
  /* The height of the bitmap's top edge above the baseline in pixels. */
  int32_t bearing_y;
  /* Tightly packed RGBA8 pixels, four bytes per pixel. */
  const uint8_t *pixels;
};

/* A shaped glyph with advances and offsets in pixels. */
struct rn_text_shaped_glyph_t {
  /* The glyph index within the font face. */
  uint32_t glyph_idx;
  /* The byte offset of the glyph's cluster in the UTF-8 input. */
  uint32_t cluster;

  /* The horizontal advance to the next glyph. */
  float x_adv;
  /* The vertical advance to the next glyph. */
  float y_adv;
  /* The horizontal offset from the pen position. */
  float x_off;
  /* The vertical offset from the pen position. */
  float y_off;
};

/* Font metrics at the selected raster size. */
struct rn_text_font_metrics_t {
  /* The requested font size in pixels. */
  uint32_t requested_size;
  /* The size in pixels used to rasterize glyphs. */
  uint32_t raster_size;
  /* The ascender of the font in pixels. */
  int32_t ascender;
  /* The distance below the baseline in pixels. */
  int32_t descender;
  /* The line height of the font in pixels. */
  int32_t line_height;
  /* The ratio of requested size to raster size. */
  float scale;
  /* True if Runara treats the face as a color font. */
  bool colored;
};

/* Initializes FreeType and stores a new font manager in *manager. */
rn_result_t rn_text_font_manager_init(struct rn_text_font_manager_t **manager);
/* Releases the font manager, its fonts and its cached glyphs. */
void rn_text_font_manager_fini(struct rn_text_font_manager_t *manager);
/* Registers the face at the requested pixel size and stores its handle
 * in *font. The manager opens the face on first use. */
rn_result_t rn_text_font_load(struct rn_text_font_manager_t *manager,
                              const char *path, uint32_t size,
                              uint32_t face_index, rn_text_font_handle_t *font);
/* Stores a handle to the same face at the requested pixel size in *resized.
 * The manager reuses a matching handle when available. */
rn_result_t rn_text_font_at_size(struct rn_text_font_manager_t *manager,
                                 rn_text_font_handle_t font, uint32_t size,
                                 rn_text_font_handle_t *resized);
/* Returns RN_OK for a scalable font or RN_ERROR_INVALID_ARGUMENT if the face
 * cannot be opened or scaled. */
rn_result_t rn_text_font_is_scalable(struct rn_text_font_manager_t *manager,
                                     rn_text_font_handle_t          font);
/* Writes the font's raster metrics and scale factor to *metrics. */
rn_result_t rn_text_font_metrics(struct rn_text_font_manager_t *manager,
                                 rn_text_font_handle_t          font,
                                 struct rn_text_font_metrics_t *metrics);
/* Writes the requested font size in pixels to *size. */
rn_result_t rn_text_font_requested_size(struct rn_text_font_manager_t *manager,
                                        rn_text_font_handle_t          font,
                                        uint32_t                      *size);
/* Writes the distance above the baseline in raster pixels to *ascender. */
rn_result_t rn_text_font_ascender(struct rn_text_font_manager_t *manager,
                                  rn_text_font_handle_t          font,
                                  int32_t                       *ascender);
/* Writes the distance below the baseline in raster pixels to *descender. */
rn_result_t rn_text_font_descender(struct rn_text_font_manager_t *manager,
                                   rn_text_font_handle_t          font,
                                   int32_t                       *descender);
/* Writes the line height in raster pixels to *height. */
rn_result_t rn_text_font_line_height(struct rn_text_font_manager_t *manager,
                                     rn_text_font_handle_t          font,
                                     int32_t                       *height);
/* Writes the ratio of requested size to raster size to *scale. */
rn_result_t rn_text_font_scale(struct rn_text_font_manager_t *manager,
                               rn_text_font_handle_t font, float *scale);
/* Sets *colored to true for faces with fixed bitmap sizes, which Runara treats
 * as color fonts. */
rn_result_t rn_text_font_is_colored(struct rn_text_font_manager_t *manager,
                                    rn_text_font_handle_t font, bool *colored);
/* Stores a pointer to the cached glyph in *glyph, rasterizing it on first use.
 * The font manager owns the glyph and its pixels. */
rn_result_t
rn_text_font_get_or_load_glyph(struct rn_text_font_manager_t *manager,
                               rn_text_font_handle_t font, uint32_t glyph_index,
                               const struct rn_text_glyph_t **glyph);
/* Shapes a UTF-8 byte range using the bidirectional level and ISO 15924
 * script tag. The result is an array of *count glyphs in *glyphs.
 * The caller releases the array with rn_text_font_shaped_glyphs_free(). */
rn_result_t rn_text_font_shape_text_with_props(
    struct rn_text_font_manager_t *manager, const char *text, size_t length,
    uint8_t bidi_level, uint32_t script_tag, rn_text_font_handle_t font,
    struct rn_text_shaped_glyph_t **glyphs, size_t *count);
/* Frees the glyph array returned by rn_text_font_shape_text_with_props(). */
void rn_text_font_shaped_glyphs_free(struct rn_text_shaped_glyph_t *glyphs);
/* Sets *supported to true if shaping the UTF-8 byte range with the given
 * bidirectional level and script tag produces no missing glyphs. */
rn_result_t rn_text_font_supports_text(struct rn_text_font_manager_t *manager,
                                       rn_text_font_handle_t          font,
                                       const char *text, size_t length,
                                       uint8_t bidi_level, uint32_t script_tag,
                                       bool *supported);

/* Horizontal alignment of each line within the rendering width. */
typedef enum rn_text_alignment_t {
  RN_TEXT_ALIGNMENT_LEFT,
  RN_TEXT_ALIGNMENT_CENTER,
  RN_TEXT_ALIGNMENT_RIGHT
} rn_text_alignment_t;

/* A UTF-8 fragment of a rich text paragraph. Adjacent spans join without
 * extra spaces or line breaks. Span boundaries must fall between graphemes.
 * The renderer borrows the array and strings only for the current call. */
struct rn_text_styled_span_t {
  const char *value;
  /* The font handle selects both the face and its size. */
  rn_text_font_handle_t font;
  /* The foreground and decoration color, including opacity. Color glyphs
   * keep their own RGB values and use the span's opacity. */
  struct rn_color_t color;
  bool              underline;
  bool              strikethrough;
  /* The byte length excludes the terminator. Zero selects a null-terminated
   * string. Embedded null bytes are invalid. */
  size_t length;
};

/* Text layout options. */
struct rn_text_layout_options_t {
  /* The wrapping width in logical pixels. */
  float max_width;
};

/* Text layout metrics in logical pixels. */
struct rn_text_layout_metrics_t {
  /* The width of the widest line. */
  float width;
  /* The total height of all lines. */
  float height;
  /* The distance between consecutive baselines. */
  float line_height;
  /* The distance from the top of a line to its baseline. */
  float ascender;
  /* The number of lines after wrapping. */
  size_t line_count;
};

/* A displayed row and its source range in a preserved layout. */
struct rn_text_preserved_line_t {
  /* The starting byte offset of the line in the original text. */
  size_t source_start;
  /* The byte offset just after the line in the original text. */
  size_t source_end;
  /* The displayed text with tabs expanded and soft-wrap indentation hidden.
   * The layout owns this string. */
  const char *display;
  /* The length in bytes of the displayed text. */
  size_t display_length;
  /* The width of the displayed line in logical pixels. */
  float width;
};

/* A horizontal span of selected text. */
struct rn_text_span_t {
  /* The left edge in logical pixels relative to the start of the text. */
  float left;
  /* The right edge in logical pixels relative to the start of the text. */
  float right;
};

/* Creates a text renderer with its own font manager and stores it in *text.
 * Text uses UTF-8 and offsets count bytes. Layout and rendering coordinates
 * are in logical pixels. */
rn_result_t rn_text_init(struct rn_text_t **text);
/* Releases the text renderer, its cached layouts and its font manager. */
void rn_text_fini(struct rn_text_t *text);
/* Returns the font manager owned by the text renderer. */
struct rn_text_font_manager_t *rn_text_font_manager(struct rn_text_t *text);
/* Sets the clipping rectangle in logical pixels. A NULL rectangle restores
 * clipping to the full canvas. */
rn_result_t rn_text_set_clip(struct rn_text_t       *text,
                             const struct rn_rect_t *clip);
/* Releases the cached glyphs in the current atlas so the text renderer can
 * draw with another Runara state. */
void rn_text_detach_renderer(struct rn_text_t *text);
/* Sets the number of device pixels per logical pixel for shaping and
 * rasterization. The scale must be finite and greater than zero. */
rn_result_t rn_text_set_scale(struct rn_text_t *text, float scale);
/* Sets the color of monochrome glyphs. Color glyphs retain their original
 * colors. */
void rn_text_set_color(struct rn_text_t *text, struct rn_color_t color);
/* Returns the current color for monochrome glyphs. */
struct rn_color_t rn_text_color(const struct rn_text_t *text);
/* Replaces the list of fallback font paths used for missing glyphs. The
 * renderer copies the paths and the optional preferred emoji font path. */
rn_result_t rn_text_set_fallback_fonts(struct rn_text_t  *text,
                                       const char *const *paths, size_t count,
                                       const char *preferred_emoji);
/* Registers a primary font at the requested pixel size and stores its handle
 * in *font. The face opens on first use. The fallback list is unchanged. */
rn_result_t rn_text_load_primary_font(struct rn_text_t *text, const char *path,
                                      uint32_t size, uint32_t index,
                                      rn_text_font_handle_t *font);
/* Returns RN_OK if the specified face is scalable or RN_ERROR_INVALID_ARGUMENT
 * if it cannot be opened or scaled. */
rn_result_t rn_text_validate_primary_font(struct rn_text_t *text,
                                          const char *path, uint32_t index);
/* Registers face zero at the requested pixel size, adds it to the fallback
 * list and stores its handle in *font. */
rn_result_t rn_text_load_font(struct rn_text_t *text, const char *path,
                              uint32_t size, rn_text_font_handle_t *font);

/* Writes the metrics of one wrapped paragraph to *metrics. Measurement and
 * rendering share a cached layout. Colors and decorations do not affect
 * line breaks or dimensions. A count of zero produces empty metrics. */
rn_result_t rn_text_measure_rich(struct rn_text_t *text,
                                 const struct rn_text_styled_span_t *spans,
                                 size_t count, float width,
                                 struct rn_text_layout_metrics_t *metrics);
/* Writes the absolute bounds of the glyph bitmaps at (x, y) to *bounds.
 * Bearings, shaping offsets and device pixel snapping can shift the origin.
 * Clipping does not affect the result.
 *
 * A width of FLT_MAX disables wrapping. Text without visible glyphs has bounds
 * {x, y, 0, 0}. Each preserved layout caches its most recent bounds by
 * position and device scale.
 */
rn_result_t rn_text_measure_exact(struct rn_text_t *text, float x, float y,
                                  const char *value, rn_text_font_handle_t font,
                                  float width, struct rn_rect_t *bounds);

/* Creates a layout without automatic wrapping. The caller receives a
 * reference in *layout and releases it with rn_text_layout_release(). */
rn_result_t rn_text_layout_create(struct rn_text_t *text, const char *value,
                                  rn_text_font_handle_t font,
                                  struct rn_text_layout_t **layout);
/* Creates a layout with the specified wrapping width. The caller receives a
 * reference in *layout and releases it with rn_text_layout_release(). */
rn_result_t rn_text_layout_create_with_options(
    struct rn_text_t *text, const char *value, rn_text_font_handle_t font,
    struct rn_text_layout_options_t options, struct rn_text_layout_t **layout);
/* Acquires an additional reference to the layout. */
void rn_text_layout_retain(struct rn_text_layout_t *layout);
/* Releases one reference to the layout. The last release frees the layout. */
void rn_text_layout_release(struct rn_text_layout_t *layout);
/* Writes the layout dimensions and line metrics to *metrics. */
rn_result_t rn_text_layout_metrics(const struct rn_text_layout_t   *layout,
                                   struct rn_text_layout_metrics_t *metrics);

/* Creates a wrapped layout that preserves whitespace and source byte offsets.
 * The caller receives a reference in *layout and releases it with
 * rn_text_preserved_layout_release(). */
rn_result_t rn_text_preserved_layout_create(
    struct rn_text_t *text, const char *value, rn_text_font_handle_t font,
    float width, struct rn_text_preserved_layout_t **layout);
/* Acquires an additional reference to the preserved layout. */
void rn_text_preserved_layout_retain(struct rn_text_preserved_layout_t *layout);
/* Releases one reference to the preserved layout. The last release frees the
 * layout. */
void rn_text_preserved_layout_release(
    struct rn_text_preserved_layout_t *layout);
/* Writes the preserved layout dimensions and line metrics to *metrics. */
rn_result_t rn_text_preserved_layout_metrics(
    const struct rn_text_preserved_layout_t *layout,
    struct rn_text_layout_metrics_t         *metrics);
/* Writes the line at the zero-based row to *line. The layout owns the
 * displayed string. */
rn_result_t
rn_text_preserved_line(const struct rn_text_preserved_layout_t *layout,
                       size_t row, struct rn_text_preserved_line_t *line);
/* Returns the zero-based row containing the source byte offset. */
size_t rn_text_preserved_row_at(const struct rn_text_preserved_layout_t *layout,
                                size_t                                   byte);
/* Maps a source byte offset to a byte offset in the displayed row. */
size_t rn_text_preserved_display_offset(
    const struct rn_text_preserved_layout_t *layout, size_t row, size_t source);
/* Maps a byte offset in the displayed row to a source byte offset. */
size_t
rn_text_preserved_source_offset(const struct rn_text_preserved_layout_t *layout,
                                size_t row, size_t display);
/* Writes the visual caret position at the given byte offset to *x, relative to
 * the start of the unwrapped text. */
rn_result_t rn_text_caret_x(struct rn_text_t *text, const char *value,
                            rn_text_font_handle_t font, size_t byte, float *x);
/* Writes the byte offset at the relative position x to *byte. When nearest is
 * true, the result is the closest caret stop. Otherwise it is the start of the
 * grapheme under x. */
rn_result_t rn_text_caret_at_x(struct rn_text_t *text, const char *value,
                               rn_text_font_handle_t font, float x,
                               bool nearest, size_t *byte);
/* Returns the visual spans for the byte range [start, end) in *spans and their
 * number in *count. The caller releases the array with
 * rn_text_selection_spans_free(). */
rn_result_t rn_text_selection_spans(struct rn_text_t *text, const char *value,
                                    rn_text_font_handle_t font, size_t start,
                                    size_t end, struct rn_text_span_t **spans,
                                    size_t *count);
/* Frees the array returned by rn_text_selection_spans(). */
void rn_text_selection_spans_free(struct rn_text_span_t *spans);
/* Writes the source byte offset and zero-based row at (x, y) to *byte
 * and *row. Coordinates are relative to the layout origin. If nearest is
 * true, the result is the closest caret stop. */
rn_result_t
rn_text_preserved_caret_at(struct rn_text_t                        *text,
                           const struct rn_text_preserved_layout_t *layout,
                           rn_text_font_handle_t font, float x, float y,
                           bool nearest, size_t *byte, size_t *row);

/* All text rendering functions require an active frame between rn_begin()
 * and rn_end(). Positions and widths are in logical pixels. */

/* Renders text at (x, y) without automatic wrapping. Explicit newlines start
 * new lines. */
rn_result_t rn_text_render(struct rn_text_t *text, struct rn_state_t *state,
                           float x, float y, const char *value,
                           rn_text_font_handle_t font);
/* Renders an existing layout at (x, y) with each line aligned within the
 * given width, regardless of text direction. The line breaks stay fixed. */
rn_result_t rn_text_render_layout(struct rn_text_t  *text,
                                  struct rn_state_t *state, float x, float y,
                                  const struct rn_text_layout_t *layout,
                                  float width, rn_text_alignment_t alignment);
/* Wraps and renders text at (x, y) using a cached layout. Left-to-right
 * lines align to the left edge and right-to-left lines to the right edge. */
rn_result_t rn_text_render_wrapped(struct rn_text_t  *text,
                                   struct rn_state_t *state, float x, float y,
                                   const char           *value,
                                   rn_text_font_handle_t font, float width);
/* Wraps and renders text at (x, y) using a cached layout. Each line is
 * centered horizontally within the given width. */
rn_result_t rn_text_render_centered(struct rn_text_t  *text,
                                    struct rn_state_t *state, float x, float y,
                                    const char           *value,
                                    rn_text_font_handle_t font, float width);
/* Wraps and renders text at (x, y) using a cached layout. Each line ends
 * at the right edge of the given width. */
rn_result_t rn_text_render_right_aligned(
    struct rn_text_t *text, struct rn_state_t *state, float x, float y,
    const char *value, rn_text_font_handle_t font, float width);
/* Renders the spans as one paragraph at (x, y). Words can cross span
 * boundaries. Each line shares a baseline and aligns within the given
 * width. The renderer manages the layout internally. */
rn_result_t rn_text_render_rich(
    struct rn_text_t *text, struct rn_state_t *state, float x, float y,
    const struct rn_text_styled_span_t *spans, size_t count, float width,
    rn_text_alignment_t alignment);
/* Wraps text at the given width and renders only lines that fit entirely
 * between clip_top and clip_bottom. The layout starts at (x, y). */
rn_result_t rn_text_render_viewport(struct rn_text_t  *text,
                                    struct rn_state_t *state, float x, float y,
                                    float clip_top, float clip_bottom,
                                    float width, const char *value,
                                    rn_text_font_handle_t font);
/* Renders an existing preserved layout at (x, y). */
rn_result_t
rn_text_render_preserved(struct rn_text_t *text, struct rn_state_t *state,
                         float x, float y,
                         const struct rn_text_preserved_layout_t *layout);
/* Wraps and renders text at (x, y) while preserving indentation, blank lines,
 * explicit line breaks and tabs. The renderer manages the cached layout. */
rn_result_t rn_text_render_preformatted(struct rn_text_t *text,
                                        struct rn_state_t *state,
                                        float x, float y, const char *value,
                                        rn_text_font_handle_t font,
                                        float width);
/* Draws the selection background for the source byte range [start, end) in the
 * preserved layout at (x, y). */
rn_result_t rn_text_render_preserved_selection(
    struct rn_text_t *text, struct rn_state_t *state, float x, float y,
    const struct rn_text_preserved_layout_t *layout, rn_text_font_handle_t font,
    size_t start, size_t end, struct rn_color_t color);

#ifdef __cplusplus
}
#endif
