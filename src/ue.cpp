#include "ue.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "crash.h"
#include "dispatch.h"
#include "log.h"
#include "mem.h"

namespace hrcc::ue {
namespace {

// --- how the engine lays out its bookkeeping (5.6) ---------------------------------
// The table of names: entries packed into blocks, each a 2-byte header (bit 0:
// wide characters; from bit 6 on: the length) and its characters. A name's id is
// the block's number and the entry's place in it, in steps of 2 bytes.
constexpr int kPoolBlock = 0x8, kPoolCursor = 0xC, kPoolBlocks = 0x10;
constexpr int kNameStride = 2, kNameBlockBits = 16, kNameLenShift = 6, kMaxNameBlocks = 8192;
constexpr int kNameBlockBytes = kNameStride << kNameBlockBits;
// The array of objects: chunks of 65,536 places.
constexpr int kArrayChunks = 0x10, kArrayMax = 0x20, kArrayNum = 0x24, kArrayMaxChunks = 0x28, kArrayNumChunks = 0x2C;
constexpr int kChunkItems = 65536, kItemSize = 24;
// An object.
constexpr int kObjFlags = 0x8, kObjIndex = 0xC, kObjClass = 0x10, kObjName = 0x18, kObjOuter = 0x20;
constexpr uint32_t kFlagDefaults = 0x10 | 0x20;                   // a class's default object, or a part of one
constexpr uint32_t kFlagsGone = 0x8000 | 0x10000 | 0x40000000;  // being destroyed, destroyed, garbage
// A struct (classes and functions are structs too), a field of one, a function.
constexpr int kFieldNext = 0x28, kStructSuper = 0x40, kStructChildren = 0x48, kStructProps = 0x50, kStructSize = 0x58;
constexpr int kPropClass = 0x8, kPropNext = 0x18, kPropName = 0x20, kPropDim = 0x30, kPropSize = 0x34, kPropFlags = 0x38,
              kPropOffset = 0x44, kPropType = 0x70, kPropValue = 0x78;
constexpr uint64_t kPropParm = 0x80;
constexpr int kFnFlags = 0xB0, kFnParamCount = 0xB4, kFnParamSize = 0xB6;
constexpr uint32_t kFnNative = 0x400, kFnStatic = 0x2000, kFnHasOut = 0x400000;
constexpr int kTableSlots = 160;      // of an object's vtable, looked through for ProcessEvent

Addr g_pool = 0;
Addr g_objects = 0;
int g_event_slot = -1;  // ProcessEvent's place in an object's vtable
volatile LONG g_state = 0;  // 0 looking, 1 ready, 2 unsupported
char g_status[256] = "waiting for the engine";
Addr g_class_class = 0;

template <typename T>
bool get(Addr at, T* out) { return mem::read_safe(at, out); }
template <typename T>
T val(Addr at) {
  T v{};
  mem::read_safe(at, &v);
  return v;
}

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }
bool same_text(const char* a, const char* b) {
  while (*a && lower(*a) == lower(*b)) ++a, ++b;
  return !*a && !*b;
}

// A name's characters without its number; the count, or -1.
int plain_text(uint32_t id, char* out, int size) {
  if (!g_pool || size < 2) return -1;
  const uint32_t block = id >> kNameBlockBits, at = (id & ((1u << kNameBlockBits) - 1)) * kNameStride;
  if (block >= static_cast<uint32_t>(kMaxNameBlocks)) return -1;
  const Addr entry = mem::read_ptr(g_pool + kPoolBlocks + block * 8);
  uint16_t header = 0;
  if (!entry || !get(entry + at, &header)) return -1;
  const int len = header >> kNameLenShift, take = std::min(len, size - 1);
  if (header & 1) {  // wide: only what fits in ASCII is shown
    for (int i = 0; i < take; ++i) {
      const wchar_t c = val<wchar_t>(entry + at + 2 + static_cast<Addr>(i) * 2);
      out[i] = c < 0x80 ? static_cast<char>(c) : '?';
    }
  } else if (take && !mem::copy_from(out, entry + at + 2, static_cast<size_t>(take))) {
    return -1;
  }
  out[take] = '\0';
  return len;
}

// --- finding the two globals ----------------------------------------------------------
// By what they hold, in the exe's data. The first block of names begins with
// "None" and "ByteProperty", which the engine puts in before anything else, and
// blocks are whole pages.
Addr find_pool(const mem::Range& data) {
  std::vector<uint64_t> q(0x1000 / 8);
  Addr found = 0;
  int n = 0;
  for (Addr page = data.begin & ~Addr{0xFFF}; page < data.end; page += 0x1000) {
    if (!mem::copy_from(q.data(), page, 0x1000)) continue;
    for (size_t i = 0; i < q.size(); ++i) {
      if ((q[i] & 0xFFF) || !mem::plausible(q[i])) continue;
      char head[20];
      if (!mem::copy_from(head, q[i], sizeof(head)) || std::memcmp(head + 2, "None", 4) != 0 ||
          std::memcmp(head + 8, "ByteProperty", 12) != 0)
        continue;
      const Addr pool = page + i * 8 - kPoolBlocks;
      const uint32_t block = val<uint32_t>(pool + kPoolBlock), cursor = val<uint32_t>(pool + kPoolCursor);
      if (block >= static_cast<uint32_t>(kMaxNameBlocks) || cursor > static_cast<uint32_t>(kNameBlockBytes) ||
          !mem::read_ptr(pool + kPoolBlocks + block * 8))
        continue;
      found = pool;
      ++n;
    }
  }
  return n == 1 ? found : 0;
}

// How many places the array has, how many are taken, and how many chunks that
// makes of each: four counts side by side that have to agree, and a first chunk
// whose objects know their own places.
Addr find_objects_array(const mem::Range& data) {
  std::vector<int32_t> d((0x1000 + kArrayNumChunks + 4) / 4);
  Addr found = 0;
  int n = 0;
  for (Addr page = data.begin & ~Addr{0xFFF}; page < data.end; page += 0x1000) {
    const size_t bytes = std::min<size_t>(d.size() * 4, data.end - page);
    if (bytes < 0x40 || !mem::copy_from(d.data(), page, bytes)) continue;
    for (size_t i = 0; i * 4 + kArrayNumChunks + 4 <= bytes && i < 0x1000 / 4; i += 2) {
      const int32_t max = d[i + kArrayMax / 4], num = d[i + kArrayNum / 4], max_chunks = d[i + kArrayMaxChunks / 4],
                    chunks = d[i + kArrayNumChunks / 4];
      if (max < kChunkItems || max > 0x4000000 || num < 1000 || num > max || max_chunks != (max + kChunkItems - 1) / kChunkItems ||
          chunks != (num + kChunkItems - 1) / kChunkItems)
        continue;
      const Addr array = page + i * 4;
      const Addr first = mem::read_ptr(mem::read_ptr(array + kArrayChunks));
      int right = 0, seen = 0;
      for (int k = 0; k < 64 && first; ++k)
        if (const Addr o = mem::read_ptr(first + static_cast<Addr>(k) * kItemSize)) {
          ++seen;
          right += val<int32_t>(o + kObjIndex) == k;
        }
      if (seen < 16 || right != seen) continue;
      found = array;
      ++n;
    }
  }
  return n == 1 ? found : 0;
}

// ProcessEvent's slot: the one of a plain object's vtable whose code asks the
// function it was given whether it is native and whether it has out parameters.
int find_event_slot(Addr object, const mem::Range& code) {
  const Addr table = mem::read_ptr(object);
  int found = -1, n = 0;
  std::vector<uint8_t> c(0x600);
  for (int slot = 0; table && slot < kTableSlots; ++slot) {
    const Addr fn = mem::read_ptr(table + static_cast<Addr>(slot) * 8);
    if (!code.contains(fn)) break;
    if (!mem::copy_from(c.data(), fn, c.size())) continue;
    bool native = false, out = false;
    for (size_t i = 0; i + 10 <= c.size(); ++i) {  // test dword ptr [reg + FunctionFlags], imm32
      if (c[i] != 0xF7 || (c[i + 1] & 0xF8) != 0x80) continue;
      int32_t at = 0;
      uint32_t bits = 0;
      std::memcpy(&at, &c[i + 2], 4);
      std::memcpy(&bits, &c[i + 6], 4);
      if (at != kFnFlags) continue;
      native |= bits == kFnNative;
      out |= bits == kFnHasOut;
    }
    if (native && out) {
      found = slot;
      ++n;
    }
  }
  return n == 1 ? found : -1;
}

bool fail(const char* what) {
  std::snprintf(g_status, sizeof(g_status), "this version of the game's engine is not one the mod knows (%s)", what);
  InterlockedExchange(&g_state, 2);
  return false;
}

Kind kind_of(Addr field) {
  const Addr cls = mem::read_ptr(field + kPropClass);
  char text[48];
  if (!cls || plain_text(val<uint32_t>(cls), text, sizeof(text)) <= 0) return Kind::None;
  static const struct {
    const char* name;
    Kind kind;
  } known[] = {{"BoolProperty", Kind::Bool},     {"ByteProperty", Kind::Byte},   {"IntProperty", Kind::Int},
               {"UInt32Property", Kind::Int},    {"Int64Property", Kind::Int64}, {"UInt64Property", Kind::Int64},
               {"FloatProperty", Kind::Float},   {"DoubleProperty", Kind::Double}, {"NameProperty", Kind::Name},
               {"StrProperty", Kind::Str},       {"TextProperty", Kind::Text},   {"ObjectProperty", Kind::Object},
               {"ObjectPtrProperty", Kind::Object}, {"ClassProperty", Kind::Object}, {"ClassPtrProperty", Kind::Object},
               {"SoftObjectProperty", Kind::SoftObject}, {"SoftClassProperty", Kind::SoftObject},
               {"StructProperty", Kind::Struct}, {"EnumProperty", Kind::Enum},   {"ArrayProperty", Kind::Array},
               {"SetProperty", Kind::Set},       {"MapProperty", Kind::Map}};
  for (const auto& k : known)
    if (same_text(text, k.name)) return k.kind;
  return Kind::Other;
}

// What the constants above say, against things that never change. As it starts,
// the engine registers every class, then gives each its functions and fields, and
// makes the default objects last: an engine class's default object there says that
// all the classes are whole. Before that nothing can be told from what is missing.
bool self_check() {
  Addr vector = 0, guid = 0, plain = 0, math = 0, math_defaults = 0;
  g_class_class = 0;
  const Wanted list[] = {{"/Script/CoreUObject.Class", &g_class_class},
                         {"/Script/CoreUObject.Vector", &vector},
                         {"/Script/CoreUObject.Guid", &guid},
                         {"/Script/CoreUObject.Default__Object", &plain},
                         {"/Script/Engine.KismetMathLibrary", &math},
                         {"/Script/Engine.Default__KismetMathLibrary", &math_defaults}};
  if (find_objects(list, 6) != 6) return false;  // not all of the engine is there yet
  if (class_of(g_class_class) != g_class_class) return fail("a class is not what it was");
  Addr c = g_class_class;
  for (const char* name : {"Class", "Struct", "Field", "Object"}) {
    if (!c || !name_is(name_of(c), name)) return fail("a class's parents are not what they were");
    c = mem::read_ptr(c + kStructSuper);
  }
  if (c) return fail("a class's parents are not what they were");
  const auto at = [](Addr s, const char* name, int offset, int size, Kind kind) {
    const Prop p = find_prop(s, name);
    return p.offset == offset && p.size == size && p.dim == 1 && p.kind == kind;
  };
  if (struct_size(vector) != 24 || !at(vector, "X", 0, 8, Kind::Double) || !at(vector, "Y", 8, 8, Kind::Double) ||
      !at(vector, "Z", 16, 8, Kind::Double) || struct_size(guid) != 16 || !at(guid, "A", 0, 4, Kind::Int) ||
      !at(guid, "D", 12, 4, Kind::Int))
    return fail("a struct's fields are not what they were");
  Function f{"/Script/Engine.KismetMathLibrary", "Add_IntInt"};
  if (!find_function(&f, math, math_defaults) || !is_static(f) || f.size != 12 || !at(f.fn, "A", 0, 4, Kind::Int) ||
      !at(f.fn, "B", 4, 4, Kind::Int) || !at(f.fn, "ReturnValue", 8, 4, Kind::Int))
    return fail("a function's parameters are not what they were");
  g_event_slot = find_event_slot(plain, mem::section(GetModuleHandleA(nullptr), ".text"));
  if (g_event_slot < 0) return fail("the way into its functions was not found");
  return true;
}

}  // namespace

