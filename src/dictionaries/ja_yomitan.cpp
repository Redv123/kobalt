/*
 * Japanese deinflection ported from Yomitan (https://github.com/yomidevs/yomitan):
 * LanguageTransformer.transform() from ext/js/language/language-transformer.js, with the
 * rule table generated from ext/js/language/ja/japanese-transforms.js (gen_yomitan_rules.mjs).
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "dictionaries/ja_yomitan.h"

#include <cstring>
#include <string>
#include <vector>

namespace kobalt {
namespace {

struct YtCondition
{
    const char *name;
    unsigned flags;
    int isDictionaryForm;
};

enum
{
    YT_SUFFIX,
    YT_PREFIX,
    YT_WHOLE
};

struct YtRule
{
    unsigned char type;
    unsigned char transform;
    const char *inflected;
    const char *deinflected;
    unsigned conditions_in;
    unsigned conditions_out;
};

#include "ja_yomitan_rules.inc"

constexpr int kYtNumTransforms = int(sizeof(kYtTransformIds) / sizeof(kYtTransformIds[0]));
constexpr int kYtMaxText = 128;
constexpr int kYtMaxChain = 8;
constexpr int kYtMaxNodes = 256;

struct Node
{
    std::string text;
    unsigned conditions = 0;
    int parent = -1;
    short rule = -1;
};

bool ruleApplies(const YtRule &r, const std::string &text)
{
    const size_t n = std::strlen(r.inflected);
    const size_t len = text.size();
    switch (r.type) {
    case YT_SUFFIX:
        return len >= n && std::memcmp(text.data() + len - n, r.inflected, n) == 0;
    case YT_PREFIX:
        return len >= n && std::memcmp(text.data(), r.inflected, n) == 0;
    default:
        return len == n && std::memcmp(text.data(), r.inflected, n) == 0;
    }
}

bool applyRule(const YtRule &r, const std::string &text, std::string &out)
{
    const size_t n = std::strlen(r.inflected);
    const size_t d = std::strlen(r.deinflected);
    const size_t len = text.size();
    const size_t outLen = r.type == YT_WHOLE ? d : len - n + d;
    if (outLen + 1 > size_t(kYtMaxText))
        return false;
    out.clear();
    out.reserve(outLen);
    if (r.type == YT_SUFFIX) {
        out.append(text.data(), len - n);
        out.append(r.deinflected, d);
    } else if (r.type == YT_PREFIX) {
        out.append(r.deinflected, d);
        out.append(text.data() + n, len - n);
    } else {
        out.append(r.deinflected, d);
    }
    return true;
}

unsigned flagsOf(const char *name)
{
    for (const auto &cond : kYtConditions)
        if (std::strcmp(cond.name, name) == 0)
            return cond.flags;
    return 0;
}

bool gExtras = true;

} // namespace

void jaYtSetExtras(bool enabled)
{
    gExtras = enabled;
}

QString jaYtTransformName(int transformIndex)
{
    if (transformIndex < 0 || transformIndex >= kYtNumTransforms)
        return {};
    return QString::fromUtf8(kYtTransformNames[transformIndex]);
}

int jaYtTransformIndex(const char *id)
{
    if (!id)
        return -1;
    for (int i = 0; i < kYtNumTransforms; ++i)
        if (std::strcmp(kYtTransformIds[i], id) == 0)
            return i;
    return -1;
}

QVector<JaYtResult> jaYtTransform(const QString &source)
{
    QVector<JaYtResult> out;
    const QByteArray utf8 = source.toUtf8();
    if (utf8.isEmpty() || utf8.size() + 1 > kYtMaxText)
        return out;

    std::vector<Node> nodes;
    nodes.reserve(kYtMaxNodes);
    nodes.push_back({ std::string(utf8.constData(), size_t(utf8.size())), 0, -1, -1 });

    // Breadth-first exactly as Yomitan: for each result, transforms in order, rules in order.
    for (size_t i = 0; i < nodes.size(); ++i) {
        const std::string text = nodes[i].text;
        const unsigned cond = nodes[i].conditions;
        for (int j = 0; j < YT_NUM_RULES; ++j) {
            const YtRule &r = kYtRules[j];
            if (!gExtras && r.transform >= YT_NUM_YOMITAN_TRANSFORMS)
                continue;
            if (!jaYtConditionsMatch(cond, r.conditions_in))
                continue;
            if (!ruleApplies(r, text))
                continue;
            // Cycle: this (transform, rule, text) frame is already in the trace.
            bool cycle = false;
            for (int k = int(i); k > 0 && !cycle; k = nodes[size_t(k)].parent) {
                if (nodes[size_t(k)].rule == j
                    && nodes[size_t(nodes[size_t(k)].parent)].text == text)
                    cycle = true;
            }
            if (cycle)
                continue;
            if (int(nodes.size()) >= kYtMaxNodes)
                goto done;
            std::string nextText;
            if (!applyRule(r, text, nextText))
                continue;
            nodes.push_back({ std::move(nextText), r.conditions_out, int(i), short(j) });
        }
    }
done:
    out.reserve(int(nodes.size()));
    for (size_t i = 0; i < nodes.size(); ++i) {
        JaYtResult item;
        item.text = QString::fromUtf8(nodes[i].text.data(), int(nodes[i].text.size()));
        item.conditions = nodes[i].conditions;
        int depth = 0;
        for (int k = int(i); k > 0; k = nodes[size_t(k)].parent)
            ++depth;
        const int chainLen = depth < kYtMaxChain ? depth : kYtMaxChain;
        item.chain.resize(chainLen);
        int pos = depth - 1;
        for (int k = int(i); k > 0; k = nodes[size_t(k)].parent, --pos) {
            if (pos < kYtMaxChain)
                item.chain[pos] = kYtRules[nodes[size_t(k)].rule].transform;
        }
        out.append(std::move(item));
    }
    return out;
}

unsigned jaYtFlagsFromDaijisenPos(const QByteArray &tag)
{
    static constexpr const char kDo[] = "\xE5\x8B\x95"; // 動
    static constexpr size_t kDoLen = sizeof(kDo) - 1;
    if (tag == "\xE5\xBD\xA2") // 形
        return flagsOf("adj-i");
    if (tag.size() <= int(kDoLen) || std::memcmp(tag.constData(), kDo, kDoLen) != 0)
        return 0;
    const char *p = tag.constData() + kDoLen;
    const char *end = tag.constData() + tag.size();
    // Skip the gyo kana (one UTF-8 character).
    if (static_cast<unsigned char>(*p) >= 0x80) {
        ++p;
        while (p < end && (static_cast<unsigned char>(*p) & 0xC0) == 0x80)
            ++p;
    } else {
        return 0;
    }
    const size_t rem = size_t(end - p);
    if (rem >= 3 && std::memcmp(p, "\xE4\xBA\x94", 3) == 0) // 五
        return flagsOf("v5");
    if (rem >= 6
        && (std::memcmp(p, "\xE4\xB8\x8A\xE4\xB8\x80", 6) == 0 // 上一
            || std::memcmp(p, "\xE4\xB8\x8B\xE4\xB8\x80", 6) == 0)) // 下一
        return flagsOf("v1");
    if (tag == "\xE5\x8B\x95\xE3\x82\xAB\xE5\xA4\x89") // 動カ変
        return flagsOf("vk");
    if (tag == "\xE5\x8B\x95\xE3\x82\xB5\xE5\xA4\x89") // 動サ変
        return flagsOf("vs") | flagsOf("vz");
    return 0;
}

namespace {

bool isDaijisenClassicalTag(const QByteArray &tag)
{
    if (tag == "\xE5\xBD\xA2\xE3\x82\xAF" // 形ク
        || tag == "\xE5\xBD\xA2\xE3\x82\xB7\xE3\x82\xAF" // 形シク
        || tag == "\xE5\x8B\x95\xE3\x83\x8A\xE5\xA4\x89" // 動ナ変
        || tag == "\xE5\x8B\x95\xE3\x83\xA9\xE5\xA4\x89") // 動ラ変
        return true;
    static constexpr const char kDo[] = "\xE5\x8B\x95"; // 動
    if (tag.size() <= 3 || std::memcmp(tag.constData(), kDo, 3) != 0)
        return false;
    const char *p = tag.constData() + 3;
    const char *end = tag.constData() + tag.size();
    if (static_cast<unsigned char>(*p) >= 0x80) {
        ++p;
        while (p < end && (static_cast<unsigned char>(*p) & 0xC0) == 0x80)
            ++p;
    } else {
        return false;
    }
    const size_t rem = size_t(end - p);
    return (rem >= 3 && std::memcmp(p, "\xE5\x9B\x9B", 3) == 0) // 四
            || (rem >= 6
                && (std::memcmp(p, "\xE4\xB8\x8A\xE4\xBA\x8C", 6) == 0 // 上二
                    || std::memcmp(p, "\xE4\xB8\x8B\xE4\xBA\x8C", 6) == 0)); // 下二
}

// Non-Daijisen Japanese/Chinese dictionaries mark verbs with 自五/他下一/动1 etc.
bool isNonDaijisenVerbTag(const QByteArray &tag)
{
    return tag.startsWith("\xE8\x87\xAA") // 自 (自五, 自下一, 自サ, 自动)
            || tag.startsWith("\xE4\xBB\x96") // 他 (他五, 他下一, 他サ, 他动)
            || tag.startsWith("\xE5\x8A\xA8"); // 动 (动1, 动2, 动3)
}

bool isDaijisenNonVerbPosTag(const QByteArray &tag)
{
    static constexpr const char *kPosParts[] = {
        "\xE5\x90\x8D", // 名
        "\xE5\xBD\xA2\xE5\x8B\x95", // 形動
        "\xE5\x89\xAF", // 副
        "\xE9\x80\xA3\xE4\xBD\x93", // 連体
        "\xE6\x8E\xA5\xE7\xB6\x9A", // 接続
        "\xE6\x84\x9F", // 感
        "\xE6\x84\x9F\xE5\x8B\x95", // 感動
        "\xE4\xBB\xA3", // 代
        "\xE4\xBB\xA3\xE5\x90\x8D", // 代名
        "\xE5\x8A\xA9", // 助
        "\xE5\x8A\xA9\xE5\x8B\x95", // 助動
        "\xE6\x8E\xA5\xE9\xA0\xAD", // 接頭
        "\xE6\x8E\xA5\xE5\xB0\xBE", // 接尾
        "\xE6\x9E\x95", // 枕
    };
    // Daijisen combines POS parts with ・ (U+30FB), e.g. ［名・形動］ or ［名］(スル).
    const QByteArray sep("\xE3\x83\xBB");
    int at = 0;
    bool anyPart = false;
    while (at <= tag.size()) {
        int next = tag.indexOf(sep, at);
        if (next < 0)
            next = tag.size();
        const QByteArray part = tag.mid(at, next - at);
        if (part.isEmpty())
            return false;
        bool matched = false;
        for (const char *known : kPosParts) {
            if (part == known) {
                matched = true;
                break;
            }
        }
        if (!matched)
            return false;
        anyPart = true;
        if (next == tag.size())
            break;
        at = next + sep.size();
    }
    return anyPart;
}

} // namespace

unsigned jaYtFlagsFromEntryHtml(const QByteArray &html, const QByteArray &headword,
                                bool *hasPosBracket)
{
    if (hasPosBracket)
        *hasPosBracket = false;
    static constexpr const char kL[] = "\xEF\xBC\xBB"; // ［
    static constexpr const char kR[] = "\xEF\xBC\xBD"; // ］
    static constexpr int kBracketLen = 3;
    if (html.isEmpty())
        return 0;
    unsigned flags = 0;
    bool rengo = false;
    bool recognizedDaijisen = false;
    bool nonDaijisenVerb = false;
    int pos = 0;
    while ((pos = html.indexOf(kL, pos)) >= 0) {
        const int b = pos + kBracketLen;
        const int e = html.indexOf(kR, b);
        if (e < 0)
            break;
        const int n = e - b;
        if (n > 0 && n < 64) {
            const QByteArray tag = html.mid(b, n);
            const unsigned tagFlags = jaYtFlagsFromDaijisenPos(tag);
            if (tagFlags != 0) {
                flags |= tagFlags;
                recognizedDaijisen = true;
            } else if (tag == "\xE9\x80\xA3\xE8\xAA\x9E") { // 連語
                rengo = true;
                recognizedDaijisen = true;
            } else if (isNonDaijisenVerbTag(tag)) {
                nonDaijisenVerb = true;
            } else if (isDaijisenClassicalTag(tag) || isDaijisenNonVerbPosTag(tag)) {
                recognizedDaijisen = true;
            }
        }
        pos = e + kBracketLen;
    }
    if (hasPosBracket)
        *hasPosBracket = recognizedDaijisen && !nonDaijisenVerb;
    // Daijisen gives set phrases (である, ておく, 違いない ...) no conjugation class.
    // Infer one from the headword's ending: くる -> vk, する -> vs, る -> v1|v5,
    // other u-row kana -> v5, い -> adj-i.
    if (rengo && !headword.isEmpty()) {
        const int hl = headword.size();
        static constexpr const char *kU[] = {
            "\xE3\x81\x86", "\xE3\x81\x8F", "\xE3\x81\x90", "\xE3\x81\x99",
            "\xE3\x81\xA4", "\xE3\x81\xAC", "\xE3\x81\xB6", "\xE3\x82\x80",
        };
        if (hl >= 3) {
            const char *last = headword.constData() + hl - 3;
            if (hl >= 6 && std::memcmp(headword.constData() + hl - 6, "\xE3\x81\x8F\xE3\x82\x8B", 6) == 0) // くる
                flags |= flagsOf("vk");
            if (hl >= 6 && std::memcmp(headword.constData() + hl - 6, "\xE3\x81\x99\xE3\x82\x8B", 6) == 0) // する
                flags |= flagsOf("vs");
            if (std::memcmp(last, "\xE3\x82\x8B", 3) == 0) // る
                flags |= flagsOf("v1") | flagsOf("v5");
            else if (std::memcmp(last, "\xE3\x81\x84", 3) == 0) // い
                flags |= flagsOf("adj-i");
            else {
                for (const char *u : kU) {
                    if (std::memcmp(last, u, 3) == 0) {
                        flags |= flagsOf("v5");
                        break;
                    }
                }
            }
        }
    }
    return flags;
}

} // namespace kobalt
