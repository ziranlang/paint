#include "ink.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/*
 * KVP1 vector art: "KVP1", varints width*16, height*16 and the path count,
 * then for each path its fill rule ('E' even-odd or 'N' nonzero), a varint
 * byte length and its commands: 'M' or 'L' with 2 coordinates, 'C' with 6,
 * or 'Z'. Coordinates are zigzag LEB128 deltas in 1/16 units from the
 * previous coordinate on the same axis, in stream order.
 */

typedef struct {
  const unsigned char *bytes;
  size_t length, at;
} Reader;

static int varint(Reader *reader, uint64_t *out) {
  uint64_t value = 0;
  for (int shift = 0; shift < 35; shift += 7) {
    if (reader->at >= reader->length) {
      return 0;
    }
    unsigned char byte = reader->bytes[reader->at++];
    value |= (uint64_t)(byte & 127) << shift;
    if (!(byte & 128)) {
      *out = value;
      return 1;
    }
  }
  return 0;
}

static int coordinate(Reader *reader, int64_t *previous, double *out) {
  uint64_t encoded;
  if (!varint(reader, &encoded) || (encoded >> 1) > 2147483647u) {
    return 0;
  }
  int64_t delta = (int64_t)(encoded >> 1);
  if (encoded & 1) {
    delta = -delta - 1;
  }
  *previous += delta;
  *out = *previous / 16.0;
  return 1;
}

/* Finds path INDEX's rule and commands. */
static int path_at(const unsigned char *bytes, size_t length, int index, char *rule,
                   Reader *commands) {
  Reader reader = {bytes, length, 4};
  uint64_t width, height, count;
  if (length < 4 || memcmp(bytes, "KVP1", 4) || !varint(&reader, &width) ||
      !varint(&reader, &height) || !varint(&reader, &count) ||
      (uint64_t)index >= count) {
    return 0;
  }
  for (int path = 0; path <= index; path++) {
    uint64_t size;
    if (reader.at >= length) {
      return 0;
    }
    *rule = (char)bytes[reader.at++];
    if (!varint(&reader, &size) || size > length - reader.at) {
      return 0;
    }
    if (path == index) {
      *commands = (Reader){bytes + reader.at, (size_t)size, 0};
      return *rule == 'E' || *rule == 'N';
    }
    reader.at += size;
  }
  return 0;
}

/* Adds path INDEX of a KVP file to the current cairo path. */
static int add_path(cairo_t *draw, const unsigned char *bytes, size_t length, int index,
                    char *rule) {
  Reader reader;
  if (!path_at(bytes, length, index, rule, &reader)) {
    return 0;
  }
  int64_t x = 0, y = 0;
  while (reader.at < reader.length) {
    unsigned char command = reader.bytes[reader.at++];
    double v[6];
    int count = command == 'C' ? 3 : command == 'Z' ? 0 : 1;
    if (command != 'M' && command != 'L' && command != 'C' && command != 'Z') {
      return 0;
    }
    for (int i = 0; i < count; i++) {
      if (!coordinate(&reader, &x, &v[i * 2]) ||
          !coordinate(&reader, &y, &v[i * 2 + 1])) {
        return 0;
      }
    }
    if (command == 'M') {
      cairo_move_to(draw, v[0], v[1]);
    } else if (command == 'L') {
      cairo_line_to(draw, v[0], v[1]);
    } else if (command == 'C') {
      cairo_curve_to(draw, v[0], v[1], v[2], v[3], v[4], v[5]);
    } else {
      cairo_close_path(draw);
    }
  }
  return 1;
}

int ink_valid(const unsigned char *bytes, size_t length) {
  char rule;
  Reader reader;
  return bytes && path_at(bytes, length, 0, &rule, &reader);
}

static void fill_path(cairo_t *draw, const unsigned char *bytes, size_t length,
                      int index, cairo_matrix_t *matrix, cairo_operator_t op) {
  char rule;
  cairo_save(draw);
  cairo_transform(draw, matrix);
  cairo_new_path(draw);
  int ok = add_path(draw, bytes, length, index, &rule);
  cairo_restore(draw);
  if (!ok) {
    cairo_new_path(draw);
    return;
  }
  cairo_set_fill_rule(draw,
                      rule == 'E' ? CAIRO_FILL_RULE_EVEN_ODD : CAIRO_FILL_RULE_WINDING);
  cairo_set_operator(draw, op);
  cairo_set_source_rgba(draw, 0, 0, 0, 1);
  cairo_fill(draw);
}

