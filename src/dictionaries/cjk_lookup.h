#pragma once
#include "support/cjk_text.h"
#include "platform/api/dictionary_service.h"
#include <QString>
#include <QStringList>
#include <QVector>

namespace kobalt {
struct CjkLookupRange
{
    QString start, end, text;
    QVector<LookupChar> lookupForward = {};
    LookupChar lookupPrefix = {};
};

struct CjkLookupCandidate
{
    QString query;
    QString start, end;
};

bool isJapaneseLookupContext(const QString &text, const QString &language);

// Candidate dictionary forms for an inflected Japanese surface form, using
// Yomichan-style recursive suffix rules. Excludes `surface` itself.
QStringList deinflectJapanese(const QString &surface);

// Ordered lookup candidates for a selection: the longest forward matches,
// compounds starting one character earlier, Japanese dictionary forms of
// each, and finally the selection itself. The list is bounded, and the
// shortest forms and the selection always fit.
QVector<CjkLookupCandidate> buildCjkLookupCandidates(const CjkLookupRange &range,
                                                     const QString &language,
                                                     bool allowExpansion);

// The first candidate from `from` on that a definition defines, or -1. Nickel
// answers a word it lacks with its nearest entry, so the entry, not the query,
// decides the match: a Kobo dictionary anchor, then a reported headword other
// than the query, then, for HTML without anchors, the candidate's text.
int definedCandidate(const QString &headword, const QString &html, const QStringList &words,
                     int from);

struct SelectionLookup
{
    DictionaryResult result;
    QString query, position;
    // Set when a longer word than the selection matched.
    QString expandedStart, expandedEnd;
    int candidates = 1;
};

// Looks up a selection. CJK selections try `buildCjkLookupCandidates` in one
// dictionary call; other text is looked up as selected.
SelectionLookup lookupSelectionText(DictionaryService &dictionary, const QString &book,
                                    const CjkLookupRange &range, const QString &language,
                                    bool allowExpansion);
} // namespace kobalt