bool ready() { return g_state == 1; }
bool unsupported() { return g_state == 2; }
const char* status() { return g_status; }

bool init() {
  if (g_state) return g_state == 1;
  const mem::Range data = mem::section(GetModuleHandleA(nullptr), ".data");
  if (data.empty()) return fail("the exe has no data section");
  if (!g_pool && !(g_pool = find_pool(data))) return false;
  if (!g_objects && !(g_objects = find_objects_array(data))) return false;
  if (!self_check()) return false;
  std::snprintf(g_status, sizeof(g_status), "ready");
  InterlockedExchange(&g_state, 1);
  const Addr base = reinterpret_cast<Addr>(GetModuleHandleA(nullptr));
  logf("ue: names at +0x%llX, objects at +0x%llX (%d of them), ProcessEvent is slot %d",
       static_cast<unsigned long long>(g_pool - base), static_cast<unsigned long long>(g_objects - base), object_count(),
       g_event_slot);
  return true;
}

// --- names ---------------------------------------------------------------------------------
bool name_text(Name n, char* out, size_t size) {
  if (!size) return false;
  const int len = plain_text(n.id, out, static_cast<int>(size));
  if (len < 0) {
    std::snprintf(out, size, "?");
    return false;
  }
  if (n.number) {
    const size_t used = std::strlen(out);
    std::snprintf(out + used, size - used, "_%u", n.number - 1);
  }
  return true;
}

