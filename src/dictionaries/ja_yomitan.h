/*
 * Japanese deinflection ported from Yomitan (https://github.com/yomidevs/yomitan),
 * ext/js/language/language-transformer.js + ja/japanese-transforms.js.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

namespace kobalt {

constexpr unsigned kJaYtDictForms = 0x1ffu; // v1 v5 vk vs vz adj-i (see ja_yomitan_rules.inc)

struct JaYtResult
{
    QString text;
    unsigned conditions = 0; // 0 = the source itself, untransformed
    QVector<short> chain; // transform indices, surface -> lemma order
};

// Rules added on top of Yomitan's (auxiliary verbs after て/で, ながら, etc.).
// Enabled by default.
void jaYtSetExtras(bool enabled);

// Same results and order as Yomitan's LanguageTransformer.transform()
// (reordered by --kobo-order in ja_yomitan_rules.inc).
QVector<JaYtResult> jaYtTransform(const QString &source);

// Yomitan's conditionsMatch(): current == 0 || (current & next) != 0
inline bool jaYtConditionsMatch(unsigned current, unsigned next)
{
    return current == 0 || (current & next) != 0;
}

// Condition flags for one Daijisen part-of-speech bracket (e.g. "動マ五（四）" -> v5).
// Returns 0 for classical classes and non-verb/adjective tags.
unsigned jaYtFlagsFromDaijisenPos(const QByteArray &tag);

// Union of the condition flags of every ［...］ bracket in a Daijisen entry;
// for ［連語］ entries a class is inferred from `headword`'s last kana.
// Sets `*hasPosBracket` (when non-null) to true if any non-empty ［...］ tag was seen.
unsigned jaYtFlagsFromEntryHtml(const QByteArray &html, const QByteArray &headword,
                                bool *hasPosBracket = nullptr);

QString jaYtTransformName(int transformIndex);
int jaYtTransformIndex(const char *id); // -1 if unknown

} // namespace kobalt
