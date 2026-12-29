#include "user/debug/value_formatters.h"

#include <algorithm>
#include <stdio.h>
#include <string.h>

namespace FeatherOS::Debug
{

namespace
{

using Kind = TypeInfo::Kind;

constexpr size_t TreePayload = 32;
constexpr size_t HashPayload = 16;
constexpr int ClimbLimit = 128;
constexpr size_t MaximumClassPreview = 4;
// Offset of the context descriptor pointer in a Swift class's metadata (no Objective-C fields).
constexpr uint64_t ClassDescription = 40;

enum class Plan
{
    None,
    Sequence,
    Single,
    Tree,
    Hash,
    Object,
};

struct Described
{
    Plan plan = Plan::None;
    LibraryValue value;
    std::string name;
    uint64_t head = 0;
    uint64_t node_type = 0;
    uint64_t left = 0;
    uint64_t right = 0;
    uint64_t parent = 0;
    bool relative = false;
};

std::string Hex(uint64_t value)
{
    char text[24];
    snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(value));
    return text;
}

const Member* Find(const TypeInfo& type, const char* name)
{
    for (const Member& member : type.members)
    {
        if (member.name == name)
        {
            return &member;
        }
    }
    return nullptr;
}

uint64_t Load(const uint8_t* data, size_t size, uint64_t offset, size_t width = 8)
{
    uint64_t value = 0;
    if (offset < size)
    {
        memcpy(&value, data + offset, std::min<size_t>(width, size - offset));
    }
    return value;
}

bool ReadWord(const Scope& scope, uint64_t address, uint64_t* value)
{
    *value = 0;
    return address != 0 && scope.context->ReadMemory(address, value, 8);
}

std::string BaseName(const std::string& name)
{
    return name.substr(0, name.find('<'));
}

const TypeInfo* StructOf(const Scope& scope, uint64_t type)
{
    const TypeInfo* stripped = scope.dwarf->Strip(type);
    return stripped != nullptr && stripped->kind == Kind::Struct ? stripped : nullptr;
}

uint64_t PointeeOf(const Scope& scope, uint64_t pointer_type)
{
    const TypeInfo* pointer = scope.dwarf->Strip(pointer_type);
    return pointer != nullptr && pointer->kind == Kind::Pointer ? pointer->target : 0;
}

Described Invalid()
{
    Described described;
    described.value.summary = "<invalid>";
    return described;
}

Described DescribeVector(const Scope& scope, const TypeInfo& type, const uint8_t* data, size_t size)
{
    const Member* begin = Find(type, "m_begin");
    const Member* end = Find(type, "m_end");
    if (begin == nullptr || end == nullptr)
    {
        return {};
    }
    const uint64_t element = PointeeOf(scope, begin->type);
    const uint64_t stride = scope.dwarf->SizeOf(element);
    const uint64_t first = Load(data, size, begin->offset);
    const uint64_t last = Load(data, size, end->offset);
    if (element == 0 || stride == 0 || last < first || (last - first) % stride != 0 ||
        (last - first) / stride > MaximumLibraryElements)
    {
        return Invalid();
    }
    Described described;
    described.plan = Plan::Sequence;
    described.value.count = static_cast<size_t>((last - first) / stride);
    described.value.summary = "size=" + std::to_string(described.value.count);
    described.value.element_type = element;
    described.value.element_address = first;
    described.value.element_stride = stride;
    return described;
}

Described DescribeUnique(const Scope& scope, const TypeInfo& type, const uint8_t* data, size_t size)
{
    const Member* pointer = Find(type, "m_pointer");
    if (pointer == nullptr)
    {
        return {};
    }
    const uint64_t address = Load(data, size, pointer->offset);
    Described described;
    described.value.summary = address == 0 ? "nullptr" : Hex(address);
    const uint64_t target = PointeeOf(scope, pointer->type);
    if (address != 0 && target != 0 && scope.dwarf->SizeOf(target) != 0)
    {
        described.plan = Plan::Single;
        described.name = "*";
        described.value.count = 1;
        described.head = address;
        described.node_type = target;
    }
    return described;
}

Described DescribeShared(const Scope& scope, const TypeInfo& type, const uint8_t* data, size_t size)
{
    const Member* pointer = Find(type, "m_pointer");
    const Member* count = Find(type, "m_count");
    if (pointer == nullptr || count == nullptr)
    {
        return {};
    }
    const uint64_t address = Load(data, size, pointer->offset);
    const uint64_t control = Load(data, size, count->offset);
    Described described;
    if (address == 0)
    {
        described.value.summary = "nullptr";
        return described;
    }
    uint64_t owners = 0;
    described.value.summary = Hex(address);
    if (ReadWord(scope, control + 8, &owners) && owners < (1ULL << 32))
    {
        described.value.summary = "use_count=" + std::to_string(owners) + ", " + Hex(address);
    }
    const uint64_t target = PointeeOf(scope, pointer->type);
    if (target != 0 && scope.dwarf->SizeOf(target) != 0)
    {
        described.plan = Plan::Single;
        described.name = "*";
        described.value.count = 1;
        described.head = address;
        described.node_type = target;
    }
    return described;
}

Described DescribeOptional(const Scope& scope, const TypeInfo& type, const uint8_t* data,
                           size_t size)
{
    const Member* engaged = Find(type, "m_engaged");
    const Member* payload = nullptr;
    for (const Member& member : type.members)
    {
        if (member.name.empty())
        {
            payload = &member;
            break;
        }
    }
    if (engaged == nullptr || payload == nullptr || type.template_args.empty())
    {
        return {};
    }
    Described described;
    if (Load(data, size, engaged->offset, 1) == 0)
    {
        described.value.summary = "nullopt";
        return described;
    }
    const uint64_t target = type.template_args[0];
    if (scope.dwarf->SizeOf(target) == 0 || payload->offset + scope.dwarf->SizeOf(target) > size)
    {
        return Invalid();
    }
    described.plan = Plan::Single;
    described.name = "value";
    described.value.summary = "engaged";
    described.value.count = 1;
    described.node_type = target;
    described.head = payload->offset;
    described.relative = true;
    described.value.element_type = target;
    described.value.payload_inside = true;
    described.value.payload_offset = payload->offset;
    return described;
}

Described DescribeNodes(const Scope& scope, const TypeInfo& type, const uint8_t* data, size_t size)
{
    const Member* tree = Find(type, "m_tree");
    const Member* table = Find(type, "m_table");
    const Member* container = tree != nullptr ? tree : table;
    if (container == nullptr)
    {
        return {};
    }
    const TypeInfo* inner = StructOf(scope, container->type);
    const Member* count = inner != nullptr ? Find(*inner, "m_size") : nullptr;
    if (inner == nullptr || count == nullptr || inner->template_args.empty())
    {
        return {};
    }
    const uint64_t total = Load(data, size, container->offset + count->offset);
    if (total > MaximumLibraryElements)
    {
        return Invalid();
    }
    Described described;
    described.value.count = static_cast<size_t>(total);
    described.value.summary = "size=" + std::to_string(total);
    described.node_type = inner->template_args[0];
    if (total == 0 || scope.dwarf->SizeOf(described.node_type) == 0)
    {
        return described;
    }
    if (tree != nullptr)
    {
        const Member* header = Find(*inner, "m_header");
        const TypeInfo* base = header != nullptr ? StructOf(scope, header->type) : nullptr;
        const Member* left = base != nullptr ? Find(*base, "left") : nullptr;
        const Member* right = base != nullptr ? Find(*base, "right") : nullptr;
        const Member* parent = base != nullptr ? Find(*base, "parent") : nullptr;
        if (left == nullptr || right == nullptr || parent == nullptr)
        {
            return {};
        }
        described.plan = Plan::Tree;
        described.head = Load(data, size, container->offset + header->offset + left->offset);
        described.left = left->offset;
        described.right = right->offset;
        described.parent = parent->offset;
    }
    else
    {
        const Member* before = Find(*inner, "m_before_begin");
        if (before == nullptr)
        {
            return {};
        }
        described.plan = Plan::Hash;
        described.head = Load(data, size, container->offset + before->offset);
    }
    return described;
}

// Swift: DWARF names a type by its mangled name and gives its size, but no fields, so the standard
// library types are decoded from their layout and everything else is reported as unsupported.
enum class SwiftKind
{
    Other,
    Integer,
    Unsigned,
    Float,
    Bool,
    String,
    Optional,
    Array,
    Dictionary,
    Set,
    Tuple,
    Closure,
    Protocol,
};

struct SwiftType
{
    SwiftKind kind = SwiftKind::Other;
    const TypeInfo* info = nullptr;
    char nominal = 0;
};

const std::string& Mangled(const TypeInfo& type)
{
    return type.linkage.empty() ? type.name : type.linkage;
}

bool IsSwiftName(const TypeInfo& type)
{
    return Mangled(type).rfind("$s", 0) == 0 ||
           (type.name.empty() && type.members.size() == 1 && type.members[0].name.empty());
}

SwiftType ClassifySwift(const Scope& scope, const TypeInfo& type)
{
    SwiftType result;
    result.info = &type;
    if (type.name.empty() && type.members.size() == 1 && type.members[0].offset == 0)
    {
        const TypeInfo* inner = StructOf(scope, type.members[0].type);
        if (inner == nullptr || Mangled(*inner).rfind("$s", 0) != 0)
        {
            return result;
        }
        result.info = inner;
    }
    const std::string& link = Mangled(*result.info);
    if (link.rfind("$s", 0) != 0 || link.size() < 4 || link.back() != 'D')
    {
        return result;
    }
    const std::string core = link.substr(2, link.size() - 3);
    result.nominal = core.empty() ? 0 : core.back();
    if (core == "Si" || core == "s4Int8V" || core == "s5Int16V" || core == "s5Int32V" ||
        core == "s5Int64V")
    {
        result.kind = SwiftKind::Integer;
    }
    else if (core == "Su" || core == "s5UInt8V" || core == "s6UInt16V" || core == "s6UInt32V" ||
             core == "s6UInt64V")
    {
        result.kind = SwiftKind::Unsigned;
    }
    else if (core == "Sd" || core == "Sf")
    {
        result.kind = SwiftKind::Float;
    }
    else if (core == "Sb")
    {
        result.kind = SwiftKind::Bool;
    }
    else if (core == "SS")
    {
        result.kind = SwiftKind::String;
    }
    else if (core.size() > 2 && core.compare(core.size() - 2, 2, "Sg") == 0)
    {
        result.kind = SwiftKind::Optional;
    }
    else if (core.rfind("Say", 0) == 0)
    {
        result.kind = SwiftKind::Array;
    }
    else if (core.rfind("SDy", 0) == 0)
    {
        result.kind = SwiftKind::Dictionary;
    }
    else if (core.rfind("Shy", 0) == 0)
    {
        result.kind = SwiftKind::Set;
    }
    else if (core.back() == 't' && core.find('_') != std::string::npos)
    {
        result.kind = SwiftKind::Tuple;
    }
    else if (core.find("Ieg") != std::string::npos || core.find("Iegy") != std::string::npos)
    {
        result.kind = SwiftKind::Closure;
    }
    else if (core.size() > 1 && core.compare(core.size() - 2, 2, "_p") == 0)
    {
        result.kind = SwiftKind::Protocol;
    }
    return result;
}

std::string Quote(const std::string& text, bool truncated)
{
    std::string out = "\"";
    for (const char letter : text)
    {
        const unsigned char code = static_cast<unsigned char>(letter);
        if (letter == '"' || letter == '\\')
        {
            out += '\\';
            out += letter;
        }
        else if (letter == '\n')
        {
            out += "\\n";
        }
        else if (code < 0x20 || code == 0x7f)
        {
            char escape[8];
            snprintf(escape, sizeof(escape), "\\x%02x", code);
            out += escape;
        }
        else
        {
            out += letter;
        }
    }
    return out + (truncated ? "\"..." : "\"");
}

constexpr size_t MaximumSwiftString = 200;
constexpr uint64_t SwiftNativeBias = 32;
constexpr uint64_t SwiftAddressMask = 0x0FFFFFFFFFFFFFFFULL;
constexpr uint64_t SwiftCountMask = 0x0000FFFFFFFFFFFFULL;

// Swift 6 String on 64-bit: (countAndFlags, object); the top nibble of the object selects the form.
std::string SwiftString(const Scope& scope, const uint8_t* data, size_t size)
{
    if (size < 16)
    {
        return "<invalid>";
    }
    const uint64_t flags = Load(data, size, 0);
    const uint64_t object = Load(data, size, 8);
    const uint64_t nibble = object >> 60;
    std::string text;
    if ((nibble & 0x2) != 0)
    {
        const size_t count = static_cast<size_t>((object >> 56) & 0x0F);
        if (count > 15)
        {
            return "<invalid>";
        }
        text.assign(reinterpret_cast<const char*>(data), count <= 8 ? count : 8);
        if (count > 8)
        {
            text.append(reinterpret_cast<const char*>(data + 8), count - 8);
        }
        return Quote(text, false);
    }
    if ((nibble & 0x1) != 0)
    {
        return "unsupported: foreign String";
    }
    const uint64_t length = flags & SwiftCountMask;
    const size_t shown = static_cast<size_t>(std::min<uint64_t>(length, MaximumSwiftString));
    text.resize(shown);
    if (shown != 0 && !scope.context->ReadMemory((object & SwiftAddressMask) + SwiftNativeBias,
                                                 text.data(), shown))
    {
        return "<invalid>";
    }
    return Quote(text, length > shown);
}

uint64_t SwiftSizeOf(const Scope& scope, uint64_t type)
{
    const TypeInfo* stripped = scope.dwarf->Strip(type);
    return stripped == nullptr ? 0 : scope.dwarf->SizeOf(type);
}

uint64_t SwiftStride(uint64_t size)
{
    uint64_t align = 1;
    while (align < 8 && align * 2 <= size)
    {
        align *= 2;
    }
    return (size + align - 1) / align * align;
}

std::string DescribeClosure(const Scope& scope, const uint8_t* data, size_t size)
{
    const uint64_t function = Load(data, size, 0);
    std::string symbol = scope.context != nullptr ? scope.context->Describe(function) : "";
    return "closure {fn " + (symbol.empty() ? Hex(function) : symbol) + ", context " +
           Hex(Load(data, size, 8)) + "}";
}

Described DescribeSwiftOptional(const Scope& scope, const SwiftType& swift, const uint8_t* data,
                                size_t size)
{
    if (swift.info->template_args.empty() && size == 16 &&
        Mangled(*swift.info).find("Ieg") != std::string::npos)
    {
        Described closure;
        closure.value.summary =
            Load(data, size, 0) == 0 ? "nil" : "some {" + DescribeClosure(scope, data, size) + "}";
        return closure;
    }
    if (swift.info->template_args.empty())
    {
        Described unknown;
        unknown.value.summary = "unsupported: Optional of a closure, tuple or existential";
        return unknown;
    }
    const uint64_t payload_type = swift.info->template_args[0];
    const uint64_t payload = SwiftSizeOf(scope, payload_type);
    const SwiftType inner = [&]
    {
        const TypeInfo* stripped = StructOf(scope, payload_type);
        return stripped != nullptr ? ClassifySwift(scope, *stripped) : SwiftType{};
    }();
    if (inner.kind == SwiftKind::Closure && size == 16)
    {
        Described closure;
        closure.value.summary =
            Load(data, size, 0) == 0 ? "nil" : "some {" + DescribeClosure(scope, data, size) + "}";
        return closure;
    }
    bool none = false;
    if (payload == 0 || payload > size)
    {
        Described unknown;
        unknown.value.summary = "unsupported: Optional of " +
                                (inner.info != nullptr ? inner.info->name : std::string("a type"));
        return unknown;
    }
    if (size == payload + 1)
    {
        const uint64_t tag = Load(data, size, payload, 1);
        if (tag > 1)
        {
            return Invalid();
        }
        none = tag == 1;
    }
    else if (size == payload &&
             (inner.kind == SwiftKind::Array || inner.kind == SwiftKind::Dictionary ||
              inner.kind == SwiftKind::Set || inner.nominal == 'C'))
    {
        none = Load(data, size, 0) == 0;
    }
    else if (size == payload && inner.kind == SwiftKind::String)
    {
        none = Load(data, size, 8) == 0;
    }
    else
    {
        Described described;
        described.value.summary = "unsupported: Optional of " +
                                  (inner.info != nullptr ? inner.info->name : std::string("type"));
        return described;
    }
    Described described;
    if (none)
    {
        described.value.summary = "nil";
        return described;
    }
    described.plan = Plan::Single;
    described.name = "value";
    described.value.summary = "some";
    described.value.count = 1;
    described.node_type = payload_type;
    described.head = 0;
    described.relative = true;
    described.value.element_type = payload_type;
    described.value.payload_inside = true;
    return described;
}

Described DescribeSwiftBuffer(const Scope& scope, const SwiftType& swift, const uint8_t* data,
                              size_t size)
{
    const uint64_t buffer = Load(data, size, 0);
    uint64_t count = 0;
    if (buffer != 0 && !ReadWord(scope, buffer + 16, &count))
    {
        return Invalid();
    }
    if (count > MaximumLibraryElements)
    {
        return Invalid();
    }
    Described described;
    if (swift.kind == SwiftKind::Array)
    {
        const uint64_t element =
            swift.info->template_args.empty() ? 0 : swift.info->template_args[0];
        const uint64_t stride = element != 0 ? SwiftStride(SwiftSizeOf(scope, element)) : 0;
        described.value.summary = "count=" + std::to_string(count);
        if (count != 0 && stride != 0)
        {
            described.plan = Plan::Sequence;
            described.value.count = static_cast<size_t>(count);
            described.value.element_type = element;
            described.value.element_address = buffer + SwiftNativeBias;
            described.value.element_stride = stride;
        }
        return described;
    }
    described.value.summary = "count=" + std::to_string(count) + " (unsupported: " +
                              (swift.kind == SwiftKind::Set ? "Set" : "Dictionary") + " entries)";
    return described;
}

Described DescribeSwiftEnum(const Scope& scope, const TypeInfo& info, const uint8_t* data,
                            size_t size)
{
    Described described;
    const std::vector<SwiftCase>& cases = info.cases;
    size_t payload_case = cases.size();
    for (size_t index = 0; index < cases.size(); ++index)
    {
        if (cases[index].payload != 0)
        {
            payload_case = index;
        }
    }
    if (payload_case == cases.size())
    {
        const uint64_t tag = size == 0 ? 0 : Load(data, size, 0, std::min<size_t>(size, 2));
        if (tag >= cases.size())
        {
            return Invalid();
        }
        described.value.summary = cases[tag].name;
        return described;
    }
    const uint64_t payload_type = cases[payload_case].payload;
    const uint64_t payload = SwiftSizeOf(scope, payload_type);
    const TypeInfo* stripped = StructOf(scope, payload_type);
    const SwiftType inner = stripped != nullptr ? ClassifySwift(scope, *stripped) : SwiftType{};
    const uint64_t empties = cases.size() - 1;
    bool has_payload = true;
    uint64_t empty = 0;
    if (cases.size() == 1)
    {
        has_payload = true;
    }
    else if (size == payload + 1)
    {
        const uint64_t tag = Load(data, size, payload, 1);
        if (tag > 1)
        {
            return Invalid();
        }
        has_payload = tag == 0;
        empty = Load(data, size, 0, std::min<size_t>(payload, 8));
    }
    else if (size == payload && payload == 8 &&
             (inner.kind == SwiftKind::Array || inner.kind == SwiftKind::Dictionary ||
              inner.kind == SwiftKind::Set || inner.nominal == 'C'))
    {
        empty = Load(data, size, 0);
        has_payload = empty >= empties;
    }
    else if (size == payload && payload == 1 && inner.kind == SwiftKind::Bool)
    {
        const uint64_t raw = Load(data, size, 0, 1);
        has_payload = raw < 2;
        empty = raw >= 2 ? raw - 2 : 0;
    }
    else
    {
        described.value.summary = "unsupported: enum payload";
        return described;
    }
    if (!has_payload)
    {
        if (empty >= empties)
        {
            return Invalid();
        }
        size_t seen = 0;
        for (size_t index = 0; index < cases.size(); ++index)
        {
            if (index != payload_case && seen++ == empty)
            {
                described.value.summary = cases[index].name;
                return described;
            }
        }
        return Invalid();
    }
    described.plan = Plan::Single;
    described.name = "value";
    described.value.summary = cases[payload_case].name;
    described.value.count = 1;
    described.node_type = payload_type;
    described.relative = true;
    described.value.element_type = payload_type;
    described.value.payload_inside = true;
    return described;
}

uint64_t DynamicObject(const Scope& scope, uint64_t static_object, uint64_t pointer,
                       std::string* name)
{
    uint64_t isa = 0;
    uint64_t description = 0;
    if (pointer != 0 && scope.context != nullptr && ReadWord(scope, pointer, &isa) && isa != 0 &&
        ReadWord(scope, isa + ClassDescription, &description) && description >= scope.base)
    {
        std::string dynamic_name;
        const uint64_t dynamic =
            scope.dwarf->SwiftDynamicClass(description - scope.base, &dynamic_name);
        if (dynamic != 0)
        {
            if (name != nullptr)
            {
                *name = dynamic_name;
            }
            return dynamic;
        }
    }
    return static_object;
}

Described DescribeSwiftClass(const Scope& scope, const TypeInfo& info, const uint8_t* data,
                             size_t size)
{
    Described described;
    const uint64_t pointer = Load(data, size, 0);
    std::string name = info.name;
    const uint64_t object_id = DynamicObject(scope, info.object, pointer, &name);
    const TypeInfo* object = scope.dwarf->Type(object_id);
    if (object == nullptr || !object->issue.empty())
    {
        described.value.summary = object == nullptr ? "<invalid>" : object->issue;
        return described;
    }
    described.value.summary = name + " " + Hex(pointer);
    if (pointer != 0 && !object->members.empty())
    {
        described.plan = Plan::Object;
        described.node_type = object_id;
        described.head = pointer;
        described.value.count = object->members.size();
        const size_t shown = std::min(object->members.size(), MaximumClassPreview);
        for (size_t index = 0; index < shown; ++index)
        {
            const Member& member = object->members[index];
            described.value.fields.push_back({member.name, member.type, pointer + member.offset});
        }
        described.value.more_fields = object->members.size() > shown;
    }
    return described;
}

Described DescribeSwift(const Scope& scope, const TypeInfo& type, const uint8_t* data, size_t size)
{
    const SwiftType swift = ClassifySwift(scope, type);
    Described described;
    switch (swift.kind)
    {
    case SwiftKind::Integer:
    case SwiftKind::Unsigned:
    {
        const size_t width = std::min<size_t>(size, 8);
        const uint64_t raw = Load(data, size, 0, width);
        if (swift.kind == SwiftKind::Integer && width != 0 && width < 8 &&
            (raw >> (width * 8 - 1)) != 0)
        {
            described.value.summary =
                std::to_string(static_cast<int64_t>(raw | (~0ULL << (width * 8))));
        }
        else if (swift.kind == SwiftKind::Integer)
        {
            described.value.summary = std::to_string(static_cast<int64_t>(raw));
        }
        else
        {
            described.value.summary = std::to_string(raw);
        }
        return described;
    }
    case SwiftKind::Float:
    {
        char text[40];
        if (size == 4)
        {
            float number;
            memcpy(&number, data, 4);
            snprintf(text, sizeof(text), "%.9g", static_cast<double>(number));
        }
        else if (size == 8)
        {
            double number;
            memcpy(&number, data, 8);
            snprintf(text, sizeof(text), "%.17g", number);
        }
        else
        {
            return Invalid();
        }
        described.value.summary = text;
        return described;
    }
    case SwiftKind::Bool:
        described.value.summary = Load(data, size, 0, 1) == 0 ? "false" : "true";
        return described;
    case SwiftKind::String:
        described.value.summary = SwiftString(scope, data, size);
        return described;
    case SwiftKind::Optional:
        return DescribeSwiftOptional(scope, swift, data, size);
    case SwiftKind::Array:
    case SwiftKind::Dictionary:
    case SwiftKind::Set:
        return DescribeSwiftBuffer(scope, swift, data, size);
    case SwiftKind::Tuple:
        if (!swift.info->members.empty())
        {
            return {};
        }
        described.value.summary =
            swift.info->issue.empty() ? "unsupported: tuple" : swift.info->issue;
        return described;
    case SwiftKind::Closure:
        described.value.summary =
            size == 16 ? DescribeClosure(scope, data, size) : "unsupported: closure";
        return described;
    case SwiftKind::Protocol:
        described.value.summary = "unsupported: existential";
        return described;
    case SwiftKind::Other:
        break;
    }
    if (Mangled(*swift.info).rfind("$s", 0) != 0 || !swift.info->members.empty())
    {
        return {};
    }
    if (swift.info->object != 0)
    {
        return DescribeSwiftClass(scope, *swift.info, data, size);
    }
    if (swift.info->swift_enum)
    {
        return DescribeSwiftEnum(scope, *swift.info, data, size);
    }
    if (!swift.info->issue.empty())
    {
        described.value.summary = swift.info->issue;
        return described;
    }
    const char* what = swift.nominal == 'C'   ? "class"
                       : swift.nominal == 'O' ? "enum"
                       : swift.nominal == 'V' ? "struct"
                                              : "type";
    described.value.summary = std::string("unsupported: Swift ") + what + " " + swift.info->name;
    return described;
}

bool KnownName(const std::string& name)
{
    for (const char* known :
         {"vector", "unique_ptr", "shared_ptr", "weak_ptr", "optional", "map", "multimap", "set",
          "multiset", "unordered_map", "unordered_multimap", "unordered_set", "unordered_multiset"})
    {
        if (name == known)
        {
            return true;
        }
    }
    return false;
}

Described Describe(const Scope& scope, const TypeInfo& type, const uint8_t* data, size_t size)
{
    if (IsSwiftName(type))
    {
        return DescribeSwift(scope, type, data, size);
    }
    const std::string name = BaseName(type.name);
    if (name == "vector")
    {
        return DescribeVector(scope, type, data, size);
    }
    if (name == "unique_ptr")
    {
        return DescribeUnique(scope, type, data, size);
    }
    if (name == "shared_ptr" || name == "weak_ptr")
    {
        return DescribeShared(scope, type, data, size);
    }
    if (name == "optional")
    {
        return DescribeOptional(scope, type, data, size);
    }
    if (name == "map" || name == "multimap" || name == "set" || name == "multiset" ||
        name == "unordered_map" || name == "unordered_multimap" || name == "unordered_set" ||
        name == "unordered_multiset")
    {
        return DescribeNodes(scope, type, data, size);
    }
    return {};
}

bool TreeNext(const Scope& scope, const Described& described, uint64_t* node)
{
    uint64_t child = 0;
    if (!ReadWord(scope, *node + described.right, &child))
    {
        return false;
    }
    if (child != 0)
    {
        *node = child;
        for (int step = 0; step < ClimbLimit; ++step)
        {
            if (!ReadWord(scope, *node + described.left, &child))
            {
                return false;
            }
            if (child == 0 || child == *node)
            {
                return true;
            }
            *node = child;
        }
        return false;
    }
    uint64_t parent = 0;
    if (!ReadWord(scope, *node + described.parent, &parent))
    {
        return false;
    }
    for (int step = 0; step < ClimbLimit; ++step)
    {
        uint64_t sibling = 0;
        if (parent == 0 || !ReadWord(scope, parent + described.right, &sibling))
        {
            return false;
        }
        if (sibling != *node)
        {
            *node = parent;
            return true;
        }
        *node = parent;
        if (!ReadWord(scope, parent + described.parent, &parent))
        {
            return false;
        }
    }
    return false;
}

} // namespace

