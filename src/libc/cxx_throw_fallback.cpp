// NOLINTBEGIN(bugprone-std-namespace-modification)
namespace std::__detail
{
[[noreturn]] void LibraryAbort(const char* message) noexcept;
}

// libfeatheros_eh.a has the throwing definitions of these; they are weak so a program built with
// -fexceptions and linked without it still ends cleanly.
namespace std::__detail
{
[[gnu::weak]] void ThrowStringConversion(const char* message, bool)
{
    LibraryAbort(message);
}
[[gnu::weak]] void ThrowOutOfRange(const char* message)
{
    LibraryAbort(message);
}
[[gnu::weak]] void ThrowLengthError(const char* message)
{
    LibraryAbort(message);
}
[[gnu::weak]] void ThrowBadOptionalAccess()
{
    LibraryAbort("optional::value: the optional is empty");
}
[[gnu::weak]] void ThrowBadVariantAccess()
{
    LibraryAbort("variant: the variant does not hold the alternative");
}
[[gnu::weak]] void ThrowBadFunctionCall()
{
    LibraryAbort("bad_function_call: an empty std::function was called");
}
[[gnu::weak]] void ThrowBadWeakPtr()
{
    LibraryAbort("bad_weak_ptr: shared_ptr from an expired weak_ptr");
}
[[gnu::weak]] void ThrowBadArrayNewLength()
{
    LibraryAbort("allocator::allocate: the size overflows");
}
[[gnu::weak]] void ThrowRegexError(int)
{
    LibraryAbort("regex_error");
}
[[gnu::weak]] void ThrowFutureError(int)
{
    LibraryAbort("future_error");
}
[[gnu::weak]] void ThrowBadAnyCast()
{
    LibraryAbort("bad_any_cast");
}
} // namespace std::__detail

namespace std::filesystem::__detail
{
[[gnu::weak]] void ThrowFilesystemError(const char* what, const char*, const char*, int)
{
    std::__detail::LibraryAbort(what);
}
} // namespace std::filesystem::__detail
// NOLINTEND(bugprone-std-namespace-modification)
