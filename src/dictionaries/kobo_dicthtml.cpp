#include "dictionaries/kobo_dicthtml.h"
#include "publication/zip_resource.h"
#include "support/qt_compat.h"
#include "support/main_thread.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QBuffer>
#include <QObject>
#include <QSaveFile>
#include <QUrl>
#include <QThread>
#include <algorithm>
#include <QVector>
#include <zlib.h>

namespace kobalt {
namespace {
// Group members are a few to a few hundred KiB once inflated.
constexpr qint64 memberLimit = 4 * 1024 * 1024;
constexpr qint64 inflatedLimit = 16 * 1024 * 1024;
// Entry images are small gaiji, about 200 bytes each.
constexpr qint64 imageLimit = 256 * 1024;
// Recently read groups. A lookup's candidates usually share one or two.
constexpr int cachedGroups = 4;

struct Group
{
    QString name;
    // Headword -> entry bodies, each ending in </w>.
    QHash<QString, QStringList> entries;
};

QByteArray gunzip(const QByteArray &input, bool *ok)
{
    *ok = false;
    z_stream stream{};
    if (inflateInit2(&stream, 16 + MAX_WBITS) != Z_OK)
        return {};
    stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(input.constData()));
    stream.avail_in = uInt(input.size());
    QByteArray output;
    int status = Z_OK;
    while (status == Z_OK) {
        if (output.size() >= inflatedLimit)
            break;
        const int at = output.size();
        output.resize(at + 64 * 1024);
        stream.next_out = reinterpret_cast<Bytef *>(output.data() + at);
        stream.avail_out = 64 * 1024;
        status = inflate(&stream, Z_NO_FLUSH);
        output.resize(output.size() - int(stream.avail_out));
    }
    inflateEnd(&stream);
    *ok = status == Z_STREAM_END;
    return output;
}

QString decodeEntities(QString text)
{
    if (!text.contains(QLatin1Char('&')))
        return text;
    text.replace(QLatin1String("&quot;"), QLatin1String("\""));
    text.replace(QLatin1String("&apos;"), QLatin1String("'"));
    text.replace(QLatin1String("&lt;"), QLatin1String("<"));
    text.replace(QLatin1String("&gt;"), QLatin1String(">"));
    text.replace(QLatin1String("&amp;"), QLatin1String("&"));
    return text;
}

// The member names that may hold `word`, most specific first. Kana words are
// grouped by two characters and kanji words by one. A prefix character outside
// a-z becomes 1, so A型 is in a1.html and μITRON in 1i.html; prefixes with
// digits or punctuation, such as R&D or 1ビット, go to 11.html.
QStringList groupNames(const QString &word)
{
    auto points = word.trimmed().toLower().toUcs4();
    QStringList names;
    if (points.isEmpty())
        return names;
    const auto add = [&names](const QString &name) {
        if (!names.contains(name))
            names.append(name);
    };
    if (points.size() > 2)
        points.resize(2);
    const auto first = qt::character(char32_t(points.at(0)));
    if (points.size() > 1)
        add(first + qt::character(char32_t(points.at(1))) + QStringLiteral(".html"));
    add(first + QStringLiteral(".html"));
    add(first + QStringLiteral("a.html"));
    QString latin;
    for (const auto point : points)
        latin += point >= 'a' && point <= 'z' ? QLatin1Char(char(point)) : QLatin1Char('1');
    if (latin.size() == 1)
        latin += QLatin1Char('a');
    add(latin + QStringLiteral(".html"));
    add(QStringLiteral("11.html"));
    return names;
}
bool isHiraganaScalar(char32_t cp)
{
    return cp >= 0x3041 && cp <= 0x309F;
}

bool isKanjiScalar(char32_t cp)
{
    return (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x3400 && cp <= 0x4DBF)
            || (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0x20000 && cp <= 0x2FA1F)
            || cp == 0x3005 || cp == 0x3006;
}

QString ucs4String(const uint *cps, int count)
{
    return QString::fromUcs4(reinterpret_cast<const char32_t *>(cps), count);
}

// Expands up to 3 pairs of optional full-width parentheses （...）, emitting
// all 2^k combinations with the all-included form first (e.g. 受（け）付（け）
// -> 受け付け, 受付け, 受け付, 受付).
void expandOptionalParens(const QString &text, const std::function<void(const QString &)> &emitWord)
{
    struct Span
    {
        int start, end;
    };
    QVector<Span> spans;
    for (int i = 0; i < text.size() && spans.size() < 3;) {
        if (text.at(i).unicode() == 0xFF08) { // （
            const int close = text.indexOf(QChar(0xFF09), i + 1); // ）
            if (close > i) {
                spans.append({ i, close + 1 });
                i = close + 1;
                continue;
            }
        }
        ++i;
    }
    if (spans.isEmpty()) {
        emitWord(text);
        return;
    }
    const int combos = 1 << spans.size();
    for (int mask = combos - 1; mask >= 0; --mask) {
        QString out;
        out.reserve(text.size());
        int cursor = 0;
        for (int p = 0; p < spans.size(); ++p) {
            out += text.mid(cursor, spans[p].start - cursor);
            if ((mask & (1 << p)) != 0)
                out += text.mid(spans[p].start + 1, spans[p].end - spans[p].start - 2);
            cursor = spans[p].end;
        }
        out += text.mid(cursor);
        emitWord(out);
    }
}

QString stripCleanHeadword(const QString &part)
{
    QString out;
    out.reserve(part.size());
    bool inBrace = false;
    for (const QChar ch : part) {
        const ushort u = ch.unicode();
        if (u == 0x3014) { // 〔
            inBrace = true;
            continue;
        }
        if (u == 0x3015) { // 〕
            inBrace = false;
            continue;
        }
        if (u == 0xFF08 || u == 0xFF09) // （ or ）
            continue;
        if (!inBrace)
            out += ch;
    }
    return out;
}

// Toggle Japanese kanji iteration mark 々 (U+3005): 淡々 <-> 淡淡.
QString makeOdorijiAlt(const QString &word)
{
    const auto cps = word.toUcs4();
    if (cps.size() < 2)
        return {};
    bool hasOdoriji = false;
    for (const auto cp : cps) {
        if (cp == 0x3005) {
            hasOdoriji = true;
            break;
        }
    }
    QVector<char32_t> out(cps.size());
    bool changed = false;
    if (hasOdoriji) {
        for (int i = 0; i < cps.size(); ++i) {
            if (cps[i] == 0x3005 && i > 0 && isKanjiScalar(char32_t(cps[i - 1]))
                && cps[i - 1] != 0x3005) {
                out[i] = out[i - 1];
                changed = true;
            } else {
                out[i] = char32_t(cps[i]);
            }
        }
    } else {
        for (int i = 0; i < cps.size(); ++i) {
            if (i > 0 && cps[i] == cps[i - 1] && isKanjiScalar(char32_t(cps[i]))
                && cps[i] != 0x3005) {
                out[i] = 0x3005;
                changed = true;
            } else {
                out[i] = char32_t(cps[i]);
            }
        }
    }
    if (!changed)
        return {};
    return QString::fromUcs4(out.constData(), out.size());
}

void addAliasTarget(DictHtmlAliases &aliases, const QString &key, const QString &member,
                    const QString &headword)
{
    const DictHtmlAliasTarget target{ member, headword == key ? QString() : headword };
    auto &list = aliases[key];
    if (!list.contains(target))
        list.append(target);
}

bool endsWithCps(const QVector<char32_t> &a, const uint *b, int blen)
{
    if (blen == 0)
        return true;
    if (a.size() < blen)
        return false;
    for (int i = 0; i < blen; ++i)
        if (a[a.size() - blen + i] != char32_t(b[i]))
            return false;
    return true;
}

// Derive kana+kanji mixed writings (e.g. やり取り from <b>やり‐とり</b>【遣り取り】,
// 見つめる from <b>み‐つ・める</b>【見詰める】) for 2-chunk kanji compounds whose
// reading has a single U+2010 hyphen.
void extractMixedWritings(const QString &member, const QString &cleanPrimary,
                          const QString &readingRaw, DictHtmlAliases &aliases)
{
    const int h1 = readingRaw.indexOf(QChar(0x2010)); // ‐
    if (h1 < 0 || readingRaw.indexOf(QChar(0x2010), h1 + 1) >= 0)
        return;
    const auto parseHalf = [](const QString &half, QVector<char32_t> &out) {
        for (const auto point : half.toUcs4()) {
            if (point == 0x30FB) // ・
                continue;
            if (!isHiraganaScalar(char32_t(point)))
                return false;
            out.append(char32_t(point));
        }
        return !out.isEmpty();
    };
    QVector<char32_t> r1, r2;
    if (!parseHalf(readingRaw.left(h1), r1) || !parseHalf(readingRaw.mid(h1 + 1), r2))
        return;

    const auto w = cleanPrimary.toUcs4();
    if (w.size() < 2)
        return;
    int cStart[3]{}, cKend[3]{}, cEnd[3]{};
    int nChunks = 0;
    int pos = 0;
    while (pos < w.size()) {
        if (!isKanjiScalar(char32_t(w[pos])) || nChunks >= 2)
            return;
        cStart[nChunks] = pos;
        while (pos < w.size() && isKanjiScalar(char32_t(w[pos])))
            ++pos;
        cKend[nChunks] = pos;
        while (pos < w.size() && isHiraganaScalar(char32_t(w[pos])))
            ++pos;
        cEnd[nChunks] = pos;
        ++nChunks;
    }

    // Two kanji with no okurigana between them (見詰める み‐つ・める, 気付く き‐づ・く):
    // split them one kanji each to produce kanji+kana (見つめる, 気づく).
    // Exclude 立 (先立つ -> 先だつ collides with the copula in 先だった).
    bool splitPair = false;
    if (nChunks == 1 && cKend[0] - cStart[0] == 2 && cEnd[0] > cKend[0]
        && w[cStart[0] + 1] != 0x7ACB) {
        splitPair = true;
        cStart[1] = cStart[0] + 1;
        cKend[1] = cKend[0];
        cEnd[1] = cEnd[0];
        cKend[0] = cEnd[0] = cStart[0] + 1;
        nChunks = 2;
    }
    if (nChunks != 2)
        return;

    const int oku1Len = cEnd[0] - cKend[0];
    const int oku2Len = cEnd[1] - cKend[1];
    if (!endsWithCps(r1, w.constData() + cKend[0], oku1Len))
        return;
    if (!endsWithCps(r2, w.constData() + cKend[1], oku2Len))
        return;

    // Require >= 2 hiragana in the kana-converted half to prevent 1-kana
    // false positives colliding with particles (一つや, 仕上げと, 借りや).
    if (!splitPair && r1.size() >= 2) {
        const auto cand = QString::fromUcs4(r1.constData(), r1.size())
                + ucs4String(w.constData() + cStart[1], cEnd[1] - cStart[1]);
        if (cand != cleanPrimary)
            addAliasTarget(aliases, cand, member, cleanPrimary);
    }
    if (r2.size() >= 2) {
        const auto cand = ucs4String(w.constData() + cStart[0], cEnd[0] - cStart[0])
                + QString::fromUcs4(r2.constData(), r2.size());
        if (cand != cleanPrimary)
            addAliasTarget(aliases, cand, member, cleanPrimary);
    }
}
} // namespace

