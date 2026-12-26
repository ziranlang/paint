#include "engine.h"
#include "ink.h"
#include "../json/host.h"
#include "zx/runtime.h"

#ifdef __EMSCRIPTEN__
#include "platform/web/service.h"

extern int zx_paint_download(const char *stem);
#else
#include "services.h"
#endif

#include <cairo-pdf.h>
#if CAIRO_HAS_FT_FONT
#include <cairo-ft.h>
#include <ft2build.h>
#include FT_FREETYPE_H
static cairo_font_face_t *open_story_font(const ZxResource *file);
#endif
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/*
 * The paint service: one coloring page and its undo history. Requests are
 * JSON objects with an "op"; pictures come back as image handles through the
 * runtime's image providers (image/x-ziran-rgba).
 */

enum { IMAGE_SLOTS = 12, REQUEST_LIMIT = 16777216 + 4096 };

static const uint32_t PALETTE[PAINT_COLORS] = {
    0x000000ff, 0x0000aaff, 0x00aa00ff, 0x00aaaaff, 0xaa0000ff, 0xaa00aaff, 0xaa5500ff,
    0xaaaaaaff, 0x555555ff, 0x5555ffff, 0x55ff55ff, 0x55ffffff, 0xff5555ff, 0xff55ffff,
    0xffff55ff, 0xffffffff, 0x828282ff, 0x0000ffff, 0x0000c3ff, 0x00a2c3ff, 0xb200cbff,
    0x00c351ff, 0x00a200ff, 0x007100ff, 0xc37100ff, 0xa25100ff, 0x820000ff, 0xff0000ff,
    0xd30000ff, 0xefef3cff, 0xffffffff, 0x828282ff, 0x4141c0ff, 0x4141a2ff, 0x4192a2ff,
    0x9a41a6ff, 0x41a269ff, 0x419241ff, 0x417941ff, 0xa27941ff, 0x926941ff, 0x824141ff,
    0xc04141ff, 0xaa4141ff, 0xb8b85fff, 0xc0c0c0ff, 0x000000ff, 0xf7b5b5ff, 0xffd1a8ff,
    0xfff4a3ff, 0xbce5adff, 0xb6e6edff, 0xb9c9f6ff, 0xe2b9edff, 0xff8b32ff, 0x5bc9b9ff,
    0xee7fbaff, 0x247980ff, 0xfff3d6ff, 0xe3bd36ff, 0x6f782eff, 0x653969ff, 0xd5ab7cff,
    0x3c3c3cff};

typedef struct {
  char name[32];
  int id;
  unsigned char *bytes;
  size_t length;
} Image;

typedef struct {
  ZxRuntime *runtime;
  int base, next_image;
  PaintPage page;
  PaintMasks masks;
  InkArt art;
  char *history[PAINT_HISTORY];
  size_t history_length[PAINT_HISTORY];
  int history_count, history_next;
  /* The object being turned, as it was when the turn began. */
  int selected;
  PaintLayer source;
  PaintExtent extent;
  Image images[IMAGE_SLOTS];
#ifdef __EMSCRIPTEN__
  char export_stem[4200];
  uint16_t *response;
  size_t response_capacity;
  cairo_font_face_t *story_font;
#endif
} Paint;

static ZxValue field(ZxRuntime *runtime, ZxValue value, const char *name) {
  return value.type == ZX_OBJECT ? zx_get(runtime, value, zx_utf8(runtime, name))
                                 : zx_void();
}

static double number(ZxValue value, double fallback) {
  return value.type == ZX_NUMBER && isfinite(value.number) ? value.number : fallback;
}

static double get(ZxRuntime *runtime, ZxValue request, const char *name,
                  double fallback) {
  return number(field(runtime, request, name), fallback);
}

static int integer(ZxRuntime *runtime, ZxValue request, const char *name,
                   int fallback) {
  double value = get(runtime, request, name, fallback);
  return value >= INT_MIN && value <= INT_MAX ? (int)value : fallback;
}

static int is(ZxValue value, const char *text) {
  if (value.type != ZX_STRING || value.heap->length != strlen(text)) {
    return 0;
  }
  for (size_t i = 0; i < value.heap->length; i++) {
    if (value.heap->text[i] != (unsigned char)text[i]) {
      return 0;
    }
  }
  return 1;
}

/* A Latin-1 copy of a string value (documents are bytes below 256). */
static char *latin(ZxValue value, size_t *length) {
  if (value.type != ZX_STRING) {
    return NULL;
  }
  char *out = malloc(value.heap->length + 1);
  if (!out) {
    return NULL;
  }
  for (size_t i = 0; i < value.heap->length; i++) {
    if (value.heap->text[i] > 255) {
      free(out);
      return NULL;
    }
    out[i] = (char)value.heap->text[i];
  }
  out[value.heap->length] = 0;
  *length = value.heap->length;
  return out;
}