/* Clears the coverage over page pixels an older raster object covers. */
static void hide(cairo_surface_t *surface, const InkTile *tile,
                 const PaintLayer *object, int page_width, int page_height) {
  cairo_surface_flush(surface);
  unsigned char *data = cairo_image_surface_get_data(surface);
  int stride = cairo_image_surface_get_stride(surface);
  for (int y = 0; y < tile->height; y++) {
    double py = floor((y + 0.5) / tile->scale_y + tile->page_y);
    if (!(py >= object->y && py < object->y + object->h && py < page_height)) {
      continue;
    }
    const unsigned char *row = object->pixels + ((int)py - object->y) * object->w;
    for (int x = 0; x < tile->width; x++) {
      double px = floor((x + 0.5) / tile->scale_x + tile->page_x);
      if (px >= object->x && px < object->x + object->w && px < page_width &&
          row[(int)px - object->x] != PAINT_TRANSPARENT) {
        memset(data + (size_t)y * stride + (size_t)x * 4, 0, 4);
      }
    }
  }
  cairo_surface_mark_dirty(surface);
}

cairo_surface_t *ink_draw(const PaintPage *page, const InkArt *art,
                          const InkTile *tile) {
  cairo_surface_t *surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, tile->width, tile->height);
  if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
    cairo_surface_destroy(surface);
    return NULL;
  }
  cairo_t *draw = cairo_create(surface);
  cairo_matrix_t view;
  cairo_matrix_init(&view, tile->scale_x, 0, 0, tile->scale_y,
                    -tile->page_x * tile->scale_x, -tile->page_y * tile->scale_y);
  int tall = page->height > page->width;
  if (page->scene >= 0 && page->scene < PAINT_SCENES) {
    const InkFile *file = &(tall ? art->tall_scenes : art->scenes)[page->scene];
    if (file->bytes) {
      fill_path(draw, file->bytes, file->length, 0, &view, CAIRO_OPERATOR_OVER);
    }
  }
  for (int at = 0; at < page->layer_count; at++) {
    const PaintLayer *object = &page->layers[page->order[at]];
    if (object->art <= 0) {
      hide(surface, tile, object, page->width, page->height);
      continue;
    }
    const InkFile *file = &art->stencils[object->art - 1];
    if (!file->bytes) {
      continue;
    }
    const PaintMatrix *m = &object->matrix;
    cairo_matrix_t placed, both;
    cairo_matrix_init(&placed, m->a, m->b, m->c, m->d, m->e, m->f);
    cairo_matrix_multiply(&both, &placed, &view);
    fill_path(draw, file->bytes, file->length, 0, &both, CAIRO_OPERATOR_DEST_OUT);
    fill_path(draw, file->bytes, file->length, 1, &both, CAIRO_OPERATOR_OVER);
  }
  cairo_set_operator(draw, CAIRO_OPERATOR_OVER);
  cairo_set_line_cap(draw, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(draw, CAIRO_LINE_JOIN_ROUND);
  for (int s = 0; s < page->stroke_count; s++) {
    const PaintStroke *stroke = &page->strokes[s];
    cairo_save(draw);
    cairo_transform(draw, &view);
    cairo_new_path(draw);
    for (int p = 0; p < stroke->count; p++) {
      double x = page->points[stroke->first + p].x / (double)PAINT_PENCIL_SCALE;
      double y = page->points[stroke->first + p].y / (double)PAINT_PENCIL_SCALE;
      if (p == 0) {
        cairo_move_to(draw, x, y);
      }
      cairo_line_to(draw, x, y);
    }
    cairo_restore(draw);
    cairo_set_line_width(draw,
                         stroke->width / (double)PAINT_PENCIL_SCALE * tile->scale_x);
    cairo_set_source_rgba(draw, 0, 0, 0, 1);
    cairo_stroke(draw);
  }
  cairo_status_t status = cairo_status(draw);
  cairo_destroy(draw);
  if (status != CAIRO_STATUS_SUCCESS) {
    cairo_surface_destroy(surface);
    return NULL;
  }
  cairo_surface_flush(surface);
  return surface;
}

/* Replaces each INK pixel near vector ink with its nearest other color:
 * two sweeps of city-block distance over the page. */
