#include <math.h>
#include <stddef.h>
#include <ziran_value.h>

typedef enum { PLAIN, ART, STORY, PENCIL, PLACEMENT, INK } Request;

typedef enum {
  DISCARD,
  ACCEPTED,
  PAGE,
  NUMBER,
  PIXELS,
  FLAG,
  TEXT,
  IMAGE,
  BOX_FLAG,
  BOX_NUMBER,
  BOX_IMAGE,
  TALL_IMAGE
} Result;

typedef struct {
  const char *name;
  size_t argc;
  const char *fields[6];
  Request request;
  Result result;
  const char *member;
} Operation;

static const Operation operations[] = {
    {"art", 4, {"masks", "scenes", "tallScenes", "stencils"}, ART, ACCEPTED, NULL},
    {"state", 0, {NULL}, PLAIN, PAGE, NULL},
    {"open", 2, {"scene", "tall"}, PLAIN, PAGE, NULL},
    {"clear", 0, {NULL}, PLAIN, PAGE, NULL},
    {"crayon", 1, {"crayon"}, PLAIN, DISCARD, NULL},
    {"story", 1, {"lines"}, STORY, DISCARD, NULL},
    {"colorAt", 2, {"x", "y"}, PLAIN, NUMBER, "color"},
    {"objectAt", 2, {"x", "y"}, PLAIN, NUMBER, "object"},
    {"fill", 3, {"x", "y", "color"}, PLAIN, PIXELS, "changed"},
    {"erase", 2, {"x", "y"}, PLAIN, FLAG, "erased"},
    {"plan", 1, {NULL}, PLACEMENT, BOX_FLAG, "valid"},
    {"placement", 2, {NULL}, PLACEMENT, BOX_IMAGE, NULL},
    {"place", 1, {NULL}, PLACEMENT, FLAG, "placed"},
    {"select", 2, {"x", "y"}, PLAIN, BOX_NUMBER, "object"},
    {"turn", 1, {"degrees"}, PLAIN, BOX_FLAG, "changed"},
    {"deselect", 0, {NULL}, PLAIN, DISCARD, NULL},
    {"pencilBegin", 2, {"x", "y"}, PENCIL, FLAG, "drawn"},
    {"pencilMove", 2, {"x", "y"}, PENCIL, FLAG, "drawn"},
    {"push", 0, {NULL}, PLAIN, DISCARD, NULL},
    {"undo", 0, {NULL}, PLAIN, FLAG, "undone"},
    {"forget", 0, {NULL}, PLAIN, DISCARD, NULL},
    {"save", 0, {NULL}, PLAIN, TEXT, "document"},
    {"load", 1, {"document"}, PLAIN, PAGE, NULL},
    {"preview", 4, {"document", "width", "height", "slot"}, PLAIN, TALL_IMAGE, NULL},
    {"export", 2, {"app", "font"}, PLAIN, TEXT, "pdf"},
    {"exportFiles", 2, {"app", "font"}, PLAIN, TEXT, "pdf"},
    {"colors", 0, {NULL}, PLAIN, IMAGE, NULL},
    {"ink",
     6,
     {"width", "height", "pageX", "pageY", "scaleX", "scaleY"},
     INK,
     IMAGE,
     NULL},
};

static int missing(zx_value value) {
  return zxv_equal(value, zxv_undefined());
}

static zx_value field(zx_value value, const char *name) {
  return missing(value) || zxv_equal(value, zxv_null())
             ? zxv_undefined()
             : zxv_get(value, zxv_string(name));
}

static void set(zx_value value, const char *name, zx_value data) {
  zxv_set(value, zxv_string(name), data);
}

static zx_value list(zx_value input, int resources) {
  /* Lua sequences also expose a zero-based view and a length to ZX. */
  zx_value length = field(input, "length");
  if (!zxv_is_array(input) &&
      !(zxv_is_number(length) && zxv_equal(zxv_typeof(input), zxv_string("object")))) {
    zxv_throw(zxv_string("Paint requires an array"));
  }
  zx_value values = zxv_array();
  for (double i = 0; i < zxv_as_number(length); i++) {
    zx_value index = zxv_number(i);
    zx_value value = zxv_get(input, index);
    if (resources) {
      value = missing(value) ? zxv_number(-1) : field(value, "__ziranResource");
    }
    zxv_set(values, index, value);
  }
  return values;
}

static double coordinate(zx_value value) {
  if (!zxv_is_number(value)) {
    zxv_throw(zxv_string("Math requires numbers"));
  }
  return zxv_as_number(value);
}