static ZxValue latin_value(ZxRuntime *runtime, const char *text, size_t length) {
  ZxValue value = zx_utf8(runtime, "");
  char *utf8 = malloc(length * 2 + 1);
  if (!utf8) {
    return value;
  }
  size_t at = 0;
  for (size_t i = 0; i < length; i++) {
    unsigned char byte = (unsigned char)text[i];
    if (byte < 128) {
      utf8[at++] = (char)byte;
    } else {
      utf8[at++] = (char)(0xc0 | byte >> 6);
      utf8[at++] = (char)(0x80 | (byte & 63));
    }
  }
  utf8[at] = 0;
  value = zx_utf8(runtime, utf8);
  free(utf8);
  return value;
}

static const ZxResource *resource(ZxRuntime *runtime, ZxValue value) {
  double index = number(value, -1);
  if (index < 0 || index > INT_MAX || floor(index) != index) {
    return NULL;
  }
#ifdef __EMSCRIPTEN__
  index = zx_web_service_resource((int)index);
#endif
  if (index < 0 || index >= runtime->program.resource_count) {
    return NULL;
  }
  return &runtime->program.resources[(uint32_t)index];
}

/* Keeps RGBA (taking ownership) as slot NAME's newest image; its handle. */
static int publish(Paint *paint, const char *name, unsigned char *rgba, int width,
                   int height) {
  Image *slot = NULL;
  for (int i = 0; i < IMAGE_SLOTS && !slot; i++) {
    if (!strcmp(paint->images[i].name, name)) {
      slot = &paint->images[i];
    }
  }
  for (int i = 0; i < IMAGE_SLOTS && !slot; i++) {
    if (!paint->images[i].name[0]) {
      slot = &paint->images[i];
    }
  }
  size_t length = 8 + (size_t)width * height * 4;
  unsigned char *bytes = slot ? malloc(length) : NULL;
  if (!bytes) {
    free(rgba);
    return 0;
  }
  for (int i = 0; i < 4; i++) {
    bytes[i] = (unsigned char)(width >> (8 * i));
    bytes[4 + i] = (unsigned char)(height >> (8 * i));
  }
  memcpy(bytes + 8, rgba, length - 8);
  free(rgba);
  free(slot->bytes);
  snprintf(slot->name, sizeof slot->name, "%s", name);
  slot->bytes = bytes;
  slot->length = length;
  if (paint->next_image >= ZX_IMAGE_SPAN - 1) {
    paint->next_image = 0;
  }
  slot->id = paint->base + ++paint->next_image;
  return slot->id;
}

static int load_image(void *state, int id, const unsigned char **bytes, size_t *length,
                      const char **mime, int *edge) {
  Paint *paint = state;
  for (int i = 0; i < IMAGE_SLOTS; i++) {
    if (paint->images[i].bytes && paint->images[i].id == id) {
      *bytes = paint->images[i].bytes;
      *length = paint->images[i].length;
      *mime = "image/x-ziran-rgba";
      *edge = 0;
      return 1;
    }
  }
  return 0;
}

static void image_result(void *state, int id, int decoded) {
  (void)state;
  (void)id;
  (void)decoded;
}

static ZxValue reply(ZxRuntime *runtime, const char *format, ...) {
  char text[512];
  va_list values;
  va_start(values, format);
  vsnprintf(text, sizeof text, format, values);
  va_end(values);
  return zx_utf8(runtime, text);
}

static ZxValue failed(ZxRuntime *runtime, const char *problem) {
  return reply(runtime, "{\"error\":\"%s\"}", problem);
}

static void deselect(Paint *paint) {
  free(paint->source.pixels);
  paint->source = (PaintLayer){0};
  paint->selected = -1;
}

static void history_clear(Paint *paint) {
  for (int i = 0; i < PAINT_HISTORY; i++) {
    free(paint->history[i]);
    paint->history[i] = NULL;
  }
  paint->history_count = paint->history_next = 0;
}

static int history_push(Paint *paint) {
  size_t length;
  char *text = paint_document(&paint->page, &length);
  if (!text) {
    return 0;
  }
  free(paint->history[paint->history_next]);
  paint->history[paint->history_next] = text;
  paint->history_length[paint->history_next] = length;
  paint->history_next = (paint->history_next + 1) % PAINT_HISTORY;
  if (paint->history_count < PAINT_HISTORY) {
    paint->history_count++;
  }
  return 1;
}

/* Returns to the newest step, keeping the chosen crayon. */
static int history_undo(Paint *paint) {
  if (!paint->history_count) {
    return 0;
  }
  int at = (paint->history_next + PAINT_HISTORY - 1) % PAINT_HISTORY;
  int crayon = paint->page.crayon;
  if (!paint_load(&paint->page, paint->history[at], paint->history_length[at])) {
    return 0;
  }
  paint->page.crayon = crayon;
  free(paint->history[at]);
  paint->history[at] = NULL;
  paint->history_next = at;
  paint->history_count--;
  deselect(paint);
  return 1;
}

