#ifndef FEATHEROS_USER_DEBUG_DWARF_H
#define FEATHEROS_USER_DEBUG_DWARF_H

#include <map>
#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>

#include "user/debug/swift_reflection.h"

namespace FeatherOS::Debug
{

constexpr uint64_t TypeInt = 1;
constexpr uint64_t TypeLong = 2;
constexpr uint64_t TypeChar = 3;
constexpr uint64_t TypeDouble = 4;

struct LineInfo
{
    uint64_t begin;
    uint64_t end;
    uint32_t file;
    uint32_t line;
    bool statement;
    bool prologue_end;
};

struct LineLocation
{
    uint64_t address;
    uint32_t file;
    uint32_t line;
};

struct Function
{
    std::string name;
    uint64_t low;
    uint64_t high;
    std::vector<uint8_t> frame_base;
    uint64_t die;
};

struct Variable
{
    std::string name;
    uint64_t type;
    std::vector<uint8_t> location;
    bool parameter;
    uint32_t depth;
    // File index for FilePath; 0 and line 0 when the debug information does not say.
    uint32_t decl_file = 0;
    uint32_t decl_line = 0;
};

struct Member
{
    std::string name;
    uint64_t type;
    uint64_t offset;
    uint32_t bit_size;
    uint32_t bit_offset;
    // An inherited base class; name is the class name.
    bool base = false;
};

struct Enumerator
{
    std::string name;
    int64_t value;
};

struct TypeInfo
{
    enum class Kind
    {
        Void,
        Base,
        Pointer,
        Reference,
        Struct,
        Array,
        Typedef,
        Qualifier,
        Enum,
        Function,
        PointerToMember,
        Unknown,
    };
    Kind kind = Kind::Unknown;
    std::string name;
    uint64_t size = 0;
    uint8_t encoding = 0;
    // Pointee, element, aliased or underlying type; 0 is void.
    uint64_t target = 0;
    bool is_union = false;
    bool rvalue = false;
    // DW_AT_linkage_name: the mangled name that identifies a Swift type.
    std::string linkage;
    // Template type arguments in order (DW_TAG_template_type_parameter).
    std::vector<uint64_t> template_args;
    // For a qualifier: "const" or "volatile".
    std::string qualifier;
    std::vector<Member> members;
    std::vector<uint64_t> dimensions;
    std::vector<Enumerator> enumerators;
    // Swift reflection: the cases of an enum, the object layout struct of a class (members at
    // their offsets from the object start), and why the type cannot be shown ("" when it can).
    std::vector<SwiftCase> cases;
    bool swift_enum = false;
    // A multi-payload enum: the tag is `swift_tag_bytes` bytes at `swift_tag_offset`.
    uint32_t swift_tag_offset = 0;
    uint8_t swift_tag_bytes = 0;
    // A multi-payload enum whose tag lives in spare bits of the payload: the spare bits common to
    // every payload (one byte per byte of the payload area), the tag's width, and how many bits of
    // the remaining payload bits number the no-payload cases.
    std::vector<uint8_t> swift_spare;
    uint8_t swift_tag_bits = 0;
    uint8_t swift_case_bits = 0;
    uint64_t object = 0;
    std::string issue;
    // An object layout whose members are read from the reflection data on first use.
    bool lazy = false;
};

// The size of a Swift standard library scalar by linkage name, for the types whose DIE has none;
// 0 when the name is not one of them.
uint64_t SwiftScalarSize(const std::string& linkage);

constexpr uint8_t EncodingBoolean = 2;
constexpr uint8_t EncodingFloat = 4;
constexpr uint8_t EncodingSigned = 5;
constexpr uint8_t EncodingSignedChar = 6;
constexpr uint8_t EncodingUnsigned = 7;
constexpr uint8_t EncodingUnsignedChar = 8;
constexpr uint8_t EncodingUtf = 0x10;

// The debug information of an ELF64 little-endian file built with -g, DWARF 4 or 5: line tables,
// functions, variables, types and the call frame address rules of .eh_frame. Addresses are
// link-time addresses.
class DwarfInfo
{
public:
    // False when the file has no usable .debug_info and .debug_line.
    bool Load(std::vector<uint8_t> image);