bool name_is(Name n, const char* text) {
  char buf[256];
  return name_text(n, buf, sizeof(buf)) && same_text(buf, text);
}

int find_names(const char* const* texts, Name* out, int n) {
  auto hash = [](const char* s, size_t len) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < len; ++i) h = (h ^ static_cast<uint8_t>(lower(s[i]))) * 1099511628211ull;
    return h;
  };
  std::unordered_multimap<uint64_t, int> wanted;
  for (int i = 0; i < n; ++i) {
    out[i] = Name{};
    wanted.emplace(hash(texts[i], std::strlen(texts[i])), i);
  }
  int found = 0;
  std::vector<char> block(kNameBlockBytes);
  const uint32_t last = val<uint32_t>(g_pool + kPoolBlock);
  for (uint32_t b = 0; g_pool && b <= last && b < static_cast<uint32_t>(kMaxNameBlocks) && found < n; ++b) {
    const Addr at = mem::read_ptr(g_pool + kPoolBlocks + b * 8);
    if (!at || !mem::copy_from(block.data(), at, block.size())) continue;
    for (size_t o = 0; o + 2 <= block.size();) {
      uint16_t header = 0;
      std::memcpy(&header, &block[o], 2);
      const size_t len = header >> kNameLenShift, bytes = (header & 1) ? len * 2 : len;
      if (!len || o + 2 + bytes > block.size()) break;
      if (!(header & 1)) {
        const auto [from, to] = wanted.equal_range(hash(&block[o + 2], len));
        for (auto it = from; it != to; ++it) {
          Name& name = out[it->second];
          const char* text = texts[it->second];
          if (!name.none() || std::strlen(text) != len || _strnicmp(text, &block[o + 2], len) != 0) continue;
          name.id = b << kNameBlockBits | static_cast<uint32_t>(o / kNameStride);
          ++found;
        }
      }
      o += (2 + bytes + kNameStride - 1) & ~static_cast<size_t>(kNameStride - 1);
    }
  }
  return found;
}