static void art_files(ZxRuntime *runtime, ZxValue list, InkFile *files, int count) {
  for (int i = 0; i < count; i++) {
    ZxValue item = list.type == ZX_ARRAY && (size_t)i < list.heap->length
                       ? list.heap->items[i]
                       : zx_void();
    const ZxResource *file = resource(runtime, item);
    files[i] = file && ink_valid(file->bytes, file->length)
                   ? (InkFile){file->bytes, file->length}
                   : (InkFile){0};
  }
}

/* Draws a stencil about to be placed: its body white, its outlines black,
 * turned and flipped as it will lie, at SCALE screen pixels per page pixel. */
static unsigned char *placement_image(const Paint *paint, const PaintPlacement *plan,
                                      double scale, int *width, int *height) {
  const InkFile *file = &paint->art.stencils[plan->art - 1];
  double pixel_width = ceil(plan->w * scale), pixel_height = ceil(plan->h * scale);
  if (!file->bytes || !(pixel_width >= 1 && pixel_width <= 4096 && pixel_height >= 1 &&
                        pixel_height <= 4096)) {
    return NULL;
  }
  *width = (int)pixel_width;
  *height = (int)pixel_height;
  /* A one-object page draws the outlines; the body is the plan's pixels. */
  PaintPage *scratch = calloc(1, sizeof *scratch);
  if (!scratch) {
    return NULL;
  }
  scratch->width = plan->w;
  scratch->height = plan->h;
  scratch->scene = -1;
  scratch->layer_count = 1;
  scratch->order[0] = 0;
  scratch->layers[0] =
      (PaintLayer){0, 0, plan->w, plan->h, 0, plan->art, NULL, plan->matrix};
  scratch->layers[0].matrix.e -= (float)plan->x;
  scratch->layers[0].matrix.f -= (float)plan->y;
  InkTile tile = {*width, *height, 0, 0, scale, scale};
  cairo_surface_t *ink = ink_draw(scratch, &paint->art, &tile);
  free(scratch);
  if (!ink) {
    return NULL;
  }
  unsigned char *rgba = malloc((size_t)*width * *height * 4);
  if (rgba) {
    const unsigned char *data = cairo_image_surface_get_data(ink);
    int stride = cairo_image_surface_get_stride(ink);
    for (int y = 0; y < *height; y++) {
      for (int x = 0; x < *width; x++) {
        unsigned char *out = rgba + ((size_t)y * *width + x) * 4;
        double px = floor((x + 0.5) / scale), py = floor((y + 0.5) / scale);
        unsigned char pixel = px < plan->w && py < plan->h
                                  ? plan->pixels[(int)py * plan->w + (int)px]
                                  : PAINT_TRANSPARENT;
        unsigned a = data[(size_t)y * stride + (size_t)x * 4 + 3];
        unsigned body = pixel == PAINT_TRANSPARENT ? 0 : 255;
        unsigned alpha = a > body ? a : body;
        unsigned shade = alpha ? 255 * (alpha - a) / alpha : 0;
        out[0] = out[1] = out[2] = (unsigned char)shade;
        out[3] = (unsigned char)alpha;
      }
    }
  }
  cairo_surface_destroy(ink);
  return rgba;
}

/* A picture's thumbnail: its fills and outlines scaled into WIDTH by HEIGHT. */
static cairo_surface_t *picture_surface(const Paint *, const PaintPage *);

static unsigned char *preview(const Paint *paint, const PaintPage *page, int width,
                              int height) {
  cairo_surface_t *full = picture_surface(paint, page);
  if (!full) {
    return NULL;
  }
  cairo_surface_t *small =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
  cairo_t *draw = cairo_create(small);
  double fit = fmin((double)width / page->width, (double)height / page->height);
  cairo_set_source_rgb(draw, 1, 1, 1);
  cairo_paint(draw);
  cairo_translate(draw, (width - page->width * fit) / 2,
                  (height - page->height * fit) / 2);
  cairo_scale(draw, fit, fit);
  cairo_set_source_surface(draw, full, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(draw), CAIRO_FILTER_GOOD);
  cairo_paint(draw);
  cairo_destroy(draw);
  cairo_surface_destroy(full);
  cairo_surface_flush(small);
  unsigned char *rgba = malloc((size_t)width * height * 4);
  if (rgba) {
    const unsigned char *pixels = cairo_image_surface_get_data(small);
    int small_stride = cairo_image_surface_get_stride(small);
    for (int y = 0; y < height; y++) {
      for (int x = 0; x < width; x++) {
        uint32_t pixel;
        memcpy(&pixel, pixels + (size_t)y * small_stride + (size_t)x * 4, 4);
        unsigned char *out = rgba + ((size_t)y * width + x) * 4;
        out[0] = (unsigned char)(pixel >> 16);
        out[1] = (unsigned char)(pixel >> 8);
        out[2] = (unsigned char)pixel;
        out[3] = 255;
      }
    }
  }
  cairo_surface_destroy(small);
  return rgba;
}

