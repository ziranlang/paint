#include "engine.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Colors and run lengths are written in these 64 letters. */
static const char CODES[] =
    "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-_";

/* Saved pictures keep code 26 for the blank page; scene codes skip it. */
enum { SAVED_BLANK = 26, BLANK = PAINT_SCENES, DOCUMENT_LIMIT = 16777216 };

static const char PICTURE_HEADER[] = "JUNGLE PICTURE 2\n";
static const char LAYER_HEADER[] = "JUNGLE PICTURE 3\n";
static const char PENCIL_HEADER[] = "JUNGLE PENCIL 1\n";
static const char VECTOR_HEADER[] = "JUNGLE VECTOR 1\n";

static int run_digit(unsigned char byte) {
  if (byte >= '0' && byte <= '9') {
    return byte - '0';
  }
  if (byte >= 'a' && byte <= 'z') {
    return byte - 'a' + 10;
  }
  if (byte >= 'A' && byte <= 'Z') {
    return byte - 'A' + 36;
  }
  return byte == '-' ? 62 : byte == '_' ? 63 : -1;
}

static int scene_code(int scene) {
  return scene == BLANK ? SAVED_BLANK : scene >= SAVED_BLANK ? scene + 1 : scene;
}

static int scene_from_code(int code) {
  return code == SAVED_BLANK ? BLANK : code > SAVED_BLANK ? code - 1 : code;
}

/* --- Masks ------------------------------------------------------------- */

int paint_masks_index(PaintMasks *masks, const unsigned char *bytes, size_t length) {
  static const char header[] = "#jungle-paint-masks-1\n";
  if (masks->bytes == bytes && masks->lines) {
    return 1;
  }
  paint_masks_free(masks);
  if (length < sizeof header - 1 || memcmp(bytes, header, sizeof header - 1)) {
    return 0;
  }
  size_t count = 0;
  for (size_t at = sizeof header - 1; at < length; at++) {
    count += bytes[at] == '\n';
  }
  masks->lines = malloc((count + 1) * sizeof *masks->lines);
  if (!masks->lines) {
    return 0;
  }
  size_t line = 0;
  masks->lines[line++] = sizeof header - 1;
  for (size_t at = sizeof header - 1; at < length && line <= count; at++) {
    if (bytes[at] == '\n') {
      masks->lines[line++] = at + 1;
    }
  }
  masks->line_count = line - 1;
  masks->bytes = bytes;
  masks->length = length;
  return 1;
}

void paint_masks_free(PaintMasks *masks) {
  free(masks->lines);
  *masks = (PaintMasks){0};
}

/* Reads mask INDEX's alternating paper and ink runs into OUT (COUNT pixels):
 * 1 for ink, 0 for paper. */
static int read_mask(const PaintMasks *masks, int index, unsigned char *out,
                     int count) {
  if (index < 0 || (size_t)index >= masks->line_count) {
    return 0;
  }
  const unsigned char *text = masks->bytes + masks->lines[index];
  const unsigned char *end = masks->bytes + masks->lines[index + 1] - 1;
  int at = 0, ink = 0, shift = 0;
  unsigned length = 0;
  for (; text < end; text++) {
    int digit = run_digit(*text);
    if (digit < 0 || shift >= 32 ||
        (unsigned)(digit & 31) > ((unsigned)(count - at) >> shift)) {
      return 0;
    }
    length |= (unsigned)(digit & 31) << shift;
    shift += 5;
    if (digit >= 32) {
      continue;
    }
    if (length > (unsigned)(count - at)) {
      return 0;
    }
    memset(out + at, ink, (size_t)length);
    at += (int)length;
    ink = !ink;
    length = shift = 0;
  }
  return at == count && shift == 0;
}

/* Masks are the wide scenes, then ink and body for each stencil size, then
 * the tall scenes. */
static int stencil_mask(int stencil, int size) {
  return PAINT_SCENES + (stencil * PAINT_STENCIL_SIZES + size - 1) * 2;
}

static int scene_mask(int scene, int tall) {
  return tall ? stencil_mask(PAINT_STENCILS, 1) + scene : scene;
}

/* --- Page --------------------------------------------------------------- */

static void layers_clear(PaintPage *page) {
  for (int i = 0; i < PAINT_LAYERS; i++) {
    free(page->layers[i].pixels);
    page->layers[i] = (PaintLayer){0};
  }
  page->layer_count = page->layer_pixels = 0;
}

static void pencil_clear(PaintPage *page) {
  page->point_count = page->stroke_count = 0;
}

void paint_clear(PaintPage *page) {
  layers_clear(page);
  pencil_clear(page);
  memset(page->story, 0, sizeof page->story);
  page->scene = -1;
  page->crayon = 14;
  page->width = 960;
  page->height = 720;
  memset(page->canvas, PAINT_PAPER, sizeof page->canvas);
  page->version++;
}

static void blank(PaintPage *page) {
  layers_clear(page);
  pencil_clear(page);
  memset(page->canvas, PAINT_PAPER, sizeof page->canvas);
}

