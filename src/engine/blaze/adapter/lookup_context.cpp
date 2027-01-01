#include "lookup_context.h"
#include "support/cjk_text.h"
#include "support/qt_compat.h"
#include <lvtinydom.h>

namespace kobalt {
namespace {
// Dictionary headwords and verb inflection chains rarely exceed this length.
constexpr int forwardLimit = 12;
// Enough preceding kana + kanji stem for backtracking from an inflection tail.
constexpr int backwardLimit = 9;
// A selection longer than this is a phrase, not a tap on a word.
constexpr int selectionLimit = 4;
constexpr int stepLimit = 64;

QString qstring(const lString32 &s)
{
    return QString::fromUtf8(UnicodeToUtf8(s).c_str());
}

bool isRubyElement(ldomNode *node)
{
    return node->isNodeName("ruby") || node->isNodeName("rubyBox") || node->isNodeName("rbc")
            || node->isNodeName("rtc") || node->isNodeName("rb") || node->isNodeName("rt")
            || node->isNodeName("rp") || node->isNodeName("inlineBox");
}

bool isRubyAnnotation(ldomNode *node)
{
    for (int depth = 0; node && depth < 12; ++depth, node = node->getParentNode())
        if (node->isNodeName("rt") || node->isNodeName("rp") || node->isNodeName("rtc"))
            return true;
    return false;
}

ldomNode *containingBlock(ldomNode *node)
{
    for (; node; node = node->getParentNode())
        if (node->getRendMethod() == erm_final && !isRubyElement(node))
            return node;
    return nullptr;
}

bool nextChar(ldomXPointerEx &p)
{
    if (!p.nextVisibleChar(false))
        return false;
    if (p.getOffset() == p.getNode()->getText().length())
        return p.nextVisibleChar(false);
    return true;
}

// The character at `p`, or 0 when `p` is outside the scanned base text.
char32_t charAt(ldomXPointerEx &p, ldomNode *block, bool includeRuby)
{
    if (!p.isText() || !p.isVisible() || (block && containingBlock(p.getNode()) != block))
        return 0;
    const auto text = p.getNode()->getText();
    const int offset = p.getOffset();
    if (offset < 0 || offset >= text.length())
        return 0;
    if (!includeRuby && isRubyAnnotation(p.getNode()))
        return 0xad; // Skipped like a soft hyphen.
    return text[offset];
}

TextRange::LookupChar lookupChar(ldomXPointerEx p, char32_t ch)
{
    auto end = p;
    end.setOffset(p.getOffset() + 1);
    return { kobalt::qt::character(ch), qstring(p.toString()), qstring(end.toString()) };
}
} // namespace

void addCjkLookupContext(const ldomXPointerEx &start, TextRange &range)
{
    if (range.text.size() > selectionLimit || !containsCjkWordText(range.text))
        return;
    ldomXPointerEx cursor(start);
    if (cursor.isText() && cursor.getOffset() >= cursor.getNode()->getText().length())
        nextChar(cursor);
    if (!cursor.isText() || !cursor.isVisible())
        return;
    const bool includeRuby = isRubyAnnotation(cursor.getNode());
    ldomNode *const block = containingBlock(cursor.getNode());
    bool hasCursor = true;
    for (int steps = 0; steps < stepLimit && range.lookupForward.size() < forwardLimit; ++steps) {
        const auto ch = charAt(cursor, block, includeRuby);
        if (!ch || (ch != 0xad && !isCjkWordScalar(ch)))
            break;
        if (ch != 0xad)
            range.lookupForward.append(lookupChar(cursor, ch));
        if (!nextChar(cursor)) {
            hasCursor = false;
            break;
        }
    }
    if (range.lookupForward.isEmpty())
        return;
    for (int steps = 0; hasCursor && steps < stepLimit; ++steps) {
        const auto ch = charAt(cursor, block, includeRuby);
        if (ch == 0xad) {
            if (!nextChar(cursor))
                break;
            continue;
        }
        if (ch)
            range.lookupAfter = kobalt::qt::character(ch);
        break;
    }
    ldomXPointerEx before(start);
    for (int steps = 0; steps < stepLimit && range.lookupBackward.size() < backwardLimit
         && before.prevVisibleChar(false);
         ++steps) {
        const auto ch = charAt(before, block, includeRuby);
        if (ch == 0xad)
            continue;
        if (!ch || !isCjkWordScalar(ch))
            break;
        range.lookupBackward.prepend(lookupChar(before, ch));
    }
    if (!range.lookupBackward.isEmpty())
        range.lookupPrefix = range.lookupBackward.last();
}
} // namespace kobalt
