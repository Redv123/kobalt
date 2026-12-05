#pragma once
#include "platform/api/dictionary_service.h"
#include <QString>
#include <QStringList>
#include <memory>

namespace kobalt {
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
// without optional okurigana in full-width parentheses.
QStringList dictHtmlHeadwords(const QString &anchor);
} // namespace kobalt