int paint_open(PaintPage *page, const PaintMasks *masks, int scene, int tall) {
  if (scene != BLANK && (scene < 0 || scene >= PAINT_SCENES)) {
    return 0;
  }
  static unsigned char mask[PAINT_PIXELS];
  if (scene != BLANK &&
      !read_mask(masks, scene_mask(scene, tall), mask, PAINT_PIXELS)) {
    return 0;
  }
  page->width = tall ? 720 : 960;
  page->height = tall ? 960 : 720;
  blank(page);
  page->scene = scene;
  memset(page->story, 0, sizeof page->story);
  if (scene != BLANK) {
    for (int at = 0; at < PAINT_PIXELS; at++) {
      page->canvas[at] = mask[at] ? PAINT_INK : PAINT_PAPER;
    }
  }
  page->version++;
  return 1;
}

int paint_color_at(const PaintPage *page, int x, int y) {
  if (x < 0 || y < 0 || x >= page->width || y >= page->height) {
    return -1;
  }
  return page->canvas[y * page->width + x];
}

int paint_object_at(const PaintPage *page, int x, int y) {
  if (!page->layer_count || x < 0 || y < 0 || x >= page->width || y >= page->height) {
    return -1;
  }
  return page->owner[y * page->width + x] - 1;
}

/* Lays layer ID over the page within the rectangle, keeping its cut-outs. */
static void overlay(PaintPage *page, int id, int left, int top, int right, int bottom) {
  PaintLayer *object = &page->layers[id];
  int x0 = left > object->x ? left : object->x;
  int y0 = top > object->y ? top : object->y;
  int x1 = right < object->x + object->w ? right : object->x + object->w;
  int y1 = bottom < object->y + object->h ? bottom : object->y + object->h;
  for (int y = y0; y < y1; y++) {
    for (int x = x0; x < x1; x++) {
      unsigned char pixel = object->pixels[(y - object->y) * object->w + x - object->x];
      if (pixel == PAINT_TRANSPARENT) {
        continue;
      }
      int at = y * page->width + x;
      page->canvas[at] = pixel;
      page->owner[at] = (unsigned char)(id + 1);
    }
  }
}

static void stamp(PaintPage *page, int x, int y) {
  int left = x - PAINT_PENCIL_WIDTH / 2, top = y - PAINT_PENCIL_WIDTH / 2;
  for (int py = top; py < top + PAINT_PENCIL_WIDTH; py++) {
    for (int px = left; px < left + PAINT_PENCIL_WIDTH; px++) {
      if (px >= 0 && py >= 0 && px < page->width && py < page->height) {
        page->canvas[py * page->width + px] = PAINT_INK;
      }
    }
  }
}

/* A pencil segment in whole page pixels. */
static void segment(PaintPage *page, PaintPoint start, PaintPoint end) {
  int x = start.x / PAINT_PENCIL_SCALE, y = start.y / PAINT_PENCIL_SCALE;
  int end_x = end.x / PAINT_PENCIL_SCALE, end_y = end.y / PAINT_PENCIL_SCALE;
  int dx = end_x - x, dy = end_y - y, step_x = 1, step_y = 1;
  if (dx < 0) {
    step_x = -1;
    dx = -dx;
  }
  if (dy < 0) {
    step_y = -1;
    dy = -dy;
  }
  int error = dx - dy;
  for (;;) {
    stamp(page, x, y);
    if (x == end_x && y == end_y) {
      break;
    }
    int twice = error * 2;
    if (twice > -dy) {
      error -= dy;
      x += step_x;
    }
    if (twice < dx) {
      error += dx;
      y += step_y;
    }
  }
}

static void pencil_render_all(PaintPage *page) {
  for (int s = 0; s < page->stroke_count; s++) {
    PaintStroke *stroke = &page->strokes[s];
    for (int p = 0; p + 1 < stroke->count; p++) {
      segment(page, page->points[stroke->first + p],
              page->points[stroke->first + p + 1]);
    }
    if (stroke->count == 1) {
      stamp(page, page->points[stroke->first].x / PAINT_PENCIL_SCALE,
            page->points[stroke->first].y / PAINT_PENCIL_SCALE);
    }
  }
}

/* Rebuilds the page from the background and every layer. */
static void recompose(PaintPage *page) {
  for (int at = 0; at < PAINT_PIXELS; at++) {
    page->canvas[at] = page->base[at];
    page->owner[at] = 0;
  }
  for (int at = 0; at < page->layer_count; at++) {
    overlay(page, page->order[at], 0, 0, page->width, page->height);
  }
  pencil_render_all(page);
}

static void paint_pixel(PaintPage *page, int at, unsigned char color) {
  page->canvas[at] = color;
  if (!page->layer_count) {
    return;
  }
  int id = page->owner[at] - 1;
  if (id < 0) {
    page->base[at] = color;
    return;
  }
  PaintLayer *object = &page->layers[id];
  object->pixels[(at / page->width - object->y) * object->w + at % page->width -
                 object->x] = color;
}

