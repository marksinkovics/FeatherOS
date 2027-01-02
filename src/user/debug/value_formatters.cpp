#include "user/debug/value_formatters.h"

#include <algorithm>
#include <math.h>
#include <stdlib.h>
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
constexpr uint64_t SwiftBoxHeader = 16;
constexpr uint64_t SwiftStructMetadata = 0x200;
constexpr uint64_t SwiftEnumMetadata = 0x201;
constexpr uint64_t SwiftLastMetadataKind = 0x7ff;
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
    Buckets,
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
    uint64_t second_stride = 0;
    uint64_t key_type = 0;
    uint64_t key_stride = 0;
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

std::string FloatText(double number, bool single)
{
    if (isnan(number))
    {
        return signbit(number) ? "-nan" : "nan";
    }
    if (isinf(number))
    {
        return number < 0 ? "-inf" : "inf";
    }
    char text[40];
    for (int digits = single ? 6 : 15; digits <= (single ? 9 : 17); ++digits)
    {
        snprintf(text, sizeof(text), "%.*g", digits, number);
        const double back = strtod(text, nullptr);
        if (single ? static_cast<float>(back) == static_cast<float>(number) : back == number)
        {
            break;
        }
    }
    std::string out = text;
    if (out.find_first_of(".e") == std::string::npos)
    {
        out += ".0";
    }
    return out;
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
    Weak,
    Substring,
    Slice,
    Range,
    Character,
    Scalar,
    Result,
    StaticString,
    ObjectId,
    Pointer,
    RawPointer,
    Buffer,
};

