#include "user/debug/swift_reflection.h"

#include "user/debug/dwarf.h"

#include <algorithm>
#include <string.h>

namespace FeatherOS::Debug
{

namespace
{

constexpr size_t MaximumTypes = 4096;
constexpr uint32_t MaximumFields = 256;
constexpr size_t MaximumDescriptors = 1 << 16;
constexpr int MaximumDepth = 12;
constexpr uint64_t MaximumObject = 1 << 16;
constexpr size_t MaximumMangled = 512;
constexpr size_t MaximumName = 256;
constexpr uint64_t ObjectHeader = 16;
constexpr uint32_t KindMask = 0x1f;
constexpr uint32_t KindModule = 0;
constexpr uint32_t KindClass = 16;
constexpr uint32_t KindStruct = 17;
constexpr uint32_t KindEnum = 18;
constexpr uint32_t GenericFlag = 0x80;
constexpr uint64_t RecordSize = 12;
constexpr uint64_t DescriptorSize = 16;
constexpr char SymbolicDirect = '\x01';
constexpr char SymbolicOther = '\x02';
const char* const Invalid = "<invalid>";

using Kind = TypeInfo::Kind;

bool ReadU32(const DwarfInfo& dwarf, uint64_t address, uint32_t* value)
{
    const uint8_t* bytes = dwarf.ImageAt(address, 4);
    if (bytes == nullptr)
    {
        return false;
    }
    memcpy(value, bytes, 4);
    return true;
}

bool ReadU16(const DwarfInfo& dwarf, uint64_t address, uint32_t* value)
{
    const uint8_t* bytes = dwarf.ImageAt(address, 2);
    if (bytes == nullptr)
    {
        return false;
    }
    *value = static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8);
    return true;
}

// A 32-bit offset from its own address; 0 means null.
bool Relative(const DwarfInfo& dwarf, uint64_t address, uint64_t* target)
{
    uint32_t raw;
    if (!ReadU32(dwarf, address, &raw))
    {
        return false;
    }
    *target =
        raw == 0 ? 0
                 : address + static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(raw)));
    return true;
}

bool ReadText(const DwarfInfo& dwarf, uint64_t address, std::string* text)
{
    text->clear();
    for (size_t index = 0; index < MaximumName; ++index)
    {
        const uint8_t* byte = dwarf.ImageAt(address + index, 1);
        if (byte == nullptr)
        {
            return false;
        }
        if (*byte == 0)
        {
            return !text->empty();
        }
        *text += static_cast<char>(*byte);
    }
    return false;
}

// A symbolic reference at `address`: 0x01 holds a relative pointer to a context descriptor, 0x02 a
// relative pointer to a slot that holds the descriptor's address.
bool SymbolicContext(const DwarfInfo& dwarf, uint64_t address, uint64_t* context)
{
    const uint8_t* kind = dwarf.ImageAt(address, 1);
    uint64_t target;
    if (kind == nullptr || (*kind != 1 && *kind != 2) || !Relative(dwarf, address + 1, &target) ||
        target == 0)
    {
        return false;
    }
    if (*kind == 1)
    {
        *context = target;
        return true;
    }
    const uint8_t* slot = dwarf.ImageAt(target, 8);
    if (slot == nullptr)
    {
        return false;
    }
    memcpy(context, slot, 8);
    return *context != 0;
}

uint64_t RoundUp(uint64_t value, uint64_t align)
{
    return align <= 1 ? value : (value + align - 1) / align * align;
}

std::string Readable(const std::string& mangled)
{
    std::string out;
    for (const char letter : mangled)
    {
        out += (letter >= ' ' && letter < 0x7f) ? letter : '?';
    }
    return out;
}

struct BuiltinType
{
    const char* text;
    const char* name;
    uint64_t size;
    bool inhabitants;
};

const BuiltinType Builtins[] = {
    {"Si", "Int", 8, false},           {"Su", "UInt", 8, false},
    {"Sd", "Double", 8, false},        {"Sf", "Float", 4, false},
    {"Sb", "Bool", 1, true},           {"SS", "String", 16, true},
    {"s4Int8V", "Int8", 1, false},     {"s5Int16V", "Int16", 2, false},
    {"s5Int32V", "Int32", 4, false},   {"s5Int64V", "Int64", 8, false},
    {"s5UInt8V", "UInt8", 1, false},   {"s6UInt16V", "UInt16", 2, false},
    {"s6UInt32V", "UInt32", 4, false}, {"s6UInt64V", "UInt64", 8, false},
};

} // namespace