int paint_fill(PaintPage *page, int x, int y, int color) {
  if (color <= PAINT_INK || color >= PAINT_COLORS || x < 0 || y < 0 ||
      x >= page->width || y >= page->height) {
    return 0;
  }
  static int stack[PAINT_PIXELS];
  int width = page->width, start = y * width + x;
  unsigned char target = page->canvas[start], paint = (unsigned char)color;
  if (target == PAINT_INK || target == paint) {
    return 0;
  }
  unsigned char region = page->layer_count ? page->owner[start] : 0;
  int changed = 0, count = 1;
  stack[0] = start;
  paint_pixel(page, start, paint);
  while (count > 0) {
    int at = stack[--count], column = at % width;
    changed++;
    int next[4] = {column > 0 ? at - 1 : -1, column < width - 1 ? at + 1 : -1,
                   at >= width ? at - width : -1,
                   at < PAINT_PIXELS - width ? at + width : -1};
    for (int k = 0; k < 4; k++) {
      int n = next[k];
      if (n >= 0 && page->canvas[n] == target &&
          (!page->layer_count || page->owner[n] == region)) {
        paint_pixel(page, n, paint);
        stack[count++] = n;
      }
    }
  }
  page->version++;
  return changed;
}

/* A free run of PIXELS in the two-canvas layer arena, ignoring layer IGNORE;
 * -1 when the arena has no room. Saved pictures record each layer's place. */
static int layer_space(const PaintPage *page, int pixels, int ignore) {
  for (int bank = 0; bank < 2; bank++) {
    int start = bank * PAINT_PIXELS, changed = 1;
    while (changed) {
      changed = 0;
      for (int at = 0; at < page->layer_count; at++) {
        if (page->order[at] == ignore) {
          continue;
        }
        const PaintLayer *object = &page->layers[page->order[at]];
        int end = object->start + object->w * object->h;
        if (start < end && start + pixels > object->start) {
          start = end;
          changed = 1;
        }
      }
      if (start + pixels > (bank + 1) * PAINT_PIXELS) {
        break;
      }
    }
    if (start + pixels <= (bank + 1) * PAINT_PIXELS) {
      return start;
    }
  }
  return -1;
}

PaintExtent paint_object_bounds(const PaintPage *page, int id) {
  PaintExtent result = {0};
  if (id < 0 || id >= PAINT_LAYERS || !page->layers[id].pixels) {
    return result;
  }
  const PaintLayer *object = &page->layers[id];
  int left = object->w, top = object->h, right = 0, bottom = 0;
  for (int y = 0; y < object->h; y++) {
    for (int x = 0; x < object->w; x++) {
      if (object->pixels[y * object->w + x] == PAINT_TRANSPARENT) {
        continue;
      }
      left = x < left ? x : left;
      top = y < top ? y : top;
      right = x + 1 > right ? x + 1 : right;
      bottom = y + 1 > bottom ? y + 1 : bottom;
    }
  }
  if (right <= left || bottom <= top) {
    return result;
  }
  return (PaintExtent){object->x + left, object->y + top, right - left, bottom - top};
}

int paint_erase(PaintPage *page, int x, int y) {
  int id = paint_object_at(page, x, y);
  if (id < 0) {
    return 0;
  }
  PaintLayer *object = &page->layers[id];
  int left = object->x, top = object->y, right = left + object->w,
      bottom = top + object->h;
  page->layer_pixels -= object->w * object->h;
  int order = 0;
  while (page->order[order] != id) {
    order++;
  }
  for (int at = order; at < page->layer_count - 1; at++) {
    page->order[at] = page->order[at + 1];
  }
  page->layer_count--;
  free(object->pixels);
  *object = (PaintLayer){0};
  for (int py = top; py < bottom; py++) {
    for (int px = left; px < right; px++) {
      int at = py * page->width + px;
      page->canvas[at] = page->base[at];
      page->owner[at] = 0;
    }
  }
  for (int at = 0; at < page->layer_count; at++) {
    overlay(page, page->order[at], left, top, right, bottom);
  }
  pencil_render_all(page);
  page->version++;
  return 1;
}

static int clamp(int value, int low, int high) {
  return value < low ? low : value > high ? high : value;
}

static double radians(double degrees) {
  return degrees * M_PI / 180.0;
}

static float wrap_degrees(float degrees) {
  return degrees - (float)floor((degrees + 180.0) / 360.0) * 360.0f;
}

/* The art placed with its centre at CX, CY: x' = a x + c y + e, y' = ... */
static PaintMatrix placed(float cx, float cy, float width, float height, float scale,
                          float degrees, int flip) {
  float sine = (float)sin(radians(degrees)), cosine = (float)cos(radians(degrees));
  float a = scale * cosine, b = scale * sine, c = -scale * sine, d = scale * cosine;
  PaintMatrix result = {a,
                        b,
                        c,
                        d,
                        cx - a * width / 2 - c * height / 2,
                        cy - b * width / 2 - d * height / 2};
  if (flip) {
    result.e += result.a * width;
    result.f += result.b * width;
    result.a = -result.a;
    result.b = -result.b;
  }
  return result;
}