QStringList dictHtmlHeadwords(const QString &anchor)
{
    QStringList out;
    const auto add = [&out](const QString &word) {
        const auto trimmed = word.trimmed();
        if (!trimmed.isEmpty() && !out.contains(trimmed))
            out.append(trimmed);
    };
    for (const auto &part : anchor.split(QChar(0xFF0F))) {
        QString clean;
        clean.reserve(part.size());
        QStringList alternates;
        bool inBrace = false;
        int braceStart = -1;
        for (int i = 0; i < part.size(); ++i) {
            const ushort u = part.at(i).unicode();
            if (u == 0x3014) { // 〔
                inBrace = true;
                braceStart = i + 1;
                continue;
            }
            if (u == 0x3015) { // 〕
                if (inBrace && braceStart >= 0 && i > braceStart)
                    alternates.append(part.mid(braceStart, i - braceStart));
                inBrace = false;
                braceStart = -1;
                continue;
            }
            if (!inBrace)
                clean += part.at(i);
        }
        expandOptionalParens(clean, add);
        for (const auto &alt : alternates)
            expandOptionalParens(alt, add);
    }
    return out;
}

namespace {
// The markup of a group member. `ok` is false for encrypted or damaged members,
// which are neither gzip nor markup.
QByteArray memberHtml(const QByteArray &packed, bool *ok)
{
    *ok = true;
    if (packed.startsWith("\x1f\x8b"))
        return gunzip(packed, ok);
    if (packed.trimmed().startsWith('<'))
        return packed;
    *ok = false;
    return {};
}

// The value of the first <a name="..."> tag in text[from, to), or a null string.
// A plain search: matching a regular expression at an offset checks the whole
// member each time, which made a full scan take seconds per megabyte.
QString anchorName(const QString &text, int from, int to, int *afterQuote = nullptr)
{
    static const QString name = QStringLiteral("name=\"");
    for (int at = text.indexOf(QLatin1String("<a"), from, Qt::CaseInsensitive); at >= 0 && at < to;
         at = text.indexOf(QLatin1String("<a"), at + 2, Qt::CaseInsensitive)) {
        int value = at + 2;
        while (value < to && text.at(value).isSpace())
            ++value;
        bool named = value > at + 2 && value + name.size() <= to;
        for (int i = 0; named && i < name.size(); ++i)
            named = text.at(value + i).toLower() == name.at(i);
        if (!named)
            continue;
        value += name.size();
        const int end = text.indexOf(QLatin1Char('"'), value);
        if (end < 0 || end >= to)
            return {};
        if (afterQuote)
            *afterQuote = end + 1;
        return text.mid(value, end - value);
    }
    return {};
}

// Calls `entry` with the decoded anchor of each <w> element, the position just
// past its closing quote, and the positions of its <w> and </w> tags.
template <typename Entry>
void eachEntry(const QString &text, Entry entry)
{
    int at = 0;
    for (;;) {
        const int open = text.indexOf(QLatin1String("<w>"), at);
        if (open < 0)
            break;
        const int close = text.indexOf(QLatin1String("</w>"), open);
        if (close < 0)
            break;
        at = close + 4;
        int afterQuote = -1;
        const auto name = anchorName(text, open + 3, close, &afterQuote);
        if (!name.isNull())
            entry(decodeEntities(name), afterQuote, open, close);
    }
}
} // namespace

