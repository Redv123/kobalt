#include "dictionaries/cjk_lookup.h"
#include "dictionaries/kobo_dicthtml.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QImage>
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
    require(dictHtmlHeadwords(QString::fromUtf8("受（け）付（け）"))
                    == QStringList({ QString::fromUtf8("受け付け"), QString::fromUtf8("受付け"),
                                     QString::fromUtf8("受け付"), QString::fromUtf8("受付") }),
            "Multiple optional okurigana pairs were not expanded in all 2^k combinations");
    require(dictHtmlHeadwords(QString::fromUtf8("読〔讀〕"))
                    == QStringList({ QString::fromUtf8("読"), QString::fromUtf8("讀") }),
            "Bracketed alternate kanji were not extracted");
    require(dictHtmlHeadwords(QString::fromUtf8("現す〔現わす〕"))
                    == QStringList({ QString::fromUtf8("現す"), QString::fromUtf8("現わす") }),
            "Bracketed alternate reading/writing was not extracted");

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
    // An alternative spelling filed under another group, as 彷徨う is in さ迷.html.
    members.append({ QString::fromUtf8("さ迷.html").toUtf8(),
                     gzip("<html>" + entry("さ迷う／彷徨う", "SAMAYOU") + "</html>") });
    members.append({ QString::fromUtf8("彷.html").toUtf8(),
                     gzip("<html>" + entry("彷徨", "HOUKOU") + "</html>") });
    // Odoriji (々) fallback: 淡々 <-> 淡淡.
    members.append({ QString::fromUtf8("淡.html").toUtf8(),
                     gzip("<html>" + entry("淡々", "TANTAN") + "</html>") });
    // Mixed kana+kanji writing extraction from single-kanji group files:
    //   遣り取り -> やり取り
    //   受け取る -> 受けとる
    //   見詰める -> 見つめる (2-kanji split pair)
    //   付き物 / 憑き物 -> つき物 (multi-entry aggregation)
    //   一つ家 (1-kana half) -> must NOT generate 一つや
    //   先立つ (立 excluded) -> must NOT generate 先だつ
    members.append({ QString::fromUtf8("遣.html").toUtf8(),
                     gzip("<html>" + entry("遣り取り", "やり‐とり") + "</html>") });
    members.append({ QString::fromUtf8("受.html").toUtf8(),
                     gzip("<html>" + entry("受け取る", "うけ‐とる") + "</html>") });
    members.append({ QString::fromUtf8("見.html").toUtf8(),
                     gzip("<html>" + entry("見詰める", "み‐つ・める") + "</html>") });
    members.append({ QString::fromUtf8("付.html").toUtf8(),
                     gzip("<html>" + entry("付き物", "つき‐もの") + "</html>") });
    members.append({ QString::fromUtf8("憑.html").toUtf8(),
                     gzip("<html>" + entry("憑き物", "つき‐もの") + "</html>") });
    members.append({ QString::fromUtf8("一.html").toUtf8(),
                     gzip("<html>" + entry("一つ家", "ひとつ‐や") + "</html>") });
    members.append({ QString::fromUtf8("先.html").toUtf8(),
                     gzip("<html>" + entry("先立つ", "さき‐だ・つ") + "</html>") });
    // A prefix character outside a-z becomes 1; digits and punctuation go to 11.
    members.append({ "a1.html", gzip("<html>" + entry("A型肝炎", "A-KATA") + "</html>") });
    members.append({ "1i.html", gzip("<html>" + entry("μITRON", "MU-ITRON") + "</html>") });
    members.append({ "11.html",
                     gzip("<html>" + entry("R&amp;Dレシオ", "RD-RATIO")
                          + entry("1ビット通信", "ONE-BIT") + "</html>") });
    // Symbols such as boxed sense numbers are gzip GIF members, as in 込む.
    members.append({ QString::fromUtf8("込.html").toUtf8(),
                     gzip("<html><w><p><a name=\"込む\" /><b>KOMU</b><p><img "
                          "src=\"dict:///02539.gif\" style=\"width:1em;height:1em;\"> </img>"
                          "ONE<img src=\"dict:///00000.gif\"> </img>TWO</p></p></w></html>") });
    members.append({ "02539.gif",
                     gzip(QByteArray::fromBase64(
                             "R0lGODlhAgACAPABAAAAAP///yH5BAAAAAAALAAAAAACAAIAAAIDRAAFADs=")) });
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
    require(dictionary.definition(QString::fromUtf8("A型肝炎")).contains("A-KATA")
                    && dictionary.definition(QString::fromUtf8("μITRON")).contains("MU-ITRON"),
            "A prefix with a non-Latin character was not read from its 1 group");
    require(dictionary.definition(QString::fromUtf8("R&Dレシオ")).contains("RD-RATIO")
                    && dictionary.definition(QString::fromUtf8("1ビット通信")).contains("ONE-BIT"),
            "A prefix with punctuation or digits was not read from 11.html");
    const auto komu = dictionary.definition(QString::fromUtf8("込む"));
    const QString png = QStringLiteral("src=\"data:image/png;base64,");
    const int pngAt = komu.indexOf(png) + png.size();
    const auto symbol = QImage::fromData(QByteArray::fromBase64(
            komu.mid(pngAt, komu.indexOf(QLatin1Char('"'), pngAt) - pngAt).toLatin1()));
    require(komu.count(png) == 1 && symbol.size() == QSize(2, 2) && qGray(symbol.pixel(0, 0)) < 128
                    && qGray(symbol.pixel(1, 0)) > 128
                    && komu.contains(QStringLiteral("src=\"dict:///00000.gif\""))
                    && komu.contains(QStringLiteral("style=\"width:1em;height:1em;\"")),
            "An entry image was not embedded from its gzip GIF member");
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

    // Odoriji (々) fallback toggles between 淡々 and 淡淡.
    require(dictionary.definition(QString::fromUtf8("淡々")).contains("TANTAN")
                    && dictionary.definition(QString::fromUtf8("淡淡")).contains("TANTAN"),
            "Odoriji iteration mark fallback did not match 淡々 / 淡淡");

    // Aliases reach alternative spellings and derived mixed writings.
    require(dictionary.definition(QString::fromUtf8("彷徨う")).isEmpty()
                    && dictionary.definition(QString::fromUtf8("さ迷う")).contains("SAMAYOU"),
            "An alternative spelling was found without aliases");
    bool complete = false;
    const auto aliases = scanDictHtmlAliases(plain, {}, &complete);
    require(complete
                    && aliases.value(QString::fromUtf8("彷徨う"))
                            == QVector<DictHtmlAliasTarget>{ { QString::fromUtf8("さ迷.html"),
                                                               QString() } },
            "The alias scan did not list the unreachable ／ spelling");
    require(aliases.contains(QString::fromUtf8("やり取り"))
                    && aliases.contains(QString::fromUtf8("受けとる"))
                    && aliases.contains(QString::fromUtf8("見つめる"))
                    && aliases.contains(QString::fromUtf8("つき物"))
                    && !aliases.contains(QString::fromUtf8("一つや"))
                    && !aliases.contains(QString::fromUtf8("先だつ")),
            "Mixed kana+kanji writing extraction did not match expected rules");
    const std::function<bool()> stop = [] { return true; };
    require(scanDictHtmlAliases(plain, stop, &complete).isEmpty() && !complete,
            "A cancelled alias scan was reported complete");
    dictionary.setAliases(aliases);
    require(dictionary.definition(QString::fromUtf8("彷徨う")).contains("SAMAYOU")
                    && dictionary.definition(QString::fromUtf8("彷徨")).contains("HOUKOU"),
            "An alias did not lead to its entry, or replaced an own-group entry");
    require(dictionary.definition(QString::fromUtf8("やり取り")).contains("やり‐とり")
                    && dictionary.definition(QString::fromUtf8("受けとる")).contains("うけ‐とる")
                    && dictionary.definition(QString::fromUtf8("見つめる")).contains("み‐つ・める"),
            "Mixed kana+kanji alias lookup did not resolve to its target entry");
    const auto tsukimono = dictionary.definition(QString::fromUtf8("つき物"));
    require(tsukimono.contains(QString::fromUtf8("付き物"))
                    && tsukimono.contains(QString::fromUtf8("憑き物"))
                    && tsukimono.count("</w>") == 2,
            "Mixed writing alias did not aggregate multiple target entries for つき物");

    const auto key = dictHtmlArchiveKey(plain);
    const auto encoded = encodeDictHtmlAliases(aliases, key);
    DictHtmlAliases decoded;
    require(!key.isEmpty() && decodeDictHtmlAliases(encoded, key, &decoded) && decoded == aliases,
            "Saved aliases did not round-trip");
    require(!decodeDictHtmlAliases(encoded, key + "0", &decoded) && decoded.isEmpty()
                    && !decodeDictHtmlAliases(encoded.left(encoded.size() - 1), key, &decoded),
            "Saved aliases of another archive or a cut-off file were accepted");
    // Archive key uses size + central-directory CRC-32, not mtime, so it is
    // unaffected by mtime changes and rejects any key mismatch.
    QFile plainFile(plain);
    require(plainFile.open(QIODevice::ReadWrite), "reopen plain archive");
    const auto originalTime = plainFile.fileTime(QFileDevice::FileModificationTime);
    if (originalTime.isValid())
        plainFile.setFileTime(originalTime.addSecs(5 * 3600), QFileDevice::FileModificationTime);
    plainFile.close();
    require(dictHtmlArchiveKey(plain) == key,
            "Archive key changed when only modification time shifted");
    const auto keyFields = key.split(' ');
    require(keyFields.size() == 2 && !decodeDictHtmlAliases(encoded, keyFields.at(0) + " 0", &decoded)
                    && !decodeDictHtmlAliases(encoded, '1' + key, &decoded),
            "Saved aliases were accepted for another CRC or size");

    // The background load scans once, saves, and later reads the saved list.
    const auto cache = temp.filePath("cache/dictionary-aliases");
    QObject context;
    const auto load = [&]() {
        bool done = false;
        DictHtmlAliases loaded;
        loadDictHtmlAliases(plain, cache, &context, [&](DictHtmlAliases result) {
            loaded = std::move(result);
            done = true;
        });
        QElapsedTimer waited;
        waited.start();
        while (!done && waited.elapsed() < 30000)
            QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents, 50);
        require(done, "The alias load did not finish");
        return loaded;
    };
    require(load() == aliases, "The background alias scan differed");
    const auto saved = QDir(cache).entryList(QDir::Files);
    require(saved.size() == 1, "The alias list was not saved");
    DictHtmlAliases marked = aliases;
    marked.insert(QStringLiteral("saved"), { { QStringLiteral("aa.html"), QString() } });
    write(QDir(cache).filePath(saved.first()), encodeDictHtmlAliases(marked, key));
    require(load() == marked, "The saved alias list was not read");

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

    require(scanDictHtmlAliases(locked, {}, &complete).isEmpty() && !complete,
            "An encrypted archive's alias scan was reported complete");

    KoboDictHtml missing;
    require(!missing.open(temp.filePath("absent.zip")) && !missing.readable(),
            "A missing archive opened");
    std::puts("PASS: Kobo dicthtml headwords, groups, aliases, homographs and encryption");
    return 0;
}