/* The page's fills with its outlines over them, as an opaque image surface. */
static cairo_surface_t *picture_surface(const Paint *paint, const PaintPage *page) {
  unsigned char *colors = ink_colors(page, &paint->art, PALETTE);
  InkTile whole = {page->width, page->height, 0, 0, 1, 1};
  cairo_surface_t *outline = colors ? ink_draw(page, &paint->art, &whole) : NULL;
  if (!outline) {
    free(colors);
    return NULL;
  }
  cairo_surface_t *full =
      cairo_image_surface_create(CAIRO_FORMAT_RGB24, page->width, page->height);
  unsigned char *data = cairo_image_surface_get_data(full);
  int stride = cairo_image_surface_get_stride(full);
  const unsigned char *ink = cairo_image_surface_get_data(outline);
  int ink_stride = cairo_image_surface_get_stride(outline);
  for (int y = 0; y < page->height; y++) {
    for (int x = 0; x < page->width; x++) {
      const unsigned char *c = colors + ((size_t)y * page->width + x) * 4;
      unsigned a = ink[(size_t)y * ink_stride + (size_t)x * 4 + 3];
      uint32_t pixel = 0xff000000u;
      for (int k = 0; k < 3; k++) {
        pixel |= (uint32_t)(c[k] * (255 - a) / 255) << (16 - 8 * k);
      }
      memcpy(data + (size_t)y * stride + (size_t)x * 4, &pixel, 4);
    }
  }
  cairo_surface_mark_dirty(full);
  free(colors);
  cairo_surface_destroy(outline);
  return full;
}

static int make_folder(const char *path) {
  char copy[4096];
  snprintf(copy, sizeof copy, "%s", path);
  for (char *at = copy + 1; *at; at++) {
    if (*at == '/') {
      *at = 0;
      if (mkdir(copy, 0700) && errno != EEXIST) {
        return 0;
      }
      *at = '/';
    }
  }
  return !mkdir(copy, 0700) || errno == EEXIST;
}

static int app_name(const char *name) {
  if (!*name || strlen(name) > 64) {
    return 0;
  }
  for (const char *at = name; *at; at++) {
    if (!((*at >= 'a' && *at <= 'z') || (*at >= '0' && *at <= '9') || *at == '-' ||
          *at == '_')) {
      return 0;
    }
  }
  return 1;
}

static void remove_export(const char *stem) {
  static const char *extensions[] = {".png", ".txt", ".pdf"};
  if (*stem) {
    for (size_t i = 0; i < sizeof extensions / sizeof *extensions; i++) {
      char path[4300];
      snprintf(path, sizeof path, "%s%s", stem, extensions[i]);
      remove(path);
    }
  }
}

/*
 * Writes the picture as a PNG, its story as text and both on a printable
 * Letter page (PDF) into the app's exports folder; PATHS gets the PDF's path.
 */
