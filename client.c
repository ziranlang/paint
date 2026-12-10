#include "zx/json.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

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
    {"export", 1, {"app"}, PLAIN, TEXT, "pdf"},
    {"exportFiles", 1, {"app"}, PLAIN, TEXT, "pdf"},
    {"colors", 0, {NULL}, PLAIN, IMAGE, NULL},
    {"ink",
     6,
     {"width", "height", "pageX", "pageY", "scaleX", "scaleY"},
     INK,
     IMAGE,
     NULL},
};

static ZxValue field(ZxRuntime *r, ZxValue value, const char *name) {
  return value.type == ZX_VOID ? value : zx_get(r, value, zx_utf8(r, name));
}

static void set(ZxRuntime *r, ZxValue value, const char *name, ZxValue data) {
  zx_set(r, value, zx_utf8(r, name), data);
}

static ZxValue list(ZxRuntime *r, ZxValue input, int resources) {
  if (input.type != ZX_ARRAY && input.type != ZX_TABLE) {
    zx_error("Paint requires an array");
  }
  size_t length = input.type == ZX_ARRAY ? input.heap->length : zx_table_length(input);
  ZxValue values = zx_array(r, NULL, 0);
  for (size_t i = 0; i < length; i++) {
    ZxValue index = zx_number((double)i);
    ZxValue value = zx_get(r, input, index);
    if (resources) {
      value =
          value.type == ZX_VOID ? zx_number(-1) : field(r, value, "__ziranResource");
    } else {
      value = zx_lua_text(r, value);
    }
    zx_set(r, values, index, value);
  }
  return values;
}

static void placement_fields(ZxRuntime *r, ZxValue request, const Operation *op,
                             const ZxValue *args) {
  const char *fields[] = {"stencil", "hugeWidth", "hugeHeight", "cx",
                          "cy",      "width",     "degrees",    "flip"};
  ZxValue round = zx_builtin(r, ZX_BUILTIN_ROUND);
  for (size_t i = 0; i < sizeof fields / sizeof *fields; i++) {
    ZxValue value = field(r, args[0], fields[i]);
    set(r, request, fields[i], i >= 3 && i <= 5 ? zx_call(r, round, &value, 1) : value);
  }
  if (op->argc == 2) {
    set(r, request, "scale", args[1]);
  }
}

static ZxValue request(ZxRuntime *r, const Operation *op, const ZxValue *args) {
  ZxValue value = zx_object(r, NULL, NULL, 0);
  set(r, value, "op", zx_utf8(r, op->name));
  if (op->request == PLACEMENT) {
    placement_fields(r, value, op, args);
    return value;
  }
  for (size_t i = 0; i < op->argc; i++) {
    ZxValue item = args[i];
    if (op->request == ART) {
      item = i == 0 ? field(r, item, "__ziranResource") : list(r, item, 1);
    } else if (op->request == STORY) {
      item = list(r, item, 0);
    } else if ((op->request == PENCIL || op->request == INK) && i < 2) {
      if (item.type != ZX_NUMBER) {
        zx_error("Math requires numbers");
      }
      item = zx_number(op->request == PENCIL ? floor(item.number) : ceil(item.number));
    } else {
      item = zx_lua_text(r, item);
    }
    set(r, value, op->fields[i], item);
  }
  return value;
}

static ZxValue number(ZxValue value) {
  return value.type == ZX_NUMBER ? value : zx_number(-1);
}

static ZxValue flag(ZxValue value) {
  return zx_boolean(value.type == ZX_BOOLEAN && value.number != 0);
}

static ZxValue box(ZxRuntime *r, ZxValue value) {
  ZxValue keys[] = {zx_utf8(r, "x"), zx_utf8(r, "y"), zx_utf8(r, "w"), zx_utf8(r, "h")};
  ZxValue items[4];
  for (size_t i = 0; i < 4; i++) {
    items[i] = number(value.type == ZX_VOID ? value : zx_get(r, value, keys[i]));
  }
  return zx_object(r, keys, items, 4);
}

static ZxValue image(ZxRuntime *r, ZxValue value) {
  ZxValue id = field(r, value, "image");
  if (id.type != ZX_NUMBER || !(id.number > 0)) {
    return zx_void();
  }
  ZxValue keys[] = {zx_utf8(r, "__ziranImage"), zx_utf8(r, "mime")};
  ZxValue items[] = {id, zx_utf8(r, "image/x-ziran-rgba")};
  return zx_object(r, keys, items, 2);
}

static ZxValue pair(ZxRuntime *r, const char *first, ZxValue a, const char *second,
                    ZxValue b) {
  ZxValue keys[] = {zx_utf8(r, first), zx_utf8(r, second)};
  ZxValue items[] = {a, b};
  return zx_object(r, keys, items, 2);
}

static ZxValue result(ZxRuntime *r, const Operation *op, ZxValue reply) {
  ZxValue member = op->member ? field(r, reply, op->member) : zx_void();
  switch (op->result) {
  case DISCARD:
    return zx_void();
  case ACCEPTED:
    return zx_boolean(reply.type != ZX_VOID);
  case PAGE:
    return reply;
  case NUMBER:
    return number(member);
  case PIXELS:
    return zx_number(fmax(0, number(member).number));
  case FLAG:
    return flag(member);
  case TEXT:
    return member.type == ZX_STRING ? member : zx_void();
  case IMAGE:
    return image(r, reply);
  case BOX_FLAG:
    return pair(r, op->member, flag(member), "box", box(r, reply));
  case BOX_NUMBER:
    return pair(r, op->member, number(member), "box", box(r, reply));
  case BOX_IMAGE:
  case TALL_IMAGE: {
    ZxValue handle = image(r, reply);
    if (handle.type == ZX_VOID) {
      return handle;
    }
    return op->result == BOX_IMAGE
               ? pair(r, "image", handle, "box", box(r, reply))
               : pair(r, "image", handle, "tall", flag(field(r, reply, "tall")));
  }
  }
  return zx_void();
}

static ZxValue reply_value(ZxRuntime *r, ZxValue transport, ZxValue value) {
  ZxValue wire = zx_json_stringify(r, value);
  ZxValue reply = zx_call(r, transport, &wire, 1);
  if (reply.type != ZX_STRING) {
    return zx_void();
  }
  ZxValue parsed = zx_json_parse(r, reply, 1);
  if (!zx_truth(field(r, parsed, "ok"))) {
    return zx_void();
  }
  ZxValue data = field(r, parsed, "value");
  if (data.type != ZX_OBJECT && data.type != ZX_ARRAY) {
    return zx_void();
  }
  return field(r, data, "error").type == ZX_VOID ? data : zx_void();
}

static ZxValue invoke(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t count) {
  (void)self;
  if (count != 3 || args[1].type != ZX_STRING || args[2].type != ZX_ARRAY) {
    zx_error("invalid Paint call");
  }
  size_t length;
  char *name = zx_to_utf8_bytes(r, args[1], &length);
  const Operation *op = NULL;
  for (size_t i = 0; i < sizeof operations / sizeof *operations; i++) {
    if (strlen(operations[i].name) == length &&
        !memcmp(name, operations[i].name, length)) {
      op = &operations[i];
      break;
    }
  }
  free(name);
  if (!op || args[2].heap->length != op->argc) {
    zx_error("invalid Paint operation or argument count");
  }
  ZxValue value = request(r, op, args[2].heap->items);
  return result(r, op, reply_value(r, args[0], value));
}

void zx_paint_register(ZxRuntime *r, void *platform) {
  (void)platform;
  zx_register_native(r, "paint.invoke", invoke);
}