int paint_placement(PaintPage *page, const PaintMasks *masks, int stencil, int sw,
                    int sh, int cx, int cy, int width, float degrees, int flip,
                    PaintPlacement *out) {
  *out = (PaintPlacement){0};
  if (stencil < 0 || stencil >= PAINT_STENCILS || width < 1 || sw < 1 || sh < 1 ||
      sw > PAINT_PIXELS / sh || !isfinite(degrees)) {
    return 0;
  }
  degrees = wrap_degrees(degrees);
  float sine = (float)sin(radians(degrees)), cosine = (float)cos(radians(degrees));
  float a = fabsf(cosine), b = fabsf(sine);
  float scale = (float)width / sw;
  float wide = a * sw + b * sh, high = b * sw + a * sh;
  if (wide * scale > page->width) {
    scale = page->width / wide;
  }
  if (high * scale > page->height) {
    scale = page->height / high;
  }
  int w = clamp((int)ceilf(wide * scale - 0.0001f), 1, page->width);
  int h = clamp((int)ceilf(high * scale - 0.0001f), 1, page->height);
  out->art = stencil + 1;
  out->x = clamp(clamp(cx, 0, page->width) - w / 2, 0, page->width - w);
  out->y = clamp(clamp(cy, 0, page->height) - h / 2, 0, page->height - h);
  out->w = w;
  out->h = h;
  out->start = layer_space(page, w * h, -1);
  out->valid = page->layer_count < PAINT_LAYERS && out->start >= 0;
  out->matrix = placed(out->x + w / 2.0f, out->y + h / 2.0f, (float)sw, (float)sh,
                       scale, degrees, flip);
  if (!out->valid) {
    return 0;
  }
  unsigned char *ink = malloc((size_t)sw * sh), *body = malloc((size_t)sw * sh);
  out->pixels = malloc((size_t)w * h);
  int ok =
      ink && body && out->pixels &&
      read_mask(masks, stencil_mask(stencil, PAINT_STENCIL_SIZES), ink, sw * sh) &&
      read_mask(masks, stencil_mask(stencil, PAINT_STENCIL_SIZES) + 1, body, sw * sh);
  if (ok) {
    for (int y = 0; y < h; y++) {
      for (int x = 0; x < w; x++) {
        float dx = (x + 0.5f - w / 2.0f) / scale, dy = (y + 0.5f - h / 2.0f) / scale;
        int sx = (int)floorf(cosine * dx + sine * dy + sw / 2.0f + 0.00001f);
        int sy = (int)floorf(-sine * dx + cosine * dy + sh / 2.0f + 0.00001f);
        unsigned char pixel = PAINT_TRANSPARENT;
        if (sx >= 0 && sy >= 0 && sx < sw && sy < sh) {
          if (flip) {
            sx = sw - 1 - sx;
          }
          int at = sy * sw + sx;
          pixel = ink[at] ? PAINT_INK : body[at] ? PAINT_PAPER : PAINT_TRANSPARENT;
        }
        out->pixels[y * w + x] = pixel;
      }
    }
  }
  free(ink);
  free(body);
  if (!ok) {
    paint_placement_free(out);
    out->valid = 0;
  }
  return ok;
}

void paint_placement_free(PaintPlacement *plan) {
  free(plan->pixels);
  plan->pixels = NULL;
}

int paint_place(PaintPage *page, PaintPlacement *plan) {
  if (!plan->valid || !plan->pixels || page->layer_count >= PAINT_LAYERS ||
      layer_space(page, plan->w * plan->h, -1) != plan->start) {
    return 0;
  }
  if (!page->layer_count) {
    memcpy(page->base, page->canvas, sizeof page->base);
    memset(page->owner, 0, sizeof page->owner);
  }
  int id = 0;
  while (page->layers[id].pixels) {
    id++;
  }
  page->layers[id] = (PaintLayer){plan->x,     plan->y,   plan->w,      plan->h,
                                  plan->start, plan->art, plan->pixels, plan->matrix};
  plan->pixels = NULL;
  page->order[page->layer_count++] = id;
  page->layer_pixels += plan->w * plan->h;
  overlay(page, id, plan->x, plan->y, plan->x + plan->w, plan->y + plan->h);
  pencil_render_all(page);
  page->version++;
  return 1;
}

int paint_copy_layer(const PaintPage *page, int id, PaintLayer *out) {
  *out = (PaintLayer){0};
  if (id < 0 || id >= PAINT_LAYERS || !page->layers[id].pixels) {
    return 0;
  }
  *out = page->layers[id];
  out->pixels = malloc((size_t)out->w * out->h);
  if (!out->pixels) {
    return 0;
  }
  memcpy(out->pixels, page->layers[id].pixels, (size_t)out->w * out->h);
  return 1;
}

/* The art after turning and scaling about FROM onto TO. */
static PaintMatrix rotated(PaintMatrix source, float fx, float fy, float tx, float ty,
                           float scale, float degrees) {
  float sine = (float)sin(radians(degrees)), cosine = (float)cos(radians(degrees));
  float ra = scale * cosine, rb = scale * sine, rc = -scale * sine, rd = scale * cosine;
  float ex = source.e - fx, ey = source.f - fy;
  return (PaintMatrix){ra * source.a + rc * source.b, rb * source.a + rd * source.b,
                       ra * source.c + rc * source.d, rb * source.c + rd * source.d,
                       ra * ex + rc * ey + tx,        rb * ex + rd * ey + ty};
}

