#include "anvil/diagnostics/diagnostics.hpp"

#include <algorithm>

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

DiagnosticBuilder DiagnosticEngine::report(Severity severity, std::optional<DiagCode> code,
                                           Span span, std::string message) {
    if (severity == Severity::Error)
        ++errorCount_;
    diags_.push_back(Diagnostic{severity, code, span, std::move(message), {}, {}});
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

void DiagnosticEngine::attachHelp(size_t index, std::string message) {
    if (index < diags_.size() && !message.empty())
        diags_[index].helps.push_back(std::move(message));
}

const DiagnosticBuilder& DiagnosticBuilder::help(std::string message) const {
    engine_->attachHelp(index_, std::move(message));
    return *this;
}

namespace {

/// Bytes that continue a UTF-8 sequence take no column of their own on screen.
bool isContinuationByte(char c) {
    return (static_cast<unsigned char>(c) & 0xC0) == 0x80;
}

size_t lineNumberWidth(const SourceManager& sm, const Diagnostic& diag) {
    size_t width = 1;
    auto widen = [&](Span span) {
        if (span.isValid())
            width = std::max(width, std::to_string(sm.lineCol(span.file, span.begin).line).size());
    };
    widen(diag.span);
    for (const Note& note : diag.notes)
        widen(note.span);
    return width;
}

/// The `--> file:line:col` line, then the source line with its underline.
/// Shared by diagnostics and their notes.
void renderSnippet(std::string& out, const SourceManager& sm, Span span, size_t width) {
    const std::string margin(width + 2, ' ');
    LineCol pos = sm.lineCol(span.file, span.begin);
    std::string_view line = sm.lineText(span.file, pos.line);
    std::string number = std::to_string(pos.line);

    out += std::string(width + 1, ' ') + "--> ";
    out += sm.fileName(span.file);
    out += ':' + number + ':' + std::to_string(pos.col) + '\n';
    out += margin + "|\n";
    out += std::string(width + 1 - number.size(), ' ') + number + " | ";
    out += line;
    out += '\n';

    // Underline: pad with the line's own tabs so the caret stays aligned.
    out += margin + "| ";
    size_t caretCol = std::min<size_t>(pos.col - 1, line.size()); // 0-based within the line
    for (size_t i = 0; i < caretCol; ++i) {
        if (line[i] == '\t')
            out += '\t';
        else if (!isContinuationByte(line[i]))
            out += ' ';
    }
    // At least one caret (zero-length spans, end of file), and a span that
    // runs over several lines is underlined to the end of its first.
    out += '^';
    size_t end = std::min(line.size(), caretCol + span.length());
    for (size_t i = caretCol + 1; i < end; ++i) {
        if (!isContinuationByte(line[i]))
            out += '~';
    }
    out += '\n';
}

} // namespace

std::string DiagnosticEngine::render(const Diagnostic& diag) const {
    const size_t width = lineNumberWidth(*sm_, diag);
    std::string out(severityName(diag.severity));
    if (diag.code)
        out += '[' + codeName(*diag.code) + ']';
    out += ": " + diag.message + '\n';
    if (diag.span.isValid())
        renderSnippet(out, *sm_, diag.span, width);
    for (const std::string& help : diag.helps)
        out += std::string(width + 2, ' ') + "= help: " + help + '\n';
    for (const Note& note : diag.notes) {
        out += "note: " + note.message + '\n';
        if (note.span.isValid())
            renderSnippet(out, *sm_, note.span, width);
    }
    return out;
}

std::string DiagnosticEngine::renderAll() const {
    std::string out;
    for (const Diagnostic& diag : diags_)
        out += render(diag) + '\n';
    if (errorCount_ > 0) {
        out += std::to_string(errorCount_);
        out += errorCount_ == 1 ? " error generated.\n" : " errors generated.\n";
    }
    return out;
}

} // namespace anvil
