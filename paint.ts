import type { ImageHandle, Resource } from "ziran";
import { native, service } from "ziran";

/*
 * A coloring page: crayon colors over black outlines, stencils placed as
 * layers, bucket fills that stop at the lines, a pencil, turning and erasing
 * stencils, an undo history and the saved picture document. The page is
 * shown as two images: its fills (`colorsImage`) and its outlines drawn from
 * vector art at the size they are shown (`inkImage`), laid over them.
 *
 * Coordinates are page pixels: 960 by 720 for a wide page, 720 by 960 for a
 * tall one. Pencil points are in eighths of a page pixel.
 */

export interface PageState {
  width: number;
  height: number;
  /** The scene, -1 for none, or `BLANK_SCENE`. */
  scene: number;
  crayon: number;
  objects: number;
  strokes: number;
  /** Changes with every edit. */
  version: number;
  /** Undo steps kept. */
  history: number;
  story: string[];
}

export interface Box {
  x: number;
  y: number;
  w: number;
  h: number;
}

export interface Placement {
  stencil: number;
  /** The stencil's Huge mask size. */
  hugeWidth: number;
  hugeHeight: number;
  /** Where its centre lies on the page, and how wide it is. */
  cx: number;
  cy: number;
  width: number;
  degrees: number;
  flip: boolean;
}

export const BLANK_SCENE = 30;
export const SCENES = 30;
export const STENCILS = 70;

const host = service("paint");

type Transport = (request: string) => string | undefined;
const invoke: (host: Transport, operation: string, args: unknown[]) => unknown =
  native("paint.invoke");

/**
 * Gives the page its art: the line-art masks file and the KVP vector art of
 * each wide scene, tall scene and stencil (undefined where missing).
 */
export function setArt(
  masks: Resource,
  scenes: (Resource | undefined)[],
  tallScenes: (Resource | undefined)[],
  stencils: (Resource | undefined)[]
): boolean {
  return invoke(host, "art", [masks, scenes, tallScenes, stencils]) as boolean;
}

export function pageState(): PageState | undefined {
  return invoke(host, "state", []) as PageState | undefined;
}

/** Starts a new picture: the scene's lines, or a blank page. */
export function openScene(scene: number, tall: boolean): PageState | undefined {
  return invoke(host, "open", [scene, tall]) as PageState | undefined;
}

/** Empties the page: no scene, no picture, the chosen crayon kept. */
export function clearPage(): PageState | undefined {
  return invoke(host, "clear", []) as PageState | undefined;
}

export function setCrayon(crayon: number) {
  invoke(host, "crayon", [crayon]);
}

export function setStory(lines: string[]) {
  invoke(host, "story", [lines]);
}

export function colorAt(x: number, y: number): number {
  return invoke(host, "colorAt", [x, y]) as number;
}

export function objectAt(x: number, y: number): number {
  return invoke(host, "objectAt", [x, y]) as number;
}

/** Fills the area around a page point up to its lines; pixels changed. */
export function fill(x: number, y: number, color: number): number {
  return invoke(host, "fill", [x, y, color]) as number;
}

/** Removes the stencil under a page point. */
export function eraseAt(x: number, y: number): boolean {
  return invoke(host, "erase", [x, y]) as boolean;
}

/** Where a stencil would lie, and whether it fits on the page now. */
export function planPlacement(plan: Placement): { valid: boolean; box: Box } {
  return invoke(host, "plan", [plan]) as { valid: boolean; box: Box };
}

/** The stencil as it would lie, drawn at SCALE screen pixels per page pixel. */
export function placementImage(
  plan: Placement,
  scale: number
): { image: ImageHandle; box: Box } | undefined {
  return invoke(host, "placement", [plan, scale]) as
    { image: ImageHandle; box: Box } | undefined;
}

/** Places the stencil on the page as a new layer. */
export function place(plan: Placement): boolean {
  return invoke(host, "place", [plan]) as boolean;
}

/** Chooses the stencil under a page point to turn; its bounds, object -1 for none. */
export function selectAt(x: number, y: number): { object: number; box: Box } {
  return invoke(host, "select", [x, y]) as { object: number; box: Box };
}

/** Turns the chosen stencil to DEGREES from how it lay when chosen. */
export function turnSelected(degrees: number): { changed: boolean; box: Box } {
  return invoke(host, "turn", [degrees]) as { changed: boolean; box: Box };
}

export function deselect() {
  invoke(host, "deselect", []);
}

export function pencilBegin(x: number, y: number): boolean {
  return invoke(host, "pencilBegin", [x, y]) as boolean;
}

export function pencilMove(x: number, y: number): boolean {
  return invoke(host, "pencilMove", [x, y]) as boolean;
}

/** Keeps the page as the newest undo step (up to eight). */
export function remember() {
  invoke(host, "push", []);
}

export function undo(): boolean {
  return invoke(host, "undo", []) as boolean;
}

export function forgetHistory() {
  invoke(host, "forget", []);
}

/** The picture document, or undefined. */
export function saveDocument(): string | undefined {
  return invoke(host, "save", []) as string | undefined;
}

/** Opens a picture document; the page is unchanged when it is damaged. */
export function loadDocument(document: string): PageState | undefined {
  return invoke(host, "load", [document]) as PageState | undefined;
}

/**
 * A thumbnail of a picture document, WIDTH by HEIGHT on white, in preview
 * SLOT (0 to 7; a slot's newest preview replaces its last).
 */
export function previewImage(
  document: string,
  width: number,
  height: number,
  slot: number
): { image: ImageHandle; tall: boolean } | undefined {
  return invoke(host, "preview", [document, width, height, slot]) as
    { image: ImageHandle; tall: boolean } | undefined;
}

/**
 * Saves the picture as a PNG, its story as text and both on a printable PDF
 * page in the app's exports folder; the PDF's path, or undefined.
 */
export function exportPicture(app: string, download = true): string | undefined {
  return invoke(host, download ? "exportFiles" : "export", [app]) as string | undefined;
}

/** The page's fills, page-sized. */
export function colorsImage(): ImageHandle | undefined {
  return invoke(host, "colors", []) as ImageHandle | undefined;
}

/** The outlines for the page part from PAGE_X, PAGE_Y at SCALE, WIDTH by HEIGHT. */
export function inkImage(
  width: number,
  height: number,
  pageX: number,
  pageY: number,
  scaleX: number,
  scaleY: number
): ImageHandle | undefined {
  return invoke(host, "ink", [width, height, pageX, pageY, scaleX, scaleY]) as
    ImageHandle | undefined;
}
