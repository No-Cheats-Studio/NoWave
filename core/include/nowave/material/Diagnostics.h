// Diagnostics and results of parsers, the material library and the room generator.
// Frozen interface (phase-2 plan 3.2): changes only after agreement.
//
// Convention: functions that read or build from untrusted input never throw for input errors.
// They return a Result whose diagnostics carry a stable code, a JSON pointer and an English text.
// std::bad_alloc may pass through (the C API maps it to NW_ERROR_OUT_OF_MEMORY).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace nowave
{
struct Diagnostic
{
    enum class Severity : int32_t
    {
        Warning, // the input was accepted; something was ignored, clamped or approximated
        Error    // the input was rejected
    };

    Severity severity { Severity::Error };
    std::string code;    // stable machine-readable code, e.g. "missing_field", "out_of_range"
    std::string path;    // JSON pointer (RFC 6901) of the offending value, "" = whole document
    std::string message; // English text for people

    static Diagnostic error(std::string code, std::string path, std::string message)
    {
        return { Severity::Error, std::move(code), std::move(path), std::move(message) };
    }

    static Diagnostic warning(std::string code, std::string path, std::string message)
    {
        return { Severity::Warning, std::move(code), std::move(path), std::move(message) };
    }
};

/** True if any diagnostic is an error. */
inline bool hasErrors(const std::vector<Diagnostic>& diagnostics) noexcept
{
    for (const Diagnostic& diagnostic : diagnostics)
        if (diagnostic.severity == Diagnostic::Severity::Error)
            return true;
    return false;
}

/**
 * Value or failure plus diagnostics. A successful result has a value and no error (warnings are
 * allowed); a failed result has no value and at least one error.
 */
template <class T>
struct Result
{
    std::optional<T> value;
    std::vector<Diagnostic> diagnostics;

    bool ok() const noexcept { return value.has_value() && !hasErrors(diagnostics); }

    /** A failed result with one error. */
    static Result failure(Diagnostic error)
    {
        Result result;
        result.diagnostics.push_back(std::move(error));
        return result;
    }
};
} // namespace nowave
