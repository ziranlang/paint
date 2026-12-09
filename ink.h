#ifndef TAO_PAINT_INK_H
#define TAO_PAINT_INK_H

#include "engine.h"

#include <cairo.h>
#include <stdint.h>

/*
 * The page's outlines drawn from vector art at the size they are shown, and
 * its fills with every line pixel near vector ink given its nearest fill, so
 * a fill runs to the middle of its line and no staircase edge shows.
 */

typedef struct {
  const unsigned char *bytes;
  size_t length;
} InkFile;

typedef struct {
  InkFile scenes[PAINT_SCENES], tall_scenes[PAINT_SCENES], stencils[PAINT_STENCILS];
} InkArt;

/* A part of the page drawn WIDTH by HEIGHT pixels, starting at page point
 * PAGE_X, PAGE_Y, at SCALE_X and SCALE_Y pixels per page pixel. */
typedef struct {
  int width, height;
  double page_x, page_y, scale_x, scale_y;
} InkTile;

int ink_valid(const unsigned char *bytes, size_t length);
/* The outlines' coverage as the alpha of an ARGB32 surface. */
cairo_surface_t *ink_draw(const PaintPage *, const InkArt *, const InkTile *);
/* Straight RGBA black with the surface's coverage as alpha. */
unsigned char *ink_rgba(cairo_surface_t *);
/* The page's fills as straight RGBA, lines bled into their nearest fill. */
unsigned char *ink_colors(const PaintPage *, const InkArt *,
                          const uint32_t palette[PAINT_COLORS]);

#endif
