#include <catch2/catch_test_macros.hpp>

#include "libc/vector_io.h"

#include <cerrno>
#include <cstring>

namespace
{

namespace LibC = FeatherOS::LibC;

struct Sink
{
    char data[64];
    size_t used = 0;
    size_t capacity = 64;
    int fail_after_calls = -1;
    int calls = 0;
};

ssize_t Take(void* context, void* buffer, size_t count)
{
    auto* sink = static_cast<Sink*>(context);
    if (sink->fail_after_calls >= 0 && sink->calls++ >= sink->fail_after_calls)
    {
        errno = EIO;
        return -1;
    }
    const size_t room = sink->capacity - sink->used;
    const size_t moved = count < room ? count : room;
    std::memcpy(sink->data + sink->used, buffer, moved);
    sink->used += moved;
    return static_cast<ssize_t>(moved);
}

} // namespace

TEST_CASE("TransferVector moves every buffer in order", "[libc][vector_io]")
{
    char a[] = "abc";
    char b[] = "defg";
    iovec vector[3] = {{a, 3}, {nullptr, 0}, {b, 4}};
    Sink sink;
    CHECK(LibC::TransferVector(vector, 3, Take, &sink) == 7);
    CHECK(std::memcmp(sink.data, "abcdefg", 7) == 0);
}

TEST_CASE("TransferVector rejects bad counts and overflowing totals", "[libc][vector_io]")
{
    char a[] = "a";
    iovec one[1] = {{a, 1}};
    Sink sink;
    errno = 0;
    CHECK(LibC::TransferVector(one, 0, Take, &sink) == -1);
    CHECK(errno == EINVAL);
    errno = 0;
    CHECK(LibC::TransferVector(one, LibC::VectorLimit + 1, Take, &sink) == -1);
    CHECK(errno == EINVAL);
    errno = 0;
    CHECK(LibC::TransferVector(nullptr, 1, Take, &sink) == -1);
    CHECK(errno == EINVAL);
    iovec huge[2] = {{a, SIZE_MAX / 2}, {a, SIZE_MAX / 2}};
    errno = 0;
    CHECK(LibC::TransferVector(huge, 2, Take, &sink) == -1);
    CHECK(errno == EINVAL);
    CHECK(sink.used == 0);
}

TEST_CASE("TransferVector stops at a short transfer", "[libc][vector_io]")
{
    char a[] = "abcd";
    char b[] = "efgh";
    iovec vector[2] = {{a, 4}, {b, 4}};
    Sink sink;
    sink.capacity = 6;
    CHECK(LibC::TransferVector(vector, 2, Take, &sink) == 6);
    CHECK(std::memcmp(sink.data, "abcdef", 6) == 0);
}

TEST_CASE("TransferVector reports an error only when nothing moved", "[libc][vector_io]")
{
    char a[] = "ab";
    char b[] = "cd";
    iovec vector[2] = {{a, 2}, {b, 2}};
    Sink later;
    later.fail_after_calls = 1;
    CHECK(LibC::TransferVector(vector, 2, Take, &later) == 2);
    Sink first;
    first.fail_after_calls = 0;
    errno = 0;
    CHECK(LibC::TransferVector(vector, 2, Take, &first) == -1);
    CHECK(errno == EIO);
}