struct SwiftReflection::Parser
{
    std::string text;
    std::vector<uint64_t> refs;
    size_t at = 0;
    size_t next_ref = 0;

    bool More() const
    {
        return at < text.size();
    }
    char Peek(size_t ahead = 0) const
    {
        return at + ahead < text.size() ? text[at + ahead] : 0;
    }
    bool Eat(char letter)
    {
        if (Peek() != letter)
        {
            return false;
        }
        ++at;
        return true;
    }
};

void SwiftReflection::Reset()
{
    indexed_ = false;
    contexts_.clear();
    descriptors_.clear();
    nominals_.clear();
    shells_.clear();
    objects_.clear();
    cycle_ = Nominal();
    cycle_.state = Nominal::State::Done;
    cycle_.self.issue = "unsupported: layout";
    types_ = 0;
}

uint64_t SwiftReflection::Add(const DwarfInfo& dwarf, TypeInfo type, std::string* issue)
{
    if (types_ >= MaximumTypes)
    {
        *issue = "unsupported: too many types";
        return 0;
    }
    ++types_;
    return dwarf.AddType(std::move(type));
}

std::string SwiftReflection::CoreOf(const DwarfInfo& dwarf, uint64_t context, int depth) const
{
    uint32_t flags;
    uint64_t name_at;
    std::string name;
    if (depth > 8 || !ReadU32(dwarf, context, &flags) || !Relative(dwarf, context + 8, &name_at) ||
        name_at == 0 || !ReadText(dwarf, name_at, &name))
    {
        return "";
    }
    const std::string prefix = std::to_string(name.size()) + name;
    const uint32_t kind = flags & KindMask;
    if (kind == KindModule)
    {
        return name == "Swift" ? "s" : prefix;
    }
    uint32_t parent_raw;
    uint64_t parent;
    if ((kind != KindClass && kind != KindStruct && kind != KindEnum) ||
        !ReadU32(dwarf, context + 4, &parent_raw) || (parent_raw & 1) != 0 ||
        !Relative(dwarf, context + 4, &parent) || parent == 0)
    {
        return "";
    }
    const std::string outer = CoreOf(dwarf, parent, depth + 1);
    if (outer.empty())
    {
        return "";
    }
    return outer + prefix + (kind == KindClass ? 'C' : kind == KindStruct ? 'V' : 'O');
}

void SwiftReflection::Index(const DwarfInfo& dwarf)
{
    if (indexed_)
    {
        return;
    }
    indexed_ = true;
    uint64_t at = dwarf.swift_fields_.address;
    const uint64_t end = at + dwarf.swift_fields_.size;
    for (size_t count = 0; count < MaximumDescriptors && at + DescriptorSize <= end; ++count)
    {
        uint64_t name_at;
        uint32_t members;
        uint32_t record;
        if (!Relative(dwarf, at, &name_at) || !ReadU32(dwarf, at + 12, &members) ||
            !ReadU16(dwarf, at + 10, &record) || record != RecordSize || members > (1U << 16))
        {
            break;
        }
        uint64_t context;
        if (name_at != 0 && SymbolicContext(dwarf, name_at, &context))
        {
            const std::string core = CoreOf(dwarf, context, 0);
            if (!core.empty())
            {
                contexts_.emplace(core, context);
                descriptors_[context] = at;
            }
        }
        at += DescriptorSize + static_cast<uint64_t>(members) * RecordSize;
    }
}

SwiftReflection::Resolved SwiftReflection::Builtin(const DwarfInfo& dwarf, const std::string& text)
{
    if (auto found = shells_.find(text); found != shells_.end())
    {
        return found->second;
    }
    for (const BuiltinType& builtin : Builtins)
    {
        if (text != builtin.text)
        {
            continue;
        }
        TypeInfo type;
        type.kind = Kind::Struct;
        type.name = builtin.name;
        type.linkage = "$s" + text + "D";
        type.size = builtin.size;
        Resolved resolved;
        resolved.text = text;
        resolved.size = builtin.size;
        resolved.align = std::min<uint64_t>(builtin.size, 8);
        resolved.inhabitants = builtin.inhabitants;
        resolved.id = Add(dwarf, std::move(type), &resolved.issue);
        shells_[text] = resolved;
        return resolved;
    }
    Resolved unknown;
    unknown.issue = "unsupported: " + Readable(text);
    return unknown;
}