int paint_rotate(PaintPage *page, int id, const PaintLayer *source, PaintExtent extent,
                 float degrees) {
  if (id < 0 || id >= PAINT_LAYERS || !page->layers[id].pixels || !source->pixels ||
      !isfinite(degrees) || extent.w <= 0 || extent.h <= 0) {
    return 0;
  }
  degrees = wrap_degrees(degrees);
  float sine = (float)sin(radians(degrees)), cosine = (float)cos(radians(degrees));
  float across = fabsf(cosine), down = fabsf(sine);
  float wide = across * extent.w + down * extent.h,
        high = down * extent.w + across * extent.h;
  float scale = 1;
  if (wide > page->width) {
    scale = page->width / wide;
  }
  if (high * scale > page->height) {
    scale = page->height / high;
  }
  int w = scale < 1 ? (int)floorf(wide * scale + 0.0001f) : (int)ceilf(wide - 0.0001f);
  int h = scale < 1 ? (int)floorf(high * scale + 0.0001f) : (int)ceilf(high - 0.0001f);
  w = clamp(w, 1, page->width);
  h = clamp(h, 1, page->height);
  int left = clamp(extent.x + extent.w / 2 - w / 2, 0, page->width - w);
  int top = clamp(extent.y + extent.h / 2 - h / 2, 0, page->height - h);
  if (degrees == 0) {
    left = source->x;
    top = source->y;
    w = source->w;
    h = source->h;
  }
  int start = layer_space(page, w * h, id);
  if (start < 0) {
    return 0;
  }
  PaintMatrix matrix = degrees == 0
                           ? source->matrix
                           : rotated(source->matrix, extent.x + extent.w / 2.0f,
                                     extent.y + extent.h / 2.0f, left + w / 2.0f,
                                     top + h / 2.0f, scale, degrees);
  unsigned char *pixels = malloc((size_t)w * h);
  if (!pixels) {
    return 0;
  }
  for (int py = 0; py < h; py++) {
    for (int px = 0; px < w; px++) {
      float dx = (px + 0.5f - w / 2.0f) / scale, dy = (py + 0.5f - h / 2.0f) / scale;
      int sx = extent.x - source->x +
               (int)floorf(cosine * dx + sine * dy + extent.w / 2.0f + 0.00001f);
      int sy = extent.y - source->y +
               (int)floorf(-sine * dx + cosine * dy + extent.h / 2.0f + 0.00001f);
      unsigned char pixel = PAINT_TRANSPARENT;
      if (degrees == 0) {
        pixel = source->pixels[py * w + px];
      } else if (sx >= 0 && sy >= 0 && sx < source->w && sy < source->h) {
        pixel = source->pixels[sy * source->w + sx];
      }
      pixels[py * w + px] = pixel;
    }
  }
  PaintLayer *object = &page->layers[id];
  int changed = left != object->x || top != object->y || w != object->w ||
                h != object->h || memcmp(pixels, object->pixels, (size_t)w * h);
  if (!changed) {
    free(pixels);
    return 0;
  }
  page->layer_pixels += w * h - object->w * object->h;
  free(object->pixels);
  *object = (PaintLayer){left, top, w, h, start, object->art, pixels, matrix};
  recompose(page);
  page->version++;
  return 1;
}

static int pencil_inside(const PaintPage *page, int x, int y) {
  return x >= 0 && y >= 0 && x < page->width && y < page->height;
}

/* Points are in eighths of a page pixel. */
int paint_pencil_begin(PaintPage *page, int x, int y) {
  if (page->stroke_count >= PAINT_STROKES || page->point_count >= PAINT_POINTS ||
      x < 0 || y < 0 ||
      !pencil_inside(page, x / PAINT_PENCIL_SCALE, y / PAINT_PENCIL_SCALE)) {
    return 0;
  }
  page->points[page->point_count] = (PaintPoint){x, y};
  page->strokes[page->stroke_count++] =
      (PaintStroke){page->point_count++, 1, PAINT_PENCIL_WIDTH * PAINT_PENCIL_SCALE};
  stamp(page, x / PAINT_PENCIL_SCALE, y / PAINT_PENCIL_SCALE);
  page->version++;
  return 1;
}

int paint_pencil_move(PaintPage *page, int x, int y) {
  if (x < 0 || y < 0 || !page->stroke_count || page->point_count >= PAINT_POINTS ||
      !pencil_inside(page, x / PAINT_PENCIL_SCALE, y / PAINT_PENCIL_SCALE)) {
    return 0;
  }
  PaintStroke *stroke = &page->strokes[page->stroke_count - 1];
  PaintPoint previous = page->points[stroke->first + stroke->count - 1];
  if (previous.x == x && previous.y == y) {
    return 1;
  }
  page->points[page->point_count++] = (PaintPoint){x, y};
  stroke->count++;
  segment(page, previous, (PaintPoint){x, y});
  page->version++;
  return 1;
}

