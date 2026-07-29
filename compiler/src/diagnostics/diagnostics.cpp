#include "anvil/diagnostics/diagnostics.hpp"

namespace anvil {

std::string_view severityName(Severity severity) {
    switch (severity) {
    case Severity::Error:
        return "error";
    case Severity::Warning:
        return "warning";
    case Severity::Note:
        return "note";
    }
    return "unknown";
}

DiagnosticBuilder DiagnosticEngine::report(Severity severity, Span span, std::string message) {
    if (severity == Severity::Error)
        ++errorCount_;
    diags_.push_back(Diagnostic{severity, span, std::move(message), {}});
    return DiagnosticBuilder(*this, diags_.size() - 1);
}

void DiagnosticEngine::attachNote(size_t index, Span span, std::string message) {
    if (index < diags_.size())
        diags_[index].notes.push_back(Note{span, std::move(message)});
}

const DiagnosticBuilder& DiagnosticBuilder::note(Span span, std::string message) const {
    engine_->attachNote(index_, span, std::move(message));
    return *this;
}

namespace {

/// One `file:line:col: <severity>: <message>` entry plus its source line and
/// caret underline. Shared by diagnostics and their notes.
void renderEntry(std::string& out, const SourceManager& sm, Severity severity, Span span,
                 const std::string& message) {
    if (!span.isValid()) {
        out += severityName(severity);
        out += ": ";
        out += message;
        out += '\n';
        return;
    }

    LineCol pos = sm.lineCol(span.file, span.begin);
    out += sm.fileName(span.file);
    out += ':';
    out += std::to_string(pos.line);
    out += ':';
    out += std::to_string(pos.col);
    out += ": ";
    out += severityName(severity);
    out += ": ";
    out += message;
    out += '\n';

    std::string_view line = sm.lineText(span.file, pos.line);
    out += "    ";
    out += line;
    out += '\n';

    // Caret line: pad with the line's own tabs so the caret stays aligned.
    out += "    ";
    uint32_t caretCol = pos.col - 1; // 0-based within the line
    for (uint32_t i = 0; i < caretCol && i < line.size(); ++i)
        out += (line[i] == '\t') ? '\t' : ' ';

    uint32_t remaining =
        caretCol <= line.size() ? static_cast<uint32_t>(line.size()) - caretCol : 0;
    uint32_t caretLen = std::min(span.length(), remaining);
    if (caretLen == 0)
        caretLen = 1; // zero-length spans (e.g. end of file) still get one caret
    out += '^';
    for (uint32_t i = 1; i < caretLen; ++i)
        out += '~';
    out += '\n';
}

} // namespace

std::string DiagnosticEngine::render(const Diagnostic& diag) const {
    std::string out;
    renderEntry(out, *sm_, diag.severity, diag.span, diag.message);
    for (const Note& note : diag.notes)
        renderEntry(out, *sm_, Severity::Note, note.span, note.message);
    return out;
}

std::string DiagnosticEngine::renderAll() const {
    std::string out;
    for (const Diagnostic& diag : diags_)
        out += render(diag);
    if (errorCount_ > 0) {
        out += std::to_string(errorCount_);
        out += errorCount_ == 1 ? " error generated.\n" : " errors generated.\n";
    }
    return out;
}

} // namespace anvil