uint64_t SwiftObjectType(const Scope& scope, uint64_t static_object, uint64_t pointer)
{
    return DynamicObject(scope, static_object, pointer, nullptr);
}

bool IsLibraryType(const TypeInfo& type)
{
    return type.kind == Kind::Struct && (KnownName(BaseName(type.name)) || IsSwiftName(type));
}

bool FormatLibraryValue(const Scope& scope, uint64_t, const TypeInfo& type, const uint8_t* data,
                        size_t size, LibraryValue* out)
{
    if (type.kind != Kind::Struct)
    {
        return false;
    }
    const Described described = Describe(scope, type, data, size);
    if (described.value.summary.empty())
    {
        return false;
    }
    *out = described.value;
    return true;
}

bool LibraryChildAt(const Scope& scope, uint64_t, const TypeInfo& type, const uint8_t* data,
                    size_t size, uint64_t address, size_t index, LibraryChild* child)
{
    const Described described = Describe(scope, type, data, size);
    if (index >= described.value.count)
    {
        return false;
    }
    child->name = "[" + std::to_string(index) + "]";
    switch (described.plan)
    {
    case Plan::Sequence:
        child->type = described.value.element_type;
        child->address = described.value.element_address + index * described.value.element_stride;
        return true;
    case Plan::Single:
        child->name = described.name;
        child->type = described.node_type;
        child->address = described.relative ? address + described.head : described.head;
        return !described.relative || address != 0;
    case Plan::Tree:
    {
        if (index >= MaximumLibraryWalk)
        {
            return false;
        }
        uint64_t node = described.head;
        for (size_t step = 0; step < index; ++step)
        {
            if (node == 0 || !TreeNext(scope, described, &node))
            {
                return false;
            }
        }
        child->type = described.node_type;
        child->address = node + TreePayload;
        return node != 0;
    }
    case Plan::Hash:
    {
        if (index >= MaximumLibraryWalk)
        {
            return false;
        }
        uint64_t node = described.head;
        for (size_t step = 0; step < index; ++step)
        {
            if (node == 0 || !ReadWord(scope, node, &node))
            {
                return false;
            }
        }
        child->type = described.node_type;
        child->address = node + HashPayload;
        return node != 0;
    }
    case Plan::Object:
    {
        const TypeInfo* object = scope.dwarf->Type(described.node_type);
        if (object == nullptr || index >= object->members.size())
        {
            return false;
        }
        const Member& member = object->members[index];
        child->name = member.name;
        child->type = member.type;
        child->address = described.head + member.offset;
        return true;
    }
    case Plan::None:
        return false;
    }
    return false;
}

} // namespace FeatherOS::Debug
