#pragma once

// LIST FORMAT display transform (QL/32-specific, not SMSQ/E behaviour).
// Source is stored as typed; this only changes how LIST shows it on screen.

#include <functional>
#include <string>
#include <string_view>

namespace ql32::language {

enum ListFormat : unsigned {
    ListFormatRaw = 0,
    ListFormatIndent = 1,
    ListFormatColour = 2,
    ListFormatBoth = 3,
};

// Colour spans are marked in-band: kListMarkup followed by an ink digit '0'..'7'
// starts a span and kListMarkup 'R' ends it. Markup never contains a newline and
// has zero display width. Literal kListMarkup bytes in source are shown as '?'.
constexpr char kListMarkup = '\x01';

// Removes colour markup so the result equals the indent-only rendering.
std::string stripListMarkup(std::string_view text);

class ListingFormatter {
public:
    // `isKeyword` reports whether an upper-case word is a statement or command.
    using KeywordTest = std::function<bool(std::string_view)>;

    // `paper` (0..7) is used to choose inks that contrast with the background.
    ListingFormatter(unsigned format, unsigned paper, KeywordTest isKeyword);

    // Feeds one stored line in program order and returns "number body\n". Lines
    // must be fed from the first program line so block depth is tracked
    // correctly; pass emit=false to advance the depth without rendering.
    std::string line(int number, std::string_view body, bool emit = true);

private:
    unsigned format_;
    unsigned paper_;
    KeywordTest isKeyword_;
    int depth_ = 0;
};

} // namespace ql32::language