SwiftReflection::Resolved SwiftReflection::Wrap(const DwarfInfo& dwarf, const Resolved& payload)
{
    Resolved resolved;
    resolved.text = payload.text + "Sg";
    if (auto found = shells_.find(resolved.text); found != shells_.end())
    {
        return found->second;
    }
    resolved.size = payload.inhabitants ? payload.size : payload.size + 1;
    resolved.align = payload.align;
    resolved.inhabitants = true;
    TypeInfo type;
    type.kind = Kind::Struct;
    type.name = "Optional";
    type.linkage = "$s" + resolved.text + "D";
    type.size = resolved.size;
    type.template_args.push_back(payload.id);
    resolved.id = Add(dwarf, std::move(type), &resolved.issue);
    shells_[resolved.text] = resolved;
    return resolved;
}

SwiftReflection::Resolved SwiftReflection::Generic(const DwarfInfo& dwarf, Parser* parser,
                                                   int depth, int arguments, const char* kind)
{
    Resolved resolved;
    if (!parser->Eat('y'))
    {
        resolved.issue = "unsupported: " + Readable(parser->text);
        return resolved;
    }
    std::vector<Resolved> args;
    for (int index = 0; index < arguments; ++index)
    {
        args.push_back(Sequence(dwarf, parser, depth + 1));
        if (!args.back().issue.empty())
        {
            return args.back();
        }
    }
    if (!parser->Eat('G'))
    {
        resolved.issue = "unsupported: " + Readable(parser->text);
        return resolved;
    }
    resolved.text = std::string(kind) + "y";
    for (const Resolved& arg : args)
    {
        resolved.text += arg.text;
    }
    resolved.text += 'G';
    if (auto found = shells_.find(resolved.text); found != shells_.end())
    {
        return found->second;
    }
    resolved.size = 8;
    resolved.align = 8;
    resolved.inhabitants = true;
    TypeInfo type;
    type.size = 8;
    type.linkage = "$s" + resolved.text + "D";
    if (kind[1] == 'p' || kind[1] == 'P')
    {
        type.kind = Kind::Pointer;
        type.target = args[0].id;
        type.linkage.clear();
    }
    else
    {
        type.kind = Kind::Struct;
        type.name = kind[1] == 'a' ? "Array" : kind[1] == 'D' ? "Dictionary" : "Set";
        for (const Resolved& arg : args)
        {
            type.template_args.push_back(arg.id);
        }
    }
    resolved.id = Add(dwarf, std::move(type), &resolved.issue);
    shells_[resolved.text] = resolved;
    return resolved;
}

