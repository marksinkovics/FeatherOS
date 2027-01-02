#include "user/debug/swift_reflection.h"

#include "user/debug/dwarf.h"

#include <algorithm>
#include <string.h>
#include <utility>

namespace FeatherOS::Debug
{

namespace
{

constexpr size_t MaximumTypes = 4096;
constexpr uint32_t MaximumFields = 256;
constexpr size_t MaximumArguments = 8;
constexpr size_t MaximumDescriptors = 1 << 16;
constexpr int MaximumDepth = 12;
constexpr uint64_t MaximumObject = 1 << 16;
constexpr size_t MaximumMangled = 512;
constexpr size_t MaximumSpareBytes = 64;
constexpr size_t MaximumName = 256;
constexpr uint64_t ObjectHeader = 16;
constexpr uint32_t KindMask = 0x1f;
constexpr uint32_t KindModule = 0;
constexpr uint32_t KindClass = 16;
constexpr uint32_t KindStruct = 17;
constexpr uint32_t KindEnum = 18;
constexpr uint32_t KindProtocol = 3;
constexpr uint32_t GenericFlag = 0x80;
// A class's generic context header follows its 44 fixed bytes and two relative offsets (the
// instantiation cache and pattern); the parameter count is its first 16 bits.
constexpr uint64_t GenericHeader = 52;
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
    return dwarf.ImageWord(target, context) && *context != 0;
}

uint64_t RoundUp(uint64_t value, uint64_t align)
{
    return align <= 1 ? value : (value + align - 1) / align * align;
}

std::string Readable(const std::string& mangled)
{
    if (mangled.find("10Foundation") != std::string::npos)
    {
        return "Foundation type";
    }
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
    bool probing = false;
    const std::vector<Resolved>* bindings = nullptr;
    // Mangling substitutions: identifiers and entities, in the order the mangler added them.
    struct Sub
    {
        std::string text;
        bool identifier = false;
        bool bound = false;
        uint64_t context = 0;
        Resolved resolved;
    };
    std::vector<Sub> subs;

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
    boxes_.clear();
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
    if ((kind != KindClass && kind != KindStruct && kind != KindEnum && kind != KindProtocol) ||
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
    return outer + prefix +
           (kind == KindClass    ? 'C'
            : kind == KindStruct ? 'V'
            : kind == KindEnum   ? 'O'
                                 : 'P');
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
    for (uint64_t entry = dwarf.swift_protocols_.address;
         entry + 4 <= dwarf.swift_protocols_.address + dwarf.swift_protocols_.size &&
         protocols_.size() < MaximumDescriptors;
         entry += 4)
    {
        uint64_t context;
        if (Relative(dwarf, entry, &context) && context != 0)
        {
            const std::string core = CoreOf(dwarf, context, 0);
            if (!core.empty() && core.back() == 'P')
            {
                protocols_.emplace(core, context);
            }
        }
    }
    at = dwarf.swift_mpenum_.address;
    const uint64_t mp_end = at + dwarf.swift_mpenum_.size;
    for (size_t count = 0; count < MaximumDescriptors && at + 8 <= mp_end; ++count)
    {
        uint64_t name_at;
        uint32_t head;
        if (!Relative(dwarf, at, &name_at) || !ReadU32(dwarf, at + 4, &head) || (head >> 16) == 0)
        {
            break;
        }
        uint64_t context;
        std::string core;
        if (name_at != 0 && SymbolicContext(dwarf, name_at, &context))
        {
            core = CoreOf(dwarf, context, 0);
        }
        else if (name_at != 0)
        {
            ReadText(dwarf, name_at, &core);
        }
        if (!core.empty())
        {
            mpenums_.emplace(core, at);
        }
        at += 4 + static_cast<uint64_t>(head >> 16) * 4;
    }
}

bool SwiftReflection::SpareBits(const DwarfInfo& dwarf, const std::string& core, uint64_t area,
                                std::vector<uint8_t>* mask, bool* found)
{
    Index(dwarf);
    mask->clear();
    const auto record = mpenums_.find(core);
    *found = record != mpenums_.end();
    if (!*found)
    {
        return true;
    }
    uint32_t head;
    uint32_t extent;
    if (!ReadU32(dwarf, record->second + 4, &head))
    {
        return false;
    }
    if ((head & 1) == 0)
    {
        return true;
    }
    if (!ReadU32(dwarf, record->second + 8, &extent))
    {
        return false;
    }
    const uint32_t count = extent & 0xffff;
    const uint32_t offset = extent >> 16;
    if (offset + count > area || count > MaximumSpareBytes)
    {
        return false;
    }
    mask->assign(area, 0);
    for (uint32_t index = 0; index < count; ++index)
    {
        const uint8_t* byte = dwarf.ImageAt(record->second + 12 + index, 1);
        if (byte == nullptr)
        {
            return false;
        }
        (*mask)[offset + index] = *byte;
    }
    return true;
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
        resolved.dense = text != "Sb" && text != "SS";
        resolved.id = Add(dwarf, std::move(type), &resolved.issue);
        shells_[text] = resolved;
        return resolved;
    }
    Resolved unknown;
    unknown.issue = "unsupported: " + Readable(text);
    return unknown;
}

SwiftReflection::Resolved SwiftReflection::Weak(const DwarfInfo& dwarf, const Resolved& referent)
{
    Resolved resolved;
    const TypeInfo* wrapper = dwarf.Type(referent.id);
    if (wrapper == nullptr || wrapper->template_args.size() != 1 || referent.text.size() < 2 ||
        referent.text.compare(referent.text.size() - 2, 2, "Sg") != 0)
    {
        resolved.issue = "unsupported: weak reference";
        return resolved;
    }
    resolved.text = referent.text + "Xw";
    if (auto found = shells_.find(resolved.text); found != shells_.end())
    {
        return found->second;
    }
    resolved.size = 8;
    resolved.align = 8;
    TypeInfo type;
    type.kind = Kind::Struct;
    type.name = "weak";
    type.linkage = "$s" + resolved.text + "D";
    type.size = 8;
    type.template_args.push_back(wrapper->template_args[0]);
    resolved.id = Add(dwarf, std::move(type), &resolved.issue);
    shells_[resolved.text] = resolved;
    return resolved;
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
    resolved = Collection(dwarf, kind, args);
    Parser::Sub bound;
    bound.bound = true;
    bound.resolved = resolved;
    parser->subs.push_back(bound);
    return resolved;
}

SwiftReflection::Resolved SwiftReflection::Collection(const DwarfInfo& dwarf, const char* kind,
                                                      const std::vector<Resolved>& args)
{
    Resolved resolved;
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

SwiftReflection::Resolved SwiftReflection::Opaque(const DwarfInfo& dwarf, const std::string& text,
                                                  uint64_t size)
{
    Resolved resolved;
    resolved.text = text;
    resolved.size = size;
    resolved.align = 8;
    resolved.inhabitants = true;
    if (auto found = shells_.find(text); found != shells_.end())
    {
        return found->second;
    }
    TypeInfo type;
    type.kind = Kind::Struct;
    type.size = size;
    type.linkage = "$s" + text + "D";
    resolved.id = Add(dwarf, std::move(type), &resolved.issue);
    shells_[text] = resolved;
    return resolved;
}

SwiftReflection::Resolved SwiftReflection::Existential(const DwarfInfo& dwarf, uint64_t protocol)
{
    uint32_t flags;
    const std::string core = CoreOf(dwarf, protocol, 0);
    if (!ReadU32(dwarf, protocol, &flags) || core.empty())
    {
        Resolved failed;
        failed.issue = Invalid;
        return failed;
    }
    const bool class_bound = ((flags >> 16) & 1) == 0;
    return Opaque(dwarf, core.substr(0, core.size() - 1) + "_p", class_bound ? 16 : 40);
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
        if (!core.empty() && core.back() == 'P')
        {
            if (!parser->Eat('_') || !parser->Eat('p'))
            {
                resolved.issue = "unsupported: " + Readable(parser->text);
                return resolved;
            }
            return Existential(dwarf, context);
        }
        for (const BuiltinType& builtin : Builtins)
        {
            if (core == builtin.text)
            {
                return Builtin(dwarf, core);
            }
        }
        return Instance(dwarf, parser, depth, context);
    }
    if (first == 'y' &&
        (parser->Peek(1) == 'p' || (parser->Peek(1) == 'X' && parser->Peek(2) == 'l')))
    {
        const bool any = parser->Peek(1) == 'p';
        parser->at += any ? 2 : 3;
        return Opaque(dwarf, any ? "yp" : "yXl", any ? 32 : 8);
    }
    if (first == 'x' || (first == 'q' && parser->Peek(1) != 'd'))
    {
        size_t index = 0;
        ++parser->at;
        if (first == 'q')
        {
            size_t number = 0;
            while (parser->Peek() >= '0' && parser->Peek() <= '9')
            {
                number = number * 10 + static_cast<size_t>(parser->Peek() - '0');
                ++parser->at;
                if (number > MaximumFields)
                {
                    resolved.issue = Invalid;
                    return resolved;
                }
            }
            if (!parser->Eat('_'))
            {
                resolved.issue = "unsupported: " + Readable(parser->text);
                return resolved;
            }
            index = number + 1;
        }
        if (parser->bindings == nullptr || index >= parser->bindings->size())
        {
            resolved.issue = "unsupported: generic parameter";
            return resolved;
        }
        return (*parser->bindings)[index];
    }
    if ((first >= '0' && first <= '9') ||
        (first == 'A' && parser->Peek(1) >= 'A' && parser->Peek(1) <= 'Z'))
    {
        return Named(dwarf, parser, depth);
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
        Parser::Sub name;
        name.text = text.substr(1, digits - 1 + length);
        name.identifier = true;
        parser->subs.push_back(name);
        Parser::Sub entity;
        entity.text = text;
        entity.resolved = Builtin(dwarf, text);
        parser->subs.push_back(entity);
        return entity.resolved;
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
        Parser::Sub bound;
        bound.bound = true;
        bound.resolved = resolved;
        parser->subs.push_back(bound);
    }
    // Reflection keeps the sugar: `SiXSa` is [Int], `SiXSq` Int?, `SSSiXSD` [String: Int].
    while (resolved.issue.empty() && parser->Peek() == 'X' && parser->Peek(1) == 'S' &&
           (parser->Peek(2) == 'a' || parser->Peek(2) == 'q'))
    {
        const bool array = parser->Peek(2) == 'a';
        parser->at += 3;
        resolved = array ? Collection(dwarf, "Sa", {resolved}) : Wrap(dwarf, resolved);
    }
    if (resolved.issue.empty() && !parser->probing && parser->More() &&
        strchr("G_tX", parser->Peek()) == nullptr &&
        !(parser->Peek() == 'S' && parser->Peek(1) == 'g'))
    {
        // `KVXSD`: a dictionary is the key, the value, then the marker.
        const size_t at = parser->at;
        const size_t next_ref = parser->next_ref;
        const size_t subs = parser->subs.size();
        parser->probing = true;
        const Resolved value = Single(dwarf, parser, depth + 1);
        parser->probing = false;
        if (value.issue.empty() && parser->Peek() == 'X' && parser->Peek(1) == 'S' &&
            parser->Peek(2) == 'D')
        {
            parser->at += 3;
            return Collection(dwarf, "SD", {resolved, value});
        }
        parser->at = at;
        parser->next_ref = next_ref;
        parser->subs.resize(subs);
    }
    if (resolved.issue.empty() && parser->Peek() == 'X' &&
        (parser->Peek(1) == 'w' || parser->Peek(1) == 'o' || parser->Peek(1) == 'u'))
    {
        const bool weak = parser->Peek(1) == 'w';
        parser->at += 2;
        if (weak)
        {
            resolved = Weak(dwarf, resolved);
        }
    }
    return resolved;
}

SwiftReflection::Resolved SwiftReflection::Instance(const DwarfInfo& dwarf, Parser* parser,
                                                    int depth, uint64_t context)
{
    std::vector<Resolved> args;
    Resolved failed;
    if (parser->Peek() != 'y')
    {
        return Context(dwarf, context, args).self;
    }
    if (!Arguments(dwarf, parser, depth + 1, &args, &failed.issue))
    {
        return failed.issue.empty() ? Context(dwarf, context, {}).self : failed;
    }
    Parser::Sub bound;
    bound.bound = true;
    bound.resolved = Context(dwarf, context, args).self;
    parser->subs.push_back(bound);
    return bound.resolved;
}

SwiftReflection::Resolved SwiftReflection::Named(const DwarfInfo& dwarf, Parser* parser, int depth)
{
    Resolved failed;
    std::string chain;
    for (int part = 0; part < MaximumDepth; ++part)
    {
        const char letter = parser->Peek();
        if (letter == 'A' && parser->Peek(1) >= 'A' && parser->Peek(1) <= 'Z')
        {
            const size_t index = static_cast<size_t>(parser->Peek(1) - 'A');
            parser->at += 2;
            if (index >= parser->subs.size())
            {
                failed.issue = "unsupported: substitution";
                return failed;
            }
            const Parser::Sub sub = parser->subs[index];
            if (sub.identifier)
            {
                chain += sub.text;
                continue;
            }
            if (sub.bound || !chain.empty())
            {
                return sub.resolved;
            }
            return Instance(dwarf, parser, depth, sub.context);
        }
        if (letter >= '0' && letter <= '9')
        {
            size_t length = 0;
            size_t at = parser->at;
            while (at < parser->text.size() && parser->text[at] >= '0' && parser->text[at] <= '9')
            {
                length = length * 10 + static_cast<size_t>(parser->text[at] - '0');
                ++at;
                if (length > MaximumName)
                {
                    failed.issue = Invalid;
                    return failed;
                }
            }
            if (at + length > parser->text.size())
            {
                failed.issue = Invalid;
                return failed;
            }
            Parser::Sub name;
            name.text = parser->text.substr(parser->at, at + length - parser->at);
            name.identifier = true;
            chain += name.text;
            parser->subs.push_back(name);
            parser->at = at + length;
            continue;
        }
        if (letter == '_' && parser->Peek(1) == 'p' && !chain.empty())
        {
            parser->at += 2;
            Index(dwarf);
            const auto protocol = protocols_.find(chain + "P");
            if (protocol == protocols_.end())
            {
                failed.issue = "unsupported: " + Readable(chain);
                return failed;
            }
            return Existential(dwarf, protocol->second);
        }
        if (letter == 'C' || letter == 'V' || letter == 'O')
        {
            ++parser->at;
            chain += letter;
            Index(dwarf);
            auto found = contexts_.find(chain);
            if (found == contexts_.end())
            {
                failed.issue = "unsupported: " + Readable(chain);
                return failed;
            }
            Parser::Sub entity;
            entity.text = chain;
            entity.context = found->second;
            parser->subs.push_back(entity);
            return Instance(dwarf, parser, depth, found->second);
        }
        break;
    }
    failed.issue = "unsupported: " + Readable(parser->text.substr(parser->at));
    return failed;
}

bool SwiftReflection::Arguments(const DwarfInfo& dwarf, Parser* parser, int depth,
                                std::vector<Resolved>* args, std::string* issue)
{
    if (!parser->Eat('y'))
    {
        *issue = "unsupported: " + Readable(parser->text);
        return false;
    }
    while (!parser->Eat('G'))
    {
        if (args->size() >= MaximumArguments || !parser->More())
        {
            *issue = "unsupported: " + Readable(parser->text);
            return false;
        }
        args->push_back(Sequence(dwarf, parser, depth, false));
        if (!args->back().issue.empty())
        {
            *issue = args->back().issue;
            return false;
        }
    }
    return !args->empty();
}

SwiftReflection::Resolved SwiftReflection::Sequence(const DwarfInfo& dwarf, Parser* parser,
                                                    int depth, bool labels)
{
    Resolved first = Single(dwarf, parser, depth);
    const char next = parser->Peek();
    if (!first.issue.empty() || (next != '_' && !(labels && next >= '0' && next <= '9')))
    {
        return first;
    }
    TypeInfo tuple;
    tuple.kind = Kind::Struct;
    Resolved resolved;
    resolved.inhabitants = false;
    resolved.dense = true;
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
        resolved.dense =
            resolved.dense && element.dense && offset == RoundUp(offset, element.align);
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

SwiftReflection::Resolved SwiftReflection::FromMangled(const DwarfInfo& dwarf, uint64_t address,
                                                       const std::vector<Resolved>& bindings)
{
    Resolved resolved;
    Parser parser;
    parser.bindings = &bindings;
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
    nominal->self.dense = count != 0;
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
        const Resolved type = FromMangled(dwarf, type_at, nominal->args);
        if (!type.issue.empty())
        {
            nominal->self.issue = type.issue;
            return;
        }
        nominal->self.dense =
            nominal->self.dense && type.dense && offset == RoundUp(offset, type.align);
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
    std::vector<Resolved> payloads;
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
            Resolved payload;
            one.indirect = (flags & 1) != 0;
            if (one.indirect)
            {
                TypeInfo box;
                box.kind = Kind::Struct;
                box.lazy = true;
                payload.size = 8;
                payload.align = 8;
                payload.inhabitants = true;
                payload.id = Add(dwarf, std::move(box), &payload.issue);
                boxes_[payload.id] = BoxKey{type_at, nominal->args};
            }
            else
            {
                payload = FromMangled(dwarf, type_at, nominal->args);
            }
            if (!payload.issue.empty())
            {
                nominal->self.issue = payload.issue;
                return;
            }
            one.payload = payload.id;
            payloads.push_back(payload);
        }
        nominal->cases.push_back(one);
    }
    if (payloads.empty())
    {
        nominal->self.size = count <= 1 ? 0 : count <= 256 ? 1 : 2;
        nominal->self.align = std::max<uint64_t>(nominal->self.size, 1);
        nominal->self.inhabitants = count > 1 && count < 256;
        return;
    }
    if (payloads.size() == 1)
    {
        const Resolved& payload = payloads[0];
        nominal->self.align = payload.align;
        nominal->self.inhabitants = true;
        nominal->self.size = (count == 1 || payload.inhabitants) ? payload.size : payload.size + 1;
        return;
    }
    // Several payloads share the payload area. The tag goes into the spare bits every payload has
    // in common (the swift5_mpenum record), else into an extra byte after the area.
    uint64_t area = 0;
    uint64_t align = 1;
    for (const Resolved& payload : payloads)
    {
        area = std::max(area, payload.size);
        align = std::max(align, payload.align);
    }
    const size_t empties = count - payloads.size();
    std::vector<uint8_t> spare;
    bool found = false;
    if (!SpareBits(dwarf, nominal->core, area, &spare, &found))
    {
        nominal->self.issue = Invalid;
        return;
    }
    uint64_t spare_count = 0;
    for (const uint8_t byte : spare)
    {
        spare_count += static_cast<uint64_t>(__builtin_popcount(byte));
    }
    const uint64_t payload_bits = area * 8 - spare_count;
    const uint64_t case_bits = std::min<uint64_t>(payload_bits, 32);
    uint64_t tags = payloads.size();
    if (empties != 0)
    {
        tags += case_bits >= 32 ? 1 : ((empties + (1ULL << case_bits) - 1) >> case_bits);
    }
    uint64_t tag_bits = 0;
    while ((1ULL << tag_bits) < tags)
    {
        ++tag_bits;
    }
    if (spare_count != 0)
    {
        if (spare_count < tag_bits)
        {
            nominal->self.issue = "unsupported: enum payload";
            return;
        }
        nominal->spare = std::move(spare);
        nominal->tag_bits = static_cast<uint8_t>(tag_bits);
        nominal->case_bits = static_cast<uint8_t>(case_bits);
        nominal->self.size = area;
        nominal->self.align = align;
        nominal->self.inhabitants = tags < (1ULL << tag_bits);
        return;
    }
    bool dense = found;
    for (const Resolved& payload : payloads)
    {
        dense = dense || (payload.dense && payload.size == area);
    }
    if (!dense || tags > 255 || (!found && empties != 0 && area < 4))
    {
        nominal->self.issue = "unsupported: enum payload";
        return;
    }
    nominal->tag_offset = static_cast<uint32_t>(area);
    nominal->tag_bytes = 1;
    nominal->case_bits = static_cast<uint8_t>(case_bits);
    nominal->self.size = area + 1;
    nominal->self.align = align;
    nominal->self.inhabitants = true;
}