static int export_picture(Paint *paint, const char *app, char *pdf_path, size_t size,
                          int download, const ZxResource *font) {
  char folder[4096];
#ifdef __EMSCRIPTEN__
  if (!paint->story_font || cairo_font_face_status(paint->story_font)) {
    return 0;
  }
  snprintf(folder, sizeof folder, "/tmp/ziran/%s/exports", app);
#else
  const char *base = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
  (void)download;
  if (base && *base) {
    snprintf(folder, sizeof folder, "%s/ziran/%s/exports", base, app);
  } else if (home && *home) {
    snprintf(folder, sizeof folder, "%s/.local/share/ziran/%s/exports", home, app);
  } else {
    return 0;
  }
#endif
  if (!make_folder(folder)) {
    return 0;
  }
  struct timeval now;
  gettimeofday(&now, NULL);
  static int number;
  char stem[4200], path[4300];
  snprintf(stem, sizeof stem, "%s/picture-%lld-%ld-%d", folder,
           (long long)now.tv_sec * 1000 + now.tv_usec / 1000, (long)getpid(), ++number);
  const PaintPage *page = &paint->page;
  cairo_surface_t *picture = picture_surface(paint, page);
  if (!picture) {
    return 0;
  }
  snprintf(path, sizeof path, "%s.png", stem);
  int ok = cairo_surface_write_to_png(picture, path) == CAIRO_STATUS_SUCCESS;
  snprintf(path, sizeof path, "%s.txt", stem);
  FILE *story = ok ? fopen(path, "w") : NULL;
  const char *lines[PAINT_STORY_LINES];
  if (story) {
    for (int row = 0; row < PAINT_STORY_LINES; row++) {
      size_t length = 0;
      while (length < PAINT_STORY_COLUMNS && page->story[row][length]) {
        length++;
      }
      lines[row] = zx_to_utf8(paint->runtime,
                              zx_string(paint->runtime, page->story[row], length));
      fprintf(story, "%s\n", lines[row]);
    }
    ok = !fclose(story);
  } else {
    ok = 0;
  }
  snprintf(path, sizeof path, "%s.pdf", stem);
  if (ok) {
    cairo_surface_t *pdf = cairo_pdf_surface_create(path, 612, 792);
    cairo_t *draw = cairo_create(pdf);
    int tall = page->height > page->width;
    double x = tall ? 171 : 66, width = tall ? 270 : 480;
    cairo_save(draw);
    cairo_translate(draw, x, 72);
    cairo_scale(draw, width / page->width, 360.0 / page->height);
    cairo_set_source_surface(draw, picture, 0, 0);
    cairo_paint(draw);
    cairo_restore(draw);
#if CAIRO_HAS_FT_FONT
    if (font) {
      cairo_font_face_t *face = open_story_font(font);
      if (face) {
        cairo_set_font_face(draw, face);
        cairo_font_face_destroy(face);
      } else {
        ok = 0;
      }
    } else
#else
    (void)font;
#endif
    {
#ifdef __EMSCRIPTEN__
      cairo_set_font_face(draw, paint->story_font);
#else
      cairo_select_font_face(draw, "Courier", CAIRO_FONT_SLANT_NORMAL,
                             CAIRO_FONT_WEIGHT_NORMAL);
#endif
    }
    cairo_set_font_size(draw, 12);
    cairo_set_source_rgb(draw, 0, 0, 0);
    for (int row = 0; row < PAINT_STORY_LINES; row++) {
      cairo_move_to(draw, 66, 472 + row * 18);
      cairo_show_text(draw, lines[row]);
    }
    cairo_show_page(draw);
    ok = ok && cairo_status(draw) == CAIRO_STATUS_SUCCESS;
    cairo_destroy(draw);
    cairo_surface_finish(pdf);
    ok = ok && cairo_surface_status(pdf) == CAIRO_STATUS_SUCCESS;
    cairo_surface_destroy(pdf);
  }
  cairo_surface_destroy(picture);
#ifdef __EMSCRIPTEN__
  if (ok && download) {
    ok = zx_paint_download(stem);
  }
  if (ok) {
    remove_export(paint->export_stem);
    snprintf(paint->export_stem, sizeof paint->export_stem, "%s", stem);
  }
#endif
  if (ok) {
    snprintf(pdf_path, size, "%s", path);
  } else {
    remove_export(stem);
  }
  return ok;
}

static int plan_from(Paint *paint, ZxRuntime *runtime, ZxValue request,
                     PaintPlacement *plan) {
  return paint_placement(
      &paint->page, &paint->masks, integer(runtime, request, "stencil", -1),
      integer(runtime, request, "hugeWidth", 0),
      integer(runtime, request, "hugeHeight", 0), integer(runtime, request, "cx", 0),
      integer(runtime, request, "cy", 0), integer(runtime, request, "width", 0),
      (float)get(runtime, request, "degrees", 0),
      zx_truth(field(runtime, request, "flip")), plan);
}

static ZxValue state(Paint *paint, ZxRuntime *runtime) {
  const PaintPage *page = &paint->page;
  char text[256 + PAINT_STORY_LINES * (6 * PAINT_STORY_COLUMNS + 3)];
  int at =
      snprintf(text, sizeof text,
               "{\"width\":%d,\"height\":%d,\"scene\":%d,\"crayon\":%d,\"objects\":%d,"
               "\"strokes\":%d,\"version\":%u,\"history\":%d,\"story\":[",
               page->width, page->height, page->scene, page->crayon, page->layer_count,
               page->stroke_count, page->version, paint->history_count);
  for (int row = 0; row < PAINT_STORY_LINES; row++) {
    at += snprintf(text + at, sizeof text - (size_t)at, "%s\"", row ? "," : "");
    for (int column = 0; column < PAINT_STORY_COLUMNS && page->story[row][column];
         column++) {
      unsigned byte = page->story[row][column];
      if (byte == '"' || byte == '\\') {
        text[at++] = '\\';
        text[at++] = (char)byte;
      } else if (byte < 128) {
        text[at++] = (char)byte;
      } else {
        at += snprintf(text + at, sizeof text - (size_t)at, "\\u%04x", byte);
      }
    }
    text[at++] = '"';
  }
  snprintf(text + at, sizeof text - (size_t)at, "]}");
  return zx_utf8(runtime, text);
}

