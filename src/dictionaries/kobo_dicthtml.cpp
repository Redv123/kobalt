#include "dictionaries/kobo_dicthtml.h"
#include "publication/zip_resource.h"
#include "support/qt_compat.h"
#include <QFile>
#include <QHash>
#include <QRegularExpression>
#include <QVector>
#include <zlib.h>

namespace kobalt {
namespace {
// Group members are a few to a few hundred KiB once inflated.
constexpr qint64 memberLimit = 4 * 1024 * 1024;
constexpr qint64 inflatedLimit = 16 * 1024 * 1024;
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

// The member names that may hold `word`, most specific first.
QStringList groupNames(const QString &word)
{
    const auto points = word.trimmed().toLower().toUcs4();
    QStringList names;
    if (points.isEmpty())
        return names;
    const auto first = qt::character(char32_t(points.at(0)));
    if (points.size() > 1)
        names.append(first + qt::character(char32_t(points.at(1))) + QStringLiteral(".html"));
    names.append(first + QStringLiteral(".html"));
    names.append(first + QStringLiteral("a.html"));
    return names;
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
    static const QRegularExpression optional(QStringLiteral("（([^（）]*)）"));
    for (const auto &part : anchor.split(QChar(0xFF0F))) {
        if (!part.contains(optional)) {
            add(part);
            continue;
        }
        QString with = part, without = part;
        with.replace(optional, QStringLiteral("\\1"));
        without.remove(optional);
        add(with);
        add(without);
    }
    return out;
}

struct KoboDictHtml::Data
{
    QString path;
    std::unique_ptr<ZipResourceIndex> index;
    QVector<Group> groups;
    // Member names known to be missing.
    QHash<QString, bool> missing;
    bool readable = true;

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
        QByteArray html;
        if (packed.startsWith("\x1f\x8b")) {
            bool ok = false;
            html = gunzip(packed, &ok);
            if (!ok) {
                readable = false;
                return nullptr;
            }
        } else if (packed.trimmed().startsWith('<')) {
            html = packed;
        } else {
            // Encrypted members are neither gzip nor markup.
            readable = false;
            return nullptr;
        }
        Group parsed;
        parsed.name = name;
        const auto text = QString::fromUtf8(html);
        static const QRegularExpression anchor(QStringLiteral("<a\\s+name=\"([^\"]*)\""),
                                               QRegularExpression::CaseInsensitiveOption);
        int at = 0;
        for (;;) {
            const int open = text.indexOf(QLatin1String("<w>"), at);
            if (open < 0)
                break;
            const int close = text.indexOf(QLatin1String("</w>"), open);
            if (close < 0)
                break;
            const auto body = text.mid(open + 3, close - open - 3) + QStringLiteral("</w>");
            at = close + 4;
            const auto match = anchor.match(body);
            if (!match.hasMatch())
                continue;
            for (const auto &headword : dictHtmlHeadwords(decodeEntities(match.captured(1)))) {
                auto &list = parsed.entries[headword];
                if (!list.contains(body))
                    list.append(body);
            }
        }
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

QString KoboDictHtml::definition(const QString &word)
{
    const auto key = word.trimmed();
    if (key.isEmpty() || !readable())
        return {};
    for (const auto &name : groupNames(key)) {
        const auto *group = data->group(name);
        if (!group)
            continue;
        auto found = group->entries.constFind(key);
        if (found == group->entries.constEnd())
            found = group->entries.constFind(key.toLower());
        if (found != group->entries.constEnd())
            return found->join(QString());
    }
    return {};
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
} // namespace kobalt
