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
    QVector<LookupChar> lookupBackward = {};
    QString lookupAfter = {};
};

struct CjkLookupCandidate
{
    QString query;
    QString start, end;
    QString surface = {};
    QString reason = {};
    unsigned posRequired = 0;
    int startIndex = 0;
    int endIndex = 0;
};

bool isJapaneseLookupContext(const QString &text, const QString &language);

// Candidate dictionary forms for an inflected Japanese surface form, using
// Yomitan's language transformer rules plus Kobalt's extra rules. Excludes
// `surface` itself.
QStringList deinflectJapanese(const QString &surface);

// Ordered lookup candidates for a selection: kanji-stem backtrack hits when
// tapping a kana inflection tail, longest forward matches, compounds starting
// one character earlier, Japanese dictionary forms of each, and finally the
// pressed character and selection itself.
QVector<CjkLookupCandidate> buildCjkLookupCandidates(const CjkLookupRange &range,
                                                     const QString &language,
                                                     bool allowExpansion);

// Moves the `<w>...</w>` entry whose `<b>...</b>` headword (ignoring `‐`, `・`,
// `-`) matches `reading` to the front of `html`, keeping all other entries in
// their original order.
QString reorderDictHtmlByReading(const QString &html, const QString &reading);

// The first candidate from `from` on that a definition defines, or -1. Nickel
// answers a word it lacks with its nearest entry, so the entry, not the query,
// decides the match: a Kobo dictionary anchor, then a reported headword other
// than the query, then, for HTML without anchors, the candidate's text.
int definedCandidate(const QString &headword, const QString &html, const QStringList &words,
                     int from);

struct LookupForm
{
    QString word, surface, reason;
    QString start, end;
    DictionaryResult result;
};

struct SelectionLookup
{
    DictionaryResult result;
    QString query, position;
    QString surface = {};
    QString reason = {};
    // All valid dictionary forms matching the winning span (winning form first).
    QVector<LookupForm> alternatives = {};
    // Set when a longer word than the selection matched.
    QString expandedStart, expandedEnd;
    int candidates = 1;
};

// Looks up a selection. CJK selections build candidates with
// `buildCjkLookupCandidates`, filter deinflections by Daijisen part-of-speech
// tags when present, apply preferred-lemma tie-breaking, and resolve JMdict
// aliases for spellings missing from Daijisen.
SelectionLookup lookupSelectionText(DictionaryService &dictionary, const QString &book,
                                    const CjkLookupRange &range, const QString &language,
                                    bool allowExpansion);
} // namespace kobalt
