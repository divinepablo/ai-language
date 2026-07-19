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

void DiagnosticEngine::report(Severity severity, Span span, std::string message) {
    if (severity == Severity::Error)
        ++errorCount_;
    diags_.push_back(Diagnostic{severity, span, std::move(message)});
}

std::string DiagnosticEngine::render(const Diagnostic& diag) const {
    std::string out;
    if (!diag.span.isValid()) {
        out += severityName(diag.severity);
        out += ": ";
        out += diag.message;
        out += '\n';
        return out;
    }

    LineCol pos = sm_->lineCol(diag.span.file, diag.span.begin);
    out += sm_->fileName(diag.span.file);
    out += ':';
    out += std::to_string(pos.line);
    out += ':';
    out += std::to_string(pos.col);
    out += ": ";
    out += severityName(diag.severity);
    out += ": ";
    out += diag.message;
    out += '\n';

    std::string_view line = sm_->lineText(diag.span.file, pos.line);
    out += "    ";
    out += line;
    out += '\n';

    // Caret line: pad with the line's own tabs so the caret stays aligned.
    out += "    ";
    uint32_t caretCol = pos.col - 1; // 0-based within the line
    for (uint32_t i = 0; i < caretCol && i < line.size(); ++i)
        out += (line[i] == '\t') ? '\t' : ' ';

    uint32_t remaining = caretCol <= line.size() ? static_cast<uint32_t>(line.size()) - caretCol : 0;
    uint32_t caretLen = std::min(diag.span.length(), remaining);
    if (caretLen == 0)
        caretLen = 1; // zero-length spans (e.g. end of file) still get one caret
    out += '^';
    for (uint32_t i = 1; i < caretLen; ++i)
        out += '~';
    out += '\n';
    return out;
}

std::string DiagnosticEngine::renderAll() const {
    std::string out;
    for (const Diagnostic& diag : diags_)
        out += render(diag);
    return out;
}

} // namespace anvil
