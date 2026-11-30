#include "ql32/listing_format.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <vector>

namespace ql32::language {

namespace {

enum class Class { Plain, Keyword, String, Comment, Number, Name };

struct Span {
    std::size_t begin;
    std::size_t end;
    Class kind;
};

struct Word {
    std::string upper;
    std::size_t statement;
};

bool isIdentStart(char c) {
    return std::isalpha(static_cast<unsigned char>(c)) || c == '_';
}

bool isIdentChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

// SuperBASIC keywords may be abbreviated to their mandatory prefix.
bool isWord(const std::string& upper, std::string_view mandatory, std::string_view full) {
    return upper.size() >= mandatory.size() && upper.size() <= full.size() &&
           full.compare(0, upper.size(), upper) == 0;
}

unsigned inkFor(Class kind, unsigned paper) {
    const bool lightPaper = paper >= 4;
    unsigned ink = 0;
    switch (kind) {
    case Class::Keyword: ink = lightPaper ? 1 : 5; break;
    case Class::String: ink = lightPaper ? 2 : 6; break;
    case Class::Comment: ink = lightPaper ? 3 : 4; break;
    case Class::Number: ink = lightPaper ? 0 : 3; break;
    case Class::Name: ink = 2; break;
    case Class::Plain: break;
    }
    if (ink == paper) ink = lightPaper ? 0 : 7;
    return ink;
}

struct Statement {
    std::vector<std::string> words;
    bool trailingThen = false;
};

} // namespace

std::string stripListMarkup(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == kListMarkup) { ++i; continue; }
        result += text[i];
    }
    return result;
}

ListingFormatter::ListingFormatter(unsigned format, unsigned paper, KeywordTest isKeyword)
    : format_(format), paper_(paper & 7u), isKeyword_(std::move(isKeyword)) {}