static void placement_fields(zx_value request, const Operation *op, zx_value args) {
  const char *fields[] = {"stencil", "hugeWidth", "hugeHeight", "cx",
                          "cy",      "width",     "degrees",    "flip"};
  zx_value placement = zxv_get(args, zxv_number(0));
  for (size_t i = 0; i < sizeof fields / sizeof *fields; i++) {
    zx_value value = field(placement, fields[i]);
    if (i >= 3 && i <= 5) {
      double x = coordinate(value), lower = floor(x);
      value = zxv_number(x - lower >= 0.5 ? lower + 1 : lower);
    }
    set(request, fields[i], value);
  }
  if (op->argc == 2) {
    set(request, "scale", zxv_get(args, zxv_number(1)));
  }
}

static zx_value request(const Operation *op, zx_value args) {
  zx_value value = zxv_object();
  set(value, "op", zxv_string(op->name));
  if (op->request == PLACEMENT) {
    placement_fields(value, op, args);
    return value;
  }
  for (size_t i = 0; i < op->argc; i++) {
    zx_value item = zxv_get(args, zxv_number(i));
    if (op->request == ART) {
      item = i == 0 ? field(item, "__ziranResource") : list(item, 1);
    } else if (op->request == STORY) {
      item = list(item, 0);
    } else if ((op->request == PENCIL || op->request == INK) && i < 2) {
      double x = coordinate(item);
      item = zxv_number(op->request == PENCIL ? floor(x) : ceil(x));
    }
    set(value, op->fields[i], item);
  }
  return value;
}

static zx_value number(zx_value value) {
  return zxv_is_number(value) ? value : zxv_number(-1);
}

static zx_value flag(zx_value value) {
  return zxv_boolean(zxv_equal(value, zxv_boolean(1)));
}

static zx_value box(zx_value value) {
  const char *keys[] = {"x", "y", "w", "h"};
  zx_value rect = zxv_object();
  for (size_t i = 0; i < 4; i++) {
    set(rect, keys[i], number(field(value, keys[i])));
  }
  return rect;
}

static zx_value pair(const char *first, zx_value a, const char *second, zx_value b) {
  zx_value value = zxv_object();
  set(value, first, a);
  set(value, second, b);
  return value;
}

static zx_value image(zx_value value) {
  zx_value id = field(value, "image");
  if (!zxv_is_number(id) || !(zxv_as_number(id) > 0)) {
    return zxv_undefined();
  }
  return pair("__ziranImage", id, "mime", zxv_string("image/x-ziran-rgba"));
}

static zx_value result(const Operation *op, zx_value reply) {
  zx_value member = op->member ? field(reply, op->member) : zxv_undefined();
  switch (op->result) {
  case DISCARD:
    return zxv_undefined();
  case ACCEPTED:
    return zxv_boolean(!missing(reply));
  case PAGE:
    return reply;
  case NUMBER:
    return number(member);
  case PIXELS:
    return zxv_as_number(number(member)) > 0 ? member : zxv_number(0);
  case FLAG:
    return flag(member);
  case TEXT:
    return zxv_is_string(member) ? member : zxv_undefined();
  case IMAGE:
    return image(reply);
  case BOX_FLAG:
    return pair(op->member, flag(member), "box", box(reply));
  case BOX_NUMBER:
    return pair(op->member, number(member), "box", box(reply));
  case BOX_IMAGE:
  case TALL_IMAGE: {
    zx_value handle = image(reply);
    if (missing(handle)) {
      return handle;
    }
    return op->result == BOX_IMAGE
               ? pair("image", handle, "box", box(reply))
               : pair("image", handle, "tall", flag(field(reply, "tall")));
  }
  }
  return zxv_undefined();
}

static zx_value reply_value(zx_value transport, zx_value value) {
  zx_value reply = zxv_call1(transport, zxv_json_stringify(value));
  if (!zxv_is_string(reply)) {
    return zxv_undefined();
  }
  zx_value parsed = zxv_json_parse_safe(reply);
  if (!zxv_truth(field(parsed, "ok"))) {
    return zxv_undefined();
  }
  zx_value data = field(parsed, "value");
  if (zxv_equal(data, zxv_null()) ||
      !zxv_equal(zxv_typeof(data), zxv_string("object"))) {
    return zxv_undefined();
  }
  return missing(field(data, "error")) ? data : zxv_undefined();
}

zx_value zx_paint_invoke(zx_value transport, zx_value name, zx_value args) {
  if (!zxv_is_string(name) || !zxv_is_array(args)) {
    zxv_throw(zxv_string("invalid Paint call"));
  }
  for (size_t i = 0; i < sizeof operations / sizeof *operations; i++) {
    const Operation *op = &operations[i];
    if (op->argc == zxv_length(args) && zxv_equal(name, zxv_string(op->name))) {
      return result(op, reply_value(transport, request(op, args)));
    }
  }
  zxv_throw(zxv_string("invalid Paint operation or argument count"));
  return zxv_undefined();
}
