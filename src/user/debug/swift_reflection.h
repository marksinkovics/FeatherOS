#ifndef FEATHEROS_USER_DEBUG_SWIFT_REFLECTION_H
#define FEATHEROS_USER_DEBUG_SWIFT_REFLECTION_H

#include <map>
#include <stddef.h>
#include <stdint.h>
#include <string>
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
        uint64_t object = 0;
    };
    struct Parser;

    void Index(const DwarfInfo& dwarf);
    std::string CoreOf(const DwarfInfo& dwarf, uint64_t context, int depth) const;
    Nominal& Context(const DwarfInfo& dwarf, uint64_t context);
    void Apply(const DwarfInfo& dwarf, const Nominal& nominal, TypeInfo* type) const;
    void LayOutStruct(const DwarfInfo& dwarf, Nominal* nominal, uint64_t fields);
    void LayOutEnum(const DwarfInfo& dwarf, Nominal* nominal, uint64_t fields);
    bool LayOutObject(const DwarfInfo& dwarf, const std::string& core, std::vector<Field>* members,
                      uint64_t* size, std::string* issue);
    Resolved FromMangled(const DwarfInfo& dwarf, uint64_t address);
    Resolved Single(const DwarfInfo& dwarf, Parser* parser, int depth);
    Resolved Sequence(const DwarfInfo& dwarf, Parser* parser, int depth);
    Resolved Atom(const DwarfInfo& dwarf, Parser* parser, int depth);
    Resolved Generic(const DwarfInfo& dwarf, Parser* parser, int depth, int arguments,
                     const char* kind);
    Resolved Wrap(const DwarfInfo& dwarf, const Resolved& payload);
    Resolved Builtin(const DwarfInfo& dwarf, const std::string& text);
    uint64_t Add(const DwarfInfo& dwarf, TypeInfo type, std::string* issue);
    bool ApplyTuple(const DwarfInfo& dwarf, const std::string& core, TypeInfo* type);

    bool indexed_ = false;
    // Core mangled name ("7module5NameV") to context descriptor, and context to FieldDescriptor.
    std::map<std::string, uint64_t> contexts_;
    std::map<uint64_t, uint64_t> descriptors_;
    std::map<uint64_t, Nominal> nominals_;
    std::map<std::string, Resolved> shells_;
    std::map<uint64_t, std::string> objects_;
    Nominal cycle_;
    size_t types_ = 0;
};

} // namespace FeatherOS::Debug

#endif