SwiftReflection::Nominal& SwiftReflection::Context(const DwarfInfo& dwarf, uint64_t context,
                                                   const std::vector<Resolved>& args)
{
    std::string argument_text;
    for (const Resolved& arg : args)
    {
        argument_text += arg.text;
    }
    auto [found, inserted] = nominals_.try_emplace({context, argument_text});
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
    nominal.args = args;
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
    if (((flags & GenericFlag) != 0) == args.empty())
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
    if (!args.empty())
    {
        nominal.self.text += "y" + argument_text + "G";
    }
    TypeInfo type;
    type.kind = Kind::Struct;
    type.name = nominal.name;
    type.linkage = "$s" + nominal.self.text + "D";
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
        objects_[nominal.object] = ObjectKey{context, args};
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
        type->swift_tag_offset = nominal.tag_offset;
        type->swift_tag_bytes = nominal.tag_bytes;
        type->swift_spare = nominal.spare;
        type->swift_tag_bits = nominal.tag_bits;
        type->swift_case_bits = nominal.case_bits;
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
    if (type->kind == Kind::Struct && type->size == 0 && type->members.empty())
    {
        // The compiler emits the unsafe pointer types without a size.
        const std::string& name = type->name;
        if (name == "UnsafePointer" || name == "UnsafeMutablePointer" ||
            name == "UnsafeRawPointer" || name == "UnsafeMutableRawPointer")
        {
            type->size = 8;
        }
        else if (name == "UnsafeBufferPointer" || name == "UnsafeMutableBufferPointer")
        {
            type->size = 16;
        }
    }
    const std::string& link = type->linkage.empty() ? type->name : type->linkage;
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
        if (core[0] >= '0' && core[0] <= '9')
        {
            Parser parser;
            parser.text = core;
            const Resolved named = Sequence(dwarf, &parser, 0);
            const TypeInfo* shell =
                named.issue.empty() && !parser.More() ? dwarf.Type(named.id) : nullptr;
            if (shell == nullptr)
            {
                type->issue = named.issue.empty() ? "unsupported: " + Readable(link) : named.issue;
                return;
            }
            if (type->size != 0 && shell->issue.empty() && shell->object == 0 &&
                type->size != shell->size)
            {
                type->issue = "unsupported: layout";
                return;
            }
            type->linkage = link;
            type->size = shell->size;
            type->name = shell->name;
            type->members = shell->members;
            type->swift_enum = shell->swift_enum;
            type->cases = shell->cases;
            type->swift_tag_offset = shell->swift_tag_offset;
            type->swift_tag_bytes = shell->swift_tag_bytes;
            type->object = shell->object;
            type->issue = shell->issue;
            return;
        }
        if (core.back() == 't' && core.find('_') != std::string::npos)
        {
            ApplyTuple(dwarf, core, type);
        }
        return;
    }
    const Nominal& nominal = Context(dwarf, context->second, {});
    if (nominal.self.issue.empty() && type->size != 0 && nominal.letter != 'C' &&
        type->size != nominal.self.size)
    {
        type->issue = "unsupported: layout";
        return;
    }
    Apply(dwarf, nominal, type);
}

