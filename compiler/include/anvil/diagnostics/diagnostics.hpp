#pragma once

#include "anvil/diagnostics/codes.hpp"
#include "anvil/diagnostics/source_manager.hpp"
#include "anvil/diagnostics/span.hpp"

#include <optional>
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
    std::optional<DiagCode> code; // always set for errors
    Span span;                    // may be invalid for location-less diagnostics
    std::string message;
    std::vector<Note> notes;
    std::vector<std::string> helps; // concrete suggestions, without a location
};

class DiagnosticEngine;

/// Handle returned by a report, so notes and suggestions can be chained onto it:
///
///     diags.error(DiagCode::Redeclaration, here, "redeclaration of 'x'")
///          .note(there, "previous declaration of 'x' here")
///          .help("use '=' to assign to the existing variable");
///
/// Holds an index rather than a pointer, so it stays valid even if the
/// diagnostic list reallocates.
class DiagnosticBuilder {
public:
    DiagnosticBuilder(DiagnosticEngine& engine, size_t index)
        : engine_(&engine), index_(index) {}

    const DiagnosticBuilder& note(Span span, std::string message) const;

    /// Attaches a suggested fix. An empty message is ignored, so callers can
    /// pass the result of a lookup that found nothing.
    const DiagnosticBuilder& help(std::string message) const;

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

    /// Every error carries a code (codes.def); there is no way to report one
    /// without it.
    DiagnosticBuilder error(DiagCode code, Span span, std::string message) {
        return report(Severity::Error, code, span, std::move(message));
    }
    DiagnosticBuilder warning(Span span, std::string message) {
        return report(Severity::Warning, std::nullopt, span, std::move(message));
    }
    DiagnosticBuilder note(Span span, std::string message) {
        return report(Severity::Note, std::nullopt, span, std::move(message));
    }

    /// Attach to an already-reported diagnostic (used by DiagnosticBuilder;
    /// rarely called directly).
    void attachNote(size_t index, Span span, std::string message);
    void attachHelp(size_t index, std::string message);

    bool hadError() const { return errorCount_ > 0; }
    unsigned errorCount() const { return errorCount_; }
    const std::vector<Diagnostic>& diagnostics() const { return diags_; }

    /// Renders one diagnostic in the canonical format (D-0031):
    ///
    ///   error[E0202]: redeclaration of 'x'
    ///     --> test.anv:4:5
    ///      |
    ///    4 |     x := 2
    ///      |     ^
    ///      = help: ...
    ///   note: previous declaration of 'x' here
    ///     --> test.anv:3:5
    ///      ...
    std::string render(const Diagnostic& diag) const;

    /// All diagnostics, rendered and separated by blank lines, ending with a summary
    /// line ("2 errors generated.") when anything failed.
    std::string renderAll() const;

private:
  DiagnosticBuilder report(Severity severity, std::optional<DiagCode> code, Span span,
                           std::string message);

  const SourceManager* sm_;
  std::vector<Diagnostic> diags_;
  unsigned errorCount_ = 0;
};

} // namespace anvil
