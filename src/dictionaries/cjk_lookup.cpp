#include "dictionaries/cjk_lookup.h"
#include "dictionaries/ja_yomitan.h"
#include "support/cjk_text.h"
#include <QSet>
#include <QVector>
#include <algorithm>
#include <cstring>

namespace kobalt {
namespace {

constexpr int kMaxCandidates = 64;
constexpr int kFormsPerSubstring = 16;
constexpr int kPrefixBudget = 12;

struct ExtraLemma
{
    const char *surface;
    const char *lemma;
    const char *reason;
};

// Deinflections Yomitan does not make, tried before its results.
constexpr ExtraLemma kExtraLemmas[] = {
    { "\xE3\x81\xA0\xE3\x81\xA3\xE3\x81\x9F", "\xE3\x81\xA0", "\xE9\x81\x8E\xE5\x8E\xBB" }, // だった -> だ (過去)
    { "\xE3\x81\xA0\xE3\x81\xA3\xE3\x81\x9F\xE3\x82\x89", "\xE3\x81\xA0", "\xE9\x81\x8E\xE5\x8E\xBB" }, // だったら -> だ
    { "\xE3\x81\xA0\xE3\x81\xA3\xE3\x81\x9F\xE3\x82\x8A", "\xE3\x81\xA0", "\xE9\x81\x8E\xE5\x8E\xBB" }, // だったり -> だ
};

// Godan verbs whose past/te forms coincide (〜った, 〜んだ) and are both headwords.
// Each pair is { preferred, dispreferred }, chosen from corpus counts in three novels.
constexpr const char *kPreferredLemma[][2] = {
    { "進む", "進ぶ" }, { "勝つ", "勝る" }, { "纏う", "纏る" }, { "疑う", "疑る" },
    { "繕う", "繕る" }, { "覆う", "覆る" }, { "装う", "装る" }, { "穿つ", "穿る" },
    { "競う", "競る" }, { "荒む", "荒ぶ" },
};

struct AliasRow
{
    const char *surface;
    const char *lemma;
    const char *reading;
};

// Writings 大辞泉 lacks -> its headword [, reading of the entry to show first],
// from JMdict; sorted by UTF-8 strcmp.
const AliasRow kKanaAlias[] = {
#include "ja_alias_table.inc"
};

constexpr size_t kAliasCount = sizeof(kKanaAlias) / sizeof(kKanaAlias[0]);

bool isKanaScalar(char32_t scalar)
{
    return (scalar >= 0x3041 && scalar <= 0x309F) || (scalar >= 0x30A1 && scalar <= 0x30FF)
            || scalar == 0x30FC;
}

bool isKanjiScalar(char32_t scalar)
{
    return (scalar >= 0x4E00 && scalar <= 0x9FFF) || (scalar >= 0x3400 && scalar <= 0x4DBF)
            || (scalar >= 0xF900 && scalar <= 0xFAFF) || (scalar >= 0x20000 && scalar <= 0x2FA1F)
            || scalar == 0x3005 || scalar == 0x3006;
}

char32_t firstScalar(const QString &s)
{
    const auto cps = s.toUcs4();
    return cps.isEmpty() ? 0 : char32_t(cps.first());
}

// Hiragana that may follow an imperative (見ろよ, 逃げろと, 待てっ, 歩けぇ).
bool imperativeFollowerOk(char32_t next)
{
    if (next < 0x3041 || next > 0x309F)
        return true;
    return next == 0x3088 || next == 0x3068 || next == 0x3063 || next == 0x3047;
}

using Group = QVector<CjkLookupCandidate>;

void appendYomitanCandidates(Group &g, const QString &surface, const QString &start,
                             const QString &end, int startIdx, int endIdx, char32_t nextCp)
{
    static const int tImperative = jaYtTransformIndex("imperative");
    static const int tGe = jaYtTransformIndex("-げ");
    const auto results = jaYtTransform(surface);
    const bool endsKi = surface.endsWith(QChar(0x6C17)); // 気
    for (int i = 1; i < results.size() && g.size() < kFormsPerSubstring; ++i) {
        const auto &r = results[i];
        if ((r.conditions & kJaYtDictForms) == 0 || r.text == surface)
            continue;
        const int lemmaCps = r.text.toUcs4().size();
        if (lemmaCps < 2)
            continue;
        bool hasGe = false;
        for (const short t : r.chain) {
            if (t == tGe) {
                hasGe = true;
                break;
            }
        }
        if (hasGe && endsKi && lemmaCps < 3)
            continue;
        if (!r.chain.isEmpty() && r.chain[0] == tImperative && !imperativeFollowerOk(nextCp))
            continue;
        int dup = -1;
        for (int k = 1; k < g.size(); ++k) {
            if (g[k].query == r.text) {
                dup = k;
                break;
            }
        }
        if (dup >= 0) {
            g[dup].posRequired |= (r.conditions & kJaYtDictForms);
            continue;
        }
        QString reason;
        for (int k = r.chain.size() - 1; k >= 0; --k) {
            if (!reason.isEmpty())
                reason += QChar(0x3001); // 、
            reason += jaYtTransformName(r.chain[k]);
        }
        g.append({ r.text, start, end, surface, reason, r.conditions & kJaYtDictForms, startIdx,
                   endIdx });
    }
}

Group makeGroup(const QString &surface, const QString &start, const QString &end, int startIdx,
                int endIdx, bool japanese, char32_t nextCp)
{
    Group g;
    g.append({ surface, start, end, surface, {}, 0, startIdx, endIdx });
    if (japanese) {
        const QByteArray utf8 = surface.toUtf8();
        for (const auto &extra : kExtraLemmas) {
            if (utf8 != extra.surface)
                continue;
            g.append({ QString::fromUtf8(extra.lemma), start, end, surface,
                       QString::fromUtf8(extra.reason), 0, startIdx, endIdx });
        }
        appendYomitanCandidates(g, surface, start, end, startIdx, endIdx, nextCp);
    }
    return g;
}

// Keeps the shortest groups that fit in `budget`, then lists them longest first.
void appendLongestFirstBudget(QVector<Group> &shortestFirst, int budget, Group &out)
{
    int used = 0, kept = 0;
    for (; kept < shortestFirst.size(); ++kept) {
        if (kept && used + shortestFirst[kept].size() > budget)
            break;
        if (shortestFirst[kept].size() > budget - used)
            shortestFirst[kept].resize(qMax(1, budget - used));
        used += shortestFirst[kept].size();
    }
    for (int i = kept - 1; i >= 0; --i)
        out += shortestFirst[i];
}

const AliasRow *findAliasBegin(const char *queryUtf8)
{
    const auto it = std::lower_bound(
            kKanaAlias, kKanaAlias + kAliasCount, queryUtf8,
            [](const AliasRow &row, const char *key) { return std::strcmp(row.surface, key) < 0; });
    if (it == kKanaAlias + kAliasCount || std::strcmp(it->surface, queryUtf8) != 0)
        return nullptr;
    return it;
}

// The reading the alias surface -> lemma names, or empty when there is no such
// row, it has no reading, or two rows disagree (お札 is おふだ and おさつ).
QString aliasReading(const char *surfaceUtf8, const char *lemmaUtf8)
{
    const AliasRow *row = findAliasBegin(surfaceUtf8);
    if (!row)
        return {};
    const char *reading = nullptr;
    for (; row < kKanaAlias + kAliasCount && std::strcmp(row->surface, surfaceUtf8) == 0; ++row) {
        if (std::strcmp(row->lemma, lemmaUtf8) != 0 || !row->reading[0])
            continue;
        if (reading && std::strcmp(reading, row->reading) != 0)
            return {};
        reading = row->reading;
    }
    return reading ? QString::fromUtf8(reading) : QString();
}

bool entryReads(const QString &html, int wStart, int wEnd, const QString &reading)
{
    const int bStart = html.indexOf(QLatin1String("<b>"), wStart);
    if (bStart < 0 || bStart >= wEnd)
        return false;
    const int rStart = bStart + 3;
    const int bEnd = html.indexOf(QLatin1String("</b>"), rStart);
    if (bEnd < 0 || bEnd > wEnd)
        return false;
    QString normalized;
    normalized.reserve(bEnd - rStart);
    for (int i = rStart; i < bEnd; ++i) {
        const ushort u = html.at(i).unicode();
        if (u == 0x2010 || u == 0x30FB || u == '-') // ‐, ・, -
            continue;
        normalized += html.at(i);
    }
    return normalized == reading;
}

bool startsWithWordPrefix(const QString &query)
{
    return query.startsWith(QChar(0x304A)) || query.startsWith(QChar(0x3054)); // お, ご
}

bool resultMatchesTarget(const DictionaryResult &result, const QString &target)
{
    if (result.html.isEmpty() || !result.error.isEmpty())
        return false;
    const QString reported = result.word.trimmed();
    return reported.isEmpty() || reported.compare(target, Qt::CaseInsensitive) == 0
            || result.html.contains(target);
}

bool entryMatchesPos(const QString &html, const QString &query, unsigned posRequired)
{
    if (posRequired == 0)
        return true;
    bool hasPosBracket = false;
    const unsigned flags = jaYtFlagsFromEntryHtml(html.toUtf8(), query.toUtf8(), &hasPosBracket);
    if (!hasPosBracket)
        return true;
    return jaYtConditionsMatch(posRequired, flags);
}

void appendDedup(const Group &src, Group &out, QSet<QString> &seen)
{
    for (const auto &candidate : src) {
        if (out.size() >= kMaxCandidates)
            break;
        if (seen.contains(candidate.query))
            continue;
        seen.insert(candidate.query);
        out.append(candidate);
    }
}

} // namespace

bool isJapaneseLookupContext(const QString &text, const QString &language)
{
    if (language.startsWith(QLatin1String("ja"), Qt::CaseInsensitive)
        || language.compare(QLatin1String("jpn"), Qt::CaseInsensitive) == 0)
        return true;
    for (const auto point : text.toUcs4())
        if (isKanaScalar(char32_t(point)))
            return true;
    return false;
}

QStringList deinflectJapanese(const QString &surface)
{
    QStringList results;
    if (surface.isEmpty())
        return results;
    const auto g = makeGroup(surface, {}, {}, 0, 0, true, 0);
    results.reserve(qMax(0, g.size() - 1));
    for (int i = 1; i < g.size(); ++i)
        results.append(g[i].query);
    return results;
}

QVector<CjkLookupCandidate> buildCjkLookupCandidates(const CjkLookupRange &range,
                                                     const QString &language, bool allowExpansion)
{
    const QString selected = range.text.simplified();
    if (selected.isEmpty())
        return {};

    QVector<LookupChar> backward = range.lookupBackward;
    if (backward.isEmpty() && !range.lookupPrefix.text.isEmpty()
        && !range.lookupPrefix.start.isEmpty()) {
        backward.append(range.lookupPrefix);
    }
    const auto &forward = range.lookupForward;

    QVector<LookupChar> chars;
    chars.reserve(backward.size() + forward.size());
    chars += backward;
    chars += forward;
    const int tap = backward.size();

    QString sample = selected;
    for (int i = qMax(0, tap - 2); i < chars.size(); ++i)
        sample += chars[i].text;
    const bool japanese = isJapaneseLookupContext(sample, language);

    const auto nextCpAfter = [&](int endIdx) -> char32_t {
        if (endIdx < chars.size())
            return firstScalar(chars[endIdx].text);
        if (!range.lookupAfter.isEmpty())
            return firstScalar(range.lookupAfter);
        return 0;
    };

    const auto spanText = [&](int from, int to) {
        QString text;
        for (int i = from; i < to; ++i)
            text += chars[i].text;
        return text;
    };

    Group primary; // Backtrack + forward matches (longest first).
    Group prefix; // Compound starting 1 char earlier.
    Group tail; // Single tapped character + selected text.

    if (allowExpansion && !forward.isEmpty()) {
        const int fwdEnd = qMin(tap + 12, int(chars.size()));

        // 1. If tapped on kana (e.g. verb inflection tail), backtrack to the
        //    immediately preceding kanji stem (up to 6 kana + up to 3 kanji).
        if (japanese && tap > 0 && isKanaScalar(firstScalar(chars[tap].text))) {
            int stem = tap - 1;
            while (stem > 0 && (tap - stem) <= 6 && isKanaScalar(firstScalar(chars[stem].text)))
                --stem;
            if (stem >= 0 && isKanjiScalar(firstScalar(chars[stem].text))) {
                int kstart = stem;
                while (kstart > 0 && (stem - kstart) < 2
                       && isKanjiScalar(firstScalar(chars[kstart - 1].text)))
                    --kstart;
                const int kfwdEnd = qMin(kstart + 12, int(chars.size()));
                QVector<Group> bgroups;
                for (int e = tap + 1; e <= kfwdEnd; ++e) {
                    bgroups.append(makeGroup(spanText(kstart, e), chars[kstart].start,
                                             chars[e - 1].end, kstart, e, japanese,
                                             nextCpAfter(e)));
                }
                for (int i = bgroups.size() - 1; i >= 0; --i)
                    primary += bgroups[i];
            }
        }

        // 2. Forward matches starting at `tap`, longest first.
        QVector<Group> fgroups;
        for (int len = 2; tap + len <= fwdEnd; ++len) {
            const int e = tap + len;
            fgroups.append(makeGroup(spanText(tap, e), chars[tap].start, chars[e - 1].end, tap, e,
                                     japanese, nextCpAfter(e)));
        }
        for (int i = fgroups.size() - 1; i >= 0; --i)
            primary += fgroups[i];

        // 3. Prefix match: tap on 2nd character of a compound.
        if (tap > 0 && isCjkWordScalar(firstScalar(chars[tap - 1].text))) {
            QVector<Group> pgroups;
            const int maxTail = qMin(3, int(forward.size()));
            for (int t = 1; t <= maxTail; ++t) {
                const int e = tap + t;
                pgroups.append(makeGroup(spanText(tap - 1, e), chars[tap - 1].start,
                                         chars[e - 1].end, tap - 1, e, japanese, nextCpAfter(e)));
            }
            appendLongestFirstBudget(pgroups, kPrefixBudget, prefix);
        }
    }

    // 4. Pressed character and selection itself always fit.
    if (allowExpansion && !forward.isEmpty() && forward.first().text != selected)
        tail.append({ forward.first().text, forward.first().start, forward.first().end,
                      forward.first().text, {}, 0, tap, tap + 1 });
    const int selLen = selected.toUcs4().size();
    tail += makeGroup(selected, range.start, range.end, tap, tap + qMax(1, selLen), japanese,
                      allowExpansion && !forward.isEmpty() ? nextCpAfter(tap + selLen) : 0);

    // Reserve capacity for unique prefix + tail items so long verb chains never
    // crowd out prefix compounds or the tapped character fallback.
    Group tailUnique;
    QSet<QString> tailSeen;
    for (const auto &c : tail) {
        if (!tailSeen.contains(c.query)) {
            tailSeen.insert(c.query);
            tailUnique.append(c);
        }
    }
    Group prefixUnique;
    QSet<QString> prefixSeen;
    for (const auto &c : prefix) {
        if (!tailSeen.contains(c.query) && !prefixSeen.contains(c.query)) {
            prefixSeen.insert(c.query);
            prefixUnique.append(c);
        }
    }
    const int reserved = prefixUnique.size() + tailUnique.size();
    const int primaryLimit = qMax(0, kMaxCandidates - reserved);

    QVector<CjkLookupCandidate> out;
    QSet<QString> seen;
    for (const auto &candidate : primary) {
        if (out.size() >= primaryLimit)
            break;
        if (seen.contains(candidate.query))
            continue;
        seen.insert(candidate.query);
        out.append(candidate);
    }
    appendDedup(prefix, out, seen);
    appendDedup(tail, out, seen);
    return out;
}

QString reorderDictHtmlByReading(const QString &html, const QString &reading)
{
    if (html.isEmpty() || reading.isEmpty())
        return html;
    const int first = html.indexOf(QLatin1String("<w>"));
    if (first < 0)
        return html;
    int pos = first;
    while (pos >= 0) {
        const int w = html.indexOf(QLatin1String("<w>"), pos);
        if (w < 0)
            break;
        const int close = html.indexOf(QLatin1String("</w>"), w);
        if (close < 0)
            break;
        const int end = close + 4;
        if (entryReads(html, w, end, reading)) {
            if (w == first)
                return html;
            QString reordered;
            reordered.reserve(html.size());
            reordered += html.left(first);
            reordered += html.mid(w, end - w);
            reordered += html.mid(first, w - first);
            reordered += html.mid(end);
            return reordered;
        }
        pos = end;
    }
    return html;
}

int definedCandidate(const QString &headword, const QString &html, const QStringList &words,
                     int from)
{
    if (html.isEmpty())
        return -1;
    const bool anchored = html.contains(QStringLiteral("name=\""));
    for (int i = qMax(0, from); i < words.size(); ++i) {
        if (anchored && html.contains(QStringLiteral("name=\"%1\"").arg(words[i])))
            return i;
    }
    for (int i = qMax(0, from) + 1; i < words.size(); ++i) {
        if (headword.trimmed() == words[i])
            return i;
    }
    if (anchored)
        return -1;
    for (int i = qMax(0, from); i < words.size(); ++i) {
        if (html.contains(words[i]))
            return i;
    }
    return -1;
}

SelectionLookup lookupSelectionText(DictionaryService &dictionary, const QString &book,
                                    const CjkLookupRange &range, const QString &language,
                                    bool allowExpansion)
{
    SelectionLookup lookup;
    lookup.query = range.text.simplified();
    lookup.position = range.start;
    if (!containsCjkWordText(lookup.query)) {
        lookup.result = dictionary.lookup(book, lookup.query);
        return lookup;
    }
    const auto candidates = buildCjkLookupCandidates(range, language, allowExpansion);
    QStringList words;
    words.reserve(candidates.size());
    for (const auto &candidate : candidates)
        words.append(candidate.query);
    lookup.candidates = int(words.size());

    QString sample = lookup.query;
    for (const auto &ch : range.lookupForward)
        sample += ch.text;
    for (const auto &ch : range.lookupBackward)
        sample += ch.text;
    const bool japanese = isJapaneseLookupContext(sample, language);

    int hit = -1;
    QString hitQuery;
    DictionaryResult hitResult;
    DictionaryResult firstResult;
    bool haveFirst = false;
    bool rejectedByPos = false;

    for (int from = 0; from < words.size();) {
        int rel = -1;
        auto res = dictionary.lookupAny(book, from == 0 ? words : words.mid(from), &rel);
        if (!haveFirst) {
            firstResult = res;
            haveFirst = true;
        }
        if (rel < 0)
            break;
        const int idx = from + rel;
        if (idx >= candidates.size())
            break;
        if (entryMatchesPos(res.html, candidates[idx].query, candidates[idx].posRequired)) {
            hit = idx;
            hitQuery = candidates[idx].query;
            hitResult = std::move(res);
            break;
        }
        rejectedByPos = true;
        from = idx + 1;
    }

    // Rule 1: preferred lemma for coinciding godan past/te forms (勝った -> 勝つ over 勝る).
    if (hit >= 0) {
        const QByteArray hitUtf8 = hitQuery.toUtf8();
        for (const auto &pair : kPreferredLemma) {
            if (hitUtf8 != pair[1])
                continue;
            const QString preferred = QString::fromUtf8(pair[0]);
            for (int j = hit + 1; j < candidates.size(); ++j) {
                if (candidates[j].startIndex != candidates[hit].startIndex
                    || candidates[j].endIndex != candidates[hit].endIndex
                    || candidates[j].query != preferred)
                    continue;
                auto alt = dictionary.lookup(book, preferred);
                if (resultMatchesTarget(alt, preferred)
                    && entryMatchesPos(alt.html, preferred, candidates[j].posRequired)) {
                    hit = j;
                    hitQuery = preferred;
                    hitResult = std::move(alt);
                }
                break;
            }
            break;
        }
    }

    // Rule 2: JMdict alias table for writings absent from 大辞泉 (唆る -> そそる,
    // お前 -> 御前). An alias replaces the hit only when ranked earlier and its
    // span contains the hit's; お/ご prefixes may also replace a hit starting earlier.
    if (japanese) {
        const int limit = hit < 0 ? candidates.size() : hit;
        for (int i = 0; i < limit; ++i) {
            const auto &cand = candidates[i];
            if (hit >= 0) {
                const auto &current = candidates[hit];
                const bool contains = cand.startIndex <= current.startIndex
                        && cand.endIndex >= current.endIndex;
                const bool prefix = startsWithWordPrefix(cand.query)
                        && cand.endIndex >= current.endIndex;
                if (!contains && !prefix)
                    continue;
            }
            const QByteArray candUtf8 = cand.query.toUtf8();
            const AliasRow *row = findAliasBegin(candUtf8.constData());
            if (!row)
                continue;
            bool replaced = false;
            for (; row < kKanaAlias + kAliasCount && std::strcmp(row->surface, candUtf8.constData()) == 0;
                 ++row) {
                const QString target = QString::fromUtf8(row->lemma);
                auto alt = dictionary.lookup(book, target);
                if (!resultMatchesTarget(alt, target)
                    || !entryMatchesPos(alt.html, target, cand.posRequired))
                    continue;
                const QString reading = aliasReading(candUtf8.constData(), row->lemma);
                if (!reading.isEmpty())
                    alt.html = reorderDictHtmlByReading(alt.html, reading);
                hit = i;
                hitQuery = target;
                hitResult = std::move(alt);
                replaced = true;
                break;
            }
            if (replaced)
                break;
        }
    }

    if (hit < 0) {
        if (haveFirst) {
            if (rejectedByPos)
                firstResult.html.clear();
            lookup.result = std::move(firstResult);
        }
        return lookup;
    }

    const auto &match = candidates[hit];
    lookup.result = hitResult;
    lookup.query = hitQuery;
    lookup.position = match.start;
    lookup.surface = match.surface;
    lookup.reason = match.reason;
    lookup.alternatives.append({ hitQuery, match.surface, match.reason, match.start, match.end,
                                 std::move(hitResult) });

    // Collect any other valid dictionary forms for the exact same span so the UI
    // can offer a candidate switcher (e.g. 放った -> 放つ / 放る).
    if (japanese) {
        constexpr int kMaxAlternatives = 6;
        QSet<QString> seenWords{ hitQuery };
        for (int j = 0; j < candidates.size() && lookup.alternatives.size() < kMaxAlternatives; ++j) {
            if (j == hit)
                continue;
            const auto &cand = candidates[j];
            if (cand.startIndex != match.startIndex || cand.endIndex != match.endIndex)
                continue;
            if (!seenWords.contains(cand.query)) {
                auto alt = dictionary.lookup(book, cand.query);
                if (resultMatchesTarget(alt, cand.query)
                    && entryMatchesPos(alt.html, cand.query, cand.posRequired)) {
                    seenWords.insert(cand.query);
                    lookup.alternatives.append({ cand.query, cand.surface, cand.reason, cand.start,
                                                 cand.end, std::move(alt) });
                    continue;
                }
            }
            const QByteArray candUtf8 = cand.query.toUtf8();
            const AliasRow *row = findAliasBegin(candUtf8.constData());
            if (!row)
                continue;
            for (; row < kKanaAlias + kAliasCount
                 && std::strcmp(row->surface, candUtf8.constData()) == 0;
                 ++row) {
                const QString target = QString::fromUtf8(row->lemma);
                if (seenWords.contains(target))
                    continue;
                auto alt = dictionary.lookup(book, target);
                if (!resultMatchesTarget(alt, target)
                    || !entryMatchesPos(alt.html, target, cand.posRequired))
                    continue;
                const QString reading = aliasReading(candUtf8.constData(), row->lemma);
                if (!reading.isEmpty())
                    alt.html = reorderDictHtmlByReading(alt.html, reading);
                seenWords.insert(target);
                lookup.alternatives.append({ target, cand.surface, cand.reason, cand.start,
                                             cand.end, std::move(alt) });
                break;
            }
        }
    }

    if (allowExpansion && (match.start != range.start || match.end != range.end)) {
        lookup.expandedStart = match.start;
        lookup.expandedEnd = match.end;
    }
    return lookup;
}

} // namespace kobalt