struct SwiftType
{
    SwiftKind kind = SwiftKind::Other;
    const TypeInfo* info = nullptr;
    char nominal = 0;
    char form = 0;
    std::string core;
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

char RangeForm(const std::string& core)
{
    if (core.rfind("Sny", 0) == 0)
    {
        return 'h';
    }
    if (core.rfind("SNy", 0) == 0)
    {
        return 'c';
    }
    if (core.rfind("s16PartialRangeFromVy", 0) == 0)
    {
        return 'f';
    }
    if (core.rfind("s16PartialRangeUpToVy", 0) == 0)
    {
        return 'u';
    }
    return core.rfind("s19PartialRangeThroughVy", 0) == 0 ? 't' : 0;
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
    if (link.rfind("$s", 0) != 0 && result.info->members.empty())
    {
        if (link == "UnsafeRawPointer" || link == "UnsafeMutableRawPointer")
        {
            result.kind = SwiftKind::RawPointer;
        }
        else if (link == "UnsafePointer" || link == "UnsafeMutablePointer")
        {
            result.kind = SwiftKind::Pointer;
        }
        else if (link == "UnsafeBufferPointer" || link == "UnsafeMutableBufferPointer")
        {
            result.kind = SwiftKind::Buffer;
        }
        return result;
    }
    if (link.rfind("$s", 0) != 0 || link.size() < 4 || link.back() != 'D')
    {
        return result;
    }
    const std::string core = link.substr(2, link.size() - 3);
    result.nominal = core.empty() ? 0 : core.back();
    if (result.nominal == 'G' && result.info->object != 0)
    {
        result.nominal = 'C';
    }
    result.core = core;
    if (core.size() > 2 && core.compare(core.size() - 2, 2, "Xw") == 0)
    {
        result.kind = SwiftKind::Weak;
    }
    else if (core == "Si" || core == "s4Int8V" || core == "s5Int16V" || core == "s5Int32V" ||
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
    else if (core == "Ss")
    {
        result.kind = SwiftKind::Substring;
    }
    else if (core == "SJ")
    {
        result.kind = SwiftKind::Character;
    }
    else if (core == "s7UnicodeO6ScalarV")
    {
        result.kind = SwiftKind::Scalar;
    }
    else if (core == "s12StaticStringV")
    {
        result.kind = SwiftKind::StaticString;
    }
    else if (core == "SO")
    {
        result.kind = SwiftKind::ObjectId;
    }
    else if (core == "SV" || core == "Sv")
    {
        result.kind = SwiftKind::RawPointer;
    }
    else if (core.rfind("SPy", 0) == 0 || core.rfind("Spy", 0) == 0)
    {
        result.kind = SwiftKind::Pointer;
    }
    else if (core.rfind("SRy", 0) == 0 || core.rfind("Sry", 0) == 0)
    {
        result.kind = SwiftKind::Buffer;
    }
    else if (core.rfind("s10ArraySliceVy", 0) == 0)
    {
        result.kind = SwiftKind::Slice;
    }
    else if (core.rfind("s15ContiguousArrayVy", 0) == 0)
    {
        result.kind = SwiftKind::Array;
    }
    else if (core.rfind("s6ResultOy", 0) == 0)
    {
        result.kind = SwiftKind::Result;
    }
    else if (const char form = RangeForm(core); form != 0)
    {
        result.kind = SwiftKind::Range;
        result.form = form;
    }
    else if (core.rfind("Say", 0) == 0 ||
             (core.size() > 3 && core.compare(core.size() - 3, 3, "XSa") == 0))
    {
        result.kind = SwiftKind::Array;
    }
    else if (core.size() > 3 && core.compare(core.size() - 3, 3, "XSD") == 0)
    {
        result.kind = SwiftKind::Dictionary;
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
    else if ((core.size() > 1 && core.compare(core.size() - 2, 2, "_p") == 0) || core == "yp" ||
             core == "yXl" || core == "s9AnyObjecta")
    {
        result.kind = SwiftKind::Protocol;
        if (core == "s9AnyObjecta")
        {
            result.core = "yXl";
        }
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
constexpr size_t MaximumHashedPreview = 12;
constexpr uint64_t SwiftNativeBias = 32;
constexpr uint64_t SwiftAddressMask = 0x0FFFFFFFFFFFFFFFULL;
constexpr uint64_t SwiftCountMask = 0x0000FFFFFFFFFFFFULL;

enum class StringStatus
{
    Ok,
    Invalid,
    Foreign,
};

// Swift 6 String on 64-bit: (countAndFlags, object); the top nibble of the object selects the form.
// Reads the UTF-8 bytes [begin, end) (clamped to the string).
StringStatus ReadSwiftString(const Scope& scope, const uint8_t* data, size_t size, uint64_t begin,
                             uint64_t end, std::string* text, bool* truncated)
{
    *truncated = false;
    if (size < 16)
    {
        return StringStatus::Invalid;
    }
    const uint64_t flags = Load(data, size, 0);
    const uint64_t object = Load(data, size, 8);
    const uint64_t nibble = object >> 60;
    if ((nibble & 0x2) != 0)
    {
        const size_t count = static_cast<size_t>((object >> 56) & 0x0F);
        std::string whole(reinterpret_cast<const char*>(data), count <= 8 ? count : 8);
        if (count > 8)
        {
            whole.append(reinterpret_cast<const char*>(data + 8), count - 8);
        }
        end = std::min<uint64_t>(end, whole.size());
        if (begin > end)
        {
            return StringStatus::Invalid;
        }
        *text = whole.substr(static_cast<size_t>(begin), static_cast<size_t>(end - begin));
        return StringStatus::Ok;
    }
    if ((nibble & 0x1) != 0)
    {
        return StringStatus::Foreign;
    }
    end = std::min<uint64_t>(end, flags & SwiftCountMask);
    if (begin > end)
    {
        return StringStatus::Invalid;
    }
    const size_t shown = static_cast<size_t>(std::min<uint64_t>(end - begin, MaximumSwiftString));
    text->resize(shown);
    *truncated = end - begin > shown;
    if (shown != 0 &&
        !scope.context->ReadMemory((object & SwiftAddressMask) + SwiftNativeBias + begin,
                                   text->data(), shown))
    {
        return StringStatus::Invalid;
    }
    return StringStatus::Ok;
}

std::string SwiftString(const Scope& scope, const uint8_t* data, size_t size)
{
    std::string text;
    bool truncated = false;
    switch (ReadSwiftString(scope, data, size, 0, ~0ULL, &text, &truncated))
    {
    case StringStatus::Ok:
        return Quote(text, truncated);
    case StringStatus::Foreign:
        return "unsupported: foreign String";
    case StringStatus::Invalid:
        break;
    }
    return "<invalid>";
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

// "closure #N in module.function" for the mangled name of a closure in a global function or a
// type's method (`$s5hello3runyS2iFS2icfU_`); "" for anything else.
std::string ReadableClosure(const std::string& name)
{
    if (name.rfind("$s", 0) == 0 && name.size() > 4)
    {
        const std::string tail = name.substr(name.size() - 2);
        if (tail == "TA")
        {
            return "partial apply forwarder";
        }
        if (tail == "TR" || tail == "Tr")
        {
            return "reabstraction thunk";
        }
    }
    const size_t marker = name.find_last_of("Uu");
    const bool implicit = marker != std::string::npos && name[marker] == 'u';
    if (name.rfind("$s", 0) != 0 || marker == std::string::npos || marker < 3 ||
        name[marker - 1] != 'f' || name.back() != '_')
    {
        return "";
    }
    size_t index = 1;
    if (marker + 2 != name.size())
    {
        if (name.size() - marker > 6)
        {
            return "";
        }
        size_t number = 0;
        for (size_t at = marker + 1; at + 1 < name.size(); ++at)
        {
            if (name[at] < '0' || name[at] > '9')
            {
                return "";
            }
            number = number * 10 + static_cast<size_t>(name[at] - '0');
        }
        index = number + 2;
    }
    const std::string body = name.substr(2, marker - 3);
    std::string path;
    size_t at = 0;
    for (bool module = true; at < body.size() && body[at] >= '0' && body[at] <= '9'; module = false)
    {
        size_t length = 0;
        while (at < body.size() && body[at] >= '0' && body[at] <= '9' && length < 1000)
        {
            length = length * 10 + static_cast<size_t>(body[at++] - '0');
        }
        if (length == 0 || at + length > body.size())
        {
            return "";
        }
        path += (path.empty() ? "" : ".") + body.substr(at, length);
        at += length;
        if (module || at >= body.size() || (body[at] >= '0' && body[at] <= '9'))
        {
            continue;
        }
        if (body[at] == 'V' || body[at] == 'C' || body[at] == 'O')
        {
            ++at;
            continue;
        }
        const size_t end = body.find('F', at);
        if (end == std::string::npos)
        {
            return "";
        }
        at = end + 1;
    }
    return path.empty() ? ""
                        : std::string(implicit ? "implicit closure #" : "closure #") +
                              std::to_string(index) + " in " + path;
}

std::string DescribeClosure(const Scope& scope, const uint8_t* data, size_t size)
{
    const uint64_t function = Load(data, size, 0);
    std::string symbol = scope.context != nullptr ? scope.context->Describe(function) : "";
    if (symbol.size() > 2 && symbol.front() == '<' && symbol.back() == '>')
    {
        const size_t plus = symbol.find('+');
        const std::string name =
            symbol.substr(1, (plus == std::string::npos ? symbol.size() - 1 : plus) - 1);
        const std::string readable = ReadableClosure(name);
        if (!readable.empty())
        {
            symbol =
                "<" + readable +
                (plus == std::string::npos ? "" : symbol.substr(plus, symbol.size() - 1 - plus)) +
                ">";
        }
    }
    return "closure {fn " + (symbol.empty() ? Hex(function) : symbol) + ", context " +
           Hex(Load(data, size, 8)) + "}";
}

bool BitAt(const uint8_t* data, size_t size, size_t position)
{
    return position / 8 < size && ((data[position / 8] >> (position % 8)) & 1) != 0;
}

// Bit positions, lowest first, of the spare bits (`spare`) or of the other payload bits.
std::vector<size_t> BitPositions(const std::vector<uint8_t>& spare, bool want_spare)
{
    std::vector<size_t> positions;
    for (size_t position = 0; position < spare.size() * 8; ++position)
    {
        if (BitAt(spare.data(), spare.size(), position) == want_spare)
        {
            positions.push_back(position);
        }
    }
    return positions;
}

// The tag sits in the highest spare bits; its most significant bit is the highest of them.
std::vector<size_t> TagPositions(const TypeInfo& info)
{
    std::vector<size_t> spare = BitPositions(info.swift_spare, true);
    if (spare.size() > info.swift_tag_bits)
    {
        spare.erase(spare.begin(), spare.end() - info.swift_tag_bits);
    }
    return spare;
}

uint64_t GatherBits(const uint8_t* data, size_t size, const std::vector<size_t>& positions,
                    size_t limit)
{
    uint64_t value = 0;
    for (size_t index = 0; index < positions.size() && index < limit && index < 64; ++index)
    {
        value |= static_cast<uint64_t>(BitAt(data, size, positions[index])) << index;
    }
    return value;
}

bool IsExistentialCore(const std::string& core)
{
    return core == "yp" || core == "yXl" ||
           (core.size() > 2 && core.compare(core.size() - 2, 2, "_p") == 0);
}

// A nil existential has a zero object word (class bound: 8 to 24 bytes) or a zero metadata word.
bool ExistentialIsNil(const uint8_t* data, size_t size)
{
    return Load(data, size, size < 32 ? 0 : 24) == 0;
}

Described DescribeExistential(const Scope& scope, const SwiftType& swift, const uint8_t* data,
                              size_t size);

bool IsPlainEnum(const SwiftType& type)
{
    if (type.info == nullptr || !type.info->swift_enum || type.info->cases.empty() ||
        type.info->cases.size() > 200 || type.info->swift_tag_bytes != 0 ||
        !type.info->swift_spare.empty())
    {
        return false;
    }
    for (const SwiftCase& one : type.info->cases)
    {
        if (one.payload != 0)
        {
            return false;
        }
    }
    return true;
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
    if (swift.info->template_args.empty() && swift.core.size() > 2 &&
        IsExistentialCore(swift.core.substr(0, swift.core.size() - 2)))
    {
        if (ExistentialIsNil(data, size))
        {
            Described none;
            none.value.summary = "nil";
            return none;
        }
        SwiftType base = swift;
        base.core = swift.core.substr(0, swift.core.size() - 2);
        Described some = DescribeExistential(scope, base, data, size);
        some.value.summary = "some " + some.value.summary;
        return some;
    }
    if (swift.info->template_args.empty())
    {
        Described unknown;
        // The DIE of an optional of an optional of a class has no arguments; the word is enough.
        size_t layers = 0;
        std::string text = swift.core;
        while (text.size() > 2 && text.compare(text.size() - 2, 2, "Sg") == 0)
        {
            text.resize(text.size() - 2);
            ++layers;
        }
        if (size == 8 && layers > 0 && !text.empty() && text.back() == 'C')
        {
            const uint64_t word = Load(data, size, 0);
            const size_t wraps = word < layers ? layers - 1 - word : layers;
            char hex[24];
            snprintf(hex, sizeof hex, "0x%llx", static_cast<unsigned long long>(word));
            std::string shown = word < layers ? "nil" : hex;
            for (size_t wrap = 0; wrap < wraps; ++wrap)
            {
                shown.insert(0, "some {");
                shown += '}';
            }
            unknown.value.summary = shown;
            return unknown;
        }
        unknown.value.summary = "unsupported: Optional of a closure or tuple";
        return unknown;
    }
    const uint64_t payload_type = swift.info->template_args[0];
    const SwiftType inner = [&]
    {
        const TypeInfo* stripped = StructOf(scope, payload_type);
        return stripped != nullptr ? ClassifySwift(scope, *stripped) : SwiftType{};
    }();
    uint64_t payload = SwiftSizeOf(scope, payload_type);
    // A field of unsafe-pointer type is a plain DWARF-style pointer, not a library struct.
    const TypeInfo* payload_info = scope.dwarf->Strip(payload_type);
    const bool plain_pointer = payload_info != nullptr && payload_info->kind == Kind::Pointer;
    if (plain_pointer)
    {
        payload = 8;
    }
    else if (payload == 0 &&
             (inner.kind == SwiftKind::Pointer || inner.kind == SwiftKind::RawPointer))
    {
        payload = 8;
    }
    else if (payload == 0 && inner.kind == SwiftKind::Buffer)
    {
        payload = 16;
    }
    if (inner.kind == SwiftKind::Closure && size == 16)
    {
        Described closure;
        closure.value.summary =
            Load(data, size, 0) == 0 ? "nil" : "some {" + DescribeClosure(scope, data, size) + "}";
        return closure;
    }
    uint64_t layers = 0;
    SwiftType base = inner;
    while (base.kind == SwiftKind::Optional && base.info != nullptr && layers < 8)
    {
        const TypeInfo* deeper = base.info->template_args.empty()
                                     ? nullptr
                                     : StructOf(scope, base.info->template_args[0]);
        ++layers;
        if (deeper != nullptr)
        {
            base = ClassifySwift(scope, *deeper);
            continue;
        }
        // The payload has no DIE of its own: read its shape from the mangled name.
        const std::string text = base.core.substr(0, base.core.size() - 2);
        base = SwiftType{};
        base.nominal = text.empty() ? 0 : text.back();
        if (text.rfind("Say", 0) == 0 ||
            (text.size() > 3 && text.compare(text.size() - 3, 3, "XSa") == 0))
        {
            base.kind = SwiftKind::Array;
        }
        else if (text.rfind("SDy", 0) == 0 ||
                 (text.size() > 3 && text.compare(text.size() - 3, 3, "XSD") == 0))
        {
            base.kind = SwiftKind::Dictionary;
        }
        else if (text.size() > 2 && text.compare(text.size() - 2, 2, "Sg") == 0)
        {
            base.kind = SwiftKind::Optional;
            base.core = text;
            base.info = inner.info;
        }
    }
    if (payload == 0 && layers > 0 &&
        (base.kind == SwiftKind::Array || base.kind == SwiftKind::Dictionary ||
         base.kind == SwiftKind::Set || base.nominal == 'C'))
    {
        payload = 8;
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
              inner.kind == SwiftKind::Set || inner.kind == SwiftKind::Slice ||
              inner.kind == SwiftKind::Pointer || inner.kind == SwiftKind::RawPointer ||
              inner.kind == SwiftKind::Buffer || inner.kind == SwiftKind::ObjectId ||
              inner.nominal == 'C' || plain_pointer))
    {
        none = Load(data, size, 0) == 0;
    }
    else if (size == payload && (layers > 0 || IsPlainEnum(inner)) &&
             (base.nominal == 'C' || base.kind == SwiftKind::Array ||
              base.kind == SwiftKind::Dictionary || base.kind == SwiftKind::Set ||
              IsPlainEnum(base)))
    {
        // Each optional layer takes the next extra inhabitant: a reference word 0, 1, ... or the
        // byte values after the last case of a payload-free enum.
        const bool plain = IsPlainEnum(base);
        none = plain ? size == 1 && Load(data, size, 0, 1) == base.info->cases.size() + layers
                     : Load(data, size, 0) == layers;
    }
    else if (size == payload &&
             (inner.kind == SwiftKind::String || inner.kind == SwiftKind::Character))
    {
        none = Load(data, size, 8) == 0;
    }
    else if (size == payload && inner.kind == SwiftKind::Substring && size >= 32)
    {
        // The base String sits after the two indices; nil is its object word being 0.
        none = Load(data, size, 24) == 0;
    }
    else if (size == payload && inner.kind == SwiftKind::Protocol)
    {
        none = ExistentialIsNil(data, size);
    }
    else if (size == payload && inner.info != nullptr && !inner.info->swift_spare.empty() &&
             size >= inner.info->swift_spare.size())
    {
        const std::vector<size_t> spare = BitPositions(inner.info->swift_spare, true);
        none = GatherBits(data, size, spare, 64) ==
               (spare.size() >= 64 ? ~0ULL : (1ULL << spare.size()) - 1);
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
    const uint64_t element = swift.info->template_args.empty() ? 0 : swift.info->template_args[0];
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

Described DescribeSwift(const Scope& scope, const TypeInfo& type, const uint8_t* data, size_t size);

bool ScalarText(const Scope& scope, uint64_t type, const uint8_t* data, size_t size,
                std::string* text)
{
    const TypeInfo* info = StructOf(scope, type);
    if (info == nullptr || !IsSwiftName(*info))
    {
        return false;
    }
    switch (ClassifySwift(scope, *info).kind)
    {
    case SwiftKind::Integer:
    case SwiftKind::Unsigned:
    case SwiftKind::Float:
    case SwiftKind::Bool:
    case SwiftKind::String:
    case SwiftKind::Character:
    case SwiftKind::Scalar:
    case SwiftKind::ObjectId:
    case SwiftKind::RawPointer:
        break;
    default:
        return false;
    }
    const Described described = DescribeSwift(scope, *info, data, size);
    *text = described.value.summary;
    return described.plan == Plan::None && described.value.count == 0 && !text->empty();
}

constexpr uint64_t FullScanScale = 12;
// A larger table is read through its first buckets only: scanning every bitmap word of a
// million-entry table on each row would stall the debugger.
constexpr uint64_t ScannedBuckets = 1ULL << 16;
constexpr size_t MaximumLargeHashedChildren = 64;
constexpr size_t MaximumInlineBytes = 64;

bool OccupiedBuckets(const Scope& scope, uint64_t bitmap, uint64_t buckets, size_t limit,
                     std::vector<uint64_t>* found)
{
    for (uint64_t word = 0; word * 64 < buckets && found->size() < limit; ++word)
    {
        uint64_t bits = 0;
        if (!ReadWord(scope, bitmap + word * 8, &bits))
        {
            return false;
        }
        for (uint64_t bit = 0; bit < 64 && found->size() < limit; ++bit)
        {
            const uint64_t bucket = word * 64 + bit;
            if (bucket < buckets && ((bits >> bit) & 1) != 0)
            {
                found->push_back(bucket);
            }
        }
    }
    return true;
}

std::string KeyText(const Scope& scope, uint64_t type, uint64_t address)
{
    const uint64_t width = SwiftSizeOf(scope, type);
    uint8_t bytes[MaximumInlineBytes];
    std::string text;
    if (width == 0 || width > sizeof(bytes) || !scope.context->ReadMemory(address, bytes, width) ||
        !ScalarText(scope, type, bytes, width, &text))
    {
        return "";
    }
    return text;
}

// Native Set and Dictionary storage: count at 16, scale at 32, the keys at 48 (a Dictionary's
// values at 56) and the occupancy bitmap after the header.
Described DescribeSwiftHashed(const Scope& scope, const SwiftType& swift, const uint8_t* data,
                              size_t size)
{
    const bool dictionary = swift.kind == SwiftKind::Dictionary;
    const uint64_t buffer = Load(data, size, 0);
    Described described;
    described.value.summary = "count=0";
    if (buffer == 0)
    {
        return described;
    }
    uint64_t count = 0;
    uint64_t shape = 0;
    uint64_t keys = 0;
    uint64_t values = 0;
    if (!ReadWord(scope, buffer + 16, &count) || !ReadWord(scope, buffer + 32, &shape) ||
        !ReadWord(scope, buffer + 48, &keys) ||
        (dictionary && !ReadWord(scope, buffer + 56, &values)))
    {
        return Invalid();
    }
    const uint64_t scale = shape & 0xff;
    if (count > MaximumLibraryElements || scale > 40 || count > (1ULL << scale))
    {
        return Invalid();
    }
    described.value.summary = "count=" + std::to_string(count);
    const bool large = scale > FullScanScale;
    const uint64_t buckets = large ? ScannedBuckets : 1ULL << scale;
    const std::vector<uint64_t>& args = swift.info->template_args;
    if (count == 0 || args.size() != (dictionary ? 2U : 1U))
    {
        return described;
    }
    const uint64_t key_width = SwiftSizeOf(scope, args[0]);
    const uint64_t value_width = dictionary ? SwiftSizeOf(scope, args[1]) : 0;
    if (key_width == 0 || (dictionary && value_width == 0))
    {
        return described;
    }
    described.plan = Plan::Buckets;
    described.value.count = static_cast<size_t>(count);
    if (large)
    {
        std::vector<uint64_t> shown;
        if (!OccupiedBuckets(scope, buffer + (dictionary ? 64 : 56), buckets,
                             MaximumLargeHashedChildren, &shown))
        {
            return described;
        }
        described.value.count = shown.size();
        described.value.summary += " (" + std::to_string(shown.size()) + " shown, ... " +
                                   std::to_string(count - shown.size()) + " more)";
    }
    described.head = keys;
    described.left = values;
    described.right = buffer + (dictionary ? 64 : 56);
    described.parent = buckets;
    described.key_type = args[0];
    described.key_stride = SwiftStride(key_width);
    described.node_type = dictionary ? args[1] : args[0];
    described.second_stride = dictionary ? SwiftStride(value_width) : described.key_stride;
    std::vector<uint64_t> found;
    if (OccupiedBuckets(scope, described.right, buckets, MaximumHashedPreview, &found))
    {
        for (const uint64_t bucket : found)
        {
            LibraryChild field;
            field.type = described.node_type;
            field.address = (dictionary ? values : keys) + bucket * described.second_stride;
            if (dictionary)
            {
                field.name = KeyText(scope, args[0], keys + bucket * described.key_stride);
                field.keyed = !field.name.empty();
                if (!field.keyed)
                {
                    field.name = "[" + std::to_string(described.value.fields.size()) + "]";
                }
            }
            described.value.fields.push_back(field);
        }
        described.value.more_fields = count > found.size();
    }
    return described;
}

std::string Utf8(uint32_t scalar)
{
    std::string out;
    if (scalar < 0x80)
    {
        out += static_cast<char>(scalar);
    }
    else if (scalar < 0x800)
    {
        out += static_cast<char>(0xC0 | (scalar >> 6));
        out += static_cast<char>(0x80 | (scalar & 0x3F));
    }
    else if (scalar < 0x10000)
    {
        out += static_cast<char>(0xE0 | (scalar >> 12));
        out += static_cast<char>(0x80 | ((scalar >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (scalar & 0x3F));
    }
    else
    {
        out += static_cast<char>(0xF0 | (scalar >> 18));
        out += static_cast<char>(0x80 | ((scalar >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((scalar >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (scalar & 0x3F));
    }
    return out;
}

Described Summary(const std::string& text)
{
    Described described;
    described.value.summary = text;
    return described;
}

Described DescribeSwiftSlice(const Scope& scope, const SwiftType& swift, const uint8_t* data,
                             size_t size)
{
    if (size < 32)
    {
        return Invalid();
    }
    const uint64_t base = Load(data, size, 8);
    const uint64_t start = Load(data, size, 16);
    const uint64_t end = Load(data, size, 24) >> 1;
    if (end < start || end - start > MaximumLibraryElements)
    {
        return Invalid();
    }
    const uint64_t count = end - start;
    const uint64_t element = swift.info->template_args.empty() ? 0 : swift.info->template_args[0];
    const uint64_t stride = element != 0 ? SwiftStride(SwiftSizeOf(scope, element)) : 0;
    Described described = Summary("count=" + std::to_string(count));
    if (count != 0 && stride != 0 && base != 0)
    {
        described.plan = Plan::Sequence;
        described.value.count = static_cast<size_t>(count);
        described.value.element_type = element;
        described.value.element_address = base + start * stride;
        described.value.element_stride = stride;
    }
    return described;
}

Described DescribeSwiftRange(const Scope& scope, const SwiftType& swift, const uint8_t* data,
                             size_t size)
{
    const uint64_t element = swift.info->template_args.empty() ? 0 : swift.info->template_args[0];
    const uint64_t width = element != 0 ? SwiftSizeOf(scope, element) : 0;
    const bool two = swift.form == 'h' || swift.form == 'c';
    const uint64_t stride = SwiftStride(width);
    const std::string unsupported =
        "unsupported: Range of " + (element != 0 ? swift.info->name : std::string("a type"));
    if (width == 0 || (two ? stride + width : width) > size)
    {
        return Summary(unsupported);
    }
    std::string first;
    std::string second;
    if (!ScalarText(scope, element, data, width, &first) ||
        (two && !ScalarText(scope, element, data + stride, width, &second)))
    {
        return Summary(unsupported);
    }
    switch (swift.form)
    {
    case 'h':
        return Summary(first + "..<" + second);
    case 'c':
        return Summary(first + "..." + second);
    case 'f':
        return Summary(first + "...");
    case 'u':
        return Summary("..<" + first);
    default:
        return Summary("..." + first);
    }
}

Described DescribeSwiftSubstring(const Scope& scope, const uint8_t* data, size_t size)
{
    if (size < 32)
    {
        return Invalid();
    }
    std::string text;
    bool truncated = false;
    switch (ReadSwiftString(scope, data + 16, size - 16, Load(data, size, 0) >> 16,
                            Load(data, size, 8) >> 16, &text, &truncated))
    {
    case StringStatus::Ok:
        return Summary(Quote(text, truncated));
    case StringStatus::Foreign:
        return Summary("unsupported: foreign String");
    case StringStatus::Invalid:
        break;
    }
    return Invalid();
}

Described DescribeSwiftScalar(const uint8_t* data, size_t size)
{
    const uint64_t value = Load(data, size, 0, 4);
    if (value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF))
    {
        return Invalid();
    }
    char head[16];
    snprintf(head, sizeof(head), "U+%04X", static_cast<unsigned>(value));
    const bool printable = value >= 0x20 && value != 0x7F && (value < 0x80 || value > 0x9F);
    return Summary(printable
                       ? std::string(head) + " " + Quote(Utf8(static_cast<uint32_t>(value)), false)
                       : std::string(head));
}

Described DescribeSwiftStatic(const Scope& scope, const uint8_t* data, size_t size)
{
    if (size < 17)
    {
        return Invalid();
    }
    if ((Load(data, size, 16, 1) & 1) != 0)
    {
        return Summary(Quote(Utf8(static_cast<uint32_t>(Load(data, size, 0, 4))), false));
    }
    const uint64_t length = Load(data, size, 8);
    const size_t shown = static_cast<size_t>(std::min<uint64_t>(length, MaximumSwiftString));
    std::string text(shown, '\0');
    if (shown != 0 && !scope.context->ReadMemory(Load(data, size, 0), text.data(), shown))
    {
        return Invalid();
    }
    return Summary(Quote(text, length > shown));
}

Described DescribeSwiftPointer(const Scope& scope, const SwiftType& swift, const uint8_t* data,
                               size_t size)
{
    const uint64_t address = Load(data, size, 0);
    Described described = Summary(Hex(address));
    if (swift.kind == SwiftKind::Buffer)
    {
        const uint64_t count = Load(data, size, 8);
        const uint64_t element =
            swift.info->template_args.empty() ? 0 : swift.info->template_args[0];
        const uint64_t stride = element != 0 ? SwiftStride(SwiftSizeOf(scope, element)) : 0;
        if (count > MaximumLibraryElements || (address == 0 && count != 0))
        {
            return Invalid();
        }
        described.value.summary = "count=" + std::to_string(count);
        if (count != 0 && stride != 0)
        {
            described.plan = Plan::Sequence;
            described.value.count = static_cast<size_t>(count);
            described.value.element_type = element;
            described.value.element_address = address;
            described.value.element_stride = stride;
        }
        return described;
    }
    const uint64_t element = swift.info->template_args.empty() ? 0 : swift.info->template_args[0];
    const uint64_t width = element != 0 ? SwiftSizeOf(scope, element) : 0;
    if (address != 0 && width != 0)
    {
        described.plan = Plan::Single;
        described.name = "pointee";
        described.value.count = 1;
        described.node_type = element;
        described.head = address;
        described.value.element_type = element;
        described.value.element_address = address;
        described.value.element_stride = width;
    }
    return described;
}

Described DescribeSwiftResult(const Scope& scope, const SwiftType& swift, const uint8_t* data,
                              size_t size)
{
    const std::vector<uint64_t>& args = swift.info->template_args;
    if (args.size() != 2)
    {
        return Summary("unsupported: Result");
    }
    const uint64_t success = SwiftSizeOf(scope, args[0]);
    const uint64_t failure = SwiftSizeOf(scope, args[1]);
    const uint64_t payload = std::max(success, failure);
    const auto is_class = [&](uint64_t type)
    {
        const TypeInfo* stripped = StructOf(scope, type);
        return stripped != nullptr && ClassifySwift(scope, *stripped).nominal == 'C';
    };
    if (size == 8 && success == 8 && failure == 8 && is_class(args[0]) && is_class(args[1]))
    {
        // Two references: the tag is the top spare bit of the pointer, which is clear in a
        // user-space address; failure has no row because the tagged word is not an address.
        const uint64_t word = Load(data, size, 0);
        if ((word & 0x00ff000000000000ULL) != 0)
        {
            return Invalid();
        }
        if ((word >> 63) != 0)
        {
            return Summary("failure {" + Hex(word & ~(1ULL << 63)) + "}");
        }
        Described described = Summary("success");
        described.plan = Plan::Single;
        described.name = "success";
        described.value.count = 1;
        described.node_type = args[0];
        described.relative = true;
        described.value.element_type = args[0];
        described.value.payload_inside = true;
        return described;
    }
    if (size != payload + 1)
    {
        return Summary("unsupported: Result layout");
    }
    const uint64_t tag = Load(data, size, payload, 1);
    if (tag > 1)
    {
        return Invalid();
    }
    const uint64_t type = tag == 0 ? args[0] : args[1];
    Described described = Summary(tag == 0 ? "success" : "failure");
    if ((tag == 0 ? success : failure) != 0)
    {
        described.plan = Plan::Single;
        described.name = described.value.summary;
        described.value.count = 1;
        described.node_type = type;
        described.relative = true;
        described.value.element_type = type;
        described.value.payload_inside = true;
    }
    return described;
}

// Inline payload bytes, or the contents of an `indirect` case's heap box (16 bytes of header).
Described PayloadRow(const SwiftCase& one, const uint8_t* data, size_t size)
{
    Described described;
    described.plan = Plan::Single;
    described.name = "value";
    described.value.summary = one.name;
    described.value.count = 1;
    described.node_type = one.payload;
    described.value.element_type = one.payload;
    if (one.indirect)
    {
        const uint64_t box = Load(data, size, 0);
        if (box == 0)
        {
            return Invalid();
        }
        described.head = box + SwiftBoxHeader;
        described.value.element_address = box + SwiftBoxHeader;
        return described;
    }
    described.relative = true;
    described.value.payload_inside = true;
    return described;
}

Described EmptyCase(const std::vector<SwiftCase>& cases, uint64_t empty)
{
    Described described;
    size_t seen = 0;
    for (const SwiftCase& one : cases)
    {
        if (one.payload == 0 && seen++ == empty)
        {
            described.value.summary = one.name;
            return described;
        }
    }
    return Invalid();
}

std::vector<uint8_t> TagClear(const TypeInfo& info)
{
    std::vector<uint8_t> clear(info.swift_spare.size(), 0);
    for (const size_t position : TagPositions(info))
    {
        clear[position / 8] = static_cast<uint8_t>(clear[position / 8] | (1U << (position % 8)));
    }
    return clear;
}

Described DescribeSwiftSpareEnum(const TypeInfo& info, const uint8_t* data, size_t size)
{
    std::vector<const SwiftCase*> payloads;
    for (const SwiftCase& one : info.cases)
    {
        if (one.payload != 0)
        {
            payloads.push_back(&one);
        }
    }
    if (size < info.swift_spare.size())
    {
        return Invalid();
    }
    const uint64_t tag = GatherBits(data, size, TagPositions(info), 64);
    if (tag < payloads.size())
    {
        Described described = PayloadRow(*payloads[tag], data, size);
        described.value.clear = TagClear(info);
        return described;
    }
    const uint64_t index =
        GatherBits(data, size, BitPositions(info.swift_spare, false), info.swift_case_bits) +
        ((tag - payloads.size()) << info.swift_case_bits);
    return EmptyCase(info.cases, index);
}

Described DescribeSwiftMultiEnum(const TypeInfo& info, const uint8_t* data, size_t size)
{
    std::vector<const SwiftCase*> payloads;
    for (const SwiftCase& one : info.cases)
    {
        if (one.payload != 0)
        {
            payloads.push_back(&one);
        }
    }
    if (info.swift_tag_offset + info.swift_tag_bytes > size)
    {
        return Invalid();
    }
    const uint64_t tag = Load(data, size, info.swift_tag_offset, info.swift_tag_bytes);
    if (tag < payloads.size())
    {
        return PayloadRow(*payloads[tag], data, size);
    }
    const uint64_t extra = tag - payloads.size();
    const uint64_t bits = std::min<uint64_t>(info.swift_case_bits, 32);
    if (extra != 0 && bits >= 32)
    {
        return Invalid();
    }
    return EmptyCase(info.cases, Load(data, size, 0, std::min<size_t>(info.swift_tag_offset, 4)) +
                                     (extra << bits));
}

Described DescribeSwiftEnum(const Scope& scope, const TypeInfo& info, const uint8_t* data,
                            size_t size)
{
    Described described;
    const std::vector<SwiftCase>& cases = info.cases;
    if (!info.swift_spare.empty())
    {
        return DescribeSwiftSpareEnum(info, data, size);
    }
    if (info.swift_tag_bytes != 0)
    {
        return DescribeSwiftMultiEnum(info, data, size);
    }
    size_t payload_case = cases.size();
    size_t payloads = 0;
    for (size_t index = 0; index < cases.size(); ++index)
    {
        if (cases[index].payload != 0)
        {
            payload_case = index;
            ++payloads;
        }
    }
    if (payloads > 1)
    {
        described.value.summary = "unsupported: enum payload";
        return described;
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
    const SwiftCase& with_payload = cases[payload_case];
    const uint64_t payload_type = with_payload.payload;
    const uint64_t payload = with_payload.indirect ? 8 : SwiftSizeOf(scope, payload_type);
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
             (with_payload.indirect || inner.kind == SwiftKind::Array ||
              inner.kind == SwiftKind::Dictionary || inner.kind == SwiftKind::Set ||
              inner.nominal == 'C'))
    {
        empty = Load(data, size, 0);
        has_payload = empty >= empties;
    }
    else if (size == payload && stripped != nullptr && !stripped->swift_spare.empty() &&
             size >= stripped->swift_spare.size())
    {
        const std::vector<size_t> spare = BitPositions(stripped->swift_spare, true);
        const uint64_t bits = spare.size() >= 64 ? ~0ULL : (1ULL << spare.size()) - 1;
        const uint64_t ones = bits - GatherBits(data, size, spare, 64);
        has_payload = ones >= empties;
        empty = ones;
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
        return empty >= empties ? Invalid() : EmptyCase(cases, empty);
    }
    return PayloadRow(with_payload, data, size);
}

// A generic class's type arguments are words in its metadata, each pointing at the argument
// type's own metadata, which names the type's descriptor.
uint64_t GenericObject(const Scope& scope, uint64_t metadata, uint64_t descriptor,
                       std::string* name)
{
    uint32_t parameters = 0;
    uint32_t offset = 0;
    if (!scope.dwarf->SwiftGenericShape(descriptor, &parameters, &offset))
    {
        return 0;
    }
    std::vector<uint64_t> arguments;
    for (uint32_t index = 0; index < parameters; ++index)
    {
        uint64_t argument = 0;
        uint64_t kind = 0;
        uint64_t argument_descriptor = 0;
        if (!ReadWord(scope, metadata + (offset + index) * 8ULL, &argument) || argument == 0 ||
            !ReadWord(scope, argument, &kind))
        {
            return 0;
        }
        const uint64_t at = kind > SwiftLastMetadataKind ? ClassDescription : 8;
        if ((kind <= SwiftLastMetadataKind && kind != SwiftStructMetadata &&
             kind != SwiftEnumMetadata) ||
            !ReadWord(scope, argument + at, &argument_descriptor) ||
            argument_descriptor < scope.base)
        {
            return 0;
        }
        arguments.push_back(argument_descriptor - scope.base);
    }
    return scope.dwarf->SwiftDynamicGeneric(descriptor, arguments, name);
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
        const uint64_t generic = GenericObject(scope, isa, description - scope.base, &dynamic_name);
        if (generic != 0)
        {
            if (name != nullptr)
            {
                *name = dynamic_name;
            }
            return generic;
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
            described.value.fields.push_back(
                {member.name, member.type, pointer + member.offset, {}});
        }
        described.value.more_fields = object->members.size() > shown;
    }
    return described;
}

Described DescribeWeak(const Scope& scope, const TypeInfo& info, const uint8_t* data, size_t size)
{
    Described described;
    const uint64_t side = Load(data, size, 0);
    if (side == 0)
    {
        described.value.summary = "nil";
        return described;
    }
    uint64_t object = 0;
    if (!ReadWord(scope, side, &object))
    {
        return Invalid();
    }
    if (object == 0)
    {
        described.value.summary = "nil";
        return described;
    }
    const TypeInfo* target =
        info.template_args.size() == 1 ? scope.dwarf->Strip(info.template_args[0]) : nullptr;
    if (target == nullptr || target->object == 0)
    {
        described.value.summary = "unsupported: weak reference";
        return described;
    }
    return DescribeSwiftClass(scope, *target, reinterpret_cast<const uint8_t*>(&object), 8);
}

// An existential container: a three word inline buffer (or a pointer to a heap box), the type
// metadata and one witness table per protocol; class-bound ones are one reference and the tables.
Described DescribeExistential(const Scope& scope, const SwiftType& swift, const uint8_t* data,
                              size_t size)
{
    Described described;
    const std::string& core = swift.core;
    bool opaque = true;
    if (core == "yXl")
    {
        opaque = false;
    }
    else if (core != "yp")
    {
        if (size >= 40 && (size - 32) % 8 == 0)
        {
            opaque = true;
        }
        else if (size >= 16 && size % 8 == 0)
        {
            opaque = false;
        }
        else
        {
            described.value.summary = "unsupported: existential";
            return described;
        }
    }
    uint64_t metadata = 0;
    if (opaque)
    {
        metadata = Load(data, size, 3 * 8);
    }
    else if (!ReadWord(scope, Load(data, size, 0), &metadata))
    {
        return Invalid();
    }
    uint64_t kind = 0;
    if (!ReadWord(scope, metadata, &kind))
    {
        return Invalid();
    }
    const bool is_class = kind == 0 || kind > SwiftLastMetadataKind;
    if (!is_class && kind != SwiftStructMetadata && kind != SwiftEnumMetadata)
    {
        described.value.summary = "unsupported: existential of metadata kind " + Hex(kind);
        return described;
    }
    uint64_t description = 0;
    if (!ReadWord(scope, metadata + (is_class ? ClassDescription : 8), &description) ||
        description < scope.base)
    {
        return Invalid();
    }
    std::string issue;
    const uint64_t type_id = scope.dwarf->SwiftTypeOfDescriptor(description - scope.base, &issue);
    const TypeInfo* dynamic = scope.dwarf->Type(type_id);
    if (dynamic == nullptr)
    {
        described.value.summary = issue.empty() ? "<invalid>" : issue;
        return described;
    }
    if (is_class)
    {
        const TypeInfo* target = scope.dwarf->Strip(type_id);
        const uint64_t object = Load(data, size, 0);
        if (target != nullptr && target->object != 0 && object != 0)
        {
            return DescribeSwiftClass(scope, *target, reinterpret_cast<const uint8_t*>(&object), 8);
        }
    }
    const uint64_t width = SwiftSizeOf(scope, type_id);
    const bool inline_value = !opaque || is_class || width <= 3 * 8;
    described.plan = Plan::Single;
    described.name = "value";
    described.node_type = type_id;
    described.value.count = 1;
    described.value.bare = true;
    described.value.element_type = type_id;
    described.value.summary = is_class ? "" : dynamic->name;
    if (inline_value)
    {
        described.relative = true;
        described.value.payload_inside = true;
        return described;
    }
    const uint64_t box = Load(data, size, 0);
    if (box == 0)
    {
        return Invalid();
    }
    described.head = box + SwiftBoxHeader;
    described.value.element_address = box + SwiftBoxHeader;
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
        if (size == 4)
        {
            float number;
            memcpy(&number, data, 4);
            return Summary(FloatText(static_cast<double>(number), true));
        }
        if (size != 8)
        {
            return Invalid();
        }
        double number;
        memcpy(&number, data, 8);
        return Summary(FloatText(number, false));
    case SwiftKind::Bool:
        described.value.summary = Load(data, size, 0, 1) == 0 ? "false" : "true";
        return described;
    case SwiftKind::String:
        described.value.summary = SwiftString(scope, data, size);
        return described;
    case SwiftKind::Optional:
        return DescribeSwiftOptional(scope, swift, data, size);
    case SwiftKind::Array:
        return DescribeSwiftBuffer(scope, swift, data, size);
    case SwiftKind::Dictionary:
    case SwiftKind::Set:
        return DescribeSwiftHashed(scope, swift, data, size);
    case SwiftKind::Slice:
        return DescribeSwiftSlice(scope, swift, data, size);
    case SwiftKind::Range:
        return DescribeSwiftRange(scope, swift, data, size);
    case SwiftKind::Substring:
        return DescribeSwiftSubstring(scope, data, size);
    case SwiftKind::Character:
        return Summary(SwiftString(scope, data, size));
    case SwiftKind::Scalar:
        return DescribeSwiftScalar(data, size);
    case SwiftKind::StaticString:
        return DescribeSwiftStatic(scope, data, size);
    case SwiftKind::ObjectId:
        return Summary("ObjectIdentifier(" + Hex(Load(data, size, 0)) + ")");
    case SwiftKind::RawPointer:
        return Summary(Hex(Load(data, size, 0)));
    case SwiftKind::Pointer:
    case SwiftKind::Buffer:
        return DescribeSwiftPointer(scope, swift, data, size);
    case SwiftKind::Result:
        return DescribeSwiftResult(scope, swift, data, size);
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
        return DescribeExistential(scope, swift, data, size);
    case SwiftKind::Weak:
        return DescribeWeak(scope, *swift.info, data, size);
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
    if (described.value.summary.empty() && !described.value.bare)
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
        child->clear = described.value.clear;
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
    case Plan::Buckets:
    {
        std::vector<uint64_t> found;
        if (index >= MaximumLibraryWalk ||
            !OccupiedBuckets(scope, described.right, described.parent, index + 1, &found) ||
            found.size() <= index)
        {
            return false;
        }
        const uint64_t bucket = found[index];
        child->type = described.node_type;
        if (described.left == 0)
        {
            child->address = described.head + bucket * described.key_stride;
            return true;
        }
        child->address = described.left + bucket * described.second_stride;
        const std::string key =
            KeyText(scope, described.key_type, described.head + bucket * described.key_stride);
        if (!key.empty())
        {
            child->name = key;
        }
        return true;
    }
    case Plan::None:
        return false;
    }
    return false;
}

} // namespace FeatherOS::Debug
