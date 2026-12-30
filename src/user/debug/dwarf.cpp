#include "user/debug/dwarf.h"

#include <algorithm>
#include <string.h>

namespace FeatherOS::Debug
{

namespace
{

struct ElfHeader
{
    uint8_t identification[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t program_offset;
    uint64_t section_offset;
    uint32_t flags;
    uint16_t header_size;
    uint16_t program_size;
    uint16_t program_count;
    uint16_t section_size;
    uint16_t section_count;
    uint16_t name_index;
};

struct ElfSection
{
    uint32_t name;
    uint32_t type;
    uint64_t flags;
    uint64_t address;
    uint64_t offset;
    uint64_t size;
    uint32_t link;
    uint32_t info;
    uint64_t alignment;
    uint64_t entry_size;
};

constexpr uint64_t SectionCompressed = 1ULL << 11;
constexpr uint64_t SectionAllocated = 1ULL << 1;
constexpr uint32_t SectionNoBits = 8;

constexpr uint32_t TagArray = 0x01;
constexpr uint32_t TagClass = 0x02;
constexpr uint32_t TagEnumeration = 0x04;
constexpr uint32_t TagParameter = 0x05;
constexpr uint32_t TagLexicalBlock = 0x0b;
constexpr uint32_t TagMember = 0x0d;
constexpr uint32_t TagInheritance = 0x1c;
constexpr uint32_t TagPtrToMember = 0x1f;
constexpr uint32_t TagTemplateType = 0x2f;
constexpr uint32_t TagPointer = 0x0f;
constexpr uint32_t TagReference = 0x10;
constexpr uint32_t TagCompileUnit = 0x11;
constexpr uint32_t TagStructure = 0x13;
constexpr uint32_t TagSubroutineType = 0x15;
constexpr uint32_t TagTypedef = 0x16;
constexpr uint32_t TagUnion = 0x17;
constexpr uint32_t TagSubrange = 0x21;
constexpr uint32_t TagBase = 0x24;
constexpr uint32_t TagConst = 0x26;
constexpr uint32_t TagEnumerator = 0x28;
constexpr uint32_t TagSubprogram = 0x2e;
constexpr uint32_t TagVariable = 0x34;
constexpr uint32_t TagVolatile = 0x35;
constexpr uint32_t TagRestrict = 0x37;
constexpr uint32_t TagRvalueReference = 0x42;
constexpr uint32_t TagAtomic = 0x47;

constexpr uint16_t AtLocation = 0x02;
constexpr uint16_t AtName = 0x03;
constexpr uint16_t AtByteSize = 0x0b;
constexpr uint16_t AtBitSize = 0x0d;
constexpr uint16_t AtStatementList = 0x10;
constexpr uint16_t AtLowPc = 0x11;
constexpr uint16_t AtHighPc = 0x12;
constexpr uint16_t AtCompDir = 0x1b;
constexpr uint16_t AtConstValue = 0x1c;
constexpr uint16_t AtUpperBound = 0x2f;
constexpr uint16_t AtAbstractOrigin = 0x31;
constexpr uint16_t AtCount = 0x37;
constexpr uint16_t AtMemberLocation = 0x38;
constexpr uint16_t AtDeclaration = 0x3c;
constexpr uint16_t AtLinkageName = 0x6e;
constexpr uint16_t AtDeclFile = 0x3a;
constexpr uint16_t AtDeclLine = 0x3b;
constexpr uint16_t AtEncoding = 0x3e;
constexpr uint16_t AtFrameBase = 0x40;
constexpr uint16_t AtSpecification = 0x47;
constexpr uint16_t AtType = 0x49;
constexpr uint16_t AtDataBitOffset = 0x6b;
constexpr uint16_t AtStrOffsetsBase = 0x72;
constexpr uint16_t AtAddrBase = 0x73;

constexpr uint16_t FormAddr = 0x01;
constexpr uint16_t FormBlock2 = 0x03;
constexpr uint16_t FormBlock4 = 0x04;
constexpr uint16_t FormData2 = 0x05;
constexpr uint16_t FormData4 = 0x06;
constexpr uint16_t FormData8 = 0x07;
constexpr uint16_t FormString = 0x08;
constexpr uint16_t FormBlock = 0x09;
constexpr uint16_t FormBlock1 = 0x0a;
constexpr uint16_t FormData1 = 0x0b;
constexpr uint16_t FormFlag = 0x0c;
constexpr uint16_t FormSdata = 0x0d;
constexpr uint16_t FormStrp = 0x0e;
constexpr uint16_t FormUdata = 0x0f;
constexpr uint16_t FormRefAddr = 0x10;
constexpr uint16_t FormRef1 = 0x11;
constexpr uint16_t FormRef2 = 0x12;
constexpr uint16_t FormRef4 = 0x13;
constexpr uint16_t FormRef8 = 0x14;
constexpr uint16_t FormRefUdata = 0x15;
constexpr uint16_t FormIndirect = 0x16;
constexpr uint16_t FormSecOffset = 0x17;
constexpr uint16_t FormExprloc = 0x18;
constexpr uint16_t FormFlagPresent = 0x19;
constexpr uint16_t FormStrx = 0x1a;
constexpr uint16_t FormAddrx = 0x1b;
constexpr uint16_t FormRefSup4 = 0x1c;
constexpr uint16_t FormStrpSup = 0x1d;
constexpr uint16_t FormData16 = 0x1e;
constexpr uint16_t FormLineStrp = 0x1f;
constexpr uint16_t FormRefSig8 = 0x20;
constexpr uint16_t FormImplicitConst = 0x21;
constexpr uint16_t FormLoclistx = 0x22;
constexpr uint16_t FormRnglistx = 0x23;
constexpr uint16_t FormRefSup8 = 0x24;
constexpr uint16_t FormStrx1 = 0x25;
constexpr uint16_t FormStrx4 = 0x28;
constexpr uint16_t FormAddrx1 = 0x29;
constexpr uint16_t FormAddrx4 = 0x2c;

constexpr size_t MaximumAbbrevCode = 1U << 20;
constexpr int MaximumNameDepth = 4;

} // namespace

struct DwarfInfo::Reader
{
    const uint8_t* data;
    size_t size;
    size_t position;
    bool failed = false;