// --- objects --------------------------------------------------------------------------------
int object_count() { return g_objects ? val<int32_t>(g_objects + kArrayNum) : 0; }

Addr object_at(int index) {
  if (index < 0 || index >= object_count()) return 0;
  const Addr chunk = mem::read_ptr(mem::read_ptr(g_objects + kArrayChunks) + static_cast<Addr>(index / kChunkItems) * 8);
  const Addr o = chunk ? mem::read_ptr(chunk + static_cast<Addr>(index % kChunkItems) * kItemSize) : 0;
  uint32_t flags = 0;
  return o && get(o + kObjFlags, &flags) && !(flags & kFlagsGone) ? o : 0;
}

bool alive(Addr object) {
  int32_t index = -1;
  return object && get(object + kObjIndex, &index) && object_at(index) == object;
}

Addr class_of(Addr object) { return object ? mem::read_ptr(object + kObjClass) : 0; }
Addr outer_of(Addr object) { return object ? mem::read_ptr(object + kObjOuter) : 0; }
Name name_of(Addr object) { return object ? val<Name>(object + kObjName) : Name{}; }
bool is_default(Addr object) { return object && (val<uint32_t>(object + kObjFlags) & kFlagDefaults) != 0; }

bool derives(Addr cls, Addr base) {
  for (int depth = 0; cls && base && depth < 64; ++depth) {
    if (cls == base) return true;
    cls = mem::read_ptr(cls + kStructSuper);
  }
  return false;
}