/* --- Documents ---------------------------------------------------------- */

typedef struct {
  char *bytes;
  size_t length, capacity;
  int failed;
} Text;

static void put(Text *text, const char *bytes, size_t length) {
  if (text->failed) {
    return;
  }
  if (text->length + length + 1 > text->capacity) {
    size_t capacity = text->capacity ? text->capacity : 4096;
    while (text->length + length + 1 > capacity) {
      capacity *= 2;
    }
    char *grown = realloc(text->bytes, capacity);
    if (!grown) {
      text->failed = 1;
      return;
    }
    text->bytes = grown;
    text->capacity = capacity;
  }
  memcpy(text->bytes + text->length, bytes, length);
  text->length += length;
  text->bytes[text->length] = 0;
}

static void put_text(Text *text, const char *value) {
  put(text, value, strlen(value));
}

static void put_byte(Text *text, char byte) {
  put(text, &byte, 1);
}

static void put_number(Text *text, long long value) {
  char digits[32];
  snprintf(digits, sizeof digits, "%lld", value);
  put_text(text, digits);
}

static void put_run_number(Text *text, long long value) {
  while (value >= 32) {
    put_byte(text, CODES[32 + (value & 31)]);
    value >>= 5;
  }
  put_byte(text, CODES[value]);
}

static void put_runs(Text *text, const unsigned char *pixels, size_t count) {
  size_t at = 0;
  while (at < count) {
    unsigned char color = pixels[at];
    size_t end = at + 1;
    while (end < count && pixels[end] == color) {
      end++;
    }
    put_byte(text, color == PAINT_TRANSPARENT ? '~' : CODES[color]);
    put_run_number(text, (long long)(end - at));
    at = end;
  }
}

static long long vector_units(float value) {
  return (long long)floor(value * 65536.0 + 0.5);
}

char *paint_document(const PaintPage *page, size_t *length) {
  Text text = {0};
  int tall = page->height > page->width;
  int layered = page->layer_count > 0 || page->stroke_count > 0;
  put_text(&text, layered ? LAYER_HEADER : PICTURE_HEADER);
  put_byte(&text, page->scene < 0 ? '-' : CODES[scene_code(page->scene)]);
  put_byte(&text, CODES[page->crayon]);
  if (tall) {
    put_byte(&text, 'T');
  }
  /* Keep legacy documents byte-for-byte when the story fits Latin-1. */
  int unicode = 0;
  for (int row = 0; row < PAINT_STORY_LINES; row++) {
    for (int column = 0; page->story[row][column]; column++) {
      unicode |= page->story[row][column] > 255;
    }
  }
  if (unicode) {
    put_byte(&text, 'U');
  }
  put_byte(&text, '\n');
  for (int row = 0; row < PAINT_STORY_LINES; row++) {
    for (int column = 0; column < PAINT_STORY_COLUMNS; column++) {
      uint16_t unit = page->story[row][column];
      if (!unicode) {
        put_byte(&text, unit ? (char)unit : ' ');
      } else if (unit) {
        put_number(&text, unit);
        put_byte(&text, ' ');
      } else {
        break;
      }
    }
    put_byte(&text, '\n');
  }
  put_runs(&text, page->canvas, PAINT_PIXELS);
  put_byte(&text, '\n');
  if (layered) {
    put_runs(&text, page->layer_count ? page->base : page->canvas, PAINT_PIXELS);
    put_byte(&text, '\n');
    put_number(&text, page->layer_count);
    put_byte(&text, '\n');
    int art = 0;
    for (int at = 0; at < page->layer_count; at++) {
      const PaintLayer *object = &page->layers[page->order[at]];
      long long values[] = {object->x, object->y, object->w, object->h, object->start};
      for (int k = 0; k < 5; k++) {
        put_number(&text, values[k]);
        put_byte(&text, k == 4 ? '\n' : ' ');
      }
      put_runs(&text, object->pixels, (size_t)object->w * object->h);
      put_byte(&text, '\n');
      art |= object->art != 0;
    }
    if (art) {
      put_text(&text, VECTOR_HEADER);
      for (int at = 0; at < page->layer_count; at++) {
        const PaintLayer *object = &page->layers[page->order[at]];
        const PaintMatrix *m = &object->matrix;
        float values[] = {m->a, m->b, m->c, m->d, m->e, m->f};
        put_number(&text, object->art);
        for (int k = 0; k < 6; k++) {
          put_byte(&text, ' ');
          put_number(&text, vector_units(values[k]));
        }
        put_byte(&text, '\n');
      }
    }
  }
  if (page->stroke_count) {
    put_text(&text, PENCIL_HEADER);
    put_number(&text, page->stroke_count);
    put_byte(&text, '\n');
    for (int s = 0; s < page->stroke_count; s++) {
      const PaintStroke *stroke = &page->strokes[s];
      put_number(&text, stroke->width);
      put_byte(&text, ' ');
      put_number(&text, stroke->count);
      put_byte(&text, '\n');
      for (int p = 0; p < stroke->count; p++) {
        put_number(&text, page->points[stroke->first + p].x);
        put_byte(&text, ' ');
        put_number(&text, page->points[stroke->first + p].y);
        put_byte(&text, '\n');
      }
    }
  }
  if (text.failed) {
    free(text.bytes);
    return NULL;
  }
  *length = text.length;
  return text.bytes;
}

