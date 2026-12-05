#include "dictionaries/cjk_lookup.h"
#include "dictionaries/kobo_dicthtml.h"
#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QtEndian>
#include <cstdio>
#include <zlib.h>
using namespace kobalt;

namespace {
void require(bool ok, const char *message)
{
    if (!ok)
        qFatal("%s", message);
}

void le16(QByteArray &b, quint16 v)
{
    v = qToLittleEndian(v);
    b.append(reinterpret_cast<char *>(&v), 2);
}

void le32(QByteArray &b, quint32 v)
{
    v = qToLittleEndian(v);
    b.append(reinterpret_cast<char *>(&v), 4);
}

QByteArray gzip(const QByteArray &input)
{
    z_stream stream{};
    require(deflateInit2(&stream, Z_BEST_SPEED, Z_DEFLATED, 16 + MAX_WBITS, 8,
                         Z_DEFAULT_STRATEGY)
                    == Z_OK,
            "gzip init");
    QByteArray output(int(deflateBound(&stream, uLong(input.size()))) + 32, '\0');
    stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(input.constData()));
    stream.avail_in = uInt(input.size());
    stream.next_out = reinterpret_cast<Bytef *>(output.data());
    stream.avail_out = uInt(output.size());
    require(deflate(&stream, Z_FINISH) == Z_STREAM_END, "gzip finish");
    output.resize(int(stream.total_out));
    deflateEnd(&stream);
    return output;
}

// Kobo stores members uncompressed, without the UTF-8 name flag.
QByteArray storedZip(const QList<QPair<QByteArray, QByteArray>> &members)
{
    QByteArray body, directory;
    for (const auto &member : members) {
        const auto crc = quint32(
                crc32(0, reinterpret_cast<const Bytef *>(member.second.constData()),
                      uInt(member.second.size())));
        const auto offset = quint32(body.size());
        le32(body, 0x04034b50);
        le16(body, 20);
        le16(body, 0);
        le16(body, 0);
        le16(body, 0);
        le16(body, 0);
        le32(body, crc);
        le32(body, quint32(member.second.size()));
        le32(body, quint32(member.second.size()));
        le16(body, quint16(member.first.size()));
        le16(body, 0);
        body += member.first + member.second;
        le32(directory, 0x02014b50);
        le16(directory, 20);
        le16(directory, 20);
        le16(directory, 0);
        le16(directory, 0);
        le16(directory, 0);
        le16(directory, 0);
        le32(directory, crc);
        le32(directory, quint32(member.second.size()));
        le32(directory, quint32(member.second.size()));
        le16(directory, quint16(member.first.size()));
        le16(directory, 0);
        le16(directory, 0);
        le16(directory, 0);
        le16(directory, 0);
        le32(directory, 0);
        le32(directory, offset);
        directory += member.first;
    }
    QByteArray end;
    le32(end, 0x06054b50);
    le16(end, 0);
    le16(end, 0);
    le16(end, quint16(members.size()));
    le16(end, quint16(members.size()));
    le32(end, quint32(directory.size()));
    le32(end, quint32(body.size()));
    le16(end, 0);
    return body + directory + end;
}

void write(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "write archive");
}