/* Replies are raw JSON data. A value with no RFC 8259 form is a defect in
 * this provider: fail with its name instead of dropping it. */
static ZxValue paint_wire(ZxRuntime *r, ZxValue data) {
  ZiranJsonHostResult written = ziran_json_host_write(r, data);
  if (written.error) {
    zx_error("paint JSON data: %s", written.error);
  }
  return written.value;
}

static ZxValue call(ZxRuntime *runtime, void *data, ZxValue input) {
  Paint *paint = data;
  PaintPage *page = &paint->page;
  if (input.type != ZX_STRING || input.heap->length > REQUEST_LIMIT) {
    return failed(runtime, "request");
  }
  ZxValue request = ziran_json_host_read(runtime, input).value;
  ZxValue op = field(runtime, request, "op");
  int x = integer(runtime, request, "x", -1), y = integer(runtime, request, "y", -1);
  if (is(op, "art")) {
    const ZxResource *masks = resource(runtime, field(runtime, request, "masks"));
    if (!masks || !paint_masks_index(&paint->masks, masks->bytes, masks->length)) {
      return failed(runtime, "masks");
    }
    art_files(runtime, field(runtime, request, "scenes"), paint->art.scenes,
              PAINT_SCENES);
    art_files(runtime, field(runtime, request, "tallScenes"), paint->art.tall_scenes,
              PAINT_SCENES);
    art_files(runtime, field(runtime, request, "stencils"), paint->art.stencils,
              PAINT_STENCILS);
    return zx_utf8(runtime, "{}");
  }
  if (is(op, "state")) {
    return state(paint, runtime);
  }
  if (is(op, "open")) {
    deselect(paint);
    int scene = integer(runtime, request, "scene", -1);
    return paint_open(page, &paint->masks, scene,
                      zx_truth(field(runtime, request, "tall")))
               ? state(paint, runtime)
               : failed(runtime, "scene");
  }
  if (is(op, "clear")) {
    deselect(paint);
    int crayon = page->crayon;
    paint_clear(page);
    page->crayon = crayon;
    return state(paint, runtime);
  }
  if (is(op, "crayon")) {
    int crayon = integer(runtime, request, "crayon", -1);
    if (crayon < 0 || crayon >= PAINT_COLORS - 16) {
      return failed(runtime, "crayon");
    }
    page->crayon = crayon;
    return zx_utf8(runtime, "{}");
  }
  if (is(op, "story")) {
    ZxValue lines = field(runtime, request, "lines");
    if (lines.type != ZX_ARRAY) {
      return failed(runtime, "request");
    }
    memset(page->story, 0, sizeof page->story);
    for (size_t row = 0; row < PAINT_STORY_LINES && row < lines.heap->length; row++) {
      ZxValue line = lines.heap->items[row];
      for (size_t column = 0; line.type == ZX_STRING && column < PAINT_STORY_COLUMNS &&
                              column < line.heap->length;
           column++) {
        unsigned code = line.heap->text[column];
        if (code >= 0xd800 && code <= 0xdbff && column + 1 < line.heap->length &&
            line.heap->text[column + 1] >= 0xdc00 &&
            line.heap->text[column + 1] <= 0xdfff) {
          if (column + 1 == PAINT_STORY_COLUMNS) {
            break;
          }
          page->story[row][column] = (uint16_t)code;
          column++;
          code = line.heap->text[column];
        } else if (code < 32 || (code >= 127 && code < 160) ||
                   (code >= 0xd800 && code <= 0xdfff)) {
          code = '?';
        }
        page->story[row][column] = (uint16_t)code;
      }
    }
    page->version++;
    return zx_utf8(runtime, "{}");
  }
  if (is(op, "colorAt")) {
    return reply(runtime, "{\"color\":%d}", paint_color_at(page, x, y));
  }
  if (is(op, "objectAt")) {
    return reply(runtime, "{\"object\":%d}", paint_object_at(page, x, y));
  }
  if (is(op, "fill")) {
    return reply(runtime, "{\"changed\":%d}",
                 paint_fill(page, x, y, integer(runtime, request, "color", -1)));
  }
  if (is(op, "erase")) {
    deselect(paint);
    return reply(runtime, "{\"erased\":%s}",
                 paint_erase(page, x, y) ? "true" : "false");
  }
  if (is(op, "plan") || is(op, "place") || is(op, "placement")) {
    PaintPlacement plan;
    int ok = plan_from(paint, runtime, request, &plan);
    ZxValue result;
    if (is(op, "place")) {
      result = reply(runtime, "{\"placed\":%s}",
                     ok && paint_place(page, &plan) ? "true" : "false");
    } else if (is(op, "placement") && ok) {
      int width, height;
      unsigned char *rgba = placement_image(
          paint, &plan, get(runtime, request, "scale", 1), &width, &height);
      int id = rgba ? publish(paint, "placement", rgba, width, height) : 0;
      result = id ? reply(runtime, "{\"image\":%d,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}",
                          id, plan.x, plan.y, plan.w, plan.h)
                  : failed(runtime, "image");
    } else {
      result = reply(runtime, "{\"valid\":%s,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}",
                     ok ? "true" : "false", plan.x, plan.y, plan.w, plan.h);
    }
    paint_placement_free(&plan);
    return result;
  }
  if (is(op, "select")) {
    deselect(paint);
    int id = paint_object_at(page, x, y);
    if (id < 0 || !paint_copy_layer(page, id, &paint->source)) {
      return reply(runtime, "{\"object\":-1}");
    }
    paint->selected = id;
    paint->extent = paint_object_bounds(page, id);
    PaintExtent e = paint->extent;
    return reply(runtime, "{\"object\":%d,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}", id,
                 e.x, e.y, e.w, e.h);
  }
  if (is(op, "turn")) {
    int changed = paint->selected >= 0 &&
                  paint_rotate(page, paint->selected, &paint->source, paint->extent,
                               (float)get(runtime, request, "degrees", 0));
    PaintExtent e = paint_object_bounds(page, paint->selected);
    return reply(runtime, "{\"changed\":%s,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}",
                 changed ? "true" : "false", e.x, e.y, e.w, e.h);
  }
  if (is(op, "deselect")) {
    deselect(paint);
    return zx_utf8(runtime, "{}");
  }
  if (is(op, "pencilBegin") || is(op, "pencilMove")) {
    int ok = is(op, "pencilBegin") ? paint_pencil_begin(page, x, y)
                                   : paint_pencil_move(page, x, y);
    return reply(runtime, "{\"drawn\":%s}", ok ? "true" : "false");
  }
  if (is(op, "push")) {
    return history_push(paint) ? zx_utf8(runtime, "{}") : failed(runtime, "memory");
  }
  if (is(op, "undo")) {
    return reply(runtime, "{\"undone\":%s}", history_undo(paint) ? "true" : "false");
  }
  if (is(op, "forget")) {
    history_clear(paint);
    return zx_utf8(runtime, "{}");
  }
  if (is(op, "save")) {
    size_t length;
    char *text = paint_document(page, &length);
    if (!text) {
      return failed(runtime, "memory");
    }
    ZxValue value = latin_value(runtime, text, length);
    free(text);
    ZxValue keys[] = {zx_utf8(runtime, "document")};
    ZxValue values[] = {value};
    return paint_wire(runtime, zx_object(runtime, keys, values, 1));
  }
  if (is(op, "load")) {
    size_t length;
    char *text = latin(field(runtime, request, "document"), &length);
    int ok = text && paint_load(page, text, length);
    free(text);
    if (ok) {
      deselect(paint);
    }
    return ok ? state(paint, runtime) : failed(runtime, "document");
  }
  if (is(op, "colors")) {
    unsigned char *rgba = ink_colors(page, &paint->art, PALETTE);
    int id = rgba ? publish(paint, "colors", rgba, page->width, page->height) : 0;
    return id ? reply(runtime, "{\"image\":%d}", id) : failed(runtime, "image");
  }
  if (is(op, "preview")) {
    int width = integer(runtime, request, "width", 0),
        height = integer(runtime, request, "height", 0);
    int slot = integer(runtime, request, "slot", -1);
    size_t length;
    char *text = latin(field(runtime, request, "document"), &length);
    PaintPage *scratch = calloc(1, sizeof *scratch);
    int ok = text && scratch && width >= 1 && height >= 1 && width <= 1024 &&
             height <= 1024 && slot >= 0 && slot < 8 &&
             paint_load(scratch, text, length);
    free(text);
    unsigned char *rgba = ok ? preview(paint, scratch, width, height) : NULL;
    if (scratch) {
      paint_clear(scratch);
      free(scratch);
    }
    char name[16];
    snprintf(name, sizeof name, "preview%d", slot);
    int id = rgba ? publish(paint, name, rgba, width, height) : 0;
    return id ? reply(runtime, "{\"image\":%d,\"tall\":%s}", id,
                      ok && height > width ? "true" : "false")
              : failed(runtime, "document");
  }
  int download = is(op, "exportFiles");
  if (download || is(op, "export")) {
    ZxValue app = field(runtime, request, "app");
    char name[72] = {0}, path[4400];
    for (size_t i = 0; app.type == ZX_STRING && i < app.heap->length && i < 70; i++) {
      name[i] = app.heap->text[i] < 128 ? (char)app.heap->text[i] : '?';
    }
    if (page->scene < 0 || !app_name(name) ||
        !export_picture(paint, name, path, sizeof path, download,
                        resource(runtime, field(runtime, request, "font")))) {
      return failed(runtime, "export");
    }
    ZxValue keys[] = {zx_utf8(runtime, "pdf")};
    ZxValue values[] = {zx_utf8(runtime, path)};
    return paint_wire(runtime, zx_object(runtime, keys, values, 1));
  }
  if (is(op, "ink")) {
    InkTile tile = {
        integer(runtime, request, "width", 0), integer(runtime, request, "height", 0),
        get(runtime, request, "pageX", 0),     get(runtime, request, "pageY", 0),
        get(runtime, request, "scaleX", 1),    get(runtime, request, "scaleY", 1)};
    if (tile.width < 1 || tile.height < 1 || tile.width > 4096 || tile.height > 4096 ||
        tile.scale_x <= 0 || tile.scale_y <= 0) {
      return failed(runtime, "request");
    }
    cairo_surface_t *surface = ink_draw(page, &paint->art, &tile);
    unsigned char *rgba = surface ? ink_rgba(surface) : NULL;
    if (surface) {
      cairo_surface_destroy(surface);
    }
    int id = rgba ? publish(paint, "ink", rgba, tile.width, tile.height) : 0;
    return id ? reply(runtime, "{\"image\":%d}", id) : failed(runtime, "image");
  }
  return failed(runtime, "request");
}