typedef struct {
  const char *text;
  size_t length, at;
} Reader;

static int paint_index(unsigned char byte) {
  const char *found = byte ? memchr(CODES, byte, PAINT_COLORS) : NULL;
  return found ? (int)(found - CODES) : -1;
}

/* Reads runs filling TOTAL pixels into OUT (when given); false if damaged. */
static int read_runs(Reader *reader, unsigned char *out, size_t total,
                     int transparent) {
  size_t filled = 0;
  while (filled < total) {
    if (reader->at >= reader->length) {
      return 0;
    }
    unsigned char byte = (unsigned char)reader->text[reader->at++];
    int color = transparent && byte == '~' ? PAINT_TRANSPARENT : paint_index(byte);
    if (color < 0) {
      return 0;
    }
    long long length = 0;
    int shift = 0;
    for (;;) {
      if (reader->at >= reader->length || shift > 30) {
        return 0;
      }
      int digit = run_digit((unsigned char)reader->text[reader->at++]);
      if (digit < 0) {
        return 0;
      }
      length |= (long long)(digit & 31) << shift;
      shift += 5;
      if (digit < 32) {
        break;
      }
    }
    if (length <= 0 || filled + (size_t)length > total) {
      return 0;
    }
    if (out) {
      memset(out + filled, color, (size_t)length);
    }
    filled += (size_t)length;
  }
  return 1;
}

static int expect(Reader *reader, char byte) {
  if (reader->at >= reader->length || reader->text[reader->at] != byte) {
    return 0;
  }
  reader->at++;
  return 1;
}

static int starts_with(const Reader *reader, const char *prefix) {
  size_t length = strlen(prefix);
  return reader->at + length <= reader->length &&
         !memcmp(reader->text + reader->at, prefix, length);
}

/* A whole number up to LIMIT ending in END; -1 when damaged. */
static long long read_number(Reader *reader, char end, long long limit) {
  long long value = 0;
  size_t start = reader->at;
  while (reader->at < reader->length && reader->text[reader->at] >= '0' &&
         reader->text[reader->at] <= '9') {
    value = value * 10 + (reader->text[reader->at++] - '0');
    if (value > limit) {
      return -1;
    }
  }
  return reader->at > start && expect(reader, end) ? value : -1;
}

static int read_signed(Reader *reader, char end, float *out) {
  int negative = expect(reader, '-');
  long long value = 0;
  size_t start = reader->at;
  while (reader->at < reader->length && reader->text[reader->at] >= '0' &&
         reader->text[reader->at] <= '9') {
    if (reader->at - start >= 13) {
      return 0;
    }
    value = value * 10 + (reader->text[reader->at++] - '0');
  }
  if (reader->at == start || !expect(reader, end)) {
    return 0;
  }
  *out = (float)((negative ? -value : value) / 65536.0);
  return 1;
}

