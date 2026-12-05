#include "dictionaries/cjk_lookup.h"
#include "support/cjk_text.h"
#include <QSet>
#include <QVector>

namespace kobalt {
namespace {
constexpr unsigned kIchidan = 1u << 0; // v1 (一段)
constexpr unsigned kGodan = 1u << 1; // v5 (五段)
constexpr unsigned kIAdj = 1u << 2; // adj-i (い形容詞)
constexpr unsigned kSuru = 1u << 3; // vs (サ変)
constexpr unsigned kKuru = 1u << 4; // vk (カ変)
constexpr unsigned kStem = 1u << 5; // masu-stem / ren'youkei intermediate
constexpr unsigned kTe = 1u << 6; // te/de intermediate
constexpr unsigned kVerb = kIchidan | kGodan | kSuru | kKuru;
constexpr unsigned kAny = kVerb | kIAdj;

struct Rule
{
    const char *kanaIn; // inflected ending to match
    const char *kanaOut; // replacement ending
    unsigned rulesIn; // required condition bits; 0 matches only the surface form
    unsigned rulesOut; // resulting condition bits after applying rule
};

// Yomichan-style Japanese suffix-replacement rules. A rule matches when the
// current term ends with `kanaIn` and either the term is the surface form
// (no condition bits yet) or it shares a bit with `rulesIn`.
const Rule kDeinflectionRules[] = {
    // --- Progressive / auxiliary chains (reduce to te/de form, then recurse) ---
    { "ています", "て", 0, kTe },
    { "ていません", "て", 0, kTe },
    { "ていました", "て", 0, kTe },
    { "ていませんでした", "て", 0, kTe },
    { "ている", "て", 0, kTe },
    { "ていない", "て", 0, kTe },
    { "ていた", "て", 0, kTe },
    { "ていなかった", "て", 0, kTe },
    { "ていて", "て", 0, kTe },
    { "ていれば", "て", 0, kTe },
    { "ていられる", "て", 0, kTe },
    { "てる", "て", 0, kTe },
    { "てない", "て", 0, kTe },
    { "てた", "て", 0, kTe },
    { "てなかった", "て", 0, kTe },
    { "ておく", "て", 0, kTe },
    { "ておいた", "て", 0, kTe },
    { "ておきます", "て", 0, kTe },
    { "ておきました", "て", 0, kTe },
    { "とく", "て", 0, kTe },
    { "といた", "て", 0, kTe },
    { "てしまう", "て", 0, kTe },
    { "てしまった", "て", 0, kTe },
    { "てしまいます", "て", 0, kTe },
    { "てしまいました", "て", 0, kTe },
    { "ちゃう", "て", 0, kTe },
    { "ちゃった", "て", 0, kTe },
    { "てみる", "て", 0, kTe },
    { "てみた", "て", 0, kTe },
    { "てみます", "て", 0, kTe },
    { "てみました", "て", 0, kTe },
    { "てくる", "て", 0, kTe },
    { "てきた", "て", 0, kTe },
    { "ていく", "て", 0, kTe },
    { "ていった", "て", 0, kTe },
    { "てある", "て", 0, kTe },
    { "てあった", "て", 0, kTe },
    { "てください", "て", 0, kTe },
    { "てくれ", "て", 0, kTe },
    { "てくれる", "て", 0, kTe },
    { "てくれた", "て", 0, kTe },
    { "てあげる", "て", 0, kTe },
    { "てあげた", "て", 0, kTe },
    { "てもらう", "て", 0, kTe },
    { "てもらった", "て", 0, kTe },
    { "でいます", "で", 0, kTe },
    { "でいません", "で", 0, kTe },
    { "でいました", "で", 0, kTe },
    { "でいませんでした", "で", 0, kTe },
    { "でいる", "で", 0, kTe },
    { "でいない", "で", 0, kTe },
    { "でいた", "で", 0, kTe },
    { "でいなかった", "で", 0, kTe },
    { "でいて", "で", 0, kTe },
    { "でる", "で", 0, kTe },
    { "でない", "で", 0, kTe },
    { "でた", "で", 0, kTe },
    { "でなかった", "で", 0, kTe },
    { "でおく", "で", 0, kTe },
    { "でおいた", "で", 0, kTe },
    { "どく", "で", 0, kTe },
    { "どいた", "で", 0, kTe },
    { "でしまう", "で", 0, kTe },
    { "でしまった", "で", 0, kTe },
    { "じゃう", "で", 0, kTe },
    { "じゃった", "で", 0, kTe },
    { "でみる", "で", 0, kTe },
    { "でみた", "で", 0, kTe },
    { "でくる", "で", 0, kTe },
    { "できた", "で", 0, kTe },
    { "でいく", "で", 0, kTe },
    { "でいった", "で", 0, kTe },
    { "である", "で", 0, kTe },
    { "であった", "で", 0, kTe },
    { "でください", "で", 0, kTe },
    { "でくれる", "で", 0, kTe },
    { "でくれた", "で", 0, kTe },

    // --- Polite (-ます) -> masu-stem ---
    { "ませんでした", "", 0, kStem },
    { "ましょう", "", 0, kStem },
    { "ました", "", 0, kStem },
    { "ません", "", 0, kStem },
    { "まして", "", 0, kStem },
    { "ます", "", 0, kStem },
    { "なさい", "", 0, kStem },
    { "ながら", "", 0, kStem },
    { "やすい", "", kIAdj, kStem },
    { "にくい", "", kIAdj, kStem },
    { "すぎる", "", kIchidan, kStem },
    { "過ぎる", "", kIchidan, kStem },
    { "たい", "", kIAdj, kStem },
    { "そう", "", 0, kStem },

    // --- Masu-stem -> dictionary form ---
    { "", "る", kStem, kIchidan },
    { "い", "う", kStem, kGodan },
    { "き", "く", kStem, kGodan },
    { "ぎ", "ぐ", kStem, kGodan },
    { "し", "す", kStem, kGodan },
    { "ち", "つ", kStem, kGodan },
    { "に", "ぬ", kStem, kGodan },
    { "び", "ぶ", kStem, kGodan },
    { "み", "む", kStem, kGodan },
    { "り", "る", kStem, kGodan },
    { "し", "する", kStem, kSuru },
    { "き", "くる", kStem, kKuru },
    { "来", "来る", kStem, kKuru },

    // --- Past / Te / Tara / Tari ---
    { "た", "る", 0, kIchidan },
    { "て", "る", kTe, kIchidan },
    { "たら", "る", 0, kIchidan },
    { "たり", "る", 0, kIchidan },
    { "った", "う", 0, kGodan },
    { "った", "つ", 0, kGodan },
    { "った", "る", 0, kGodan },
    { "って", "う", kTe, kGodan },
    { "って", "つ", kTe, kGodan },
    { "って", "る", kTe, kGodan },
    { "ったら", "う", 0, kGodan },
    { "ったら", "つ", 0, kGodan },
    { "ったら", "る", 0, kGodan },
    { "ったり", "う", 0, kGodan },
    { "ったり", "つ", 0, kGodan },
    { "ったり", "る", 0, kGodan },
    { "行った", "行く", 0, kGodan },
    { "行って", "行く", kTe, kGodan },
    { "行ったら", "行く", 0, kGodan },
    { "いた", "く", 0, kGodan },
    { "いて", "く", kTe, kGodan },
    { "いたら", "く", 0, kGodan },
    { "いたり", "く", 0, kGodan },
    { "いだ", "ぐ", 0, kGodan },
    { "いで", "ぐ", kTe, kGodan },
    { "いだら", "ぐ", 0, kGodan },
    { "いだり", "ぐ", 0, kGodan },
    { "した", "す", 0, kGodan },
    { "して", "す", kTe, kGodan },
    { "したら", "す", 0, kGodan },
    { "したり", "す", 0, kGodan },
    { "んだ", "ぬ", 0, kGodan },
    { "んだ", "ぶ", 0, kGodan },
    { "んだ", "む", 0, kGodan },
    { "んで", "ぬ", kTe, kGodan },
    { "んで", "ぶ", kTe, kGodan },
    { "んで", "む", kTe, kGodan },
    { "んだら", "ぬ", 0, kGodan },
    { "んだら", "ぶ", 0, kGodan },
    { "んだら", "む", 0, kGodan },
    { "んだり", "ぬ", 0, kGodan },
    { "んだり", "ぶ", 0, kGodan },
    { "んだり", "む", 0, kGodan },
    { "した", "する", 0, kSuru },
    { "して", "する", kTe, kSuru },
    { "したら", "する", 0, kSuru },
    { "したり", "する", 0, kSuru },
    { "きた", "くる", 0, kKuru },
    { "きて", "くる", kTe, kKuru },
    { "来た", "来る", 0, kKuru },
    { "来て", "来る", kTe, kKuru },

    // --- I-adjective inflections ---
    { "くなかった", "い", 0, kIAdj },
    { "くなくて", "い", 0, kIAdj },
    { "くない", "い", 0, kIAdj },
    { "かったら", "い", 0, kIAdj },
    { "かったり", "い", 0, kIAdj },
    { "かった", "い", 0, kIAdj },
    { "ければ", "い", 0, kIAdj },
    { "くて", "い", 0, kIAdj },
    { "く", "い", 0, kIAdj },
    { "さ", "い", 0, kIAdj },

    // --- Negative (-ない / -ず / -ぬ / -ん) ---
    // Note: -ない itself conjugates as an i-adjective, so e.g. 食べなかった -> 食べない -> 食べる.
    { "ない", "る", kIAdj, kIchidan },
    { "わない", "う", kIAdj, kGodan },
    { "かない", "く", kIAdj, kGodan },
    { "がない", "ぐ", kIAdj, kGodan },
    { "さない", "す", kIAdj, kGodan },
    { "たない", "つ", kIAdj, kGodan },
    { "なない", "ぬ", kIAdj, kGodan },
    { "ばない", "ぶ", kIAdj, kGodan },
    { "まない", "む", kIAdj, kGodan },
    { "らない", "る", kIAdj, kGodan },
    { "しない", "する", kIAdj, kSuru },
    { "こない", "くる", kIAdj, kKuru },
    { "来ない", "来る", kIAdj, kKuru },
    { "ず", "る", 0, kIchidan },
    { "わず", "う", 0, kGodan },
    { "かず", "く", 0, kGodan },
    { "がず", "ぐ", 0, kGodan },
    { "さず", "す", 0, kGodan },
    { "たず", "つ", 0, kGodan },
    { "なず", "ぬ", 0, kGodan },
    { "ばず", "ぶ", 0, kGodan },
    { "まず", "む", 0, kGodan },
    { "らず", "る", 0, kGodan },
    { "せず", "する", 0, kSuru },
    { "こず", "くる", 0, kKuru },
    { "来ず", "来る", 0, kKuru },
    { "ぬ", "る", 0, kIchidan },
    { "わぬ", "う", 0, kGodan },
    { "かぬ", "く", 0, kGodan },
    { "がぬ", "ぐ", 0, kGodan },
    { "さぬ", "す", 0, kGodan },
    { "たぬ", "つ", 0, kGodan },
    { "なぬ", "ぬ", 0, kGodan },
    { "ばぬ", "ぶ", 0, kGodan },
    { "まぬ", "む", 0, kGodan },
    { "らぬ", "る", 0, kGodan },
    { "せぬ", "する", 0, kSuru },

    // --- Causative-passive ---
    { "させられる", "る", kIchidan, kIchidan },
    { "わされる", "う", kIchidan, kGodan },
    { "かされる", "く", kIchidan, kGodan },
    { "がされる", "ぐ", kIchidan, kGodan },
    { "たされる", "つ", kIchidan, kGodan },
    { "なされる", "ぬ", kIchidan, kGodan },
    { "ばされる", "ぶ", kIchidan, kGodan },
    { "まされる", "む", kIchidan, kGodan },
    { "らされる", "る", kIchidan, kGodan },

    // --- Passive / Potential / Causative (result is ichidan, so chains like 食べられなかった work) ---
    { "られる", "る", kIchidan, kIchidan },
    { "させる", "る", kIchidan, kIchidan },
    { "われる", "う", kIchidan, kGodan },
    { "かれる", "く", kIchidan, kGodan },
    { "がれる", "ぐ", kIchidan, kGodan },
    { "される", "す", kIchidan, kGodan },
    { "たれる", "つ", kIchidan, kGodan },
    { "なれる", "ぬ", kIchidan, kGodan },
    { "ばれる", "ぶ", kIchidan, kGodan },
    { "まれる", "む", kIchidan, kGodan },
    { "られる", "る", kIchidan, kGodan },
    { "わせる", "う", kIchidan, kGodan },
    { "かせる", "く", kIchidan, kGodan },
    { "がせる", "ぐ", kIchidan, kGodan },
    { "させる", "す", kIchidan, kGodan },
    { "たせる", "つ", kIchidan, kGodan },
    { "なせる", "ぬ", kIchidan, kGodan },
    { "ばせる", "ぶ", kIchidan, kGodan },
    { "ませる", "む", kIchidan, kGodan },
    { "らせる", "る", kIchidan, kGodan },
    { "える", "う", kIchidan, kGodan },
    { "ける", "く", kIchidan, kGodan },
    { "げる", "ぐ", kIchidan, kGodan },
    { "せる", "す", kIchidan, kGodan },
    { "てる", "つ", kIchidan, kGodan },
    { "ねる", "ぬ", kIchidan, kGodan },
    { "べる", "ぶ", kIchidan, kGodan },
    { "める", "む", kIchidan, kGodan },
    { "れる", "る", kIchidan, kGodan | kIchidan },
    { "される", "する", kIchidan, kSuru },
    { "させる", "する", kIchidan, kSuru },
    { "できる", "する", kIchidan, kSuru },
    { "こられる", "くる", kIchidan, kKuru },
    { "来られる", "来る", kIchidan, kKuru },
    { "こさせる", "くる", kIchidan, kKuru },
    { "来させる", "来る", kIchidan, kKuru },

    // --- Conditional (-ば) ---
    { "れば", "る", 0, kIchidan | kGodan },
    { "えば", "う", 0, kGodan },
    { "けば", "く", 0, kGodan },
    { "げば", "ぐ", 0, kGodan },
    { "せば", "す", 0, kGodan },
    { "てば", "つ", 0, kGodan },
    { "ねば", "ぬ", 0, kGodan },
    { "べば", "ぶ", 0, kGodan },
    { "めば", "む", 0, kGodan },
    { "すれば", "する", 0, kSuru },
    { "くれば", "くる", 0, kKuru },
    { "来れば", "来る", 0, kKuru },

    // --- Volitional ---
    { "よう", "る", 0, kIchidan },
    { "おう", "う", 0, kGodan },
    { "こう", "く", 0, kGodan },
    { "ごう", "ぐ", 0, kGodan },
    { "そう", "す", 0, kGodan },
    { "とう", "つ", 0, kGodan },
    { "のう", "ぬ", 0, kGodan },
    { "ぼう", "ぶ", 0, kGodan },
    { "もう", "む", 0, kGodan },
    { "ろう", "る", 0, kGodan },
    { "しよう", "する", 0, kSuru },
    { "こよう", "くる", 0, kKuru },
    { "来よう", "来る", 0, kKuru },

    // --- Imperative ---
    { "ろ", "る", 0, kIchidan },
    { "よ", "る", 0, kIchidan },
    { "しろ", "する", 0, kSuru },
    { "せよ", "する", 0, kSuru },
    { "こい", "くる", 0, kKuru },
    { "来い", "来る", 0, kKuru },
};


bool isKanaScalar(char32_t scalar)
{
    const auto script = QChar::script(scalar);
    return script == QChar::Script_Hiragana || script == QChar::Script_Katakana
            || scalar == 0x30FC;
}

struct CompiledRule
{
    QString in, out;
    unsigned rulesIn, rulesOut;
};

const QVector<CompiledRule> &compiledRules()
{
    static const QVector<CompiledRule> rules = [] {
        QVector<CompiledRule> list;
        for (const auto &raw : kDeinflectionRules)
            list.append({ QString::fromUtf8(raw.kanaIn), QString::fromUtf8(raw.kanaOut),
                          raw.rulesIn, raw.rulesOut });
        return list;
    }();
    return rules;
}

// Candidates per substring: the surface form and at most this many dictionary forms.
constexpr int formsPerSubstring = 3;
// Each candidate is a dictionary lookup on the GUI thread, so the groups
// have fixed shares. Longer groups are dropped first.
constexpr int forwardBudget = 14;
constexpr int prefixBudget = 6;

using Group = QVector<CjkLookupCandidate>;

Group group(const QString &text, const QString &start, const QString &end, bool japanese)
{
    Group out{ { text, start, end } };
    if (japanese) {
        const auto forms = deinflectJapanese(text);
        for (int i = 0; i < forms.size() && i < formsPerSubstring; ++i)
            out.append({ forms[i], start, end });
    }
    return out;
}

// Keeps the shortest groups that fit in `budget`, then lists them longest first.
void appendLongestFirst(QVector<Group> shortestFirst, int budget, Group &out)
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
    // Every rule that applies to a surface form ends in kana.
    if (surface.size() < 2 || surface.size() > 24
        || !isKanaScalar(surface.at(surface.size() - 1).unicode()))
        return results;

