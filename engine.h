#ifndef TAO_PAINT_ENGINE_H
#define TAO_PAINT_ENGINE_H

#include <stddef.h>
#include <stdint.h>

/*
 * A coloring page: crayon colors over black lines. A pixel is a line exactly
 * when it is INK; crayons start at 16, so no fill ever paints INK. Stencils
 * placed on the page are layers with their own pixels (TRANSPARENT where
 * they are cut out); the page shows the background with every layer over it
 * in order, and owner says which layer each page pixel came from.
 */

enum {
  PAINT_INK = 0,
  PAINT_PAPER = 15,
  PAINT_TRANSPARENT = 255,
  PAINT_COLORS = 64,
  PAINT_PIXELS = 960 * 720,
  PAINT_LAYERS = 32,
  PAINT_LAYER_PIXELS = PAINT_PIXELS * 2,
  PAINT_PENCIL_SCALE = 8,
  PAINT_PENCIL_WIDTH = 4,
  PAINT_STROKES = 128,
  PAINT_POINTS = 8192,
  PAINT_STORY_LINES = 8,
  PAINT_STORY_COLUMNS = 38,
  PAINT_SCENES = 30,
  PAINT_STENCILS = 70,
  PAINT_STENCIL_SIZES = 4,
  PAINT_HISTORY = 8,
};

/* Where a stencil's vector art lies on the page:
 * x' = a x + c y + e, y' = b x + d y + f. */
typedef struct {
  float a, b, c, d, e, f;
} PaintMatrix;

typedef struct {
  int x, y, w, h, start, art;
  unsigned char *pixels;
  PaintMatrix matrix;
} PaintLayer;

typedef struct {
  int x, y;
} PaintPoint;

typedef struct {
  int first, count, width;
} PaintStroke;

/* The run-length line-art masks, one per line of a masks file. */
typedef struct {
  const unsigned char *bytes;
  size_t length;
  size_t *lines;
  size_t line_count;
} PaintMasks;

typedef struct {
  int width, height;
  /* The scene's index, -1 for none, or PAINT_SCENES for a blank page. */
  int scene, crayon;
  uint16_t story[PAINT_STORY_LINES][PAINT_STORY_COLUMNS + 1];
  unsigned char canvas[PAINT_PIXELS], base[PAINT_PIXELS], owner[PAINT_PIXELS];
  PaintLayer layers[PAINT_LAYERS];
  int order[PAINT_LAYERS], layer_count, layer_pixels;
  PaintPoint points[PAINT_POINTS];
  PaintStroke strokes[PAINT_STROKES];
  int point_count, stroke_count;
  /* Bumped by every change, so views know when to draw again. */
  unsigned version;
} PaintPage;

typedef struct {
  int x, y, w, h;
} PaintExtent;

/* A stencil ready to place: its pixels, page box and vector placement. */
typedef struct {
  int art, x, y, w, h, start, valid;
  PaintMatrix matrix;
  unsigned char *pixels;
} PaintPlacement;

int paint_masks_index(PaintMasks *, const unsigned char *bytes, size_t length);
void paint_masks_free(PaintMasks *);

void paint_clear(PaintPage *);
int paint_open(PaintPage *, const PaintMasks *, int scene, int tall);
int paint_color_at(const PaintPage *, int x, int y);
int paint_object_at(const PaintPage *, int x, int y);
PaintExtent paint_object_bounds(const PaintPage *, int id);
int paint_fill(PaintPage *, int x, int y, int color);
int paint_erase(PaintPage *, int x, int y);

/* The stencil's size in its Huge mask, from the stencil sizes table. */
int paint_placement(PaintPage *, const PaintMasks *, int stencil, int huge_width,
                    int huge_height, int cx, int cy, int width, float degrees, int flip,
                    PaintPlacement *);
int paint_place(PaintPage *, PaintPlacement *);
void paint_placement_free(PaintPlacement *);

/* Turns object ID from SOURCE (a copy taken when the turn began). */
int paint_rotate(PaintPage *, int id, const PaintLayer *source, PaintExtent extent,
                 float degrees);
int paint_copy_layer(const PaintPage *, int id, PaintLayer *out);

int paint_pencil_begin(PaintPage *, int x, int y);
int paint_pencil_move(PaintPage *, int x, int y);

/* The document text; NULL when out of memory. */
char *paint_document(const PaintPage *, size_t *length);
/* Reads a whole document; the page is unchanged when it is damaged. */
int paint_load(PaintPage *, const char *text, size_t length);

#endif