bool SwiftReflection::LayOutObject(const DwarfInfo& dwarf, const ObjectKey& key,
                                   std::vector<Field>* members, uint64_t* size, std::string* issue)
{
    std::vector<uint64_t> chain;
    uint64_t context = key.context;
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
            const Resolved type = FromMangled(dwarf, type_at, key.args);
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

uint64_t SwiftReflection::ContextOf(const DwarfInfo& dwarf, const std::string& core)
{
    Index(dwarf);
    auto found = contexts_.find(core);
    return found == contexts_.end() ? 0 : found->second;
}

uint64_t SwiftReflection::DynamicClass(const DwarfInfo& dwarf, uint64_t descriptor,
                                       std::string* name)
{
    Index(dwarf);
    uint32_t flags;
    if (descriptors_.find(descriptor) == descriptors_.end() ||
        !ReadU32(dwarf, descriptor, &flags) || (flags & KindMask) != KindClass ||
        (flags & GenericFlag) != 0)
    {
        return 0;
    }
    const Nominal& nominal = Context(dwarf, descriptor, {});
    if (nominal.letter != 'C' || !nominal.self.issue.empty())
    {
        return 0;
    }
    *name = nominal.name;
    return nominal.object;
}

SwiftReflection::Resolved SwiftReflection::OfDescriptor(const DwarfInfo& dwarf, uint64_t descriptor)
{
    Resolved none;
    static const struct
    {
        const char* core;
        const char* text;
    } scalars[] = {
        {"s3IntV", "Si"},           {"s4UIntV", "Su"},          {"s6DoubleV", "Sd"},
        {"s5FloatV", "Sf"},         {"s4BoolV", "Sb"},          {"s6StringV", "SS"},
        {"s4Int8V", "s4Int8V"},     {"s5Int16V", "s5Int16V"},   {"s5Int32V", "s5Int32V"},
        {"s5Int64V", "s5Int64V"},   {"s5UInt8V", "s5UInt8V"},   {"s6UInt16V", "s6UInt16V"},
        {"s6UInt32V", "s6UInt32V"}, {"s6UInt64V", "s6UInt64V"},
    };
    Index(dwarf);
    uint32_t flags;
    if (!ReadU32(dwarf, descriptor, &flags))
    {
        none.issue = Invalid;
        return none;
    }
    const std::string core = CoreOf(dwarf, descriptor, 0);
    for (const auto& scalar : scalars)
    {
        if (core == scalar.core)
        {
            return Builtin(dwarf, scalar.text);
        }
    }
    if ((flags & GenericFlag) != 0)
    {
        none.issue = "unsupported: generic " + Readable(core);
        return none;
    }
    const Nominal& nominal = Context(dwarf, descriptor, {});
    if (!nominal.self.issue.empty() || nominal.self.id == 0)
    {
        none.issue = nominal.self.issue.empty() ? Invalid : nominal.self.issue;
        return none;
    }
    return nominal.self;
}

uint64_t SwiftReflection::TypeOfDescriptor(const DwarfInfo& dwarf, uint64_t descriptor,
                                           std::string* issue)
{
    const Resolved resolved = OfDescriptor(dwarf, descriptor);
    *issue = resolved.issue;
    return resolved.issue.empty() ? resolved.id : 0;
}

bool SwiftReflection::GenericShape(const DwarfInfo& dwarf, uint64_t descriptor,
                                   uint32_t* parameters, uint32_t* offset)
{
    Index(dwarf);
    uint32_t flags;
    uint32_t positive;
    uint32_t immediate;
    uint32_t header;
    if (descriptors_.find(descriptor) == descriptors_.end() ||
        !ReadU32(dwarf, descriptor, &flags) || (flags & KindMask) != KindClass ||
        (flags & GenericFlag) == 0 || !ReadU32(dwarf, descriptor + 28, &positive) ||
        !ReadU32(dwarf, descriptor + 32, &immediate) ||
        !ReadU32(dwarf, descriptor + GenericHeader, &header))
    {
        return false;
    }
    *parameters = header & 0xffff;
    *offset = positive - immediate;
    return *parameters != 0 && *parameters <= MaximumArguments && immediate <= positive;
}

uint64_t SwiftReflection::DynamicGeneric(const DwarfInfo& dwarf, uint64_t descriptor,
                                         const std::vector<uint64_t>& arguments, std::string* name)
{
    std::vector<Resolved> args;
    for (const uint64_t argument : arguments)
    {
        args.push_back(OfDescriptor(dwarf, argument));
        if (!args.back().issue.empty())
        {
            return 0;
        }
    }
    const Nominal& nominal = Context(dwarf, descriptor, args);
    if (nominal.letter != 'C' || !nominal.self.issue.empty())
    {
        return 0;
    }
    *name = nominal.name;
    return nominal.object;
}

void SwiftReflection::FillObject(const DwarfInfo& dwarf, uint64_t id, TypeInfo* type)
{
    type->lazy = false;
    if (auto box = boxes_.find(id); box != boxes_.end())
    {
        const Resolved payload = FromMangled(dwarf, box->second.type_at, box->second.args);
        const TypeInfo* shell = payload.issue.empty() ? dwarf.Type(payload.id) : nullptr;
        if (shell == nullptr)
        {
            type->issue = payload.issue.empty() ? Invalid : payload.issue;
            return;
        }
        *type = *shell;
        return;
    }
    auto object = objects_.find(id);
    std::vector<Field> members;
    uint64_t size = 0;
    if (object == objects_.end() ||
        !LayOutObject(dwarf, object->second, &members, &size, &type->issue))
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