struct KoboDictHtml::Data
{
    QString path;
    std::unique_ptr<ZipResourceIndex> index;
    QVector<Group> groups;
    // Member names known to be missing.
    QHash<QString, bool> missing;
    DictHtmlAliases aliases;
    // Member name -> PNG data URL, or an empty string when it cannot be read.
    QHash<QString, QString> images;
    bool readable = true;

    // Japanese dictionaries draw symbols such as boxed sense numbers with
    // gzip GIF members, named in <img src="dict:///02539.gif">. Rich text
    // draws only embedded PNG images.
    QString image(const QString &name)
    {
        const auto cached = images.constFind(name);
        if (cached != images.constEnd())
            return *cached;
        QString url;
        ZipResource member;
        if (member.open(path, name, *index, imageLimit)) {
            QByteArray bytes;
            while (member.valid() && !member.finished())
                bytes += member.next();
            bool ok = member.valid();
            if (ok && bytes.startsWith("\x1f\x8b"))
                bytes = gunzip(bytes, &ok);
            QImage decoded;
            QByteArray png;
            QBuffer buffer(&png);
            if (ok && decoded.loadFromData(bytes) && buffer.open(QIODevice::WriteOnly)
                && decoded.save(&buffer, "PNG"))
                url = QStringLiteral("data:image/png;base64,")
                        + QString::fromLatin1(png.toBase64());
        }
        images.insert(name, url);
        return url;
    }