std::string ListingFormatter::line(int number, std::string_view body, bool emit) {
    const bool indent = (format_ & ListFormatIndent) != 0;
    const bool colour = (format_ & ListFormatColour) != 0;
    if (!indent && !colour) {
        if (!emit) return {};
        return std::to_string(number) + (body.empty() ? std::string() : " " + std::string(body)) + "\n";
    }

    std::vector<Span> spans;
    std::vector<Statement> statements(1);
    int defineStage = 0;
    for (std::size_t i = 0; i < body.size();) {
        const char c = body[i];
        if (c == '"') {
            std::size_t j = i + 1;
            while (j < body.size()) {
                if (body[j] == '"') {
                    if (j + 1 < body.size() && body[j + 1] == '"') { j += 2; continue; }
                    ++j;
                    break;
                }
                ++j;
            }
            spans.push_back({i, j, Class::String});
            i = j;
        } else if (c == '\'') {
            spans.push_back({i, body.size(), Class::Comment});
            i = body.size();
        } else if (c == ':') {
            statements.emplace_back();
            ++i;
        } else if (std::isdigit(static_cast<unsigned char>(c)) ||
                   (c == '.' && i + 1 < body.size() &&
                    std::isdigit(static_cast<unsigned char>(body[i + 1]))) ||
                   (c == '&' && i + 2 < body.size() &&
                    std::strchr("HhBb", body[i + 1]) != nullptr &&
                    std::isxdigit(static_cast<unsigned char>(body[i + 2])))) {
            std::size_t j = i + 1;
            while (j < body.size() && (std::isalnum(static_cast<unsigned char>(body[j])) ||
                                       body[j] == '.' ||
                                       ((body[j] == '+' || body[j] == '-') &&
                                        (body[j - 1] == 'E' || body[j - 1] == 'e') &&
                                        std::isdigit(static_cast<unsigned char>(body[i])))))
                ++j;
            spans.push_back({i, j, Class::Number});
            statements.back().trailingThen = false;
            i = j;
        } else if (isIdentStart(c)) {
            std::size_t j = i + 1;
            while (j < body.size() && isIdentChar(body[j])) ++j;
            if (j < body.size() && (body[j] == '$' || body[j] == '%')) ++j;
            std::string upper(body.substr(i, j - i));
            std::transform(upper.begin(), upper.end(), upper.begin(),
                [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
            auto& statement = statements.back();
            const bool statementStart = statement.words.empty();
            if (statementStart && isWord(upper, "REM", "REMARK")) {
                spans.push_back({i, body.size(), Class::Comment});
                statement.words.push_back("REMARK");
                i = body.size();
                continue;
            }
            Class kind = Class::Plain;
            if (defineStage == 2) {
                kind = Class::Name;
                defineStage = 0;
            } else if (isKeyword_ && isKeyword_(upper)) {
                kind = Class::Keyword;
            }
            if (defineStage == 1) {
                defineStage = isWord(upper, "PROC", "PROCEDURE") || isWord(upper, "FN", "FUNCTION") ? 2 : 0;
            } else if (statementStart && isWord(upper, "DEF", "DEFINE")) {
                defineStage = 1;
            }
            if (kind != Class::Plain) spans.push_back({i, j, kind});
            statement.words.push_back(upper);
            statement.trailingThen = upper == "THEN";
            i = j;
        } else {
            if (!std::isspace(static_cast<unsigned char>(c))) statements.back().trailingThen = false;
            ++i;
        }
    }

    // Statement-level block structure. FOR/REPeat followed by ':' are inline
    // loops and neither indent nor need a closing statement of their own.
    while (statements.size() > 1 && statements.back().words.empty()) statements.pop_back();
    int current = depth_;
    int lowest = depth_;
    int inlineFor = 0;
    const auto close = [&] { current = std::max(0, current - 1); lowest = std::min(lowest, current); };
    for (std::size_t s = 0; s < statements.size(); ++s) {
        const auto& words = statements[s].words;
        if (words.empty()) continue;
        const bool last = s + 1 == statements.size();
        const std::string& first = words[0];
        const std::string second = words.size() > 1 ? words[1] : std::string();
        if (first == "END") {
            if (isWord(second, "FOR", "FOR") || second == "IF" || isWord(second, "REP", "REPEAT") ||
                isWord(second, "SEL", "SELECT") || isWord(second, "DEF", "DEFINE"))
                close();
        } else if (isWord(first, "NEXT", "NEXT")) {
            if (inlineFor > 0) --inlineFor;
            else close();
        } else if (first == "ELSE") {
            lowest = std::min(lowest, std::max(0, current - 1));
        } else if (first == "FOR") {
            if (last) ++current; else ++inlineFor;
        } else if (isWord(first, "REP", "REPEAT")) {
            if (last) ++current;
        } else if (isWord(first, "SEL", "SELECT")) {
            if (last) ++current;
        } else if (isWord(first, "DEF", "DEFINE")) {
            ++current;
        } else if (first == "IF" && statements[s].trailingThen) {
            ++current;
        }
    }
    const int level = lowest;
    depth_ = current;
    if (!emit) return {};

    std::string result = std::to_string(number);
    if (body.empty()) return result + "\n";
    result += ' ';
    std::size_t start = 0;
    if (indent) {
        while (start < body.size() && std::isspace(static_cast<unsigned char>(body[start]))) ++start;
        result.append(static_cast<std::size_t>(level) * 2u, ' ');
    }
    std::size_t at = start;
    const auto copy = [&](std::size_t from, std::size_t to) {
        for (; from < to; ++from) result += body[from] == kListMarkup ? '?' : body[from];
    };
    for (const Span& span : spans) {
        if (span.end <= start) continue;
        const std::size_t from = std::max(span.begin, start);
        if (!colour) continue;
        copy(at, from);
        result += kListMarkup;
        result += static_cast<char>('0' + inkFor(span.kind, paper_));
        copy(from, span.end);
        result += kListMarkup;
        result += 'R';
        at = span.end;
    }
    copy(at, body.size());
    result += '\n';
    return result;
}

} // namespace ql32::language