SwiftReflection::Resolved SwiftReflection::Atom(const DwarfInfo& dwarf, Parser* parser, int depth)
{
    Resolved resolved;
    if (depth > MaximumDepth || !parser->More())
    {
        resolved.issue = "unsupported: " + Readable(parser->text);
        return resolved;
    }
    const char first = parser->Peek();
    if (first == SymbolicDirect)
    {
        ++parser->at;
        if (parser->next_ref >= parser->refs.size())
        {
            resolved.issue = Invalid;
            return resolved;
        }
        const uint64_t context = parser->refs[parser->next_ref++];
        const std::string core = CoreOf(dwarf, context, 0);
        for (const BuiltinType& builtin : Builtins)
        {
            if (core == builtin.text)
            {
                return Builtin(dwarf, core);
            }
        }
        const Nominal& nominal = Context(dwarf, context);
        resolved = nominal.self;
        if (resolved.issue.empty() && parser->Peek() == 'y')
        {
            resolved.issue = "unsupported: generic " + nominal.name;
        }
        return resolved;
    }
    if (first == 'S' && parser->Peek(1) != 0)
    {
        const char second = parser->Peek(1);
        const std::string text = std::string("S") + second;
        if (second == 'a' || second == 'D' || second == 'h' || second == 'p' || second == 'P')
        {
            parser->at += 2;
            return Generic(dwarf, parser, depth, second == 'D' ? 2 : 1, text.c_str());
        }
        if (second == 'v' || second == 'V')
        {
            parser->at += 2;
            resolved.text = text;
            resolved.size = 8;
            resolved.align = 8;
            resolved.inhabitants = true;
            if (auto found = shells_.find(text); found != shells_.end())
            {
                return found->second;
            }
            TypeInfo type;
            type.kind = Kind::Pointer;
            type.size = 8;
            resolved.id = Add(dwarf, std::move(type), &resolved.issue);
            shells_[text] = resolved;
            return resolved;
        }
        parser->at += 2;
        return Builtin(dwarf, text);
    }
    if (first == 's' && parser->Peek(1) >= '0' && parser->Peek(1) <= '9')
    {
        size_t digits = 1;
        size_t length = 0;
        while (parser->Peek(digits) >= '0' && parser->Peek(digits) <= '9' && digits < 4)
        {
            length = length * 10 + static_cast<size_t>(parser->Peek(digits) - '0');
            ++digits;
        }
        const std::string text = parser->text.substr(parser->at, digits + length + 1);
        parser->at += text.size();
        return Builtin(dwarf, text);
    }
    resolved.issue = "unsupported: " + Readable(parser->text.substr(parser->at));
    return resolved;
}

SwiftReflection::Resolved SwiftReflection::Single(const DwarfInfo& dwarf, Parser* parser, int depth)
{
    Resolved resolved = Atom(dwarf, parser, depth);
    while (resolved.issue.empty() && parser->Peek() == 'S' && parser->Peek(1) == 'g')
    {
        parser->at += 2;
        resolved = Wrap(dwarf, resolved);
    }
    return resolved;
}

SwiftReflection::Resolved SwiftReflection::Sequence(const DwarfInfo& dwarf, Parser* parser,
                                                    int depth)
{
    Resolved first = Single(dwarf, parser, depth);
    const char next = parser->Peek();
    if (!first.issue.empty() || (next != '_' && !(next >= '0' && next <= '9')))
    {
        return first;
    }
    TypeInfo tuple;
    tuple.kind = Kind::Struct;
    Resolved resolved;
    resolved.inhabitants = false;
    Resolved element = first;
    std::string text;
    uint64_t offset = 0;
    for (size_t index = 0; index < MaximumFields; ++index)
    {
        std::string label;
        if (parser->Peek() >= '0' && parser->Peek() <= '9')
        {
            size_t length = 0;
            while (parser->Peek() >= '0' && parser->Peek() <= '9')
            {
                length = length * 10 + static_cast<size_t>(parser->Peek() - '0');
                ++parser->at;
                if (length > MaximumName)
                {
                    resolved.issue = Invalid;
                    return resolved;
                }
            }
            label = parser->text.substr(parser->at, length);
            parser->at += length;
        }
        offset = RoundUp(offset, element.align);
        Member member{};
        member.name = label.empty() ? std::to_string(index) : label;
        member.type = element.id;
        member.offset = offset;
        tuple.members.push_back(member);
        offset += element.size;
        resolved.align = std::max(resolved.align, element.align);
        resolved.inhabitants = resolved.inhabitants || element.inhabitants;
        text += element.text + (label.empty() ? "" : std::to_string(label.size()) + label);
        if (parser->Eat('t'))
        {
            text += 't';
            break;
        }
        if (!parser->Eat('_'))
        {
            resolved.issue = "unsupported: " + Readable(parser->text);
            return resolved;
        }
        text += '_';
        element = Single(dwarf, parser, depth + 1);
        if (!element.issue.empty())
        {
            return element;
        }
    }
    if (text.empty() || text.back() != 't')
    {
        resolved.issue = Invalid;
        return resolved;
    }
    resolved.text = text;
    if (auto found = shells_.find(text); found != shells_.end())
    {
        return found->second;
    }
    resolved.size = offset;
    tuple.size = offset;
    tuple.name = text;
    tuple.linkage = "$s" + text + "D";
    resolved.id = Add(dwarf, std::move(tuple), &resolved.issue);
    shells_[text] = resolved;
    return resolved;
}

