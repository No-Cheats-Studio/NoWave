// Helpers shared by the C API sources (nowave_c.cpp, nowave_c_material.cpp): error messages per
// thread, argument helpers and guarded(), which keeps every C++ exception inside the library.
// Private to capi/src; nothing here is exported.
#pragma once

#include <nowave/nowave.h>

#include <cstddef>
#include <exception>
#include <initializer_list>
#include <limits>
#include <new>
#include <string_view>

namespace nowave::capi
{
/** Capacity of the per-thread error message buffer (including the NUL). */
inline constexpr std::size_t kErrorCapacity = 1024;

/** Returned by boundedLength() when the text has no NUL within the limit. */
inline constexpr std::size_t kNoTerminator = std::numeric_limits<std::size_t>::max();

/** The calling thread's message (never null); what nw_last_error_message() returns. */
const char* lastErrorMessage() noexcept;

/** Bytes of `text` that fit into `capacity` without cutting a UTF-8 sequence. */
std::size_t utf8Prefix(std::string_view text, std::size_t capacity) noexcept;

/** NUL-terminated copy into a fixed buffer, shortened at a UTF-8 boundary. */
void copyText(char* destination, std::size_t size, std::string_view text) noexcept;

/** Sets the thread's error message from parts and returns `code`; never allocates. */
nw_result fail(nw_result code, std::initializer_list<std::string_view> parts) noexcept;
nw_result invalid(const char* function, std::string_view message) noexcept;
nw_result invalidState(const char* function, std::string_view message) noexcept;

/** Length of an input string, or kNoTerminator without a NUL within `limit` bytes (NUL included). */
std::size_t boundedLength(const char* text, std::size_t limit) noexcept;

/** Throws the exception chosen by the test hook (setInjectedException), if any. */
void throwIfInjected();

/** Runs `body` and turns every exception into a result code with a message. */
template <typename Body>
nw_result guarded(const char* function, Body&& body) noexcept
{
    try
    {
        throwIfInjected();
        return body();
    }
    catch (const std::bad_alloc&)
    {
        return fail(NW_ERROR_OUT_OF_MEMORY, { function, ": out of memory" });
    }
    catch (const std::exception& exception)
    {
        return fail(NW_ERROR_INTERNAL, { function, ": internal error: ", exception.what() });
    }
    catch (...)
    {
        return fail(NW_ERROR_INTERNAL, { function, ": internal error: unknown exception" });
    }
}
} // namespace nowave::capi

namespace nowave::capi_testing
{
// Test hook (not exported from the shared library, see tests/capi/CApiTests.cpp): while set, every
// nw_ function that runs inside guarded() throws on the calling thread before doing anything else.
// 0 off, 1 std::runtime_error, 2 std::bad_alloc, 3 a non-std exception.
void setInjectedException(int kind) noexcept;
} // namespace nowave::capi_testing
