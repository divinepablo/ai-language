#pragma once

#include "anvil/diagnostics/source_manager.hpp"
#include "anvil/diagnostics/span.hpp"

#include <string>
#include <vector>

namespace anvil {

enum class Severity { Error, Warning, Note };

std::string_view severityName(Severity severity);

/// A secondary location attached to a diagnostic: "previous declaration here",
/// "parameter declared here". Notes never stand alone and never count as errors.
struct Note {
    Span span; // may be invalid
    std::string message;
};

struct Diagnostic {
    Severity severity = Severity::Error;
    Span span; // may be invalid for location-less diagnostics
    std::string message;
    std::vector<Note> notes;
};

class DiagnosticEngine;

/// Handle returned by a report, so notes can be chained onto it:
///
///     diags.error(here, "redeclaration of 'x'")
///          .note(there, "previous declaration of 'x' here");
///
/// Holds an index rather than a pointer, so it stays valid even if the
/// diagnostic list reallocates.
class DiagnosticBuilder {
public:
    DiagnosticBuilder(DiagnosticEngine& engine, size_t index)
        : engine_(&engine), index_(index) {}

    const DiagnosticBuilder& note(Span span, std::string message) const;

private:
    DiagnosticEngine* engine_;
    size_t index_;
};

/// Collects diagnostics from every pipeline stage. Reporting never aborts; stages
/// keep going where recovery is sane and callers consult hadError() at phase
/// boundaries.
class DiagnosticEngine {
public:
    explicit DiagnosticEngine(const SourceManager& sm) : sm_(&sm) {}

    DiagnosticBuilder report(Severity severity, Span span, std::string message);
    DiagnosticBuilder error(Span span, std::string message) {
        return report(Severity::Error, span, std::move(message));
    }
    DiagnosticBuilder warning(Span span, std::string message) {
        return report(Severity::Warning, span, std::move(message));
    }
    DiagnosticBuilder note(Span span, std::string message) {
        return report(Severity::Note, span, std::move(message));
    }

    /// Attaches a note to an already-reported diagnostic (used by
    /// DiagnosticBuilder; rarely called directly).
    void attachNote(size_t index, Span span, std::string message);

    bool hadError() const { return errorCount_ > 0; }
    unsigned errorCount() const { return errorCount_; }
    const std::vector<Diagnostic>& diagnostics() const { return diags_; }

    /// Renders one diagnostic in the canonical format, followed by any notes:
    ///
    ///   test.anv:3:8: error: unterminated string literal
    ///       msg := "abc
    ///              ^~~~
    std::string render(const Diagnostic& diag) const;

    /// All diagnostics, rendered and newline-joined, ending with a summary
    /// line ("2 errors generated.") when anything failed.
    std::string renderAll() const;

private:
    const SourceManager* sm_;
    std::vector<Diagnostic> diags_;
    unsigned errorCount_ = 0;
};

} // namespace anvil