SwiftReflection::Resolved SwiftReflection::FromMangled(const DwarfInfo& dwarf, uint64_t address)
{
    Resolved resolved;
    Parser parser;
    for (uint64_t at = address; parser.text.size() < MaximumMangled;)
    {
        const uint8_t* byte = dwarf.ImageAt(at, 1);
        if (byte == nullptr)
        {
            resolved.issue = Invalid;
            return resolved;
        }
        if (*byte == 0)
        {
            break;
        }
        if (*byte > 0x1f)
        {
            parser.text += static_cast<char>(*byte);
            ++at;
        }
        else if (*byte == 1 || *byte == 2)
        {
            uint64_t target;
            if (!SymbolicContext(dwarf, at, &target))
            {
                resolved.issue = Invalid;
                return resolved;
            }
            parser.text += SymbolicDirect;
            parser.refs.push_back(target);
            at += 5;
        }
        else
        {
            parser.text += SymbolicOther;
            at += *byte < 0x18 ? 5 : 9;
        }
    }
    if (parser.text.empty() || parser.text.size() >= MaximumMangled)
    {
        resolved.issue = Invalid;
        return resolved;
    }
    resolved = Sequence(dwarf, &parser, 0);
    if (resolved.issue.empty() && parser.More())
    {
        resolved.issue = "unsupported: " + Readable(parser.text);
    }
    if (resolved.issue.empty() && resolved.id == 0)
    {
        resolved.issue = "unsupported: too many types";
    }
    return resolved;
}

void SwiftReflection::LayOutStruct(const DwarfInfo& dwarf, Nominal* nominal, uint64_t fields)
{
    uint32_t count;
    if (!ReadU32(dwarf, fields + 12, &count) || count > MaximumFields)
    {
        nominal->self.issue = Invalid;
        return;
    }
    uint64_t offset = 0;
    for (uint32_t index = 0; index < count; ++index)
    {
        const uint64_t record = fields + DescriptorSize + index * RecordSize;
        uint64_t type_at;
        uint64_t name_at;
        Field field;
        if (!Relative(dwarf, record + 4, &type_at) || !Relative(dwarf, record + 8, &name_at) ||
            type_at == 0 || name_at == 0 || !ReadText(dwarf, name_at, &field.name))
        {
            nominal->self.issue = Invalid;
            return;
        }
        const Resolved type = FromMangled(dwarf, type_at);
        if (!type.issue.empty())
        {
            nominal->self.issue = type.issue;
            return;
        }
        offset = RoundUp(offset, type.align);
        field.type = type.id;
        field.offset = offset;
        nominal->fields.push_back(field);
        offset += type.size;
        nominal->self.align = std::max(nominal->self.align, type.align);
        nominal->self.inhabitants = nominal->self.inhabitants || type.inhabitants;
    }
    nominal->self.size = offset;
}

void SwiftReflection::LayOutEnum(const DwarfInfo& dwarf, Nominal* nominal, uint64_t fields)
{
    uint32_t count;
    if (!ReadU32(dwarf, fields + 12, &count) || count > MaximumFields)
    {
        nominal->self.issue = Invalid;
        return;
    }
    size_t payloads = 0;
    Resolved payload;
    for (uint32_t index = 0; index < count; ++index)
    {
        const uint64_t record = fields + DescriptorSize + index * RecordSize;
        uint32_t flags;
        uint64_t type_at;
        uint64_t name_at;
        SwiftCase one;
        if (!ReadU32(dwarf, record, &flags) || !Relative(dwarf, record + 4, &type_at) ||
            !Relative(dwarf, record + 8, &name_at) || name_at == 0 ||
            !ReadText(dwarf, name_at, &one.name))
        {
            nominal->self.issue = Invalid;
            return;
        }
        if (type_at != 0)
        {
            payload = FromMangled(dwarf, type_at);
            if ((flags & 1) != 0 || !payload.issue.empty())
            {
                nominal->self.issue =
                    (flags & 1) != 0 ? "unsupported: enum payload" : payload.issue;
                return;
            }
            one.payload = payload.id;
            ++payloads;
        }
        nominal->cases.push_back(one);
    }
    if (payloads > 1)
    {
        nominal->self.issue = "unsupported: enum payload";
        return;
    }
    if (payloads == 0)
    {
        nominal->self.size = count <= 1 ? 0 : count <= 256 ? 1 : 2;
        nominal->self.align = std::max<uint64_t>(nominal->self.size, 1);
        nominal->self.inhabitants = count > 1 && count < 256;
        return;
    }
    nominal->self.align = payload.align;
    nominal->self.inhabitants = true;
    nominal->self.size = (count == 1 || payload.inhabitants) ? payload.size : payload.size + 1;
}

