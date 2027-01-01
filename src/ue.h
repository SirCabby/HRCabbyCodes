#pragma once

#include <cstddef>
#include <cstdint>

// The engine (Unreal 5.6), as far as the mod knows it: the table of names, the
// array of objects, and the reflection data that says what every class, struct
// and function of the game's looks like. Nothing here holds an address or an
// offset of the game's own: the two globals are found by what they hold
// (init()), and every class, field, function and parameter by its name. What the
// mod does know is how the engine lays out its own bookkeeping - the constants in
// ue.cpp -, and a self-check compares that with things that never change (Vector
// is X, Y, Z ...) before anything is used. Should it fail - the game moved to
// another engine version - the mod says so and leaves the game alone.
//
// Reads are guarded copies (mem.h): they work from any thread, and a wrong guess
// is a false, not a crash. Calls are for the tick alone (dispatch.h).
namespace hrcc::ue {

using Addr = uintptr_t;  // an object, a class, a function ... of the game's; 0: none

struct Name {  // FName, as it lies in the game's memory
  uint32_t id = 0, number = 0;
  bool operator==(const Name&) const = default;
  bool none() const { return !id && !number; }
};

struct Array {  // TArray, as it lies in the game's memory
  Addr data = 0;
  int32_t num = 0, max = 0;
};

// --- start-up (the mod's thread) -------------------------------------------------
bool init();         // looks for the engine; true once it is found and checked
bool ready();
bool unsupported();  // it is there, but not laid out the way the mod knows
const char* status();

// --- names -----------------------------------------------------------------------
// A name's text as the engine shows it ("Item_Scope", "PC_Default_C_2"); false,
// and "?", for none.
bool name_text(Name n, char* out, size_t size);
bool name_is(Name n, const char* text);  // (case aside, as the engine compares them)
// The names with these texts, those that exist: one walk of the whole table for
// all of them (~20 ms), so asked rarely. Returns how many were found.
int find_names(const char* const* texts, Name* out, int n);

// --- objects --------------------------------------------------------------------
int object_count();
Addr object_at(int index);  // 0 for a free place or an object being destroyed
bool alive(Addr object);    // it is still in the array, and not being destroyed
Addr class_of(Addr object);
Addr outer_of(Addr object);
Name name_of(Addr object);
bool is_a(Addr object, Addr cls);        // its class is `cls` or derives from it
bool derives(Addr cls, Addr base);
bool is_default(Addr object);            // a class's default object, or a part of one

// Objects by their full name ("/Script/Project.ItemManager"), all in one walk of
// the array. Returns how many of them were found; one that is not stays 0.
struct Wanted {
  const char* path;
  Addr* out;
};
int find_objects(const Wanted* list, int n);
// The first object of a class (or of one derived from it) that is not a default
// object - and, given one, that belongs to `outer`. A walk of the array: for
// what is looked for once a game or once a level.
Addr first_instance(Addr cls, Addr outer = 0);

// --- reflection -----------------------------------------------------------------
enum class Kind : uint8_t { None, Bool, Byte, Int, Int64, Float, Double, Name, Str, Text, Object, SoftObject, Struct, Enum,
                            Array, Set, Map, Other };
struct Prop {
  int offset = -1;       // in the object, the struct or the parameters
  int size = 0;          // of one element
  int dim = 0;
  Kind kind = Kind::None;
  uint8_t byte = 0, mask = 0xFF;  // a bool's: the byte in it, and its bit
  uint64_t flags = 0;
  Addr type = 0;                  // a struct's ScriptStruct, an object's class
  Addr inner = 0, value = 0;      // an array's or a set's element, a map's key and value (FProperty, for prop_at)
  bool ok() const { return offset >= 0; }
};
Prop find_prop(Addr strukt, const char* name);  // its own or one it inherits
Prop prop_at(Addr field);                       // an FProperty as it is
int struct_size(Addr strukt);
// A field of a class, looked for by name and checked for what it is; false, with
// a line in the log, when it is not there or something else.
bool field(Addr cls, const char* name, Kind kind, int* offset);

// A set or a map as it lies in memory: the elements in use, one after another.
struct SetView {
  Addr data = 0;
  int num = 0;        // places, used or not
  int stride = 0;     // from one element to the next
  int value_at = 0;   // a map's value, from the element's start
  Addr bits = 0;      // which places are in use
};
bool set_view(Addr at, const Prop& prop, SetView* out);
Addr set_element(const SetView& v, int i);  // 0 for a place not in use

// --- values ----------------------------------------------------------------------
bool read_string(Addr at, char* out, size_t size);  // an FString, as UTF-8
bool read_bool(Addr object, const Prop& p);

// --- calls (the tick only) ---------------------------------------------------------
// One of the game's functions, found by its class and name once, with its
// parameters checked against those the mod gives and takes.
struct Function {
  const char* cls;   // "/Script/Project.ItemManager"
  const char* name;  // "AddItemInInventory"
  Addr fn = 0;
  Addr home = 0;      // its class: what a call's object has to be (an interface's function: set it to a class that has it)
  Addr defaults = 0;  // that class's default object: what a static function is called on
  int size = 0;       // its parameters, all together
};
constexpr int kMaxParams = 1024;
bool find_function(Function* f, Addr cls, Addr defaults);  // false when the class has none of that name
bool is_static(const Function& f);

class Args {
 public:
  explicit Args(const Function& f) : f_(f) {}
  // A parameter, by its name; a wrong name or size makes call() refuse.
  template <typename T>
  Args& in(const char* name, const T& v) {
    put(name, &v, sizeof(T));
    return *this;
  }
  template <typename T>
  T out(const char* name) const {
    T v{};
    get(name, &v, sizeof(T));
    return v;
  }
  bool call(Addr object = 0);  // on `object`, or - a static function - on its class's default object
  const char* why() const { return why_; }

 private:
  void put(const char* name, const void* v, size_t n);
  bool get(const char* name, void* v, size_t n) const;
  const Function& f_;
  const char* why_ = "";
  bool called_ = false;
  alignas(16) uint8_t params_[kMaxParams] = {};
};

}  // namespace hrcc::ue
