#pragma once

#include "anvil/diagnostics/source_manager.hpp"
#include "anvil/diagnostics/span.hpp"

#include <string>
#include <vector>

namespace anvil {

enum class Severity { Error, Warning, Note };

std::string_view severityName(Severity severity);

struct Diagnostic {
    Severity severity = Severity::Error;
    Span span; // may be invalid for location-less diagnostics
    std::string message;
};

/// Collects diagnostics from every pipeline stage. Reporting never aborts; stages
/// keep going where recovery is sane and callers consult hadError() at phase
/// boundaries.
class DiagnosticEngine {
public:
    explicit DiagnosticEngine(const SourceManager& sm) : sm_(&sm) {}

    void report(Severity severity, Span span, std::string message);
    void error(Span span, std::string message) { report(Severity::Error, span, std::move(message)); }
    void warning(Span span, std::string message) {
        report(Severity::Warning, span, std::move(message));
    }
    void note(Span span, std::string message) { report(Severity::Note, span, std::move(message)); }

    bool hadError() const { return errorCount_ > 0; }
    unsigned errorCount() const { return errorCount_; }
    const std::vector<Diagnostic>& diagnostics() const { return diags_; }

    /// Renders one diagnostic in the canonical format:
    ///
    ///   test.anv:3:8: error: unterminated string literal
    ///       msg := "abc
    ///              ^~~~
    std::string render(const Diagnostic& diag) const;

    /// All diagnostics, rendered and newline-joined.
    std::string renderAll() const;

private:
    const SourceManager* sm_;
    std::vector<Diagnostic> diags_;
    unsigned errorCount_ = 0;
};

} // namespace anvil