    Reader(const uint8_t* bytes, size_t length, size_t at = 0)
        : data(bytes), size(length), position(at)
    {
    }
    bool Done() const
    {
        return failed || position >= size;
    }
    bool Have(uint64_t count)
    {
        if (failed || count > size - std::min(position, size))
        {
            failed = true;
            return false;
        }
        return true;
    }
    uint64_t Unsigned(size_t bytes)
    {
        uint64_t value = 0;
        if (Have(bytes))
        {
            memcpy(&value, data + position, bytes);
            position += bytes;
        }
        return value;
    }
    uint64_t U8()
    {
        return Unsigned(1);
    }
    uint64_t U16()
    {
        return Unsigned(2);
    }
    uint64_t U32()
    {
        return Unsigned(4);
    }
    uint64_t U64()
    {
        return Unsigned(8);
    }
    uint64_t Uleb()
    {
        uint64_t value = 0;
        unsigned shift = 0;
        for (;;)
        {
            if (!Have(1))
            {
                return 0;
            }
            const uint8_t byte = data[position++];
            if (shift < 64)
            {
                value |= static_cast<uint64_t>(byte & 0x7f) << shift;
            }
            shift += 7;
            if ((byte & 0x80) == 0)
            {
                return value;
            }
        }
    }
    int64_t Sleb()
    {
        int64_t value = 0;
        unsigned shift = 0;
        for (;;)
        {
            if (!Have(1))
            {
                return 0;
            }
            const uint8_t byte = data[position++];
            if (shift < 64)
            {
                value |= static_cast<int64_t>(byte & 0x7f) << shift;
            }
            shift += 7;
            if ((byte & 0x80) == 0)
            {
                if (shift < 64 && (byte & 0x40) != 0)
                {
                    value |= -(static_cast<int64_t>(1) << shift);
                }
                return value;
            }
        }
    }
    const char* String()
    {
        if (failed || position >= size)
        {
            failed = true;
            return "";
        }
        const char* text = reinterpret_cast<const char*>(data + position);
        const size_t length = strnlen(text, size - position);
        if (position + length >= size)
        {
            failed = true;
            return "";
        }
        position += length + 1;
        return text;
    }
    void Skip(uint64_t count)
    {
        if (Have(count))
        {
            position += count;
        }
    }
};

const DwarfInfo::Value* DwarfInfo::Die::Get(uint16_t name) const
{
    for (const Attribute& attribute : attributes)
    {
        if (attribute.name == name)
        {
            return &attribute.value;
        }
    }
    return nullptr;
}

namespace
{

const char* TextAt(const uint8_t* data, size_t size, uint64_t offset)
{
    if (offset >= size)
    {
        return "";
    }
    const char* text = reinterpret_cast<const char*>(data + offset);
    return strnlen(text, size - offset) < size - offset ? text : "";
}

} // namespace

bool DwarfInfo::Load(std::vector<uint8_t> image)
{
    image_ = std::move(image);
    info_ = abbrev_ = str_ = line_ = line_str_ = eh_frame_ = debug_frame_ = str_offsets_ = addr_ =
        Section();
    units_.clear();
    abbrev_tables_.clear();
    abbrev_offsets_.clear();
    rows_.clear();
    files_.clear();
    unit_files_.clear();
    functions_.clear();
    globals_.clear();
    types_.clear();
    pointers_.clear();
    allocated_.clear();
    swift_fields_ = Section();
    swift_mpenum_ = Section();
    swift_protocols_ = Section();
    relocations_ = Section();
    swift_.Reset();
    cies_.clear();
    fdes_.clear();
    frames_loaded_ = false;

    ElfHeader header;
    if (image_.size() < sizeof(header))
    {
        return false;
    }
    memcpy(&header, image_.data(), sizeof(header));
    if (memcmp(header.identification,
               "\x7f"
               "ELF",
               4) != 0 ||
        header.identification[4] != 2 || header.identification[5] != 1 ||
        header.section_size != sizeof(ElfSection) || header.section_offset > image_.size() ||
        static_cast<uint64_t>(header.section_count) * sizeof(ElfSection) >
            image_.size() - header.section_offset ||
        header.name_index >= header.section_count)
    {
        return false;
    }
    auto section_at = [&](uint32_t index)
    {
        ElfSection section;
        memcpy(&section, image_.data() + header.section_offset + index * sizeof(ElfSection),
               sizeof(section));
        return section;
    };
    const ElfSection names = section_at(header.name_index);
    if (names.offset > image_.size() || names.size > image_.size() - names.offset)
    {
        return false;
    }
    for (uint32_t index = 0; index < header.section_count; ++index)
    {
        const ElfSection section = section_at(index);
        if (section.type == SectionNoBits || section.offset > image_.size() ||
            section.size > image_.size() - section.offset)
        {
            continue;
        }
        const std::string name = TextAt(image_.data() + names.offset, names.size, section.name);
        if ((section.flags & SectionAllocated) != 0)
        {
            Section range;
            range.data = image_.data() + section.offset;
            range.size = section.size;
            range.address = section.address;
            allocated_.push_back(range);
            if (name == "swift5_fieldmd")
            {
                swift_fields_ = range;
            }
            else if (name == "swift5_protocols")
            {
                swift_protocols_ = range;
            }
            else if (name == "swift5_mpenum")
            {
                swift_mpenum_ = range;
            }
            else if (name == ".rela.dyn")
            {
                relocations_ = range;
            }
        }
        Section* target = name == ".debug_info"          ? &info_
                          : name == ".debug_abbrev"      ? &abbrev_
                          : name == ".debug_str"         ? &str_
                          : name == ".debug_line"        ? &line_
                          : name == ".debug_line_str"    ? &line_str_
                          : name == ".debug_str_offsets" ? &str_offsets_
                          : name == ".debug_addr"        ? &addr_
                          : name == ".eh_frame"          ? &eh_frame_
                          : name == ".debug_frame"       ? &debug_frame_
                                                         : nullptr;
        if (target == nullptr || (section.flags & SectionCompressed) != 0)
        {
            continue;
        }
        target->data = image_.data() + section.offset;
        target->size = section.size;
        target->address = section.address;
    }
    if (info_.size == 0 || abbrev_.size == 0 || line_.size == 0)
    {
        return false;
    }
    if (!LoadUnits())
    {
        return false;
    }
    std::stable_sort(rows_.begin(), rows_.end(),
                     [](const Row& left, const Row& right)
                     {
                         if (left.address != right.address)
                         {
                             return left.address < right.address;
                         }
                         return left.end && !right.end;
                     });
    std::sort(functions_.begin(), functions_.end(),
              [](const Function& left, const Function& right) { return left.low < right.low; });
    return !rows_.empty();
}

bool DwarfInfo::ReadUnitHeader(Reader* reader, Unit* unit)
{
    unit->offset = reader->position;
    const uint64_t length = reader->U32();
    if (length == 0xffffffffULL || length < 7 || !reader->Have(length))
    {
        return false;
    }
    unit->end = reader->position + length;
    unit->version = static_cast<uint16_t>(reader->U16());
    uint64_t abbrev_offset;
    if (unit->version >= 5)
    {
        const uint64_t type = reader->U8();
        unit->address_size = static_cast<uint8_t>(reader->U8());
        abbrev_offset = reader->U32();
        if (type == 4 || type == 5)
        {
            reader->Skip(8);
        }
        else if (type == 2 || type == 6)
        {
            reader->Skip(12);
        }
    }
    else if (unit->version >= 2)
    {
        abbrev_offset = reader->U32();
        unit->address_size = static_cast<uint8_t>(reader->U8());
    }
    else
    {
        return false;
    }
    unit->first = reader->position;
    unit->string_base = 8;
    unit->address_base = 8;
    if (reader->failed || unit->address_size == 0 || unit->address_size > 8)
    {
        return false;
    }
    return LoadAbbrevs(abbrev_offset, &unit->abbrevs);
}

bool DwarfInfo::LoadAbbrevs(uint64_t offset, size_t* index)
{
    if (auto found = abbrev_offsets_.find(offset); found != abbrev_offsets_.end())
    {
        *index = found->second;
        return true;
    }
    Reader reader(abbrev_.data, abbrev_.size, offset);
    if (offset >= abbrev_.size)
    {
        return false;
    }
    std::vector<Abbrev> table;
    for (;;)
    {
        const uint64_t code = reader.Uleb();
        if (reader.failed)
        {
            return false;
        }
        if (code == 0)
        {
            break;
        }
        if (code > MaximumAbbrevCode)
        {
            return false;
        }
        if (table.size() <= code)
        {
            table.resize(code + 1);
        }
        Abbrev& abbrev = table[code];
        abbrev.valid = true;
        abbrev.tag = static_cast<uint32_t>(reader.Uleb());
        abbrev.children = reader.U8() != 0;
        for (;;)
        {
            const uint64_t name = reader.Uleb();
            const uint64_t form = reader.Uleb();
            int64_t implicit = 0;
            if (form == FormImplicitConst)
            {
                implicit = reader.Sleb();
            }
            if (reader.failed)
            {
                return false;
            }
            if (name == 0 && form == 0)
            {
                break;
            }
            abbrev.attributes.push_back(
                {static_cast<uint16_t>(name), static_cast<uint16_t>(form), implicit});
        }
    }
    abbrev_tables_.push_back(std::move(table));
    *index = abbrev_tables_.size() - 1;
    abbrev_offsets_[offset] = *index;
    return true;
}

bool DwarfInfo::ReadValue(const Unit& unit, Reader* reader, uint16_t form, int64_t implicit,
                          Value* value) const
{
    value->form = form;
    value->present = true;
    switch (form)
    {
    case FormAddr:
        value->number = reader->Unsigned(unit.address_size);
        break;
    case FormBlock2:
    case FormBlock4:
    case FormBlock1:
    case FormBlock:
    case FormExprloc:
        value->length = form == FormBlock2   ? reader->U16()
                        : form == FormBlock4 ? reader->U32()
                        : form == FormBlock1 ? reader->U8()
                                             : reader->Uleb();
        if (reader->Have(value->length))
        {
            value->block = reader->data + reader->position;
            reader->position += value->length;
        }
        break;
    case FormData1:
    case FormFlag:
        value->number = reader->U8();
        break;
    case FormData2:
        value->number = reader->U16();
        break;
    case FormData4:
        value->number = reader->U32();
        break;
    case FormData8:
        value->number = reader->U64();
        break;
    case FormData16:
        reader->Skip(16);
        break;
    case FormSdata:
        value->number = static_cast<uint64_t>(reader->Sleb());
        break;
    case FormUdata:
    case FormStrx:
    case FormAddrx:
    case FormLoclistx:
    case FormRnglistx:
        value->number = reader->Uleb();
        break;
    case FormString:
        value->text = reader->String();
        break;
    case FormStrp:
        value->text = TextAt(str_.data, str_.size, reader->U32());
        break;
    case FormLineStrp:
        value->text = TextAt(line_str_.data, line_str_.size, reader->U32());
        break;
    case FormStrpSup:
    case FormSecOffset:
    case FormRefSup4:
        value->number = reader->U32();
        break;
    case FormRefSup8:
    case FormRefSig8:
        value->number = reader->U64();
        break;
    case FormRefAddr:
        value->number = unit.version <= 2 ? reader->Unsigned(unit.address_size) : reader->U32();
        break;
    case FormRef1:
        value->number = unit.offset + reader->U8();
        break;
    case FormRef2:
        value->number = unit.offset + reader->U16();
        break;
    case FormRef4:
        value->number = unit.offset + reader->U32();
        break;
    case FormRef8:
        value->number = unit.offset + reader->U64();
        break;
    case FormRefUdata:
        value->number = unit.offset + reader->Uleb();
        break;
    case FormFlagPresent:
        value->number = 1;
        break;
    case FormImplicitConst:
        value->number = static_cast<uint64_t>(implicit);
        break;
    case FormIndirect:
        return ReadValue(unit, reader, static_cast<uint16_t>(reader->Uleb()), 0, value);
    default:
        if (form >= FormStrx1 && form <= FormStrx4)
        {
            value->number = reader->Unsigned(form - FormStrx1 + 1);
        }
        else if (form >= FormAddrx1 && form <= FormAddrx4)
        {
            value->number = reader->Unsigned(form - FormAddrx1 + 1);
        }
        else
        {
            reader->failed = true;
        }
        break;
    }
    return !reader->failed;
}

bool DwarfInfo::ReadDie(const Unit& unit, Reader* reader, Die* die) const
{
    die->offset = reader->position;
    const uint64_t code = reader->Uleb();
    die->attributes.clear();
    if (reader->failed)
    {
        return false;
    }
    if (code == 0)
    {
        die->tag = 0;
        die->children = false;
        return true;
    }
    const std::vector<Abbrev>& table = abbrev_tables_[unit.abbrevs];
    if (code >= table.size() || !table[code].valid)
    {
        return false;
    }
    const Abbrev& abbrev = table[code];
    die->tag = abbrev.tag;
    die->children = abbrev.children;
    for (const AbbrevAttribute& attribute : abbrev.attributes)
    {
        Attribute entry;
        entry.name = attribute.name;
        if (!ReadValue(unit, reader, attribute.form, attribute.implicit, &entry.value))
        {
            return false;
        }
        die->attributes.push_back(entry);
    }
    uint64_t string_base = unit.string_base;
    uint64_t address_base = unit.address_base;
    for (const Attribute& attribute : die->attributes)
    {
        if (attribute.name == AtStrOffsetsBase)
        {
            string_base = attribute.value.number;
        }
        else if (attribute.name == AtAddrBase)
        {
            address_base = attribute.value.number;
        }
    }
    for (Attribute& attribute : die->attributes)
    {
        Value& value = attribute.value;
        if (value.form == FormStrx || (value.form >= FormStrx1 && value.form <= FormStrx4))
        {
            const uint64_t at = string_base + value.number * 4;
            value.text = at + 4 <= str_offsets_.size
                             ? TextAt(str_.data, str_.size,
                                      Reader(str_offsets_.data, str_offsets_.size, at).U32())
                             : "";
            value.form = FormString;
        }
        else if (value.form == FormAddrx || (value.form >= FormAddrx1 && value.form <= FormAddrx4))
        {
            const uint64_t at = address_base + value.number * unit.address_size;
            value.number = at + unit.address_size <= addr_.size
                               ? Reader(addr_.data, addr_.size, at).Unsigned(unit.address_size)
                               : 0;
            value.form = FormAddr;
        }
    }
    return true;
}

const DwarfInfo::Unit* DwarfInfo::UnitAt(uint64_t offset) const
{
    auto after =
        std::upper_bound(units_.begin(), units_.end(), offset,
                         [](uint64_t value, const Unit& unit) { return value < unit.offset; });
    if (after == units_.begin())
    {
        return nullptr;
    }
    const Unit* unit = &*(after - 1);
    return offset < unit->end ? unit : nullptr;
}

bool DwarfInfo::ReadDieAt(uint64_t offset, Die* die, const Unit** unit_out) const
{
    const Unit* unit = UnitAt(offset);
    if (unit == nullptr || offset < unit->first)
    {
        return false;
    }
    Reader reader(info_.data, unit->end, offset);
    if (unit_out != nullptr)
    {
        *unit_out = unit;
    }
    return ReadDie(*unit, &reader, die) && die->tag != 0;
}

std::string DwarfInfo::NameOf(const Die& die, int depth) const
{
    if (const Value* name = die.Get(AtName); name != nullptr && name->text != nullptr)
    {
        return name->text;
    }
    for (const uint16_t link : {AtSpecification, AtAbstractOrigin})
    {
        const Value* reference = die.Get(link);
        Die other;
        if (reference != nullptr && depth < MaximumNameDepth &&
            ReadDieAt(reference->number, &other))
        {
            return NameOf(other, depth + 1);
        }
    }
    return "";
}

bool DwarfInfo::LoadUnits()
{
    Reader reader(info_.data, info_.size);
    Die die;
    while (!reader.Done())
    {
        Unit unit;
        if (!ReadUnitHeader(&reader, &unit))
        {
            return !units_.empty();
        }
        units_.push_back(unit);
        const Unit& stored = units_.back();
        reader.position = stored.first;
        Reader walk(info_.data, stored.end, stored.first);
        int depth = 0;
        int function_depth = -1;
        bool root = true;
        std::string name;
        std::string comp_dir;
        uint64_t stmt_list = UINT64_MAX;
        while (!walk.Done())
        {
            if (!ReadDie(stored, &walk, &die))
            {
                break;
            }
            if (die.tag == 0)
            {
                if (--depth <= 0)
                {
                    break;
                }
                if (function_depth >= 0 && depth < function_depth)
                {
                    function_depth = -1;
                }
                continue;
            }
            if (root && die.tag == TagCompileUnit)
            {
                root = false;
                if (const Value* value = die.Get(AtName); value != nullptr && value->text)
                {
                    name = value->text;
                }
                if (const Value* value = die.Get(AtCompDir); value != nullptr && value->text)
                {
                    comp_dir = value->text;
                }
                if (const Value* value = die.Get(AtStatementList); value != nullptr)
                {
                    stmt_list = value->number;
                }
                units_.back().comp_dir = comp_dir;
                if (const Value* value = die.Get(AtStrOffsetsBase); value != nullptr)
                {
                    units_.back().string_base = value->number;
                }
                if (const Value* value = die.Get(AtAddrBase); value != nullptr)
                {
                    units_.back().address_base = value->number;
                }
                if (stmt_list != UINT64_MAX)
                {
                    ReadLineProgram(units_.back(), stmt_list, name);
                }
            }
            else if (function_depth < 0 && die.tag == TagSubprogram)
            {
                RecordFunction(die);
                if (die.children)
                {
                    function_depth = depth + 1;
                }
            }
            else if (function_depth < 0 && die.tag == TagVariable)
            {
                RecordGlobal(stored, die);
            }
            if (die.children)
            {
                ++depth;
            }
            else if (depth == 0)
            {
                break;
            }
        }
        reader.position = stored.end;
    }
    return !units_.empty();
}

void DwarfInfo::RecordFunction(const Die& die)
{
    const Value* low = die.Get(AtLowPc);
    const Value* high = die.Get(AtHighPc);
    if (low == nullptr || high == nullptr || low->number == 0 || die.Get(AtDeclaration) != nullptr)
    {
        return;
    }
    Function function;
    function.name = NameOf(die);
    function.low = low->number;
    function.high = high->form == FormAddr ? high->number : low->number + high->number;
    function.die = die.offset;
    if (const Value* base = die.Get(AtFrameBase); base != nullptr && base->block != nullptr)
    {
        function.frame_base.assign(base->block, base->block + base->length);
    }
    functions_.push_back(std::move(function));
}

std::vector<uint8_t> DwarfInfo::ResolveLocation(const Unit& unit, const Value& value) const
{
    std::vector<uint8_t> code(value.block, value.block + value.length);
    // DW_OP_addrx: the address is in .debug_addr; the evaluator only knows DW_OP_addr.
    if (!code.empty() && code[0] == 0xa1)
    {
        Reader reader(code.data(), code.size(), 1);
        const uint64_t index = reader.Uleb();
        const uint64_t at = unit.address_base + index * unit.address_size;
        uint64_t address = 0;
        if (!reader.failed && at + unit.address_size <= addr_.size)
        {
            address = Reader(addr_.data, addr_.size, at).Unsigned(unit.address_size);
        }
        std::vector<uint8_t> resolved(9);
        resolved[0] = 0x03;
        memcpy(resolved.data() + 1, &address, 8);
        resolved.insert(resolved.end(), code.begin() + static_cast<long>(reader.position),
                        code.end());
        return resolved;
    }
    return code;
}

void DwarfInfo::Declaration(const Unit& unit, const Die& die, Variable* variable) const
{
    const Value* file = die.Get(AtDeclFile);
    const Value* line = die.Get(AtDeclLine);
    const auto base = unit_files_.find(unit.offset);
    if (file == nullptr || line == nullptr || base == unit_files_.end())
    {
        return;
    }
    const uint64_t index = base->second + file->number;
    if (index < files_.size())
    {
        variable->decl_file = static_cast<uint32_t>(index);
        variable->decl_line = static_cast<uint32_t>(line->number);
    }
}

void DwarfInfo::RecordGlobal(const Unit& unit, const Die& die)
{
    const Value* location = die.Get(AtLocation);
    const Value* type = die.Get(AtType);
    if (location == nullptr || location->block == nullptr || location->length == 0 ||
        (location->block[0] != 0x03 && location->block[0] != 0xa1) ||
        die.Get(AtDeclaration) != nullptr)
    {
        return;
    }
    Variable variable;
    variable.name = NameOf(die);
    variable.type = type != nullptr ? type->number : 0;
    variable.location = ResolveLocation(unit, *location);
    variable.parameter = false;
    variable.depth = 0;
    Declaration(unit, die, &variable);
    if (!variable.name.empty())
    {
        globals_.push_back({std::move(variable)});
    }
}

namespace
{

std::string JoinPath(const std::string& directory, const std::string& name)
{
    if (!name.empty() && name[0] == '/')
    {
        return name;
    }
    if (directory.empty())
    {
        return name;
    }
    return directory.back() == '/' ? directory + name : directory + "/" + name;
}

} // namespace

bool DwarfInfo::ReadLineProgram(const Unit& unit, uint64_t offset, const std::string& unit_name)
{
    if (offset >= line_.size)
    {
        return false;
    }
    Reader reader(line_.data, line_.size, offset);
    const uint64_t length = reader.U32();
    if (length == 0xffffffffULL || !reader.Have(length))
    {
        return false;
    }
    const size_t end = reader.position + length;
    Reader body(line_.data, end, reader.position);
    const uint64_t version = body.U16();
    if (version < 2 || version > 5)
    {
        return false;
    }
    if (version >= 5)
    {
        body.Skip(2);
    }
    const uint64_t header_length = body.U32();
    const size_t program = body.position + header_length;
    const uint64_t min_instruction = body.U8();
    if (version >= 4)
    {
        body.Skip(1);
    }
    const bool default_statement = body.U8() != 0;
    const int8_t line_base = static_cast<int8_t>(body.U8());
    const uint64_t line_range = body.U8();
    const uint64_t opcode_base = body.U8();
    std::vector<uint8_t> lengths(opcode_base > 0 ? opcode_base - 1 : 0);
    for (uint8_t& value : lengths)
    {
        value = static_cast<uint8_t>(body.U8());
    }
    if (body.failed || line_range == 0 || program > end)
    {
        return false;
    }

    std::vector<std::string> directories;
    const size_t first_file = files_.size();
    unit_files_[unit.offset] = first_file;
    auto add_file = [&](const std::string& name, uint64_t directory)
    {
        std::string base = unit.comp_dir;
        const size_t index = version >= 5 ? directory : directory == 0 ? SIZE_MAX : directory - 1;
        if (index != SIZE_MAX && index < directories.size())
        {
            base = JoinPath(unit.comp_dir, directories[index]);
        }
        files_.push_back(JoinPath(base, name));
    };
    if (version >= 5)
    {
        for (int table = 0; table < 2; ++table)
        {
            const uint64_t format_count = body.U8();
            std::vector<std::pair<uint64_t, uint64_t>> formats;
            for (uint64_t index = 0; index < format_count; ++index)
            {
                const uint64_t content = body.Uleb();
                const uint64_t form = body.Uleb();
                formats.emplace_back(content, form);
            }
            const uint64_t count = body.Uleb();
            for (uint64_t entry = 0; entry < count && !body.failed; ++entry)
            {
                std::string path;
                uint64_t directory = 0;
                for (const auto& [content, form] : formats)
                {
                    Value value;
                    if (!ReadValue(unit, &body, static_cast<uint16_t>(form), 0, &value))
                    {
                        return false;
                    }
                    if (content == 1 && value.text != nullptr)
                    {
                        path = value.text;
                    }
                    else if (content == 2)
                    {
                        directory = value.number;
                    }
                }
                if (table == 0)
                {
                    directories.push_back(path);
                }
                else
                {
                    add_file(path, directory);
                }
            }
        }
    }
    else
    {
        while (!body.failed)
        {
            const std::string directory = body.String();
            if (directory.empty())
            {
                break;
            }
            directories.push_back(directory);
        }
        files_.push_back(unit_name);
        while (!body.failed)
        {
            const std::string name = body.String();
            if (name.empty())
            {
                break;
            }
            const uint64_t directory = body.Uleb();
            body.Uleb();
            body.Uleb();
            add_file(name, directory);
        }
    }
    if (body.failed)
    {
        return false;
    }

    Reader code(line_.data, end, program);
    struct State
    {
        uint64_t address = 0;
        uint64_t file = 1;
        int64_t line = 1;
        bool statement;
        bool prologue_end = false;
    } state;
    state.statement = default_statement;
    bool first_in_sequence = true;
    uint64_t sequence_start = 0;
    const size_t sequence_rows = rows_.size();
    size_t keep_from = sequence_rows;
    auto emit = [&](bool sequence_end)
    {
        if (first_in_sequence)
        {
            sequence_start = state.address;
            first_in_sequence = false;
            keep_from = rows_.size();
        }
        rows_.push_back({state.address, static_cast<uint32_t>(first_file + state.file),
                         static_cast<uint32_t>(state.line), state.statement, state.prologue_end,
                         sequence_end});
        state.prologue_end = false;
    };
    auto reset = [&]()
    {
        // A sequence the linker dropped starts at address 0.
        if (!first_in_sequence && sequence_start == 0)
        {
            rows_.resize(keep_from);
        }
        state = State();
        state.statement = default_statement;
        first_in_sequence = true;
    };
    while (!code.Done())
    {
        const uint64_t opcode = code.U8();
        if (opcode >= opcode_base)
        {
            const uint64_t adjusted = opcode - opcode_base;
            state.address += (adjusted / line_range) * min_instruction;
            state.line += line_base + static_cast<int64_t>(adjusted % line_range);
            emit(false);
        }
        else if (opcode == 0)
        {
            const uint64_t size = code.Uleb();
            const size_t next = code.position + size;
            const uint64_t extended = code.U8();
            if (extended == 1)
            {
                emit(true);
                reset();
            }
            else if (extended == 2 && size >= 2)
            {
                state.address = code.Unsigned(std::min<uint64_t>(size - 1, 8));
            }
            code.position = next;
        }
        else
        {
            switch (opcode)
            {
            case 1:
                emit(false);
                break;
            case 2:
                state.address += code.Uleb() * min_instruction;
                break;
            case 3:
                state.line += code.Sleb();
                break;
            case 4:
                state.file = code.Uleb();
                break;
            case 5:
                code.Uleb();
                break;
            case 6:
                state.statement = !state.statement;
                break;
            case 7:
                break;
            case 8:
                state.address += ((255 - opcode_base) / line_range) * min_instruction;
                break;
            case 9:
                state.address += code.U16();
                break;
            case 10:
                state.prologue_end = true;
                break;
            case 11:
                break;
            case 12:
                code.Uleb();
                break;
            default:
                for (uint8_t index = 0; opcode - 1 < lengths.size() && index < lengths[opcode - 1];
                     ++index)
                {
                    code.Uleb();
                }
                break;
            }
        }
        if (code.failed)
        {
            break;
        }
    }
    return true;
}

bool DwarfInfo::LookupLine(uint64_t pc, LineInfo* info) const
{
    auto after = std::upper_bound(rows_.begin(), rows_.end(), pc, [](uint64_t value, const Row& row)
                                  { return value < row.address; });
    if (after == rows_.begin() || after == rows_.end())
    {
        return false;
    }
    const Row& row = *(after - 1);
    if (row.end || row.line == 0)
    {
        return false;
    }
    info->begin = row.address;
    info->end = after->address;
    info->file = row.file;
    info->line = row.line;
    info->statement = row.statement;
    info->prologue_end = row.prologue_end;
    return true;
}

bool DwarfInfo::LineRange(uint64_t pc, LineInfo* info) const
{
    if (!LookupLine(pc, info))
    {
        return false;
    }
    auto after = std::upper_bound(rows_.begin(), rows_.end(), pc, [](uint64_t value, const Row& row)
                                  { return value < row.address; });
    size_t index = static_cast<size_t>(after - rows_.begin()) - 1;
    auto same = [&](size_t at)
    { return !rows_[at].end && rows_[at].line == info->line && rows_[at].file == info->file; };
    size_t last = index + 1;
    while (last < rows_.size() && same(last))
    {
        ++last;
    }
    info->end = rows_[last < rows_.size() ? last : rows_.size() - 1].address;
    while (index > 0 && same(index - 1))
    {
        --index;
    }
    info->begin = rows_[index].address;
    return true;
}

std::string DwarfInfo::BaseName(const std::string& path)
{
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

const std::string& DwarfInfo::FilePath(uint32_t file) const
{
    static const std::string empty;
    return file < files_.size() ? files_[file] : empty;
}

size_t DwarfInfo::FileRows(const std::string& file, uint32_t* first, uint32_t* last) const
{
    const bool has_directory = file.find('/') != std::string::npos;
    size_t count = 0;
    *first = UINT32_MAX;
    *last = 0;
    for (const Row& row : rows_)
    {
        if (row.end || !row.statement || row.file >= files_.size())
        {
            continue;
        }
        const std::string& path = files_[row.file];
        const bool match =
            has_directory ? path == file ||
                                (path.size() > file.size() &&
                                 path.compare(path.size() - file.size(), file.size(), file) == 0 &&
                                 path[path.size() - file.size() - 1] == '/')
                          : BaseName(path) == file;
        if (match)
        {
            ++count;
            *first = std::min(*first, row.line);
            *last = std::max(*last, row.line);
        }
    }
    return count;
}

bool DwarfInfo::FindLine(const std::string& file, uint32_t line, LineLocation* location) const
{
    const bool has_directory = file.find('/') != std::string::npos;
    bool found = false;
    uint32_t best_line = UINT32_MAX;
    uint64_t best_address = 0;
    uint32_t best_file = 0;
    for (const Row& row : rows_)
    {
        if (row.end || !row.statement || row.line < line || row.line > best_line ||
            row.file >= files_.size())
        {
            continue;
        }
        const std::string& path = files_[row.file];
        const bool match =
            has_directory ? path == file ||
                                (path.size() > file.size() &&
                                 path.compare(path.size() - file.size(), file.size(), file) == 0 &&
                                 path[path.size() - file.size() - 1] == '/')
                          : BaseName(path) == file;
        if (match && (row.line < best_line || row.address < best_address))
        {
            best_line = row.line;
            best_address = row.address;
            best_file = row.file;
            found = true;
        }
    }
    if (!found)
    {
        return false;
    }
    // A breakpoint on a function's first line goes past its prologue.
    const Function* function = FunctionAt(best_address);
    if (function != nullptr && function->low == best_address)
    {
        auto from =
            std::upper_bound(rows_.begin(), rows_.end(), best_address,
                             [](uint64_t value, const Row& row) { return value < row.address; });
        const Row* chosen = nullptr;
        for (auto row = from; row != rows_.end() && row->address < function->high; ++row)
        {
            if (row->end || !row->statement || row->line == 0)
            {
                continue;
            }
            if (row->prologue_end)
            {
                chosen = &*row;
                break;
            }
            if (chosen == nullptr && row->line != best_line)
            {
                chosen = &*row;
            }
        }
        if (chosen != nullptr)
        {
            best_address = chosen->address;
            best_line = chosen->line;
        }
    }
    location->address = best_address;
    location->file = best_file;
    location->line = best_line;
    return true;
}

const Function* DwarfInfo::FunctionAt(uint64_t pc) const
{
    auto after = std::upper_bound(functions_.begin(), functions_.end(), pc,
                                  [](uint64_t value, const Function& function)
                                  { return value < function.low; });
    while (after != functions_.begin())
    {
        --after;
        if (pc < after->high)
        {
            return &*after;
        }
        if (pc - after->low > (1ULL << 24))
        {
            break;
        }
    }
    return nullptr;
}

const Function* DwarfInfo::FindFunction(const std::string& name) const
{
    for (const Function& function : functions_)
    {
        if (function.name == name)
        {
            return &function;
        }
    }
    return nullptr;
}

const Variable* DwarfInfo::FindGlobal(const std::string& name) const
{
    for (const Global& global : globals_)
    {
        if (global.variable.name == name)
        {
            return &global.variable;
        }
    }
    return nullptr;
}

bool DwarfInfo::SkipChildren(const Unit& unit, Reader* reader) const
{
    Die die;
    int depth = 1;
    while (depth > 0)
    {
        if (!ReadDie(unit, reader, &die))
        {
            return false;
        }
        if (die.tag == 0)
        {
            --depth;
        }
        else if (die.children)
        {
            ++depth;
        }
    }
    return true;
}

void DwarfInfo::CollectVariables(const Unit& unit, Reader* reader, uint64_t pc, uint32_t depth,
                                 std::vector<Variable>* out) const
{
    Die die;
    while (!reader->Done())
    {
        if (!ReadDie(unit, reader, &die) || die.tag == 0)
        {
            return;
        }
        if (die.tag == TagParameter || die.tag == TagVariable)
        {
            Variable variable;
            variable.name = NameOf(die);
            const Value* type = die.Get(AtType);
            variable.type = type != nullptr ? type->number : 0;
            variable.parameter = die.tag == TagParameter;
            variable.depth = depth;
            Declaration(unit, die, &variable);
            if (const Value* location = die.Get(AtLocation);
                location != nullptr && location->block != nullptr && location->form == FormExprloc)
            {
                variable.location = ResolveLocation(unit, *location);
            }
            if (!variable.name.empty())
            {
                out->push_back(std::move(variable));
            }
        }
        if (!die.children)
        {
            continue;
        }
        bool enter = die.tag == TagLexicalBlock;
        if (enter)
        {
            const Value* low = die.Get(AtLowPc);
            const Value* high = die.Get(AtHighPc);
            if (low != nullptr && high != nullptr)
            {
                const uint64_t end =
                    high->form == FormAddr ? high->number : low->number + high->number;
                enter = pc >= low->number && pc < end;
            }
        }
        if (enter)
        {
            CollectVariables(unit, reader, pc, depth + 1, out);
        }
        else if (!SkipChildren(unit, reader))
        {
            return;
        }
    }
}

std::vector<Variable> DwarfInfo::Variables(const Function& function, uint64_t pc) const
{
    std::vector<Variable> all;
    const Unit* unit = UnitAt(function.die);
    if (unit == nullptr)
    {
        return all;
    }
    Reader reader(info_.data, unit->end, function.die);
    Die die;
    if (!ReadDie(*unit, &reader, &die) || !die.children)
    {
        return all;
    }
    CollectVariables(*unit, &reader, pc, 0, &all);
    std::vector<Variable> ordered;
    uint32_t deepest = 0;
    for (const Variable& variable : all)
    {
        if (variable.parameter)
        {
            ordered.push_back(variable);
        }
        deepest = std::max(deepest, variable.depth);
    }
    for (uint32_t depth = deepest + 1; depth-- > 0;)
    {
        for (const Variable& variable : all)
        {
            if (!variable.parameter && variable.depth == depth)
            {
                ordered.push_back(variable);
            }
        }
    }
    return ordered;
}

uint64_t DwarfInfo::PointerTo(uint64_t target) const
{
    if (auto found = pointers_.find(target); found != pointers_.end())
    {
        return found->second;
    }
    const uint64_t id = next_synthetic_++;
    TypeInfo type;
    type.kind = TypeInfo::Kind::Pointer;
    type.size = 8;
    type.target = target;
    types_[id] = type;
    pointers_[target] = id;
    return id;
}

uint64_t SwiftScalarSize(const std::string& linkage)
{
    static const struct
    {
        const char* name;
        uint64_t size;
    } scalars[] = {{"$sSiD", 8},       {"$sSuD", 8},       {"$sSdD", 8},        {"$sSfD", 4},
                   {"$sSbD", 1},       {"$ss4Int8VD", 1},  {"$ss5Int16VD", 2},  {"$ss5Int32VD", 4},
                   {"$ss5Int64VD", 8}, {"$ss5UInt8VD", 1}, {"$ss6UInt16VD", 2}, {"$ss6UInt32VD", 4},
                   {"$ss6UInt64VD", 8}};
    for (const auto& scalar : scalars)
    {
        if (linkage == scalar.name)
        {
            return scalar.size;
        }
    }
    return 0;
}

bool DwarfInfo::ParseType(uint64_t id, TypeInfo* type) const
{
    Die die;
    const Unit* unit = nullptr;
    if (!ReadDieAt(id, &die, &unit))
    {
        return false;
    }
    using Kind = TypeInfo::Kind;
    const Value* target = die.Get(AtType);
    type->target = target != nullptr ? target->number : 0;
    type->name = NameOf(die);
    if (const Value* linkage = die.Get(AtLinkageName);
        linkage != nullptr && linkage->text != nullptr)
    {
        type->linkage = linkage->text;
    }
    if (const Value* size = die.Get(AtByteSize); size != nullptr)
    {
        type->size = size->number;
    }
    else if (!type->linkage.empty())
    {
        type->size = SwiftScalarSize(type->linkage);
    }
    switch (die.tag)
    {
    case TagBase:
        type->kind = Kind::Base;
        if (const Value* encoding = die.Get(AtEncoding); encoding != nullptr)
        {
            type->encoding = static_cast<uint8_t>(encoding->number);
        }
        break;
    case TagPointer:
    case TagReference:
    case TagRvalueReference:
        type->kind = die.tag == TagPointer ? Kind::Pointer : Kind::Reference;
        type->size = unit->address_size;
        type->rvalue = die.tag == TagRvalueReference;
        break;
    case TagPtrToMember:
        type->kind = Kind::PointerToMember;
        type->size = 8;
        break;
    case TagTypedef:
        type->kind = Kind::Typedef;
        break;
    case TagConst:
    case TagVolatile:
    case TagRestrict:
    case TagAtomic:
        type->kind = Kind::Qualifier;
        type->qualifier = die.tag == TagConst      ? "const"
                          : die.tag == TagVolatile ? "volatile"
                          : die.tag == TagRestrict ? "restrict"
                                                   : "_Atomic";
        break;
    case TagSubroutineType:
        type->kind = Kind::Function;
        type->size = 1;
        break;
    case TagStructure:
    case TagClass:
    case TagUnion:
    case TagEnumeration:
    case TagArray:
    {
        type->kind = die.tag == TagEnumeration ? Kind::Enum
                     : die.tag == TagArray     ? Kind::Array
                                               : Kind::Struct;
        type->is_union = die.tag == TagUnion;
        if (!die.children)
        {
            // The explicit instantiation of our std::string is compiled in the library, so user
            // code sees only a declaration; the formatter knows the fixed 32-byte layout.
            if (die.Get(AtDeclaration) != nullptr && type->size == 0 &&
                type->name.rfind("basic_string<char", 0) == 0)
            {
                type->size = 32;
            }
            break;
        }
        Reader reader(info_.data, unit->end, die.offset);
        Die child;
        ReadDie(*unit, &reader, &child);
        while (!reader.Done() && ReadDie(*unit, &reader, &child) && child.tag != 0)
        {
            if (child.children)
            {
                SkipChildren(*unit, &reader);
            }
            if (child.tag == TagTemplateType && die.tag != TagEnumeration)
            {
                const Value* argument = child.Get(AtType);
                type->template_args.push_back(argument != nullptr ? argument->number : 0);
            }
            else if ((child.tag == TagMember || child.tag == TagInheritance) &&
                     die.tag != TagEnumeration)
            {
                Member member;
                member.name = NameOf(child);
                const Value* member_type = child.Get(AtType);
                member.type = member_type != nullptr ? member_type->number : 0;
                if (child.tag == TagInheritance)
                {
                    member.base = true;
                    Die base;
                    if (member.type != 0 && ReadDieAt(member.type, &base))
                    {
                        member.name = NameOf(base);
                    }
                }
                const Value* location = child.Get(AtMemberLocation);
                member.offset =
                    location != nullptr && location->block == nullptr ? location->number : 0;
                const Value* bits = child.Get(AtBitSize);
                member.bit_size = bits != nullptr ? static_cast<uint32_t>(bits->number) : 0;
                const Value* bit_offset = child.Get(AtDataBitOffset);
                member.bit_offset =
                    bit_offset != nullptr ? static_cast<uint32_t>(bit_offset->number) : 0;
                if (bit_offset != nullptr)
                {
                    member.offset = 0;
                }
                type->members.push_back(std::move(member));
            }
            else if (child.tag == TagEnumerator)
            {
                const Value* value = child.Get(AtConstValue);
                type->enumerators.push_back(
                    {NameOf(child), value != nullptr ? static_cast<int64_t>(value->number) : 0});
            }
            else if (child.tag == TagSubrange && die.tag == TagArray)
            {
                const Value* count = child.Get(AtCount);
                const Value* upper = child.Get(AtUpperBound);
                uint64_t elements = 0;
                if (count != nullptr && count->block == nullptr)
                {
                    elements = count->number;
                }
                else if (upper != nullptr && upper->block == nullptr &&
                         upper->number != UINT32_MAX && upper->number != UINT64_MAX)
                {
                    elements = upper->number + 1;
                }
                type->dimensions.push_back(elements);
            }
        }
        break;
    }
    default:
        type->kind = Kind::Unknown;
        break;
    }
    return true;
}

uint64_t DwarfInfo::ArrayOf(uint64_t element, std::vector<uint64_t> dimensions) const
{
    const uint64_t id = next_synthetic_++;
    TypeInfo type;
    type.kind = TypeInfo::Kind::Array;
    type.target = element;
    type.dimensions = std::move(dimensions);
    types_[id] = std::move(type);
    return id;
}

uint64_t DwarfInfo::AddType(TypeInfo type) const
{
    const uint64_t id = next_synthetic_++;
    types_[id] = std::move(type);
    return id;
}

const uint8_t* DwarfInfo::ImageAt(uint64_t address, uint64_t size) const
{
    for (const Section& section : allocated_)
    {
        if (address >= section.address && size <= section.size &&
            address - section.address <= section.size - size)
        {
            return section.data + (address - section.address);
        }
    }
    return nullptr;
}

bool DwarfInfo::RelativeAddend(const uint8_t* table, size_t size, uint64_t address, uint64_t* value)
{
    // Elf64_Rela: offset, info (type in the low 32 bits), addend; R_X86_64_RELATIVE and
    // R_AARCH64_RELATIVE.
    for (size_t at = 0; table != nullptr && at + 24 <= size; at += 24)
    {
        uint64_t entry[3];
        memcpy(entry, table + at, sizeof(entry));
        const uint64_t type = entry[1] & 0xffffffffULL;
        if (entry[0] == address && (type == 8 || type == 1027))
        {
            *value = entry[2];
            return true;
        }
    }
    return false;
}

bool DwarfInfo::ImageWord(uint64_t address, uint64_t* value) const
{
    const uint8_t* slot = ImageAt(address, 8);
    if (slot == nullptr)
    {
        return false;
    }
    memcpy(value, slot, 8);
    if (*value != 0)
    {
        return true;
    }
    RelativeAddend(relocations_.data, relocations_.size, address, value);
    return true;
}

uint64_t DwarfInfo::SwiftDynamicClass(uint64_t descriptor, std::string* name) const
{
    return swift_.DynamicClass(*this, descriptor, name);
}

uint64_t DwarfInfo::SwiftTypeOfDescriptor(uint64_t descriptor, std::string* issue) const
{
    return swift_.TypeOfDescriptor(*this, descriptor, issue);
}

bool DwarfInfo::SwiftGenericShape(uint64_t descriptor, uint32_t* parameters, uint32_t* offset) const
{
    return swift_.GenericShape(*this, descriptor, parameters, offset);
}

uint64_t DwarfInfo::SwiftDynamicGeneric(uint64_t descriptor, const std::vector<uint64_t>& arguments,
                                        std::string* name) const
{
    return swift_.DynamicGeneric(*this, descriptor, arguments, name);
}

uint64_t DwarfInfo::SwiftContext(const std::string& core) const
{
    return swift_.ContextOf(*this, core);
}

const TypeInfo* DwarfInfo::Type(uint64_t id) const
{
    if (id == 0)
    {
        return nullptr;
    }
    if (auto found = types_.find(id); found != types_.end())
    {
        if (found->second.lazy)
        {
            swift_.FillObject(*this, id, &found->second);
        }
        return &found->second;
    }
    TypeInfo type;
    if (id >= TypeInt && id <= TypeDouble)
    {
        type.kind = TypeInfo::Kind::Base;
        type.name = id == TypeInt    ? "int"
                    : id == TypeLong ? "long"
                    : id == TypeChar ? "char"
                                     : "double";
        type.size = id == TypeInt ? 4 : id == TypeChar ? 1 : 8;
        type.encoding = id == TypeChar     ? EncodingSignedChar
                        : id == TypeDouble ? EncodingFloat
                                           : EncodingSigned;
    }
    else if (!ParseType(id, &type))
    {
        return nullptr;
    }
    else
    {
        swift_.Complete(*this, &type);
        if (type.linkage.empty() && type.members.size() == 1 && type.members[0].name.empty() &&
            type.members[0].offset == 0)
        {
            const TypeInfo* inner = Type(type.members[0].type);
            if (inner != nullptr && inner->kind == TypeInfo::Kind::Struct &&
                inner->linkage.compare(0, 2, "$s") == 0 &&
                (!inner->members.empty() || inner->swift_enum || inner->object != 0))
            {
                const uint64_t size = type.size;
                type = *inner;
                type.size = size != 0 ? size : inner->size;
            }
        }
    }
    return &(types_[id] = std::move(type));
}

const TypeInfo* DwarfInfo::Strip(uint64_t id) const
{
    for (int guard = 0; guard < 32; ++guard)
    {
        const TypeInfo* type = Type(id);
        if (type == nullptr ||
            (type->kind != TypeInfo::Kind::Typedef && type->kind != TypeInfo::Kind::Qualifier))
        {
            return type;
        }
        id = type->target;
    }
    return nullptr;
}

uint64_t DwarfInfo::SizeOf(uint64_t id) const
{
    const TypeInfo* type = Strip(id);
    if (type == nullptr)
    {
        return 1;
    }
    if (type->kind == TypeInfo::Kind::Array)
    {
        uint64_t count = 1;
        for (const uint64_t dimension : type->dimensions)
        {
            count *= dimension;
        }
        return count * SizeOf(type->target);
    }
    return type->size;
}

void DwarfInfo::LoadFrames() const
{
    frames_loaded_ = true;
    ParseFrames(eh_frame_, true);
    ParseFrames(debug_frame_, false);
}

// .debug_frame (what GCC emits for -g without unwind tables) differs from .eh_frame in the CIE
// marker (0xffffffff), the CIE reference (an offset from the section start) and absolute addresses.
void DwarfInfo::ParseFrames(const Section& section, bool eh) const
{
    Reader reader(section.data, section.size);
    auto read_encoded = [&](Reader* source, uint8_t encoding, uint64_t* value) -> bool
    {
        const uint64_t field = section.address + source->position;
        switch (encoding & 0x0f)
        {
        case 0x00:
        case 0x04:
        case 0x0c:
            *value = source->U64();
            break;
        case 0x02:
            *value = source->U16();
            break;
        case 0x03:
            *value = source->U32();
            break;
        case 0x0a:
            *value = static_cast<uint64_t>(static_cast<int16_t>(source->U16()));
            break;
        case 0x0b:
            *value = static_cast<uint64_t>(static_cast<int32_t>(source->U32()));
            break;
        default:
            return false;
        }
        if ((encoding & 0x70) == 0x10)
        {
            *value += field;
        }
        return !source->failed;
    };
    std::map<uint64_t, size_t> cie_index;
    while (!reader.Done())
    {
        const size_t start = reader.position;
        const uint64_t length = reader.U32();
        if (length == 0 || length == 0xffffffffULL || !reader.Have(length))
        {
            break;
        }
        const size_t end = reader.position + length;
        const size_t id_position = reader.position;
        const uint64_t id = reader.U32();
        Reader body(section.data, end, reader.position);
        if (eh ? id == 0 : id == 0xffffffffULL)
        {
            CieRecord cie = {};
            const uint64_t version = body.U8();
            const std::string augmentation = body.String();
            if (version >= 4)
            {
                body.U8();
                body.U8();
            }
            cie.code_alignment = body.Uleb();
            cie.data_alignment = body.Sleb();
            if (version == 1)
            {
                body.U8();
            }
            else
            {
                body.Uleb();
            }
            cie.pointer_encoding = 0;
            if (!augmentation.empty() && augmentation[0] == 'z')
            {
                cie.augmented = true;
                const uint64_t augmentation_length = body.Uleb();
                const size_t after = body.position + augmentation_length;
                for (size_t index = 1; index < augmentation.size(); ++index)
                {
                    if (augmentation[index] == 'R')
                    {
                        cie.pointer_encoding = static_cast<uint8_t>(body.U8());
                    }
                    else if (augmentation[index] == 'L')
                    {
                        body.U8();
                    }
                    else if (augmentation[index] == 'P')
                    {
                        const uint8_t encoding = static_cast<uint8_t>(body.U8());
                        uint64_t ignored;
                        read_encoded(&body, encoding, &ignored);
                    }
                }
                body.position = after;
            }
            cie.instructions = section.data + std::min(body.position, end);
            cie.end = section.data + end;
            if (!body.failed)
            {
                cie_index[start] = cies_.size();
                cies_.push_back(cie);
            }
        }
        else
        {
            auto found = cie_index.find(eh ? id_position - id : id);
            if (found != cie_index.end())
            {
                const CieRecord& cie = cies_[found->second];
                FdeRecord fde = {};
                uint64_t range = 0;
                if (read_encoded(&body, cie.pointer_encoding, &fde.begin) &&
                    read_encoded(&body, cie.pointer_encoding & 0x0f, &range))
                {
                    if (cie.augmented)
                    {
                        body.position += body.Uleb();
                    }
                    fde.end = fde.begin + range;
                    fde.cie = found->second;
                    fde.instructions = section.data + std::min(body.position, end);
                    fde.stop = section.data + end;
                    if (!body.failed)
                    {
                        fdes_.push_back(fde);
                    }
                }
            }
        }
        reader.position = end;
    }
    std::sort(fdes_.begin(), fdes_.end(), [](const FdeRecord& left, const FdeRecord& right)
              { return left.begin < right.begin; });
}

bool DwarfInfo::FrameRule(uint64_t pc, uint32_t* reg, int64_t* offset) const
{
    if (!frames_loaded_)
    {
        LoadFrames();
    }
    const FdeRecord* fde = nullptr;
    for (const FdeRecord& candidate : fdes_)
    {
        if (pc >= candidate.begin && pc < candidate.end)
        {
            fde = &candidate;
            break;
        }
    }
    if (fde == nullptr)
    {
        return false;
    }
    const CieRecord& cie = cies_[fde->cie];
    struct Rule
    {
        uint32_t reg = 0;
        int64_t offset = 0;
        bool valid = false;
    };
    Rule current;
    std::vector<Rule> stack;
    uint64_t location = fde->begin;
    bool in_fde = false;
    for (const auto& [begin, stop] :
         {std::pair{cie.instructions, cie.end}, std::pair{fde->instructions, fde->stop}})
    {
        Reader code(begin, static_cast<size_t>(stop - begin));
        while (!code.Done())
        {
            const uint8_t byte = static_cast<uint8_t>(code.U8());
            const uint8_t high = byte & 0xc0;
            const uint8_t low = byte & 0x3f;
            uint64_t advance = 0;
            bool advanced = false;
            if (high == 0x40)
            {
                advance = low * cie.code_alignment;
                advanced = true;
            }
            else if (high == 0x80)
            {
                code.Uleb();
            }
            else if (high == 0xc0)
            {
                // Restores concern registers, not the CFA.
            }
            else
            {
                switch (byte)
                {
                case 0x00:
                    break;
                case 0x02:
                    advance = code.U8() * cie.code_alignment;
                    advanced = true;
                    break;
                case 0x03:
                    advance = code.U16() * cie.code_alignment;
                    advanced = true;
                    break;
                case 0x04:
                    advance = code.U32() * cie.code_alignment;
                    advanced = true;
                    break;
                case 0x05:
                case 0x09:
                case 0x14:
                    code.Uleb();
                    code.Uleb();
                    break;
                case 0x06:
                case 0x07:
                case 0x08:
                case 0x2e:
                    code.Uleb();
                    break;
                case 0x0a:
                    stack.push_back(current);
                    break;
                case 0x0b:
                    if (!stack.empty())
                    {
                        current = stack.back();
                        stack.pop_back();
                    }
                    break;
                case 0x0c:
                    current.reg = static_cast<uint32_t>(code.Uleb());
                    current.offset = static_cast<int64_t>(code.Uleb());
                    current.valid = true;
                    break;
                case 0x0d:
                    current.reg = static_cast<uint32_t>(code.Uleb());
                    break;
                case 0x0e:
                    current.offset = static_cast<int64_t>(code.Uleb());
                    break;
                case 0x0f:
                    current.valid = false;
                    code.Skip(code.Uleb());
                    break;
                case 0x10:
                case 0x16:
                    code.Uleb();
                    code.Skip(code.Uleb());
                    break;
                case 0x11:
                case 0x15:
                case 0x2f:
                    code.Uleb();
                    code.Sleb();
                    break;
                case 0x12:
                    current.reg = static_cast<uint32_t>(code.Uleb());
                    current.offset = code.Sleb() * cie.data_alignment;
                    current.valid = true;
                    break;
                case 0x13:
                    current.offset = code.Sleb() * cie.data_alignment;
                    break;
                default:
                    return false;
                }
            }
            if (code.failed)
            {
                return false;
            }
            if (advanced)
            {
                if (in_fde && location + advance > pc)
                {
                    break;
                }
                location += advance;
            }
        }
        in_fde = true;
    }
    if (!current.valid)
    {
        return false;
    }
    *reg = current.reg;
    *offset = current.offset;
    return true;
}

} // namespace FeatherOS::Debug