    bool Loaded() const
    {
        return !rows_.empty();
    }
    size_t FunctionCount() const
    {
        return functions_.size();
    }

    // The line table row that covers pc; end is the address of the next row.
    bool LookupLine(uint64_t pc, LineInfo* info) const;
    // Like LookupLine, but widened over the neighbouring rows of the same file and line.
    bool LineRange(uint64_t pc, LineInfo* info) const;
    // The first statement row of a file and line, or of the next line that has code.
    bool FindLine(const std::string& file, uint32_t line, LineLocation* location) const;
    // The statement rows of a file (same matching as FindLine): their number and line range.
    size_t FileRows(const std::string& file, uint32_t* first, uint32_t* last) const;
    size_t RowCount() const
    {
        return rows_.size();
    }
    const std::string& FilePath(uint32_t file) const;
    static std::string BaseName(const std::string& path);

    const Function* FunctionAt(uint64_t pc) const;
    const Function* FindFunction(const std::string& name) const;
    // Parameters first, then the locals of the blocks that contain pc, innermost first.
    std::vector<Variable> Variables(const Function& function, uint64_t pc) const;
    const Variable* FindGlobal(const std::string& name) const;

    const TypeInfo* Type(uint64_t id) const;
    uint64_t PointerTo(uint64_t target) const;
    // An array of `dimensions` elements of `element`, for a row of a multi-dimensional array.
    uint64_t ArrayOf(uint64_t element, std::vector<uint64_t> dimensions) const;
    // Registers a type that has no DIE (Swift reflection builds these) and returns its id.
    uint64_t AddType(TypeInfo type) const;
    // The object layout of the Swift class whose context descriptor sits at a link-time address.
    uint64_t SwiftDynamicClass(uint64_t descriptor, std::string* name) const;
    bool SwiftGenericShape(uint64_t descriptor, uint32_t* parameters, uint32_t* offset) const;
    uint64_t SwiftDynamicGeneric(uint64_t descriptor, const std::vector<uint64_t>& arguments,
                                 std::string* name) const;
    uint64_t SwiftContext(const std::string& core) const;
    // The type for a nominal type's context descriptor (link-time address); 0 with `issue` set.
    uint64_t SwiftTypeOfDescriptor(uint64_t descriptor, std::string* issue) const;
    // The bytes of the image at a link-time address of an allocated section; null when the range
    // does not lie inside one section.
    const uint8_t* ImageAt(uint64_t address, uint64_t size) const;
    // The type with typedefs and qualifiers removed.
    const TypeInfo* Strip(uint64_t id) const;
    uint64_t SizeOf(uint64_t id) const;

    // The pointer stored at an address of the image; a slot the linker left to a RELATIVE
    // relocation (a PIE) reads as that relocation's addend.
    bool ImageWord(uint64_t address, uint64_t* value) const;
    static bool RelativeAddend(const uint8_t* table, size_t size, uint64_t address,
                               uint64_t* value);

