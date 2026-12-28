#ifndef FEATHEROS_USER_DEBUG_EXPRESSION_H
#define FEATHEROS_USER_DEBUG_EXPRESSION_H

#include "user/debug/dwarf.h"

#include <stdint.h>
#include <string>
#include <vector>

namespace FeatherOS::Debug
{

// What the program under test offers while it is stopped; the debugger implements it.
class EvalContext
{
public:
    virtual ~EvalContext() = default;
    virtual bool ReadMemory(uint64_t address, void* buffer, size_t length) = 0;
    virtual bool ReadRegister(uint32_t dwarf_register, uint64_t* value) = 0;
    // $pc, $sp, $rax and the like.
    virtual bool NamedRegister(const std::string& name, uint64_t* value) = 0;
    // "<symbol+offset>" for a runtime address, or empty.
    virtual std::string Describe(uint64_t address) const = 0;
};

// The frame an expression is evaluated in. pc is a link-time address; base is the load bias that
// turns link-time addresses of variables into runtime ones.
struct Scope
{
    const DwarfInfo* dwarf;
    const Function* function;
    uint64_t pc;
    uint64_t base;
    EvalContext* context;
};

struct Value
{
    uint64_t type = 0;
    std::vector<uint8_t> bytes;
    bool in_memory = false;
    uint64_t address = 0;
};

bool ReadVariable(const Scope& scope, const Variable& variable, Value* value, std::string* error);
bool Evaluate(const std::string& expression, const Scope& scope, Value* value, std::string* error);
// format: 0 for the natural form, 'x' for hexadecimal, 'd' for signed decimal.
std::string FormatValue(const Scope& scope, const Value& value, char format, bool top_level);

// Decodes the 32-byte object of our std::string (local buffer or heap pointer, size, capacity)
// into at most 200 bytes of text; false when the heap bytes cannot be read.
bool DecodeFeatherString(EvalContext& context, const uint8_t* data, size_t size,
                         std::string* content, bool* truncated);
std::string TypeName(const DwarfInfo& dwarf, uint64_t type);

} // namespace FeatherOS::Debug

#endif