QByteArray entry(const char *headword, const char *text)
{
    return QByteArray("<w><p><a name=\"") + headword + "\" /><b>" + text + "</b></p></w>";
}
} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    require(temp.isValid(), "temporary directory");

    require(dictHtmlHeadwords(QString::fromUtf8("騒ぎ歌／騒ぎ唄"))
                    == QStringList({ QString::fromUtf8("騒ぎ歌"), QString::fromUtf8("騒ぎ唄") }),
            "Alternative headwords were not split");
    require(dictHtmlHeadwords(QString::fromUtf8("部屋持（ち）"))
                    == QStringList({ QString::fromUtf8("部屋持ち"), QString::fromUtf8("部屋持") }),
            "Optional okurigana were not expanded");

    // As in the device's Japanese dictionary: kanji groups use one character,
    // kana groups two, and the archive holds more members than a publication may.
    QList<QPair<QByteArray, QByteArray>> members;
    members.append({ "words", QByteArray("We love Marisa.") });
    members.append({ QString::fromUtf8("騒.html").toUtf8(),
                     gzip("<?xml version=\"1.0\"?><html>" + entry("騒ぎ", "SAWAGI")
                          + entry("騒がしい", "SAWAGASHII") + entry("騒", "SOU")
                          + entry("騒がす", "SAWAGASU") + "</html>") });
    members.append({ QString::fromUtf8("部.html").toUtf8(),
                     gzip("<html>" + entry("部", "BU") + entry("部屋", "HEYA-1")
                          + entry("部屋", "HEYA-2") + "</html>") });
    members.append({ QString::fromUtf8("さわ.html").toUtf8(),
                     gzip("<html>" + entry("さわがしい", "KANA") + "</html>") });
    members.append({ "aa.html", gzip("<html>" + entry("a&amp;b", "AMP") + "</html>") });
    for (int i = 0; i < 5000; ++i)
        members.append({ "pad" + QByteArray::number(i) + ".gif", QByteArray("x") });
    // Kobo's archives end with a 512-byte block after the end record.
    const auto plain = temp.filePath("dicthtml-ja.zip");
    write(plain, storedZip(members) + QByteArray(512, '\x5a'));

    KoboDictHtml dictionary;
    require(dictionary.open(plain) && dictionary.readable(), "A plain dicthtml archive did not open");
    require(dictionary.definition(QString::fromUtf8("騒がしい")).contains("SAWAGASHII")
                    && !dictionary.definition(QString::fromUtf8("騒がしい")).contains("SAWAGI"),
            "An exact headword did not select its own entry");
    const auto rooms = dictionary.definition(QString::fromUtf8("部屋"));
    require(rooms.contains("HEYA-1") && rooms.contains("HEYA-2") && rooms.count("</w>") == 2,
            "Homograph entries were not all returned in Nickel's form");
    require(dictionary.definition(QString::fromUtf8("さわがしい")).contains("KANA"),
            "A two-character kana group was not read");
    require(dictionary.definition(QStringLiteral("A&B")).contains("AMP"),
            "Entity-coded or capitalized headwords were not matched");
    require(dictionary.definition(QString::fromUtf8("騒がしかった")).isEmpty(),
            "A word without an entry matched its nearest entry");

    // Longest first, as buildCjkLookupCandidates orders them: the exact longest
    // word wins, never a nearby entry for a shorter or unrelated candidate.
    const QStringList candidates{ QString::fromUtf8("騒がしい声"), QString::fromUtf8("騒がしい"),
                                  QString::fromUtf8("騒がし"), QString::fromUtf8("騒が"),
                                  QString::fromUtf8("騒") };
    int matched = -2;
    const auto result = dictionary.lookupAny(candidates, &matched);
    require(matched == 1 && result.word == QString::fromUtf8("騒がしい")
                    && result.html.contains("SAWAGASHII") && result.received,
            "The longest defined candidate did not win");
    const auto none = dictionary.lookupAny({ QString::fromUtf8("外国") }, &matched);
    require(matched == -1 && none.received && none.html.isEmpty(),
            "A missing word was not reported as missing");

    // Encrypted members are neither gzip nor markup, and turn the reader off.
    const auto locked = temp.filePath("dicthtml-locked.zip");
    write(locked,
          storedZip({ { "words", QByteArray("We love Marisa.") },
                      { QString::fromUtf8("部.html").toUtf8(), QByteArray("\x2a\x84\xa7\x98zz") } }));
    KoboDictHtml encrypted;
    require(encrypted.open(locked), "An encrypted archive's directory did not open");
    const auto refused = encrypted.lookupAny({ QString::fromUtf8("部") }, &matched);
    require(!refused.received && matched == -1 && !encrypted.readable(),
            "An encrypted archive was treated as readable");

    KoboDictHtml missing;
    require(!missing.open(temp.filePath("absent.zip")) && !missing.readable(),
            "A missing archive opened");
    std::puts("PASS: Kobo dicthtml exact headwords, groups, homographs and encrypted fallback");
    return 0;
}
