#include <exception>
#include <any>
#include <functional>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <variant>
#include <stdlib.h>
#include <string.h>

namespace std
{

namespace __detail
{

namespace
{
// A count in front of the text; the whole block is freed with the last copy.
struct Block
{
    long references;
    char text[1];
};

Block* BlockOf(const char* text) noexcept
{
    return reinterpret_cast<Block*>(const_cast<char*>(text) - offsetof(Block, text));
}
} // namespace

ExceptionMessage::ExceptionMessage(const char* text) noexcept
{
    const size_t length = strlen(text);
    auto* block = static_cast<Block*>(malloc(sizeof(Block) + length));
    if (block == nullptr)
    {
        abort();
    }
    block->references = 1;
    memcpy(block->text, text, length + 1);
    text_ = block->text;
}

ExceptionMessage::ExceptionMessage(const ExceptionMessage& other) noexcept : text_(other.text_)
{
    __atomic_fetch_add(&BlockOf(text_)->references, 1, __ATOMIC_RELAXED);
}

ExceptionMessage& ExceptionMessage::operator=(const ExceptionMessage& other) noexcept
{
    __atomic_fetch_add(&BlockOf(other.text_)->references, 1, __ATOMIC_RELAXED);
    ExceptionMessage old(*this);
    __atomic_fetch_sub(&BlockOf(text_)->references, 1, __ATOMIC_ACQ_REL);
    text_ = other.text_;
    return *this;
}

ExceptionMessage::~ExceptionMessage()
{
    if (__atomic_fetch_sub(&BlockOf(text_)->references, 1, __ATOMIC_ACQ_REL) == 1)
    {
        free(BlockOf(text_));
    }
}

} // namespace __detail

logic_error::logic_error(const char* message) : message_(message) {}
logic_error::~logic_error() = default;

const char* logic_error::what() const noexcept
{
    return message_.c_str();
}

runtime_error::runtime_error(const char* message) : message_(message) {}
runtime_error::~runtime_error() = default;

const char* runtime_error::what() const noexcept
{
    return message_.c_str();
}

#define FEATHEROS_STDEXCEPT_DEFINE(NAME, BASE)                                                     \
    NAME::NAME(const char* message) : BASE(message) {}                                             \
    NAME::~NAME() = default

FEATHEROS_STDEXCEPT_DEFINE(domain_error, logic_error);
FEATHEROS_STDEXCEPT_DEFINE(invalid_argument, logic_error);
FEATHEROS_STDEXCEPT_DEFINE(length_error, logic_error);
FEATHEROS_STDEXCEPT_DEFINE(out_of_range, logic_error);
FEATHEROS_STDEXCEPT_DEFINE(range_error, runtime_error);
FEATHEROS_STDEXCEPT_DEFINE(overflow_error, runtime_error);
FEATHEROS_STDEXCEPT_DEFINE(underflow_error, runtime_error);

} // namespace std