static void bleed(unsigned char *pixels, const unsigned char *near, int width,
                  int height) {
  enum { FAR = 65535 };

  int count = width * height;
  uint16_t *distance = malloc((size_t)count * sizeof *distance);
  if (!distance) {
    return;
  }
  for (int at = 0; at < count; at++) {
    distance[at] = pixels[at] == PAINT_INK ? FAR : 0;
  }
  for (int at = 0; at < count; at++) {
    if (!distance[at]) {
      continue;
    }
    if (at % width > 0 && distance[at - 1] != FAR &&
        distance[at - 1] + 1 < distance[at]) {
      distance[at] = (uint16_t)(distance[at - 1] + 1);
      if (near[at]) {
        pixels[at] = pixels[at - 1];
      }
    }
    if (at >= width && distance[at - width] != FAR &&
        distance[at - width] + 1 < distance[at]) {
      distance[at] = (uint16_t)(distance[at - width] + 1);
      if (near[at]) {
        pixels[at] = pixels[at - width];
      }
    }
  }
  for (int at = count - 1; at >= 0; at--) {
    if (!distance[at]) {
      continue;
    }
    if (at % width < width - 1 && distance[at + 1] != FAR &&
        distance[at + 1] + 1 < distance[at]) {
      distance[at] = (uint16_t)(distance[at + 1] + 1);
      if (near[at]) {
        pixels[at] = pixels[at + 1];
      }
    }
    if (at < count - width && distance[at + width] != FAR &&
        distance[at + width] + 1 < distance[at]) {
      distance[at] = (uint16_t)(distance[at + width] + 1);
      if (near[at]) {
        pixels[at] = pixels[at + width];
      }
    }
    if (distance[at] == FAR && near[at]) {
      pixels[at] = PAINT_PAPER;
    }
  }
  free(distance);
}

enum { NEAR = 2 };

unsigned char *ink_colors(const PaintPage *page, const InkArt *art,
                          const uint32_t palette[PAINT_COLORS]) {
  int width = page->width, height = page->height, count = width * height;
  unsigned char *pixels = malloc((size_t)count);
  unsigned char *near = calloc((size_t)count, 1);
  unsigned char *rgba = malloc((size_t)count * 4);
  InkTile whole = {width, height, 0, 0, 1, 1};
  cairo_surface_t *coverage =
      pixels && near && rgba ? ink_draw(page, art, &whole) : NULL;
  if (!coverage) {
    free(pixels);
    free(near);
    free(rgba);
    return NULL;
  }
  const unsigned char *data = cairo_image_surface_get_data(coverage);
  int stride = cairo_image_surface_get_stride(coverage);
  for (int y = 0; y < height; y++) {
    for (int x = 0; x < width; x++) {
      if (!data[(size_t)y * stride + (size_t)x * 4 + 3]) {
        continue;
      }
      for (int dy = -NEAR; dy <= NEAR; dy++) {
        for (int dx = -NEAR; dx <= NEAR; dx++) {
          int nx = x + dx, ny = y + dy;
          if (nx >= 0 && ny >= 0 && nx < width && ny < height) {
            near[ny * width + nx] = 1;
          }
        }
      }
    }
  }
  cairo_surface_destroy(coverage);
  memcpy(pixels, page->canvas, (size_t)count);
  bleed(pixels, near, width, height);
  for (int at = 0; at < count; at++) {
    uint32_t color = palette[pixels[at] < PAINT_COLORS ? pixels[at] : PAINT_PAPER];
    rgba[at * 4] = (unsigned char)(color >> 24);
    rgba[at * 4 + 1] = (unsigned char)(color >> 16);
    rgba[at * 4 + 2] = (unsigned char)(color >> 8);
    rgba[at * 4 + 3] = 255;
  }
  free(pixels);
  free(near);
  return rgba;
}

unsigned char *ink_rgba(cairo_surface_t *surface) {
  int width = cairo_image_surface_get_width(surface);
  int height = cairo_image_surface_get_height(surface);
  int stride = cairo_image_surface_get_stride(surface);
  const unsigned char *data = cairo_image_surface_get_data(surface);
  unsigned char *rgba = malloc((size_t)width * height * 4);
  if (!rgba) {
    return NULL;
  }
  for (int y = 0; y < height; y++) {
    for (int x = 0; x < width; x++) {
      unsigned char *out = rgba + ((size_t)y * width + x) * 4;
      out[0] = out[1] = out[2] = 0;
      out[3] = data[(size_t)y * stride + (size_t)x * 4 + 3];
    }
  }
  return rgba;
}