    // Replaces the archive's image URLs in `html` with embedded images.
    QString embedImages(QString html)
    {
        static const QString scheme = QStringLiteral("\"dict:///");
        for (int at = html.indexOf(scheme); at >= 0; at = html.indexOf(scheme, at + 1)) {
            const int start = at + 1, end = html.indexOf(QLatin1Char('"'), start);
            if (end < 0)
                break;
            const auto name =
                    QUrl::fromPercentEncoding(html.mid(start + 8, end - start - 8).toUtf8());
            const auto url = image(name);
            if (url.isEmpty())
                continue;
            html.replace(start, end - start, url);
            at = start + url.size();
        }
        return html;
    }

    // nullptr when the member is missing or unreadable.
    const Group *group(const QString &name)
    {
        for (int i = 0; i < groups.size(); ++i)
            if (groups[i].name == name) {
                if (i) {
                    const Group recent = groups[i];
                    groups.remove(i);
                    groups.prepend(recent);
                }
                return &groups.first();
            }
        if (missing.contains(name) || !readable)
            return nullptr;
        ZipResource member;
        if (!member.open(path, name, *index, memberLimit)) {
            missing.insert(name, true);
            return nullptr;
        }
        QByteArray packed;
        while (member.valid() && !member.finished())
            packed += member.next();
        if (!member.valid()) {
            missing.insert(name, true);
            return nullptr;
        }
        bool ok = false;
        const auto html = memberHtml(packed, &ok);
        if (!ok) {
            readable = false;
            return nullptr;
        }
        Group parsed;
        parsed.name = name;
        const auto text = QString::fromUtf8(html);
        eachEntry(text, [&](const QString &anchor, int, int open, int close) {
            const auto body = text.mid(open + 3, close - open - 3) + QStringLiteral("</w>");
            for (const auto &headword : dictHtmlHeadwords(anchor)) {
                auto &list = parsed.entries[headword];
                if (!list.contains(body))
                    list.append(body);
            }
        });
        groups.prepend(std::move(parsed));
        if (groups.size() > cachedGroups)
            groups.remove(groups.size() - 1);
        return &groups.first();
    }
};