    struct Node
    {
        QString term;
        unsigned rules;
        int depth;
    };

    QVector<Node> queue;
    queue.reserve(32);
    queue.append({ surface, 0, 0 });

    QSet<QString> visitedStates;
    visitedStates.insert(surface + QLatin1Char('#') + QString::number(0));
    QSet<QString> emitted;
    emitted.insert(surface);

    const auto &rules = compiledRules();
    constexpr int maxDepth = 5;
    constexpr int maxQueue = 48;
    constexpr int maxResults = 16;

    for (int i = 0; i < queue.size() && results.size() < maxResults; ++i) {
        const Node current = queue[i];
        if (current.depth >= maxDepth)
            continue;
        for (const auto &rule : rules) {
            if (current.rules != 0 && (current.rules & rule.rulesIn) == 0)
                continue;
            if (rule.in.isEmpty() ? (current.rules & rule.rulesIn) == 0
                                  : !current.term.endsWith(rule.in))
                continue;
            const QString next = current.term.left(current.term.size() - rule.in.size()) + rule.out;
            if (next.size() < 2 || next == current.term)
                continue;
            const QString stateKey = next + QLatin1Char('#') + QString::number(rule.rulesOut);
            if (!visitedStates.contains(stateKey) && queue.size() < maxQueue) {
                visitedStates.insert(stateKey);
                queue.append({ next, rule.rulesOut, current.depth + 1 });
            }
            // Only emit forms that can stand as dictionary entries (not te/stem states).
            if ((rule.rulesOut & kAny) != 0 && !emitted.contains(next)) {
                emitted.insert(next);
                results.append(next);
                if (results.size() >= maxResults)
                    break;
            }
        }
    }
    return results;
}

QVector<CjkLookupCandidate> buildCjkLookupCandidates(const CjkLookupRange &range,
                                                     const QString &language, bool allowExpansion)
{
    const QString selected = range.text.simplified();
    if (selected.isEmpty())
        return {};
    QString sample = selected;
    for (const auto &ch : range.lookupForward)
        sample += ch.text;
    const bool japanese = isJapaneseLookupContext(sample, language);
    const auto &forward = range.lookupForward;

    Group ordered;
    if (allowExpansion && !forward.isEmpty()) {
        const auto &tapStart = forward.first().start;
        QVector<Group> groups;
        for (int len = 2; len <= forward.size(); ++len) {
            QString text;
            for (int i = 0; i < len; ++i)
                text += forward[i].text;
            groups.append(group(text, tapStart, forward[len - 1].end, japanese));
        }
        appendLongestFirst(groups, forwardBudget, ordered);

        // A press on the second character of a compound.
        if (!range.lookupPrefix.text.isEmpty() && !range.lookupPrefix.start.isEmpty()) {
            groups.clear();
            QString text = range.lookupPrefix.text;
            for (int tail = 1; tail <= qMin(3, int(forward.size())); ++tail) {
                text += forward[tail - 1].text;
                groups.append(group(text, range.lookupPrefix.start, forward[tail - 1].end,
                                    japanese));
            }
            appendLongestFirst(groups, prefixBudget, ordered);
        }
    }
    // The pressed character and the selection itself always fit.
    if (allowExpansion && !forward.isEmpty() && forward.first().text != selected)
        ordered.append({ forward.first().text, forward.first().start, forward.first().end });
    ordered += group(selected, range.start, range.end, japanese);

    QVector<CjkLookupCandidate> out;
    QSet<QString> seen;
    for (const auto &candidate : ordered)
        if (!seen.contains(candidate.query)) {
            seen.insert(candidate.query);
            out.append(candidate);
        }
    return out;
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
    for (const auto &candidate : candidates)
        words.append(candidate.query);
    int matched = -1;
    lookup.candidates = int(words.size());
    lookup.result = dictionary.lookupAny(book, words, &matched);
    if (matched < 0 || matched >= candidates.size())
        return lookup;
    const auto &match = candidates[matched];
    lookup.query = match.query;
    lookup.position = match.start;
    if (allowExpansion && (match.start != range.start || match.end != range.end)) {
        lookup.expandedStart = match.start;
        lookup.expandedEnd = match.end;
    }
    return lookup;
}
} // namespace kobalt
