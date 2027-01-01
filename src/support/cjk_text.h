#pragma once
#include <QChar>
#include <QString>
#include <QVector>

namespace kobalt {
struct LookupChar
{
    QString text, start, end;
};

// Han, Hiragana and Katakana, plus the Japanese iteration marks and the
// prolonged sound mark, which belong inside words.
inline bool isCjkWordScalar(char32_t scalar)
{
    const auto script = QChar::script(scalar);
    return script == QChar::Script_Han || script == QChar::Script_Hiragana
            || script == QChar::Script_Katakana || scalar == 0x3005 || scalar == 0x3006
            || scalar == 0x30FC;
}

inline bool containsCjkWordText(const QString &text)
{
    for (const auto point : text.toUcs4())
        if (isCjkWordScalar(char32_t(point)))
            return true;
    return false;
}
} // namespace kobalt