    // The canonical frame address at pc is register + offset, with a DWARF register number.
    bool FrameRule(uint64_t pc, uint32_t* reg, int64_t* offset) const;

private:
    friend class SwiftReflection;
    struct Section
    {
        const uint8_t* data = nullptr;
        size_t size = 0;
        uint64_t address = 0;
    };
    struct AbbrevAttribute
    {
        uint16_t name;
        uint16_t form;
        int64_t implicit;
    };
    struct Abbrev
    {
        uint32_t tag = 0;
        bool children = false;
        bool valid = false;
        std::vector<AbbrevAttribute> attributes;
    };
    struct Unit
    {
        uint64_t offset;
        uint64_t end;
        uint64_t first;
        uint16_t version;
        uint8_t address_size;
        size_t abbrevs;
        uint64_t string_base;
        uint64_t address_base;
        std::string comp_dir;
    };
    struct Value
    {
        uint64_t number = 0;
        const uint8_t* block = nullptr;
        uint64_t length = 0;
        const char* text = nullptr;
        uint16_t form = 0;
        bool present = false;
    };
    struct Attribute
    {
        uint16_t name;
        Value value;
    };
    struct Die
    {
        uint64_t offset = 0;
        uint32_t tag = 0;
        bool children = false;
        std::vector<Attribute> attributes;
        const Value* Get(uint16_t name) const;
    };
    struct Reader;
    struct Row
    {
        uint64_t address;
        uint32_t file;
        uint32_t line;
        bool statement;
        bool prologue_end;
        bool end;
    };
    struct Global
    {
        Variable variable;
    };
    struct CieRecord
    {
        uint64_t code_alignment;
        int64_t data_alignment;
        uint8_t pointer_encoding;
        bool augmented;
        const uint8_t* instructions;
        const uint8_t* end;
    };
    struct FdeRecord
    {
        uint64_t begin;
        uint64_t end;
        size_t cie;
        const uint8_t* instructions;
        const uint8_t* stop;
    };

    bool LoadUnits();
    bool ReadUnitHeader(Reader* reader, Unit* unit);
    bool LoadAbbrevs(uint64_t offset, size_t* index);
    bool ReadDie(const Unit& unit, Reader* reader, Die* die) const;
    bool ReadValue(const Unit& unit, Reader* reader, uint16_t form, int64_t implicit,
                   Value* value) const;
    bool ReadDieAt(uint64_t offset, Die* die, const Unit** unit = nullptr) const;
    const Unit* UnitAt(uint64_t offset) const;
    std::string NameOf(const Die& die, int depth = 0) const;
    bool ReadLineProgram(const Unit& unit, uint64_t offset, const std::string& name);
    void RecordFunction(const Die& die);
    void RecordGlobal(const Unit& unit, const Die& die);
    void Declaration(const Unit& unit, const Die& die, Variable* variable) const;
    std::vector<uint8_t> ResolveLocation(const Unit& unit, const Value& value) const;
    void CollectVariables(const Unit& unit, Reader* reader, uint64_t pc, uint32_t depth,
                          std::vector<Variable>* out) const;
    bool SkipChildren(const Unit& unit, Reader* reader) const;
    bool ParseType(uint64_t id, TypeInfo* type) const;
    void LoadFrames() const;
    void ParseFrames(const Section& section, bool eh) const;

    std::vector<uint8_t> image_;
    Section info_;
    Section abbrev_;
    Section str_;
    Section line_;
    Section line_str_;
    Section eh_frame_;
    Section debug_frame_;
    Section str_offsets_;
    Section addr_;
    std::vector<Unit> units_;
    std::vector<std::vector<Abbrev>> abbrev_tables_;
    std::map<uint64_t, size_t> abbrev_offsets_;
    std::map<uint64_t, size_t> unit_files_;
    std::vector<Row> rows_;
    std::vector<std::string> files_;
    std::vector<Function> functions_;
    std::vector<Global> globals_;
    mutable std::map<uint64_t, TypeInfo> types_;
    mutable uint64_t next_synthetic_ = 1ULL << 62;
    mutable std::map<uint64_t, uint64_t> pointers_;
    std::vector<Section> allocated_;
    Section swift_fields_;
    Section swift_mpenum_;
    Section swift_protocols_;
    Section relocations_;
    mutable SwiftReflection swift_;
    mutable bool frames_loaded_ = false;
    mutable std::vector<CieRecord> cies_;
    mutable std::vector<FdeRecord> fdes_;
};

} // namespace FeatherOS::Debug

#endif