KoboDictHtml::KoboDictHtml() : data(std::make_unique<Data>()) { }

KoboDictHtml::~KoboDictHtml() = default;

bool KoboDictHtml::open(const QString &path)
{
    data = std::make_unique<Data>();
    if (!QFile::exists(path))
        return false;
    // Kobo's own archives end with a 512-byte block; others may not. Every
    // dicthtml archive has a `words` index, and opening it reads the directory.
    for (const qint64 trailing : { qint64(512), qint64(0) }) {
        data->index = std::make_unique<ZipResourceIndex>(65536, trailing);
        ZipResource words;
        if (words.open(path, QStringLiteral("words"), *data->index, 64 << 20)) {
            data->path = path;
            return true;
        }
    }
    data->index.reset();
    return false;
}

QString KoboDictHtml::path() const
{
    return data->path;
}

bool KoboDictHtml::readable() const
{
    return !data->path.isEmpty() && data->readable;
}

void KoboDictHtml::setAliases(DictHtmlAliases aliases)
{
    data->aliases = std::move(aliases);
}

QString KoboDictHtml::definition(const QString &word)
{
    const auto definitionExact = [this](const QString &key) -> QString {
        // The headword as written, or else in lower case, as group names are.
        QString headword;
        QStringList bodies;
        for (const auto &name : groupNames(key)) {
            const auto *group = data->group(name);
            if (!group)
                continue;
            for (const auto &candidate : { key, key.toLower() }) {
                const auto found = group->entries.constFind(candidate);
                if (found != group->entries.constEnd()) {
                    headword = candidate;
                    bodies = *found;
                    break;
                }
            }
            if (!bodies.isEmpty())
                break;
        }
        int aliasHits = 0;
        for (const auto &candidate : { key, key.toLower() }) {
            if (!headword.isEmpty() && candidate != headword)
                continue;
            for (const auto &target : data->aliases.value(candidate)) {
                if (aliasHits >= 4)
                    break;
                const auto *group = data->group(target.member);
                if (!group)
                    continue;
                const QString &lookupWord = target.headword.isEmpty() ? candidate : target.headword;
                const auto found = group->entries.value(lookupWord);
                if (found.isEmpty())
                    continue;
                for (const auto &body : found)
                    if (!bodies.contains(body))
                        bodies.append(body);
                ++aliasHits;
            }
            if (!bodies.isEmpty())
                break;
        }
        return data->embedImages(bodies.join(QString()));
    };

    const auto key = word.trimmed();
    if (key.isEmpty() || !readable())
        return {};
    const auto direct = definitionExact(key);
    if (!direct.isEmpty())
        return direct;
    const auto alt = makeOdorijiAlt(key);
    return alt.isEmpty() ? QString() : definitionExact(alt);
}