bool is_a(Addr object, Addr cls) { return derives(class_of(object), cls); }

namespace {

struct Head {  // an object's first bytes
  uint64_t table;
  uint32_t flags;
  int32_t index;
  uint64_t cls;
  Name name;
  uint64_t outer;
};
static_assert(sizeof(Head) == 0x28 && offsetof(Head, cls) == kObjClass && offsetof(Head, name) == kObjName &&
              offsetof(Head, outer) == kObjOuter);

// Every object there is, in one walk; the visitor returns false to end it.
template <typename Visit>
void each_object(Visit&& visit) {
  const int count = object_count();
  const Addr chunks = mem::read_ptr(g_objects + kArrayChunks);
  constexpr int kStep = 512;
  std::vector<uint8_t> items(static_cast<size_t>(kStep) * kItemSize);
  for (int i = 0; i < count; i += kStep) {
    const Addr chunk = mem::read_ptr(chunks + static_cast<Addr>(i / kChunkItems) * 8);
    if (!chunk || !mem::copy_from(items.data(), chunk + static_cast<Addr>(i % kChunkItems) * kItemSize, items.size())) continue;
    for (int k = 0; k < kStep && i + k < count; ++k) {
      Addr o = 0;
      std::memcpy(&o, &items[static_cast<size_t>(k) * kItemSize], 8);
      Head h;
      if (!mem::plausible(o) || !get(o, &h) || h.index != i + k || (h.flags & kFlagsGone)) continue;
      if (!visit(o, h)) return;
    }
  }
}

}  // namespace

int find_objects(const Wanted* list, int n) {
  // The names first (each path's package and object), then the objects that carry them.
  std::vector<std::string> parts(static_cast<size_t>(n) * 2);
  std::vector<const char*> texts(parts.size());
  std::vector<Name> names(parts.size());
  int found = 0;
  for (int i = 0; i < n; ++i) {
    *list[i].out = 0;
    const char* dot = std::strrchr(list[i].path, '.');
    if (!dot) continue;
    parts[i * 2].assign(list[i].path, dot);
    parts[i * 2 + 1] = dot + 1;
  }
  for (size_t i = 0; i < parts.size(); ++i) texts[i] = parts[i].c_str();
  find_names(texts.data(), names.data(), static_cast<int>(texts.size()));
  std::unordered_multimap<uint32_t, int> wanted;
  for (int i = 0; i < n; ++i)
    if (!names[i * 2].none() && !names[i * 2 + 1].none()) wanted.emplace(names[i * 2 + 1].id, i);
  each_object([&](Addr o, const Head& h) {
    if (h.name.number) return true;
    const auto [from, to] = wanted.equal_range(h.name.id);
    for (auto it = from; it != to; ++it) {
      const Wanted& w = list[it->second];
      if (*w.out || !h.outer || name_of(h.outer) != names[it->second * 2] || outer_of(h.outer)) continue;
      *w.out = o;
      ++found;
    }
    return found < n;
  });
  return found;
}

Addr first_instance(Addr cls, Addr outer) {
  Addr found = 0;
  Addr last_no = 0;  // most neighbours share a class
  each_object([&](Addr o, const Head& h) {
    if ((h.flags & kFlagDefaults) || h.cls == last_no || (outer && h.outer != outer)) return true;
    if (derives(h.cls, cls)) {
      found = o;
      return false;
    }
    last_no = h.cls;
    return true;
  });
  return found;
}