static void dispose(void *data) {
  Paint *paint = data;
#ifdef __EMSCRIPTEN__
  remove_export(paint->export_stem);
  free(paint->response);
  if (paint->story_font) {
    cairo_font_face_destroy(paint->story_font);
  }
#endif
  history_clear(paint);
  deselect(paint);
  paint_clear(&paint->page);
  paint_masks_free(&paint->masks);
  for (int i = 0; i < IMAGE_SLOTS; i++) {
    free(paint->images[i].bytes);
  }
  zx_image_provider_close(paint->runtime, paint);
  free(paint);
}

#if CAIRO_HAS_FT_FONT
typedef struct {
  FT_Library library;
  FT_Face face;
} StoryFont;

static void close_story_font(void *data) {
  StoryFont *font = data;
  if (font->face) {
    FT_Done_Face(font->face);
  }
  if (font->library) {
    FT_Done_FreeType(font->library);
  }
  free(font);
}

static cairo_font_face_t *open_story_font(const ZxResource *file) {
  static cairo_user_data_key_t key;
  StoryFont *font = calloc(1, sizeof *font);
  if (!font) {
    return NULL;
  }
  if (FT_Init_FreeType(&font->library) ||
      (file ? FT_New_Memory_Face(font->library, file->bytes, file->length, 0,
                                 &font->face)
            : FT_New_Face(font->library, "/ziran/paint/LiberationMono-Regular.ttf", 0,
                          &font->face))) {
    close_story_font(font);
    return NULL;
  }
  cairo_font_face_t *face =
      cairo_ft_font_face_create_for_ft_face(font->face, FT_LOAD_DEFAULT);
  if (cairo_font_face_set_user_data(face, &key, font, close_story_font)) {
    cairo_font_face_destroy(face);
    close_story_font(font);
    return NULL;
  }
  return face;
}