DictionaryResult KoboDictHtml::lookupAny(const QStringList &words, int *matchedIndex)
{
    if (matchedIndex)
        *matchedIndex = -1;
    DictionaryResult result;
    if (!words.isEmpty())
        result.word = words.first();
    for (int i = 0; i < words.size() && readable(); ++i) {
        const auto html = definition(words[i]);
        if (html.isEmpty())
            continue;
        if (matchedIndex)
            *matchedIndex = i;
        result.word = words[i].trimmed();
        result.html = html;
        break;
    }
    result.received = readable();
    result.restored = true;
    return result;
}

DictHtmlAliases scanDictHtmlAliases(const QString &path, const std::function<bool()> &cancelled,
                                    bool *complete)
{
    *complete = false;
    DictHtmlAliases aliases;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return aliases;
    std::unique_ptr<ZipResourceIndex> index;
    for (const qint64 trailing : { qint64(512), qint64(0) }) {
        index = std::make_unique<ZipResourceIndex>(65536, trailing);
        ZipResource words;
        if (words.open(file, QStringLiteral("words"), *index, 64 << 20))
            break;
        index.reset();
    }
    if (!index)
        return aliases;
    for (const auto &name : index->names()) {
        if (!name.endsWith(QLatin1String(".html")))
            continue;
        if (cancelled && cancelled())
            return {};
        ZipResource member;
        if (!member.open(file, name, *index, memberLimit))
            return {};
        QByteArray packed;
        while (member.valid() && !member.finished())
            packed += member.next();
        bool ok = member.valid();
        const auto html = ok ? memberHtml(packed, &ok) : QByteArray();
        if (!ok)
            return {};
        const QString text = QString::fromUtf8(html);
        const QString stem = name.left(name.size() - 5);
        const auto stemPoints = stem.toUcs4();
        const bool isKanjiFile = stemPoints.size() == 1 && isKanjiScalar(char32_t(stemPoints[0]));
        eachEntry(text, [&](const QString &anchor, int afterQuote, int, int close) {
            for (const auto &headword : dictHtmlHeadwords(anchor)) {
                if (groupNames(headword).contains(name))
                    continue;
                addAliasTarget(aliases, headword, name, {});
            }
            if (isKanjiFile && afterQuote >= 0 && afterQuote < close) {
                const int bStart = text.indexOf(QLatin1String("<b>"), afterQuote);
                if (bStart >= afterQuote && bStart - afterQuote < 16 && bStart < close) {
                    const int rStart = bStart + 3;
                    const int bEnd = text.indexOf(QLatin1String("</b>"), rStart);
                    if (bEnd > rStart && bEnd - rStart < 96 && bEnd <= close) {
                        const int slash = anchor.indexOf(QChar(0xFF0F));
                        const QString primary = slash >= 0 ? anchor.left(slash) : anchor;
                        const QString cleanPrimary = stripCleanHeadword(primary);
                        if (!cleanPrimary.isEmpty())
                            extractMixedWritings(name, cleanPrimary,
                                                 text.mid(rStart, bEnd - rStart), aliases);
                    }
                }
            }
        });
    }
    *complete = true;
    return aliases;
}

QByteArray dictHtmlArchiveKey(const QString &path)
{
    const QFileInfo info(path);
    if (!info.isFile())
        return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    for (const qint64 trailing : { qint64(512), qint64(0) }) {
        ZipResourceIndex index(65536, trailing);
        ZipResource words;
        if (words.open(file, QStringLiteral("words"), index, 64 << 20))
            return QByteArray::number(info.size()) + ' '
                    + QByteArray::number(index.directoryCrc(), 16);
    }
    return {};
}