/* Parses a document into TARGET (which may be a scratch page). */
static int parse(PaintPage *target, const char *text, size_t length) {
  Reader reader = {text, length, 0};
  int layered = starts_with(&reader, LAYER_HEADER);
  if (length > DOCUMENT_LIMIT || (!layered && !starts_with(&reader, PICTURE_HEADER))) {
    return 0;
  }
  reader.at = sizeof PICTURE_HEADER - 1;
  if (reader.at + 4 > length) {
    return 0;
  }
  unsigned char scene_byte = (unsigned char)text[reader.at];
  int scene = scene_byte == '-' ? -1 : paint_index(scene_byte);
  int crayon = paint_index((unsigned char)text[reader.at + 1]);
  if ((scene < 0 && scene_byte != '-') ||
      (scene >= 0 && scene_from_code(scene) > BLANK) || crayon < 0 ||
      crayon >= PAINT_COLORS - 16) {
    return 0;
  }
  reader.at += 2;
  int tall = expect(&reader, 'T');
  int unicode = expect(&reader, 'U');
  if (!expect(&reader, '\n')) {
    return 0;
  }
  paint_clear(target);
  target->scene = scene < 0 ? -1 : scene_from_code(scene);
  target->crayon = crayon;
  target->width = tall ? 720 : 960;
  target->height = tall ? 960 : 720;
  for (int row = 0; row < PAINT_STORY_LINES; row++) {
    int used = 0, high = 0;
    for (int column = 0; column < PAINT_STORY_COLUMNS; column++) {
      if (reader.at >= length) {
        return 0;
      }
      if (unicode && text[reader.at] == '\n') {
        break;
      }
      int unit = unicode ? (int)read_number(&reader, ' ', UINT16_MAX)
                         : (unsigned char)text[reader.at++];
      if (unit < 32 || (unit >= 127 && unit < 160) ||
          high != (unit >= 0xdc00 && unit <= 0xdfff)) {
        return 0;
      }
      high = unit >= 0xd800 && unit <= 0xdbff;
      target->story[row][column] = (uint16_t)unit;
      if (unicode || unit != ' ') {
        used = column + 1;
      }
    }
    if (high) {
      return 0;
    }
    memset(target->story[row] + used, 0,
           (PAINT_STORY_COLUMNS + 1 - used) * sizeof(uint16_t));
    if (!expect(&reader, '\n')) {
      return 0;
    }
  }
  if (!read_runs(&reader, target->canvas, PAINT_PIXELS, 0) || !expect(&reader, '\n')) {
    return 0;
  }
  if (!layered) {
    return reader.at == length;
  }
  if (!read_runs(&reader, target->base, PAINT_PIXELS, 0) || !expect(&reader, '\n')) {
    return 0;
  }
  long long count = read_number(&reader, '\n', PAINT_LAYERS);
  if (count < 0) {
    return 0;
  }
  long long total = 0;
  for (int index = 0; index < count; index++) {
    long long x = read_number(&reader, ' ', target->width - 1);
    long long y = read_number(&reader, ' ', target->height - 1);
    long long w = read_number(&reader, ' ', target->width);
    long long h = read_number(&reader, ' ', target->height);
    long long start = read_number(&reader, '\n', PAINT_LAYER_PIXELS - 1);
    if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > target->width ||
        y + h > target->height || start < 0 ||
        start % PAINT_PIXELS + w * h > PAINT_PIXELS) {
      return 0;
    }
    for (int earlier = 0; earlier < index; earlier++) {
      const PaintLayer *other = &target->layers[earlier];
      if (start < other->start + other->w * other->h && start + w * h > other->start) {
        return 0;
      }
    }
    total += w * h;
    PaintLayer *object = &target->layers[index];
    object->pixels = malloc((size_t)(w * h));
    if (total > PAINT_LAYER_PIXELS || !object->pixels) {
      return 0;
    }
    *object = (PaintLayer){(int)x,     (int)y, (int)w,         (int)h,
                           (int)start, 0,      object->pixels, {0, 0, 0, 0, 0, 0}};
    if (!read_runs(&reader, object->pixels, (size_t)(w * h), 1) ||
        !expect(&reader, '\n')) {
      return 0;
    }
    target->order[index] = index;
    target->layer_count++;
    target->layer_pixels += (int)(w * h);
  }
  if (starts_with(&reader, VECTOR_HEADER)) {
    reader.at += sizeof VECTOR_HEADER - 1;
    for (int index = 0; index < count; index++) {
      long long art = read_number(&reader, ' ', PAINT_STENCILS);
      float values[6];
      if (art < 0) {
        return 0;
      }
      for (int k = 0; k < 6; k++) {
        if (!read_signed(&reader, k == 5 ? '\n' : ' ', &values[k])) {
          return 0;
        }
      }
      target->layers[index].art = (int)art;
      target->layers[index].matrix = (PaintMatrix){values[0], values[1], values[2],
                                                   values[3], values[4], values[5]};
    }
  }
  if (reader.at < length) {
    if (!starts_with(&reader, PENCIL_HEADER)) {
      return 0;
    }
    reader.at += sizeof PENCIL_HEADER - 1;
    long long strokes = read_number(&reader, '\n', PAINT_STROKES);
    if (strokes <= 0) {
      return 0;
    }
    for (int s = 0; s < strokes; s++) {
      long long width =
          read_number(&reader, ' ', PAINT_PENCIL_WIDTH * PAINT_PENCIL_SCALE);
      long long points = read_number(&reader, '\n', PAINT_POINTS);
      if (width <= 0 || width % PAINT_PENCIL_SCALE || points <= 0 ||
          target->point_count + points > PAINT_POINTS) {
        return 0;
      }
      target->strokes[target->stroke_count++] =
          (PaintStroke){target->point_count, (int)points, (int)width};
      for (int p = 0; p < points; p++) {
        long long x = read_number(&reader, ' ', target->width * PAINT_PENCIL_SCALE - 1);
        long long y =
            read_number(&reader, '\n', target->height * PAINT_PENCIL_SCALE - 1);
        if (x < 0 || y < 0) {
          return 0;
        }
        target->points[target->point_count++] = (PaintPoint){(int)x, (int)y};
      }
    }
  } else if (!count) {
    return 0;
  }
  if (reader.at != length) {
    return 0;
  }
  recompose(target);
  return 1;
}

int paint_load(PaintPage *page, const char *text, size_t length) {
  PaintPage *scratch = calloc(1, sizeof *scratch);
  if (!scratch) {
    return 0;
  }
  if (!parse(scratch, text, length)) {
    layers_clear(scratch);
    free(scratch);
    return 0;
  }
  layers_clear(page);
  unsigned version = page->version;
  memcpy(page, scratch, sizeof *page);
  page->version = version + 1;
  free(scratch);
  return 1;
}
