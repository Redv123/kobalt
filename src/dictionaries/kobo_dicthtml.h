#pragma once
#include "platform/api/dictionary_service.h"
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>
#include <atomic>
#include <functional>
#include <memory>
class QObject;

namespace kobalt {
struct DictHtmlAliasTarget
{
    QString member;
    // Empty when the target headword equals the alias key.
    QString headword;

    bool operator==(const DictHtmlAliasTarget &other) const
    {
        return member == other.member && headword == other.headword;
    }
};

// Headwords that their own group names do not reach, with the members (and
// optional target headwords, for derived mixed kana/kanji writings) that hold
// them. 彷徨う is only an alternative in さ迷う／彷徨う, filed in さ迷.html.
using DictHtmlAliases = QHash<QString, QVector<DictHtmlAliasTarget>>;

// Reads a Kobo dicthtml archive directly. Entries are grouped into gzip HTML
// members named by the first one or two characters of their headwords, and
// each entry is a <w> element with an <a name="headword"> anchor. Encrypted
// archives are not readable; callers fall back to Nickel for them.
class KoboDictHtml
{
public:
    KoboDictHtml();
    ~KoboDictHtml();
    KoboDictHtml(const KoboDictHtml &) = delete;
    KoboDictHtml &operator=(const KoboDictHtml &) = delete;

    // Reads the archive directory. Fails for a missing file or a non-dicthtml archive.
    bool open(const QString &path);
    QString path() const;
    // False once a group member could not be decoded, as in an encrypted archive.
    bool readable() const;

    // Entries for alias headwords are also read from the members named here.
    void setAliases(DictHtmlAliases aliases);

    // The entries whose headword is exactly `word`, in Nickel's form: each entry
    // body followed by </w>. Empty when the word has no entry.
    QString definition(const QString &word);
    // The first of `words` with an entry. `matchedIndex` receives it or -1.
    // `result.received` is false when the archive turned out to be unreadable.
    DictionaryResult lookupAny(const QStringList &words, int *matchedIndex);

private:
    struct Data;
    std::unique_ptr<Data> data;
};

// Headword spellings an anchor names: alternatives separated by ／, with and
// without optional okurigana in full-width parentheses, plus 〔...〕 variants.
QStringList dictHtmlHeadwords(const QString &anchor);

// Reads every group member of `path` for its aliases. This inflates the whole
// archive, so it belongs on a worker thread. `complete` is false when
// `cancelled` stopped it or a member could not be read, as in an encrypted
// archive.
DictHtmlAliases scanDictHtmlAliases(const QString &path, const std::function<bool()> &cancelled,
                                    bool *complete);
// Size and central-directory CRC-32 of `path`, which a saved alias list must
// match. Empty when the file is missing or not a readable dicthtml archive.
QByteArray dictHtmlArchiveKey(const QString &path);
QByteArray encodeDictHtmlAliases(const DictHtmlAliases &aliases, const QByteArray &key);
// False for another format, another archive key or damaged data.
bool decodeDictHtmlAliases(const QByteArray &bytes, const QByteArray &key,
                           DictHtmlAliases *aliases);

// On an idle-priority worker thread, reads the aliases of `archive` from its
// file in `cacheDirectory`, or scans the archive and saves them there. `done`
// then runs on `context`'s thread, unless the returned flag was set or
// `context` is gone. Setting the flag also stops a scan.
std::shared_ptr<std::atomic_bool> loadDictHtmlAliases(const QString &archive,
                                                      const QString &cacheDirectory,
                                                      QObject *context,
                                                      std::function<void(DictHtmlAliases)> done);
} // namespace kobalt
