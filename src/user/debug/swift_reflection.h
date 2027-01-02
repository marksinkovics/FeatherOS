#ifndef FEATHEROS_USER_DEBUG_SWIFT_REFLECTION_H
#define FEATHEROS_USER_DEBUG_SWIFT_REFLECTION_H

#include <map>
#include <stddef.h>
#include <stdint.h>
#include <string>
#include <utility>
#include <vector>

namespace FeatherOS::Debug
{

class DwarfInfo;
struct TypeInfo;

struct SwiftCase
{
    std::string name;
    // Type id of the associated value; 0 for a case without one.
    uint64_t payload = 0;
    // The payload is a heap box (an `indirect` case); the enum holds one reference to it.
    bool indirect = false;
};

// Field, enum case and class layout of Swift types, read from the binary's reflection sections
// (swift5_fieldmd, swift5_typeref, swift5_reflstr). DWARF names a Swift type but lists no fields.
// Every read is bounded and validated: corrupt data gives an `issue` string, never a crash.
class SwiftReflection
{
public:
    void Reset();
    // Adds the fields, cases or object layout of a nominal type named by its DWARF linkage name.
    void Complete(const DwarfInfo& dwarf, TypeInfo* type);
    // Reads the members of a class's object layout (TypeInfo::lazy).
    void FillObject(const DwarfInfo& dwarf, uint64_t id, TypeInfo* type);
    // The object layout of the non-generic class whose context descriptor is at the link-time
    // address `descriptor`, or 0; `name` receives the class name.
    uint64_t DynamicClass(const DwarfInfo& dwarf, uint64_t descriptor, std::string* name);
    // The context descriptor of a nominal type by its core mangled name, or 0.
    uint64_t ContextOf(const DwarfInfo& dwarf, const std::string& core);
    // The type (a class is its reference type) of the non-generic nominal type or standard
    // library scalar whose context descriptor is at the link-time address `descriptor`, or 0 with
    // `issue` set.
    uint64_t TypeOfDescriptor(const DwarfInfo& dwarf, uint64_t descriptor, std::string* issue);
    // A generic class's type parameter count and the word offset of its generic arguments in the
    // metadata.
    bool GenericShape(const DwarfInfo& dwarf, uint64_t descriptor, uint32_t* parameters,
                      uint32_t* offset);
    // The object layout of a generic class instantiated with the types of `arguments`' descriptors.
    uint64_t DynamicGeneric(const DwarfInfo& dwarf, uint64_t descriptor,
                            const std::vector<uint64_t>& arguments, std::string* name);

private:
    struct Field
    {
        std::string name;
        uint64_t type = 0;
        uint64_t offset = 0;
    };
    struct Resolved
    {
        uint64_t id = 0;
        uint64_t size = 0;
        uint64_t align = 1;
        bool inhabitants = false;
        // Every bit of every byte is a value bit: no spare bits, so an enum puts its tag elsewhere.
        bool dense = false;
        std::string text;
        std::string issue;
    };
    struct Nominal
    {
        enum class State
        {
            Fresh,
            Busy,
            Done,
        };
        State state = State::Fresh;
        char letter = 0;
        std::string core;
        std::string name;
        uint64_t descriptor = 0;
        Resolved self;
        std::vector<Field> fields;
        std::vector<SwiftCase> cases;
        std::vector<Resolved> args;
        uint64_t object = 0;
        uint32_t tag_offset = 0;
        uint8_t tag_bytes = 0;
        std::vector<uint8_t> spare;
        uint8_t tag_bits = 0;
        uint8_t case_bits = 0;
    };
    struct ObjectKey
    {
        uint64_t context = 0;
        std::vector<Resolved> args;
    };
    // The payload type of an `indirect` case, resolved when first used: it usually contains the
    // enum itself, which is still being laid out.
    struct BoxKey
    {
        uint64_t type_at = 0;
        std::vector<Resolved> args;
    };
    struct Parser;

    Resolved OfDescriptor(const DwarfInfo& dwarf, uint64_t descriptor);

    void Index(const DwarfInfo& dwarf);
    std::string CoreOf(const DwarfInfo& dwarf, uint64_t context, int depth) const;
    Nominal& Context(const DwarfInfo& dwarf, uint64_t context, const std::vector<Resolved>& args);
    void Apply(const DwarfInfo& dwarf, const Nominal& nominal, TypeInfo* type) const;
    void LayOutStruct(const DwarfInfo& dwarf, Nominal* nominal, uint64_t fields);
    void LayOutEnum(const DwarfInfo& dwarf, Nominal* nominal, uint64_t fields);
    // The spare bits common to the payloads of a multi-payload enum, from its swift5_mpenum
    // record: `found` is false without a record, and `mask` stays empty when the record says the
    // enum has none.
    bool SpareBits(const DwarfInfo& dwarf, const std::string& core, uint64_t area,
                   std::vector<uint8_t>* mask, bool* found);
    bool LayOutObject(const DwarfInfo& dwarf, const ObjectKey& key, std::vector<Field>* members,
                      uint64_t* size, std::string* issue);
    Resolved FromMangled(const DwarfInfo& dwarf, uint64_t address,
                         const std::vector<Resolved>& bindings);
    Resolved Single(const DwarfInfo& dwarf, Parser* parser, int depth);
    Resolved Sequence(const DwarfInfo& dwarf, Parser* parser, int depth, bool labels = true);
    bool Arguments(const DwarfInfo& dwarf, Parser* parser, int depth, std::vector<Resolved>* args,
                   std::string* issue);
    Resolved Instance(const DwarfInfo& dwarf, Parser* parser, int depth, uint64_t context);
    Resolved Named(const DwarfInfo& dwarf, Parser* parser, int depth);
    Resolved Atom(const DwarfInfo& dwarf, Parser* parser, int depth);
    Resolved Generic(const DwarfInfo& dwarf, Parser* parser, int depth, int arguments,
                     const char* kind);
    Resolved Opaque(const DwarfInfo& dwarf, const std::string& text, uint64_t size);
    Resolved Existential(const DwarfInfo& dwarf, uint64_t protocol);
    Resolved Wrap(const DwarfInfo& dwarf, const Resolved& payload);
    Resolved Collection(const DwarfInfo& dwarf, const char* kind,
                        const std::vector<Resolved>& args);
    Resolved Builtin(const DwarfInfo& dwarf, const std::string& text);
    Resolved Weak(const DwarfInfo& dwarf, const Resolved& referent);
    uint64_t Add(const DwarfInfo& dwarf, TypeInfo type, std::string* issue);
    bool ApplyTuple(const DwarfInfo& dwarf, const std::string& core, TypeInfo* type);

    bool indexed_ = false;
    // Core mangled name ("7module5NameV") to context descriptor, and context to FieldDescriptor.
    std::map<std::string, uint64_t> contexts_;
    std::map<uint64_t, uint64_t> descriptors_;
    std::map<std::string, uint64_t> mpenums_;
    std::map<std::string, uint64_t> protocols_;
    std::map<std::pair<uint64_t, std::string>, Nominal> nominals_;
    std::map<std::string, Resolved> shells_;
    std::map<uint64_t, ObjectKey> objects_;
    std::map<uint64_t, BoxKey> boxes_;
    Nominal cycle_;
    size_t types_ = 0;
};

} // namespace FeatherOS::Debug

#endif