#endif

#ifdef __EMSCRIPTEN__
static ptrdiff_t call_web(void *state, ptrdiff_t length, const uint16_t **response) {
  Paint *paint = state;
  ZxValue input = zx_void();
  if (length >= 0 && length <= REQUEST_LIMIT) {
    uint16_t *units = malloc((length + 1) * sizeof *units);
    if (units) {
      zx_web_request_units(0, length, units);
      input = zx_string(paint->runtime, units, length);
      free(units);
    }
  }
  ZxValue output = call(paint->runtime, paint, input);
  size_t size = output.heap->length;
  if (size > paint->response_capacity) {
    uint16_t *grown = realloc(paint->response, size * sizeof *grown);
    if (!grown) {
      return -1;
    }
    paint->response = grown;
    paint->response_capacity = size;
  }
  memcpy(paint->response, output.heap->text, size * sizeof *paint->response);
  *response = paint->response;
  return (ptrdiff_t)size;
}
#endif

void zx_paint_prepare(ZxRuntime *runtime, void *platform) {
  (void)platform;
  Paint *paint = calloc(1, sizeof *paint);
  if (!paint) {
    zx_error("cannot allocate the paint page");
  }
  paint->runtime = runtime;
  paint->selected = -1;
  paint_clear(&paint->page);
  paint->base = zx_image_provider(runtime, load_image, image_result, paint);
#ifdef __EMSCRIPTEN__
  paint->story_font = open_story_font(NULL);
  zx_web_register_service("paint", call_web, dispose, paint);
#else
  zx_register_service(runtime, "paint", call, paint, dispose);
#endif
}