// --- reflection ------------------------------------------------------------------------------
Prop prop_at(Addr field) {
  Prop p;
  if (!field) return p;
  p.kind = kind_of(field);
  p.dim = val<int32_t>(field + kPropDim);
  p.size = val<int32_t>(field + kPropSize);
  p.flags = val<uint64_t>(field + kPropFlags);
  p.offset = val<int32_t>(field + kPropOffset);
  switch (p.kind) {
    case Kind::Bool: {
      const uint32_t b = val<uint32_t>(field + kPropType);  // field size, byte, its mask, the field's mask
      p.byte = static_cast<uint8_t>(b >> 8);
      p.mask = static_cast<uint8_t>(b >> 24);
      break;
    }
    case Kind::Struct:
    case Kind::Object:
      p.type = mem::read_ptr(field + kPropType);
      break;
    case Kind::Array:
      p.inner = mem::read_ptr(field + kPropValue);  // (after its allocator's flags)
      break;
    case Kind::Set:
      p.inner = mem::read_ptr(field + kPropType);
      break;
    case Kind::Map:
      p.inner = mem::read_ptr(field + kPropType);
      p.value = mem::read_ptr(field + kPropValue);
      break;
    default:
      break;
  }
  return p;
}

Prop find_prop(Addr strukt, const char* name) {
  for (int depth = 0; strukt && depth < 64; ++depth) {
    Addr f = mem::read_ptr(strukt + kStructProps);
    for (int i = 0; f && i < 8192; ++i) {
      if (name_is(val<Name>(f + kPropName), name)) return prop_at(f);
      f = mem::read_ptr(f + kPropNext);
    }
    strukt = mem::read_ptr(strukt + kStructSuper);
  }
  return Prop{};
}

int struct_size(Addr strukt) { return strukt ? val<int32_t>(strukt + kStructSize) : 0; }

bool field(Addr cls, const char* name, Kind kind, int* offset) {
  const Prop p = find_prop(cls, name);
  *offset = -1;
  if (p.kind == kind && p.offset >= 0) {
    *offset = p.offset;
    return true;
  }
  char owner[96];
  name_text(name_of(cls), owner, sizeof(owner));
  logf("ERROR: ue: %s has %s %s", owner, p.ok() ? "another kind of" : "no", name);
  return false;
}

bool set_view(Addr at, const Prop& prop, SetView* out) {
  *out = SetView{};
  if (prop.kind != Kind::Set && prop.kind != Kind::Map) return false;
  const Prop key = prop_at(prop.inner);
  if (key.size <= 0) return false;
  int size = key.size;
  // An element's alignment is its largest part's: 8 for whatever holds a pointer
  // or a 64-bit number, 4 for the rest the game keeps in its sets (names are two
  // 32-bit numbers).
  auto align_of = [](const Prop& p) {
    switch (p.kind) {
      case Kind::Bool:
      case Kind::Byte:
      case Kind::Int:
      case Kind::Float:
      case Kind::Name:
      case Kind::Enum:
        return 4;
      case Kind::Struct: {
        char name[64];
        name_text(name_of(p.type), name, sizeof(name));
        return same_text(name, "GameplayTag") || same_text(name, "Guid") ? 4 : 8;
      }
      default:
        return 8;
    }
  };
  int align = align_of(key);
  if (prop.kind == Kind::Map) {
    const Prop value = prop_at(prop.value);
    if (value.size <= 0) return false;
    out->value_at = value.offset;  // a map's value carries its place in the pair
    size = value.offset + value.size;
    align = std::max(align, align_of(value));
  }
  size = (size + 3) & ~3;  // then the next element's place and the bucket's, 4 bytes each
  out->stride = (size + 8 + align - 1) / align * align;
  Array a;
  if (!get(at, &a) || a.num < 0 || a.num > 1000000) return false;
  out->data = a.data;
  out->num = a.num;
  // Which places are in use: up to 128 bits in the container itself, more on the heap.
  const Addr heap = mem::read_ptr(at + 0x20);
  out->bits = heap ? heap : at + 0x10;
  return a.num == 0 || mem::plausible(a.data);
}

