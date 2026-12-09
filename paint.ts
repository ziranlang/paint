import { parseJson } from "ziran";
import type { ImageHandle, Resource } from "ziran";
import { service } from "ziran/host";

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

function call(request: unknown): Record<string, unknown> | undefined {
  const reply = host(JSON.stringify(request));
  if (reply === undefined) {
    return undefined;
  }
  const parsed = parseJson(reply);
  if (!parsed.ok || typeof parsed.value !== "object" || parsed.value === null) {
    return undefined;
  }
  const value = parsed.value as Record<string, unknown>;
  return value.error === undefined ? value : undefined;
}

function count(result: Record<string, unknown> | undefined, name: string): number {
  return result !== undefined && typeof result[name] === "number"
    ? (result[name] as number)
    : -1;
}

function flag(result: Record<string, unknown> | undefined, name: string): boolean {
  return result !== undefined && result[name] === true;
}

function box(result: Record<string, unknown> | undefined): Box {
  return {
    x: count(result, "x"),
    y: count(result, "y"),
    w: count(result, "w"),
    h: count(result, "h")
  };
}

function page(result: Record<string, unknown> | undefined): PageState | undefined {
  return result === undefined ? undefined : (result as unknown as PageState);
}

function handle(result: Record<string, unknown> | undefined): ImageHandle | undefined {
  const image = count(result, "image");
  return image > 0 ? { __ziranImage: image, mime: "image/x-ziran-rgba" } : undefined;
}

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
  const ids = (list: (Resource | undefined)[]) =>
    list.map((file) => (file === undefined ? -1 : file.__ziranResource));
  return (
    call({
      op: "art",
      masks: masks.__ziranResource,
      scenes: ids(scenes),
      tallScenes: ids(tallScenes),
      stencils: ids(stencils)
    }) !== undefined
  );
}

export function pageState(): PageState | undefined {
  return page(call({ op: "state" }));
}

/** Starts a new picture: the scene's lines, or a blank page. */
export function openScene(scene: number, tall: boolean): PageState | undefined {
  return page(call({ op: "open", scene: scene, tall: tall }));
}

/** Empties the page: no scene, no picture, the chosen crayon kept. */
export function clearPage(): PageState | undefined {
  return page(call({ op: "clear" }));
}

export function setCrayon(crayon: number) {
  call({ op: "crayon", crayon: crayon });
}

export function setStory(lines: string[]) {
  call({ op: "story", lines: lines });
}

export function colorAt(x: number, y: number): number {
  return count(call({ op: "colorAt", x: x, y: y }), "color");
}

export function objectAt(x: number, y: number): number {
  return count(call({ op: "objectAt", x: x, y: y }), "object");
}

/** Fills the area around a page point up to its lines; pixels changed. */
export function fill(x: number, y: number, color: number): number {
  return Math.max(0, count(call({ op: "fill", x: x, y: y, color: color }), "changed"));
}

/** Removes the stencil under a page point. */
export function eraseAt(x: number, y: number): boolean {
  return flag(call({ op: "erase", x: x, y: y }), "erased");
}

function placementRequest(op: string, plan: Placement, extra: Record<string, unknown>) {
  const request: Record<string, unknown> = {
    op: op,
    stencil: plan.stencil,
    hugeWidth: plan.hugeWidth,
    hugeHeight: plan.hugeHeight,
    cx: Math.round(plan.cx),
    cy: Math.round(plan.cy),
    width: Math.round(plan.width),
    degrees: plan.degrees,
    flip: plan.flip
  };
  const keys = Object.keys(extra);
  for (let i = 0; i < keys.length; i++) {
    request[keys[i]] = extra[keys[i]];
  }
  return call(request);
}

/** Where a stencil would lie, and whether it fits on the page now. */
export function planPlacement(plan: Placement): { valid: boolean; box: Box } {
  const result = placementRequest("plan", plan, {});
  return { valid: flag(result, "valid"), box: box(result) };
}

/** The stencil as it would lie, drawn at SCALE screen pixels per page pixel. */
export function placementImage(
  plan: Placement,
  scale: number
): { image: ImageHandle; box: Box } | undefined {
  const result = placementRequest("placement", plan, { scale: scale });
  const image = handle(result);
  return image === undefined ? undefined : { image: image, box: box(result) };
}

/** Places the stencil on the page as a new layer. */
export function place(plan: Placement): boolean {
  return flag(placementRequest("place", plan, {}), "placed");
}

/** Chooses the stencil under a page point to turn; its bounds, object -1 for none. */
export function selectAt(x: number, y: number): { object: number; box: Box } {
  const result = call({ op: "select", x: x, y: y });
  return { object: count(result, "object"), box: box(result) };
}

/** Turns the chosen stencil to DEGREES from how it lay when chosen. */
export function turnSelected(degrees: number): { changed: boolean; box: Box } {
  const result = call({ op: "turn", degrees: degrees });
  return { changed: flag(result, "changed"), box: box(result) };
}

export function deselect() {
  call({ op: "deselect" });
}

export function pencilBegin(x: number, y: number): boolean {
  return flag(call({ op: "pencilBegin", x: Math.floor(x), y: Math.floor(y) }), "drawn");
}

export function pencilMove(x: number, y: number): boolean {
  return flag(call({ op: "pencilMove", x: Math.floor(x), y: Math.floor(y) }), "drawn");
}

/** Keeps the page as the newest undo step (up to eight). */
export function remember() {
  call({ op: "push" });
}

export function undo(): boolean {
  return flag(call({ op: "undo" }), "undone");
}

export function forgetHistory() {
  call({ op: "forget" });
}

/** The picture document, or undefined. */
export function saveDocument(): string | undefined {
  const result = call({ op: "save" });
  return result !== undefined && typeof result.document === "string"
    ? result.document
    : undefined;
}

/** Opens a picture document; the page is unchanged when it is damaged. */
export function loadDocument(document: string): PageState | undefined {
  return page(call({ op: "load", document: document }));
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
  const result = call({
    op: "preview",
    document: document,
    width: width,
    height: height,
    slot: slot
  });
  const image = handle(result);
  return image === undefined ? undefined : { image: image, tall: flag(result, "tall") };
}

/**
 * Saves the picture as a PNG, its story as text and both on a printable PDF
 * page in the app's exports folder; the PDF's path, or undefined.
 */
export function exportPicture(app: string): string | undefined {
  const result = call({ op: "export", app: app });
  return result !== undefined && typeof result.pdf === "string"
    ? result.pdf
    : undefined;
}

/** The page's fills, page-sized. */
export function colorsImage(): ImageHandle | undefined {
  return handle(call({ op: "colors" }));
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
  return handle(
    call({
      op: "ink",
      width: Math.ceil(width),
      height: Math.ceil(height),
      pageX: pageX,
      pageY: pageY,
      scaleX: scaleX,
      scaleY: scaleY
    })
  );
}