namespace {
const QByteArray aliasFormat = QByteArrayLiteral("kobalt-dicthtml-aliases 2");

bool sameArchiveKey(const QByteArray &kept, const QByteArray &current)
{
    return !current.isEmpty() && kept == current;
}
} // namespace

QByteArray encodeDictHtmlAliases(const DictHtmlAliases &aliases, const QByteArray &key)
{
    QByteArray out = aliasFormat + '\n' + key + '\n';
    auto words = aliases.keys();
    std::sort(words.begin(), words.end());
    for (const auto &word : words) {
        for (const auto &target : aliases.value(word)) {
            out += word.toUtf8() + '\t' + target.member.toUtf8();
            if (!target.headword.isEmpty())
                out += '\t' + target.headword.toUtf8();
            out += '\n';
        }
    }
    return out;
}

bool decodeDictHtmlAliases(const QByteArray &bytes, const QByteArray &key, DictHtmlAliases *aliases)
{
    aliases->clear();
    const auto lines = bytes.split('\n');
    // Every encoded list ends with a newline, so a cut-off one is rejected.
    if (lines.size() < 3 || lines.at(0) != aliasFormat || !sameArchiveKey(lines.at(1), key)
        || !lines.at(lines.size() - 1).isEmpty())
        return false;
    DictHtmlAliases parsed;
    for (int i = 2; i < lines.size() - 1; ++i) {
        const auto fields = QString::fromUtf8(lines.at(i)).split(QLatin1Char('\t'));
        if ((fields.size() != 2 && fields.size() != 3) || fields.at(0).isEmpty()
            || fields.at(1).isEmpty())
            return false;
        const QString headword = fields.size() == 3 ? fields.at(2) : QString();
        addAliasTarget(parsed, fields.at(0), fields.at(1), headword);
    }
    *aliases = std::move(parsed);
    return true;
}

namespace {
// Holds no reference to its starter, which may be gone when it finishes.
class AliasJob final : public QThread
{
public:
    QString archive, cacheFile;
    std::shared_ptr<std::atomic_bool> stopped;
    DictHtmlAliases aliases;
    bool ready = false;

    void run() override
    {
        const auto key = dictHtmlArchiveKey(archive);
        if (key.isEmpty())
            return;
        QFile saved(cacheFile);
        // About 100 KiB for a large Japanese dictionary.
        if (saved.size() <= 16 * 1024 * 1024 && saved.open(QIODevice::ReadOnly)
            && decodeDictHtmlAliases(saved.readAll(), key, &aliases)) {
            ready = true;
            return;
        }
        saved.close();
        bool complete = false;
        aliases = scanDictHtmlAliases(archive, [this] { return stopped->load(); }, &complete);
        if (!complete)
            return;
        ready = true;
        mainthread::blocking("dictionary alias cache");
        QDir().mkpath(QFileInfo(cacheFile).absolutePath());
        QSaveFile file(cacheFile);
        if (file.open(QIODevice::WriteOnly)) {
            file.write(encodeDictHtmlAliases(aliases, key));
            file.commit();
        }
    }
};
} // namespace

std::shared_ptr<std::atomic_bool> loadDictHtmlAliases(const QString &archive,
                                                      const QString &cacheDirectory,
                                                      QObject *context,
                                                      std::function<void(DictHtmlAliases)> done)
{
    auto stopped = std::make_shared<std::atomic_bool>(false);
    auto *job = new AliasJob;
    job->archive = archive;
    // Standard and custom dictionaries may share a file name, so the whole path names the file.
    const auto name = QCryptographicHash::hash(archive.toUtf8(), QCryptographicHash::Sha1).toHex();
    job->cacheFile = QDir(cacheDirectory).filePath(QString::fromLatin1(name + ".aliases"));
    job->stopped = stopped;
    QObject::connect(job, &QThread::finished, context, [job, stopped, done] {
        if (job->ready && !stopped->load() && done)
            done(std::move(job->aliases));
    });
    QObject::connect(job, &QThread::finished, job, &QObject::deleteLater);
    // Idle priority runs the scan only on otherwise unused processor time.
    job->start(QThread::IdlePriority);
    return stopped;
}
} // namespace kobalt