SwiftReflection::Nominal& SwiftReflection::Context(const DwarfInfo& dwarf, uint64_t context)
{
    auto [found, inserted] = nominals_.try_emplace(context);
    Nominal& nominal = found->second;
    if (nominal.state == Nominal::State::Busy)
    {
        return cycle_;
    }
    if (nominal.state == Nominal::State::Done)
    {
        return nominal;
    }
    nominal.state = Nominal::State::Busy;
    Index(dwarf);
    auto fail = [&](const std::string& issue) -> Nominal&
    {
        nominal.self.issue = issue;
        nominal.state = Nominal::State::Done;
        return nominal;
    };
    uint32_t flags;
    uint64_t name_at;
    if (!ReadU32(dwarf, context, &flags) || !Relative(dwarf, context + 8, &name_at) ||
        name_at == 0 || !ReadText(dwarf, name_at, &nominal.name))
    {
        return fail(Invalid);
    }
    const uint32_t kind = flags & KindMask;
    nominal.letter = kind == KindClass    ? 'C'
                     : kind == KindStruct ? 'V'
                     : kind == KindEnum   ? 'O'
                                          : '\0';
    nominal.core = CoreOf(dwarf, context, 0);
    if (nominal.letter == 0 || nominal.core.empty())
    {
        return fail("unsupported: " + nominal.name);
    }
    if ((flags & GenericFlag) != 0)
    {
        return fail("unsupported: generic " + nominal.name);
    }
    auto fields = descriptors_.find(context);
    if (fields == descriptors_.end())
    {
        return fail("unsupported: " + nominal.name);
    }
    nominal.descriptor = fields->second;
    nominal.self.text = nominal.core;
    TypeInfo type;
    type.kind = Kind::Struct;
    type.name = nominal.name;
    type.linkage = "$s" + nominal.core + "D";
    if (nominal.letter == 'V')
    {
        LayOutStruct(dwarf, &nominal, nominal.descriptor);
    }
    else if (nominal.letter == 'O')
    {
        LayOutEnum(dwarf, &nominal, nominal.descriptor);
    }
    else
    {
        nominal.self.size = 8;
        nominal.self.align = 8;
        nominal.self.inhabitants = true;
        TypeInfo object;
        object.kind = Kind::Struct;
        object.name = nominal.name;
        object.lazy = true;
        nominal.object = Add(dwarf, std::move(object), &nominal.self.issue);
        objects_[nominal.object] = nominal.core;
    }
    nominal.state = Nominal::State::Done;
    if (!nominal.self.issue.empty())
    {
        return nominal;
    }
    type.size = nominal.self.size;
    Apply(dwarf, nominal, &type);
    nominal.self.id = Add(dwarf, std::move(type), &nominal.self.issue);
    return nominal;
}

void SwiftReflection::Apply(const DwarfInfo&, const Nominal& nominal, TypeInfo* type) const
{
    if (!nominal.self.issue.empty())
    {
        type->issue = nominal.self.issue;
        return;
    }
    if (nominal.letter == 'V')
    {
        for (const Field& field : nominal.fields)
        {
            Member member{};
            member.name = field.name;
            member.type = field.type;
            member.offset = field.offset;
            type->members.push_back(member);
        }
    }
    else if (nominal.letter == 'O')
    {
        type->swift_enum = true;
        type->cases = nominal.cases;
    }
    else
    {
        type->object = nominal.object;
    }
}

bool SwiftReflection::ApplyTuple(const DwarfInfo& dwarf, const std::string& core, TypeInfo* type)
{
    Parser parser;
    parser.text = core;
    const Resolved tuple = Sequence(dwarf, &parser, 0);
    const TypeInfo* shell = tuple.issue.empty() && !parser.More() ? dwarf.Type(tuple.id) : nullptr;
    if (shell == nullptr || shell->members.empty())
    {
        return false;
    }
    if (type->size != 0 && type->size != shell->size)
    {
        type->issue = "unsupported: layout";
        return true;
    }
    type->members = shell->members;
    type->size = shell->size;
    return true;
}

