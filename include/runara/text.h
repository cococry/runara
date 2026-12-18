#pragma once

#include <runara/runara.h>

#ifdef __cplusplus
extern "C" {
#endif

/* handle to a font registered with a font manager */
typedef uint32_t rn_text_font_handle_t;

/* opaque handle to a font manager */
struct rn_text_font_manager_t;
/* opaque handle to a text renderer */
struct rn_text_t;
/* opaque handle to a text layout */
struct rn_text_layout_t;
/* opaque handle to a preserved text layout. a preserved text layout keeps the
 * text's structure by preserving indentation, blank lines, explicit line
 * breaks, tabs etc.  */
struct rn_text_preserved_layout_t;

/* a loaded text glyph */
struct rn_text_glyph_t {
  /* the width of the glyph in pixels */
  uint32_t width;
  /* the width of the glyph in pixels */
  uint32_t height;
  /* the x bearing of the glyph in pixels */
  int32_t bearing_x;
  /* the y bearing of the glyph in pixels */
  int32_t bearing_y;
  /* tighly packed rgba color data of the loaded glyph (width * height * 4
   * total bytes) */
  const uint8_t *pixels;
};

/* data associated with a shaped glyph */
struct rn_text_shaped_glyph_t {
  /* the glyph index returned from harfbuzz */
  uint32_t glyph_idx;
  /* the cluster returned from harfbuzz */
  uint32_t cluster;

  /* the x advance returned from harfbuzz */
  float x_adv;
  /* the y advance returned from harfbuzz */
  float y_adv;
  /* the x offset returned from harfbuzz */
  float x_off;
  /* the y offset returned from harfbuzz */
  float y_off;
};

/* metrics of a loaded font  */
struct rn_text_font_metrics_t {
  /* the requested size in pixels with which the font should load glyphs */
  uint32_t requested_size;
  /* the actual size in pixels at which the font loads glyphs */
  uint32_t raster_size;
  /* the ascender of the font in pixels */
  int32_t ascender;
  /* the descender of the font in pixels */
  int32_t descender;
  /* the line height of the font in pixels */
  int32_t line_height;
  /* the scale of the font in pixels */
  float scale;
  /* wether or not the font is colored (emoji fonts are colored for example) */
  bool colored;
};

/* intialize the font manager. intializes the freetype library. passes an
 * allocated value to *manager. */
rn_result_t rn_text_font_manager_init(struct rn_text_font_manager_t **manager);
/* tear down the font manager */
void rn_text_font_manager_fini(struct rn_text_font_manager_t *manager);
/* loads a font at a given path, face index and pixel size. */
rn_result_t rn_text_font_load(struct rn_text_font_manager_t *manager,
                              const char *path, uint32_t size,
                              uint32_t face_index, rn_text_font_handle_t *font);
/* returns an entry of the given font handle at the given size if cached and
 * otherwise creates it. */
rn_result_t rn_text_font_at_size(struct rn_text_font_manager_t *manager,
                                 rn_text_font_handle_t font, uint32_t size,
                                 rn_text_font_handle_t *resized);
/* returns RN_OK if the font backed by the handle is scalable,
 * RN_ERROR_INVALID_ARGUMENT if not */
rn_result_t rn_text_font_is_scalable(struct rn_text_font_manager_t *manager,
                                     rn_text_font_handle_t          font);
/* get metrics of a given font by handle */
rn_result_t rn_text_font_metrics(struct rn_text_font_manager_t *manager,
                                 rn_text_font_handle_t          font,
                                 struct rn_text_font_metrics_t *metrics);
/* return the size in pixels of the font backed by the font handle */
rn_result_t rn_text_font_requested_size(struct rn_text_font_manager_t *manager,
                                        rn_text_font_handle_t          font,
                                        uint32_t                      *size);
/* get the ascender of a font by handle */
rn_result_t rn_text_font_ascender(struct rn_text_font_manager_t *manager,
                                  rn_text_font_handle_t          font,
                                  int32_t                       *ascender);
/* get the descender of a font by handle */
rn_result_t rn_text_font_descender(struct rn_text_font_manager_t *manager,
                                   rn_text_font_handle_t          font,
                                   int32_t                       *descender);
/* get the line height of a font */
rn_result_t rn_text_font_line_height(struct rn_text_font_manager_t *manager,
                                     rn_text_font_handle_t          font,
                                     int32_t                       *height);
/* get the scale of a font */
rn_result_t rn_text_font_scale(struct rn_text_font_manager_t *manager,
                               rn_text_font_handle_t font, float *scale);
/* writes true into *colored if the font is colored and false if not  */
rn_result_t rn_text_font_is_colored(struct rn_text_font_manager_t *manager,
                                    rn_text_font_handle_t font, bool *colored);
/* retrieves a cached glyph by index if it was already loaded or loads it if
 * not, and puts it into *glyph */
rn_result_t
rn_text_font_get_or_load_glyph(struct rn_text_font_manager_t *manager,
                               rn_text_font_handle_t font, uint32_t glyph_index,
                               const struct rn_text_glyph_t **glyph);
/* retrieve shaped glyphs of a given text with a given font and shaping
 * properties. the glyphs are put into *glyphs and the number of glyphs is put
 * into *count */
rn_result_t rn_text_font_shape_text_with_props(
    struct rn_text_font_manager_t *manager, const char *text, size_t length,
    uint8_t bidi_level, uint32_t script_tag, rn_text_font_handle_t font,
    struct rn_text_shaped_glyph_t **glyphs, size_t *count);
/* frees shaped glyphs */
void rn_text_font_shaped_glyphs_free(struct rn_text_shaped_glyph_t *glyphs);
/* writes true into *supported if the font supports the text with the given
 * properties and false if not */
rn_result_t rn_text_font_supports_text(struct rn_text_font_manager_t *manager,
                                       rn_text_font_handle_t          font,
                                       const char *text, size_t length,
                                       uint8_t bidi_level, uint32_t script_tag,
                                       bool *supported);

/* text layout options */
struct rn_text_layout_options_t {
  /* maximum width in pixels of a line in the layed out text (relative to the
   * starting x position of the text) */
  float max_width;
};

/* text layout metrics */
struct rn_text_layout_metrics_t {
  /* the width of the layed out text */
  float width;
  /* the height of the layed out text */
  float height;
  /* the line height of the layed out text */
  float line_height;
  /* the ascender of the layed out text */
  float ascender;
  /* the number of lines in the layed out text */
  size_t line_count;
};

/* a line of text in preserved text */
struct rn_text_preserved_line_t {
  /* the starting byte offset of the line in the original text */
  size_t source_start;
  /* the byte offset just after the line in the original text */
  size_t source_end;
  /* the displayed text with tabs expanded and soft-wrap indentation hidden.
   * the layout owns this string */
  const char *display;
  /* the length in bytes of the displayed text */
  size_t display_length;
  /* the width of the displayed line in logical pixels */
  float width;
};

/* a horizontal span of selected text */
struct rn_text_span_t {
  /* the left edge in logical pixels relative to the start of the text */
  float left;
  /* the right edge in logical pixels relative to the start of the text */
  float right;
};

/* initialize the text renderer and its font manager. passes an allocated value
 * to *text. text strings are utf-8 and text offsets are measured in bytes */
rn_result_t rn_text_init(struct rn_text_t **text);
/* tear down the text renderer and its font manager */
void rn_text_fini(struct rn_text_t *text);
/* get the font manager owned by the text renderer. do not free it separately */
struct rn_text_font_manager_t *rn_text_font_manager(struct rn_text_t *text);
/* set the clipping rectangle in the same logical coordinates as rendered text.
 * pass NULL to use the full canvas */
rn_result_t rn_text_set_clip(struct rn_text_t       *text,
                             const struct rn_rect_t *clip);
/* forget cached atlas locations so the text renderer can use another runara
 * state. the previous state's atlas images stay owned by that state */
void rn_text_detach_renderer(struct rn_text_t *text);
/* set the device pixel scale used for shaping and rasterization. positions and
 * layout widths stay in logical pixels. scale must be greater than zero */
rn_result_t rn_text_set_scale(struct rn_text_t *text, float scale);
/* set the color used to render ordinary glyphs. colored glyphs keep their own
 * colors */
void rn_text_set_color(struct rn_text_t *text, struct rn_color_t color);
/* get the color used to render ordinary glyphs */
struct rn_color_t rn_text_color(const struct rn_text_t *text);
/* load fallback fonts that will be used across all rendered text runs when an
 * encoutered glyph/grapheme is not supported by the primary font that the text
 * is rendered with. */
rn_result_t rn_text_set_fallback_fonts(struct rn_text_t  *text,
                                       const char *const *paths, size_t count,
                                       const char *preferred_emoji);
/* register a font at the given path, size and face index and put its handle
 * into *font. the font opens on first use and is not added as a fallback */
rn_result_t rn_text_load_primary_font(struct rn_text_t *text, const char *path,
                                      uint32_t size, uint32_t index,
                                      rn_text_font_handle_t *font);
/* check if the font at the given path and face index supports scalable text.
 * returns RN_OK if it does and RN_ERROR_INVALID_ARGUMENT if not */
rn_result_t rn_text_validate_primary_font(struct rn_text_t *text,
                                          const char *path, uint32_t index);
/* register a font at the given path and size, add it to the fallback fonts and
 * put its handle into *font. uses face index zero */
rn_result_t rn_text_load_font(struct rn_text_t *text, const char *path,
                              uint32_t size, rn_text_font_handle_t *font);
/* shape and lay out text with the given options and put the layout into
 * *layout. release it with rn_text_layout_release when done */
rn_result_t rn_text_measure_with_options(
    struct rn_text_t *text, const char *value, rn_text_font_handle_t font,
    struct rn_text_layout_options_t options, struct rn_text_layout_t **layout);
/* measure text without a wrapping width and put the layout into *layout.
 * release it with rn_text_layout_release when done */
rn_result_t rn_text_measure(struct rn_text_t *text, const char *value,
                            rn_text_font_handle_t     font,
                            struct rn_text_layout_t **layout);
/* Measure the exact glyph bitmap bounds of a text at x and y in logical pixels,
 * including bearings, shaping offsets and device-pixel snapping.
 * Pass FLT_MAX to width for no wrapping. The returned bounds are in
 * absolute coordinates, so their origin can differ from x and y.
 * Text with no visible glyphs returns {x, y, 0, 0}.
 * The most recent bounds are cached with each preserved layout by position
 * and device scale. Note that clipping do not affect measurement.
 */
rn_result_t rn_text_measure_exact(struct rn_text_t *text, float x, float y,
                                  const char *value, rn_text_font_handle_t font,
                                  float width, struct rn_rect_t *bounds);
/* keep an additional reference to a text layout */
void rn_text_layout_retain(struct rn_text_layout_t *layout);
/* release a reference to a text layout. frees it when no references remain */
void rn_text_layout_release(struct rn_text_layout_t *layout);
/* put the metrics of the given text layout into *metrics. dimensions are in
 * logical pixels */
rn_result_t rn_text_layout_metrics(const struct rn_text_layout_t   *layout,
                                   struct rn_text_layout_metrics_t *metrics);
/* lay out text within the given logical width while preserving its structure
 * and source byte offsets. put the result into *layout and release it with
 * rn_text_preserved_layout_release when done */
rn_result_t
rn_text_preserved_layout(struct rn_text_t *text, const char *value,
                         rn_text_font_handle_t font, float width,
                         struct rn_text_preserved_layout_t **layout);
/* keep an additional reference to a preserved text layout */
void rn_text_preserved_layout_retain(struct rn_text_preserved_layout_t *layout);
/* release a reference to a preserved text layout. frees it when no references
 * remain */
void rn_text_preserved_layout_release(
    struct rn_text_preserved_layout_t *layout);
/* put the metrics of the given preserved text layout into *metrics.
 * dimensions are in logical pixels */
rn_result_t rn_text_preserved_layout_metrics(
    const struct rn_text_preserved_layout_t *layout,
    struct rn_text_layout_metrics_t         *metrics);
/* put the line at the given zero-based row into *line. the displayed text
 * stays owned by the layout */
rn_result_t
rn_text_preserved_line(const struct rn_text_preserved_layout_t *layout,
                       size_t row, struct rn_text_preserved_line_t *line);
/* get the zero-based row containing the given byte offset in the original
 * text */
size_t rn_text_preserved_row_at(const struct rn_text_preserved_layout_t *layout,
                                size_t                                   byte);
/* map a byte offset in the original text to a byte offset in the displayed
 * text of the given row */
size_t rn_text_preserved_display_offset(
    const struct rn_text_preserved_layout_t *layout, size_t row, size_t source);
/* map a byte offset in the displayed text of the given row back to a byte
 * offset in the original text */
size_t
rn_text_preserved_source_offset(const struct rn_text_preserved_layout_t *layout,
                                size_t row, size_t display);
/* put the visual caret position at the given utf-8 byte offset into *x.
 * the position is in logical pixels relative to the start of unwrapped text */
rn_result_t rn_text_caret_x(struct rn_text_t *text, const char *value,
                            rn_text_font_handle_t font, size_t byte, float *x);
/* put the byte offset at the given relative x position into *byte. if nearest
 * is true, use the closest caret stop, otherwise use the grapheme under x */
rn_result_t rn_text_caret_at_x(struct rn_text_t *text, const char *value,
                               rn_text_font_handle_t font, float x,
                               bool nearest, size_t *byte);
/* get the visual spans for the selection from start up to, but not including,
 * end. both are utf-8 byte offsets. put the spans into *spans and their number
 * into *count. free them with rn_text_selection_spans_free when done */
rn_result_t rn_text_selection_spans(struct rn_text_t *text, const char *value,
                                    rn_text_font_handle_t font, size_t start,
                                    size_t end, struct rn_text_span_t **spans,
                                    size_t *count);
/* free selection spans returned by rn_text_selection_spans */
void rn_text_selection_spans_free(struct rn_text_span_t *spans);
/* find the caret at x and y relative to the start of the preserved layout.
 * put the original text's byte offset into *byte and the zero-based row into
 * *row. nearest selects the closest caret stop */
rn_result_t
rn_text_preserved_caret_at(struct rn_text_t                        *text,
                           const struct rn_text_preserved_layout_t *layout,
                           rn_text_font_handle_t font, float x, float y,
                           bool nearest, size_t *byte, size_t *row);
/* render text at x and y with the given font. explicit newlines start new
 * lines. call between rn_begin and rn_end */
rn_result_t rn_text_render(struct rn_text_t *text, struct rn_state_t *state,
                           float x, float y, const char *value,
                           rn_text_font_handle_t font);
/* render an existing layout at x and y within the given logical width.
 * center the lines if centered is true, otherwise right-align rtl lines.
 * call between rn_begin and rn_end */
rn_result_t rn_text_render_layout(struct rn_text_t  *text,
                                  struct rn_state_t *state, float x, float y,
                                  const struct rn_text_layout_t *layout,
                                  float width, bool centered);
/* lay out and render text at x and y with wrapping at the given logical width.
 * put the layout into *layout and release it with rn_text_layout_release when
 * done. call between rn_begin and rn_end */
rn_result_t rn_text_render_wrapped(struct rn_text_t  *text,
                                   struct rn_state_t *state, float x, float y,
                                   const char           *value,
                                   rn_text_font_handle_t font, float width,
                                   struct rn_text_layout_t **layout);
/* render wrapped text at x and y, centered within the given logical width.
 * call between rn_begin and rn_end */
rn_result_t rn_text_render_centered(struct rn_text_t  *text,
                                    struct rn_state_t *state, float x, float y,
                                    const char           *value,
                                    rn_text_font_handle_t font, float width);
/* render wrapped text at x and y, drawing only complete lines between
 * clip_top and clip_bottom. width is relative to x. call between rn_begin
 * and rn_end */
rn_result_t rn_text_render_viewport(struct rn_text_t  *text,
                                    struct rn_state_t *state, float x, float y,
                                    float clip_top, float clip_bottom,
                                    float width, const char *value,
                                    rn_text_font_handle_t font);
/* render a preserved layout at x and y. call between rn_begin and rn_end */
rn_result_t
rn_text_render_preserved(struct rn_text_t *text, struct rn_state_t *state,
                         float x, float y,
                         const struct rn_text_preserved_layout_t *layout);
/* lay out and render text at x and y within the given logical width while
 * preserving indentation, blank lines, explicit line breaks and tabs (like HTML's white-space: pre).
 * the layout is cached and managed internally. call between rn_begin and
 * rn_end */
rn_result_t rn_text_render_preformatted(struct rn_text_t *text,
                                        struct rn_state_t *state,
                                        float x, float y, const char *value,
                                        rn_text_font_handle_t font,
                                        float width);
/* render the selection from start up to, but not including, end in a
 * preserved layout at x and y. start and end are original text byte offsets.
 * call between rn_begin and rn_end */
rn_result_t rn_text_render_preserved_selection(
    struct rn_text_t *text, struct rn_state_t *state, float x, float y,
    const struct rn_text_preserved_layout_t *layout, rn_text_font_handle_t font,
    size_t start, size_t end, struct rn_color_t color);

#ifdef __cplusplus
}
#endif
