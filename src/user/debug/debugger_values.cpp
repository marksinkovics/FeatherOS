#include "user/debug/debugger.h"

#include "user/debug/value_formatters.h"

#include <algorithm>
#include <ctype.h>

namespace FeatherOS::Debug
{

namespace
{

constexpr size_t MaximumValueText = 240;
constexpr size_t MaximumExpression = 400;
constexpr size_t MaximumMembers = 4096;
constexpr int MaximumAnonymousDepth = 4;

using Kind = TypeInfo::Kind;

bool IsText(const DwarfInfo& dwarf, uint64_t type)
{
    const TypeInfo* stripped = dwarf.Strip(type);
    return stripped != nullptr && stripped->kind == Kind::Base && stripped->size == 1 &&
           (stripped->encoding == EncodingSignedChar || stripped->encoding == EncodingUnsignedChar);
}

void CollectMembers(const DwarfInfo& dwarf, const TypeInfo& type, int depth,
                    std::vector<std::string>* names)
{
    for (const Member& member : type.members)
    {
        if (names->size() >= MaximumMembers)
        {
            return;
        }
        if (!member.name.empty())
        {
            names->push_back(member.name);
            continue;
        }
        const TypeInfo* inner = dwarf.Strip(member.type);
        if (inner != nullptr && inner->kind == Kind::Struct && depth < MaximumAnonymousDepth)
        {
            CollectMembers(dwarf, *inner, depth + 1, names);
        }
    }
}

enum class Shape
{
    None,
    Members,
    Elements,
    Pointee,
    Library,
};

struct Layout
{
    Shape shape = Shape::None;
    std::vector<std::string> names;
    size_t count = 0;
    bool through_pointer = false;
};

Layout LayoutOf(const Scope& scope, const Value& value)
{
    Layout layout;
    const DwarfInfo& dwarf = *scope.dwarf;
    const TypeInfo* type = dwarf.Strip(value.type);
    if (type == nullptr)
    {
        return layout;
    }
    LibraryValue library;
    if (type->kind == Kind::Struct &&
        FormatLibraryValue(scope, value.type, *type, value.bytes.data(), value.bytes.size(),
                           &library))
    {
        layout.shape = library.count != 0 ? Shape::Library : Shape::None;
        layout.count = library.count;
    }
    else if (type->kind == Kind::Struct)
    {
        CollectMembers(dwarf, *type, 0, &layout.names);
        layout.shape = layout.names.empty() ? Shape::None : Shape::Members;
        layout.count = layout.names.size();
    }
    else if (type->kind == Kind::Array)
    {
        if (!type->dimensions.empty() && type->dimensions[0] != 0 &&
            (type->dimensions.size() > 1 || !IsText(dwarf, type->target)))
        {
            layout.shape = Shape::Elements;
            layout.count = type->dimensions[0];
        }
    }
    else if (type->kind == Kind::Pointer || type->kind == Kind::Reference)
    {
        const TypeInfo* target = type->target != 0 ? dwarf.Strip(type->target) : nullptr;
        uint64_t address = 0;
        for (size_t index = 0; index < std::min<size_t>(8, value.bytes.size()); ++index)
        {
            address |= static_cast<uint64_t>(value.bytes[index]) << (8 * index);
        }
        if (target == nullptr || target->kind == Kind::Function || target->kind == Kind::Void ||
            address == 0 || IsText(dwarf, type->target))
        {
            return layout;
        }
        layout.through_pointer = true;
        if (target->kind == Kind::Struct && !IsLibraryType(*target))
        {
            CollectMembers(dwarf, *target, 0, &layout.names);
            layout.shape = layout.names.empty() ? Shape::None : Shape::Members;
            layout.count = layout.names.size();
        }
        else
        {
            layout.shape = Shape::Pointee;
            layout.count = 1;
        }
    }
    return layout;
}

bool Plain(const std::string& text)
{
    return !text.empty() && std::all_of(text.begin(), text.end(), [](unsigned char letter)
                                        { return isalnum(letter) || letter == '_'; });
}

} // namespace

std::string ClipValue(const std::string& text)
{
    if (text.size() <= MaximumValueText)
    {
        return text;
    }
    return text.substr(0, MaximumValueText) + "...";
}

bool ExpandableValue(const Scope& scope, const Value& value)
{
    return LayoutOf(scope, value).shape != Shape::None;
}

class Debugger::OuterFrame : public EvalContext
{
public:
    OuterFrame(Debugger& debugger, uint64_t frame_pointer)
        : debugger_(debugger), frame_pointer_(frame_pointer)
    {
    }
    bool ReadMemory(uint64_t address, void* buffer, size_t length) override
    {
        return debugger_.ReadMemory(address, buffer, length);
    }
    // An outer frame is read through its frame pointer; the registers are the innermost
    // frame's.
    bool ReadRegister(uint32_t number, uint64_t* value) override
    {
        if (number < debugger_.arch_.dwarf_register_count &&
            (debugger_.arch_.dwarf_registers[number] == debugger_.arch_.fp ||
             debugger_.arch_.dwarf_registers[number] == debugger_.arch_.sp))
        {
            *value = frame_pointer_;
            return true;
        }
        return debugger_.ReadRegister(number, value);
    }
    bool NamedRegister(const std::string& name, uint64_t* value) override
    {
        return debugger_.NamedRegister(name, value);
    }
    std::string Describe(uint64_t address) const override
    {
        return debugger_.Describe(address);
    }

private:
    Debugger& debugger_;
    uint64_t frame_pointer_;
};

bool Debugger::ScopeAt(size_t frame, Scope* scope, std::unique_ptr<EvalContext>* hold)
{
    const std::vector<FrameInfo> frames = Frames();
    if (dwarf_ == nullptr || frame >= frames.size())
    {
        return false;
    }
    EvalContext* context = this;
    if (frame > 0)
    {
        *hold = std::make_unique<OuterFrame>(*this, frames[frame].frame_pointer);
        context = hold->get();
    }
    const uint64_t pc = frames[frame].pc - base_ - (frame > 0 ? 1 : 0);
    *scope = Scope{dwarf_, dwarf_->FunctionAt(pc), pc, base_, context};
    return true;
}

ValueInfo Debugger::EvaluateExpression(size_t frame, const std::string& expression)
{
    ValueInfo row;
    row.name = expression;
    row.expression = expression;
    Scope scope;
    std::unique_ptr<EvalContext> hold;
    Value value;
    std::string error;
    if (!ScopeAt(frame, &scope, &hold))
    {
        row.ok = false;
        row.value = "<not stopped>";
    }
    else if (!Evaluate(expression, scope, &value, &error))
    {
        row.ok = false;
        row.value = "<" + ClipValue(error) + ">";
    }
    else
    {
        row.type = TypeName(*dwarf_, value.type);
        row.value = ClipValue(FormatValue(scope, value, 0, false));
        row.expandable = expression.size() < MaximumExpression && ExpandableValue(scope, value);
    }
    return row;
}

std::vector<ValueInfo> Debugger::Children(size_t frame, const std::string& expression, size_t first,
                                          size_t limit, size_t* total)
{
    std::vector<ValueInfo> rows;
    *total = 0;
    Scope scope;
    std::unique_ptr<EvalContext> hold;
    Value value;
    std::string error;
    if (!ScopeAt(frame, &scope, &hold) || !Evaluate(expression, scope, &value, &error))
    {
        return rows;
    }
    const Layout layout = LayoutOf(scope, value);
    *total = layout.count;
    const std::string base = Plain(expression) ? expression : "(" + expression + ")";
    const size_t last = std::min(layout.count, first + limit);
    for (size_t index = first; index < last; ++index)
    {
        std::string name;
        std::string child;
        switch (layout.shape)
        {
        case Shape::Members:
            name = layout.names[index];
            child = base;
            child += layout.through_pointer ? "->" : ".";
            child += name;
            break;
        case Shape::Elements:
            name = "[" + std::to_string(index) + "]";
            child = base + name;
            break;
        case Shape::Pointee:
            name = "*";
            child = "*" + base;
            break;
        case Shape::Library:
        {
            LibraryChild library;
            const TypeInfo* type = dwarf_->Strip(value.type);
            if (type == nullptr ||
                !LibraryChildAt(scope, value.type, *type, value.bytes.data(), value.bytes.size(),
                                value.in_memory ? value.address : 0, index, &library))
            {
                return rows;
            }
            name = library.name;
            child = base + "." + LibraryChildPrefix + std::to_string(index);
            break;
        }
        case Shape::None:
            return rows;
        }
        ValueInfo row = EvaluateExpression(frame, child);
        row.name = name;
        rows.push_back(std::move(row));
    }
    return rows;
}

bool Debugger::Definition(size_t frame, const std::string& name, std::string* file, size_t* line)
{
    if (dwarf_ == nullptr || name.empty())
    {
        return false;
    }
    auto found = [&](uint32_t index, uint32_t at)
    {
        if (at == 0 || dwarf_->FilePath(index).empty())
        {
            return false;
        }
        *file = dwarf_->FilePath(index);
        *line = at;
        return true;
    };
    Scope scope;
    std::unique_ptr<EvalContext> hold;
    if (ScopeAt(frame, &scope, &hold) && scope.function != nullptr)
    {
        for (const Variable& variable : dwarf_->Variables(*scope.function, scope.pc))
        {
            if (variable.name == name)
            {
                return found(variable.decl_file, variable.decl_line);
            }
        }
    }
    if (const Variable* global = dwarf_->FindGlobal(name); global != nullptr)
    {
        return found(global->decl_file, global->decl_line);
    }
    if (const Function* function = dwarf_->FindFunction(name); function != nullptr)
    {
        LineInfo info;
        return dwarf_->LookupLine(function->low, &info) && found(info.file, info.line);
    }
    return false;
}

} // namespace FeatherOS::Debug