Addr set_element(const SetView& v, int i) {
  if (i < 0 || i >= v.num) return 0;
  const uint32_t word = val<uint32_t>(v.bits + static_cast<Addr>(i / 32) * 4);
  return (word >> (i % 32)) & 1 ? v.data + static_cast<Addr>(i) * v.stride : 0;
}

// --- values -----------------------------------------------------------------------------------
bool read_string(Addr at, char* out, size_t size) {
  if (!size) return false;
  out[0] = '\0';
  Array a;
  if (!get(at, &a) || a.num < 0 || a.num > 65536) return false;
  if (a.num <= 1) return true;
  std::vector<wchar_t> w(static_cast<size_t>(a.num));
  if (!mem::copy_from(w.data(), a.data, w.size() * sizeof(wchar_t))) return false;
  w.back() = L'\0';
  return WideCharToMultiByte(CP_UTF8, 0, w.data(), -1, out, static_cast<int>(size), nullptr, nullptr) > 0;
}

bool read_bool(Addr object, const Prop& p) {
  return object && p.ok() && (val<uint8_t>(object + p.offset + p.byte) & p.mask) != 0;
}

// --- calls --------------------------------------------------------------------------------------
bool find_function(Function* f, Addr cls, Addr defaults) {
  f->fn = 0;
  for (Addr c = cls; c && !f->fn; c = mem::read_ptr(c + kStructSuper)) {
    Addr child = mem::read_ptr(c + kStructChildren);
    for (int i = 0; child && i < 8192; ++i) {
      if (name_is(name_of(child), f->name)) {
        f->fn = child;
        break;
      }
      child = mem::read_ptr(child + kFieldNext);
    }
  }
  f->home = cls;
  f->defaults = defaults;
  f->size = f->fn ? val<uint16_t>(f->fn + kFnParamSize) : 0;
  return f->fn && f->size <= kMaxParams;
}

bool is_static(const Function& f) { return f.fn && (val<uint32_t>(f.fn + kFnFlags) & kFnStatic) != 0; }

void Args::put(const char* name, const void* v, size_t n) {
  const Prop p = find_prop(f_.fn, name);
  if (!p.ok() || !(p.flags & kPropParm) || static_cast<size_t>(p.size) * static_cast<size_t>(p.dim) != n ||
      static_cast<size_t>(p.offset) + n > static_cast<size_t>(f_.size)) {
    why_ = name;
    return;
  }
  std::memcpy(params_ + p.offset, v, n);
}

bool Args::get(const char* name, void* v, size_t n) const {
  const Prop p = find_prop(f_.fn, name);
  if (!called_ || !p.ok() || !(p.flags & kPropParm) || static_cast<size_t>(p.size) * static_cast<size_t>(p.dim) != n ||
      static_cast<size_t>(p.offset) + n > sizeof(params_))
    return false;
  std::memcpy(v, params_ + p.offset, n);
  return true;
}

bool Args::call(Addr object) {
  if (!object && is_static(f_)) object = f_.defaults;
  const char* problem = !f_.fn              ? "the function is not there"
                        : why_[0]           ? "a parameter is not what the mod knows"
                        : !dispatch::in_tick() ? "not the game's thread"
                        : !alive(object) || !alive(f_.fn) ? "its object is gone"
                        : !is_a(object, f_.home) ? "its object is another kind"
                                                 : nullptr;
  const Addr table = problem ? 0 : mem::read_ptr(object);
  const Addr event = table ? mem::read_ptr(table + static_cast<Addr>(g_event_slot) * 8) : 0;
  if (!problem && !event) problem = "its object has no way in";
  if (problem) {
    static int logged = 0;
    if (logged++ < 40)
      logf("ERROR: ue: %s.%s not called: %s%s%s", f_.cls, f_.name, problem, why_[0] ? ": " : "", why_);
    return false;
  }
  using ProcessEventFn = void(__attribute__((ms_abi)) *)(Addr, Addr, void*);
  watch_call(f_.cls, f_.name);
  reinterpret_cast<ProcessEventFn>(event)(object, f_.fn, params_);
  watch_call(nullptr, nullptr);
  called_ = true;
  return true;
}

}  // namespace hrcc::ue