void SwiftReflection::Complete(const DwarfInfo& dwarf, TypeInfo* type)
{
    const std::string& link = type->linkage;
    if (type->kind != Kind::Struct || !type->members.empty() || link.size() < 5 ||
        link.compare(0, 2, "$s") != 0 || link.back() != 'D')
    {
        return;
    }
    const std::string core = link.substr(2, link.size() - 3);
    Index(dwarf);
    auto context = contexts_.find(core);
    if (context == contexts_.end())
    {
        if (core.back() == 't' && core.find('_') != std::string::npos)
        {
            ApplyTuple(dwarf, core, type);
        }
        return;
    }
    const Nominal& nominal = Context(dwarf, context->second);
    if (nominal.self.issue.empty() && type->size != 0 && nominal.letter != 'C' &&
        type->size != nominal.self.size)
    {
        type->issue = "unsupported: layout";
        return;
    }
    Apply(dwarf, nominal, type);
}

bool SwiftReflection::LayOutObject(const DwarfInfo& dwarf, const std::string& core,
                                   std::vector<Field>* members, uint64_t* size, std::string* issue)
{
    auto start = contexts_.find(core);
    std::vector<uint64_t> chain;
    if (start == contexts_.end())
    {
        *issue = Invalid;
        return false;
    }
    uint64_t context = start->second;
    while (context != 0)
    {
        auto fields = descriptors_.find(context);
        uint64_t superclass;
        if (chain.size() >= 8 || fields == descriptors_.end() ||
            !Relative(dwarf, fields->second + 4, &superclass))
        {
            *issue = chain.size() >= 8 ? "unsupported: layout" : "unsupported: superclass";
            return false;
        }
        chain.push_back(context);
        context = 0;
        if (superclass != 0)
        {
            uint64_t target;
            if (!SymbolicContext(dwarf, superclass, &target))
            {
                *issue = "unsupported: superclass";
                return false;
            }
            uint32_t flags;
            if (!ReadU32(dwarf, target, &flags) || (flags & KindMask) != KindClass)
            {
                *issue = "unsupported: superclass";
                return false;
            }
            context = target;
        }
    }
    uint64_t offset = ObjectHeader;
    for (auto level = chain.rbegin(); level != chain.rend(); ++level)
    {
        const uint64_t fields = descriptors_[*level];
        uint32_t count;
        if (!ReadU32(dwarf, fields + 12, &count) || count > MaximumFields)
        {
            *issue = Invalid;
            return false;
        }
        for (uint32_t index = 0; index < count; ++index)
        {
            const uint64_t record = fields + DescriptorSize + index * RecordSize;
            uint64_t type_at;
            uint64_t name_at;
            Field field;
            if (!Relative(dwarf, record + 4, &type_at) || !Relative(dwarf, record + 8, &name_at) ||
                type_at == 0 || name_at == 0 || !ReadText(dwarf, name_at, &field.name))
            {
                *issue = Invalid;
                return false;
            }
            const Resolved type = FromMangled(dwarf, type_at);
            if (!type.issue.empty())
            {
                *issue = type.issue;
                return false;
            }
            offset = RoundUp(offset, type.align);
            field.type = type.id;
            field.offset = offset;
            members->push_back(field);
            offset += type.size;
            if (offset > MaximumObject)
            {
                *issue = Invalid;
                return false;
            }
        }
    }
    *size = offset;
    return true;
}

void SwiftReflection::FillObject(const DwarfInfo& dwarf, uint64_t id, TypeInfo* type)
{
    type->lazy = false;
    auto core = objects_.find(id);
    std::vector<Field> members;
    uint64_t size = 0;
    if (core == objects_.end() || !LayOutObject(dwarf, core->second, &members, &size, &type->issue))
    {
        if (type->issue.empty())
        {
            type->issue = Invalid;
        }
        return;
    }
    type->size = size;
    for (const Field& field : members)
    {
        Member member{};
        member.name = field.name;
        member.type = field.type;
        member.offset = field.offset;
        type->members.push_back(member);
    }
}

} // namespace FeatherOS::Debug
