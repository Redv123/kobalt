#include "dictionaries/kobo_dicthtml.h"
#include "publication/zip_resource.h"
#include "support/file_time.h"
#include "support/qt_compat.h"
#include "support/main_thread.h"
#include <QCryptographicHash>
#include <QDateTime>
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
#include <QRegularExpression>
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
QString anchorName(const QString &text, int from, int to)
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
        return text.mid(value, end - value);
    }
    return {};
}

// Calls `entry` with the decoded anchor of each <w> element and the positions
// of its <w> and </w> tags.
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
        const auto name = anchorName(text, open + 3, close);
        if (!name.isNull())
            entry(decodeEntities(name), open, close);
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
        eachEntry(text, [&](const QString &anchor, int open, int close) {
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
    const auto key = word.trimmed();
    if (key.isEmpty() || !readable())
        return {};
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
    for (const auto &candidate : { key, key.toLower() }) {
        if (!headword.isEmpty() && candidate != headword)
            continue;
        for (const auto &name : data->aliases.value(candidate)) {
            const auto *group = data->group(name);
            if (!group)
                continue;
            for (const auto &body : group->entries.value(candidate))
                if (!bodies.contains(body))
                    bodies.append(body);
        }
        if (!bodies.isEmpty())
            break;
    }
    return data->embedImages(bodies.join(QString()));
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
        eachEntry(QString::fromUtf8(html), [&](const QString &anchor, int, int) {
            for (const auto &headword : dictHtmlHeadwords(anchor)) {
                if (groupNames(headword).contains(name))
                    continue;
                auto &members = aliases[headword];
                if (!members.contains(name))
                    members.append(name);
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
    return QByteArray::number(info.size()) + ' '
            + QByteArray::number(info.lastModified().toMSecsSinceEpoch());
}

namespace {
const QByteArray aliasFormat = QByteArrayLiteral("kobalt-dicthtml-aliases 1");

// The same size, and a time that matches under FileTimeMatch.
bool sameArchiveKey(const QByteArray &kept, const QByteArray &current)
{
    if (kept == current)
        return true;
    const auto before = kept.split(' '), after = current.split(' ');
    if (before.size() != 2 || after.size() != 2 || before.at(0) != after.at(0))
        return false;
    bool valid = false, validAfter = false;
    const qint64 keptTime = before.at(1).toLongLong(&valid);
    const qint64 currentTime = after.at(1).toLongLong(&validAfter);
    return valid && validAfter && sameFileTime(keptTime, currentTime);
}
} // namespace

QByteArray encodeDictHtmlAliases(const DictHtmlAliases &aliases, const QByteArray &key)
{
    QByteArray out = aliasFormat + '\n' + key + '\n';
    auto words = aliases.keys();
    std::sort(words.begin(), words.end());
    for (const auto &word : words)
        out += word.toUtf8() + '\t' + aliases.value(word).join(QLatin1Char('\t')).toUtf8() + '\n';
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
        if (fields.size() < 2 || fields.at(0).isEmpty())
            return false;
        parsed.insert(fields.at(0), fields.mid(1));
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
