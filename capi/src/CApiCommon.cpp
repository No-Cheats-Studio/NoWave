// Shared helpers of the C API, see CApiCommon.h. Moved unchanged from nowave_c.cpp (P2-08).
#include "CApiCommon.h"

#include <cstring>
#include <stdexcept>

namespace nowave::capi
{
namespace
{
thread_local char tlsError[kErrorCapacity] = {};
thread_local int tlsInjectedException = 0;

struct InjectedNonStdException
{
};
} // namespace

const char* lastErrorMessage() noexcept
{
    return tlsError;
}

std::size_t utf8Prefix(std::string_view text, std::size_t capacity) noexcept
{
    if (text.size() <= capacity)
        return text.size();
    std::size_t n = capacity;
    while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xC0u) == 0x80u)
        --n; // text[n] continues a sequence that starts before n: cut before that sequence
    return n;
}

void copyText(char* destination, std::size_t size, std::string_view text) noexcept
{
    if (size == 0)
        return;
    const std::size_t n = utf8Prefix(text, size - 1);
    std::memcpy(destination, text.data(), n);
    destination[n] = '\0';
}

nw_result fail(nw_result code, std::initializer_list<std::string_view> parts) noexcept
{
    std::size_t used = 0;
    for (const std::string_view part : parts)
    {
        const std::size_t n = utf8Prefix(part, kErrorCapacity - 1 - used);
        std::memcpy(tlsError + used, part.data(), n);
        used += n;
        if (n < part.size())
            break;
    }
    tlsError[used] = '\0';
    return code;
}

nw_result invalid(const char* function, std::string_view message) noexcept
{
    return fail(NW_ERROR_INVALID_ARGUMENT, { function, ": ", message });
}

nw_result invalidState(const char* function, std::string_view message) noexcept
{
    return fail(NW_ERROR_INVALID_STATE, { function, ": ", message });
}

std::size_t boundedLength(const char* text, std::size_t limit) noexcept
{
    for (std::size_t i = 0; i < limit; ++i)
        if (text[i] == '\0')
            return i;
    return kNoTerminator;
}

/** Strict UTF-8 (no overlong forms, no surrogates, at most U+10FFFF), as the file system layer needs it. */
bool isValidUtf8(std::string_view text) noexcept
{
    std::size_t i = 0;
    while (i < text.size())
    {
        const auto lead = static_cast<unsigned char>(text[i]);
        std::size_t extra = 0;
        std::uint32_t code = 0;
        std::uint32_t minimum = 0;
        if (lead < 0x80)
        {
            ++i;
            continue;
        }
        if (lead >= 0xC2 && lead <= 0xDF)
        {
            extra = 1;
            code = lead & 0x1Fu;
            minimum = 0x80;
        }
        else if (lead >= 0xE0 && lead <= 0xEF)
        {
            extra = 2;
            code = lead & 0x0Fu;
            minimum = 0x800;
        }
        else if (lead >= 0xF0 && lead <= 0xF4)
        {
            extra = 3;
            code = lead & 0x07u;
            minimum = 0x10000;
        }
        else
            return false;
        if (i + extra >= text.size())
            return false; // truncated sequence
        for (std::size_t k = 1; k <= extra; ++k)
        {
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0u) != 0x80u)
                return false;
            code = (code << 6) | (next & 0x3Fu);
        }
        if (code < minimum || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF))
            return false;
        i += extra + 1;
    }
    return true;
}

/** Text output rules of the header: *needed includes the NUL; NULL buffer only reports. */
nw_result copyOut(const char* function, std::string_view text, char* buffer, std::size_t bufferSize, std::size_t* needed)
{
    *needed = text.size() + 1;
    if (buffer == nullptr)
        return NW_OK;
    if (bufferSize < *needed)
        return fail(NW_ERROR_BUFFER_TOO_SMALL, { function, ": the buffer is smaller than *needed" });
    std::memcpy(buffer, text.data(), text.size());
    buffer[text.size()] = '\0';
    return NW_OK;
}
void fillDiagnostic(const Diagnostic& diagnostic, nw_diagnostic& out) noexcept
{
    std::memset(&out, 0, sizeof(out));
    out.struct_size = sizeof(nw_diagnostic);
    out.severity = diagnostic.severity == Diagnostic::Severity::Warning ? NW_DIAGNOSTIC_WARNING : NW_DIAGNOSTIC_ERROR;
    copyText(out.code, sizeof(out.code), diagnostic.code);
    copyText(out.pointer, sizeof(out.pointer), diagnostic.path);
    copyText(out.message, sizeof(out.message), diagnostic.message);
}

const Diagnostic* firstError(const std::vector<Diagnostic>& diagnostics) noexcept
{
    for (const Diagnostic& diagnostic : diagnostics)
        if (diagnostic.severity == Diagnostic::Severity::Error)
            return &diagnostic;
    return nullptr;
}

/** Message "<function>: <code> at <pointer>: <text>" of the first error; returns `code`. */
nw_result failWith(nw_result code, const char* function, const std::vector<Diagnostic>& diagnostics)
{
    const Diagnostic* error = firstError(diagnostics);
    if (error == nullptr)
        return fail(code, { function, ": failed" });
    const std::string_view at = error->path.empty() ? std::string_view() : std::string_view(" at ");
    return fail(code, { function, ": ", error->code, at, error->path, ": ", error->message });
}

void throwIfInjected()
{
    switch (tlsInjectedException)
    {
        case 1: throw std::runtime_error("injected test exception");
        case 2: throw std::bad_alloc();
        case 3: throw InjectedNonStdException {};
        default: break;
    }
}
} // namespace nowave::capi

namespace nowave::capi_testing
{
void setInjectedException(int kind) noexcept
{
    capi::tlsInjectedException = kind;
}
} // namespace nowave::capi_testing
