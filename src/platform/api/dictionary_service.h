#pragma once
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVector>

namespace kobalt {
struct DictionaryChoice
{
    QString id, name;
    QString language = {};
    bool fallback = false;
};

struct DictionaryResult
{
    QString word, html, source, dictionary, dictionaryId, language, error;
    QUrl baseUrl;
    qint64 elapsedMs = 0;
    bool received = false, restored = false;
};

// The first of `words` that `lookup` defines, or the first word's result. A
// failure other than a missing word ends the search.
template <typename Lookup>
DictionaryResult firstDefinition(const QStringList &words, int *matchedIndex, Lookup &&lookup)
{
    if (matchedIndex)
        *matchedIndex = -1;
    DictionaryResult first;
    for (int i = 0; i < words.size(); ++i) {
        auto result = lookup(words[i]);
        if (!result.html.isEmpty() && result.error.isEmpty()) {
            if (matchedIndex)
                *matchedIndex = i;
            return result;
        }
        if (!result.error.isEmpty())
            return result;
        if (!i)
            first = std::move(result);
    }
    return first;
}

// Choice id prefixes. Book checkpoints save choice ids as `dictionary_id`, so
// these strings must not change.
namespace dictionaryIds {
constexpr char downloaded[] = "downloaded:";
constexpr char folder[] = "folder:";

inline bool has(const QString &id, const char *prefix)
{
    return id.startsWith(QLatin1String(prefix));
}

// The id without `prefix`. Call it only when `has(id, prefix)`.
inline QString withoutPrefix(const QString &id, const char *prefix)
{
    return id.mid(int(qstrlen(prefix)));
}
} // namespace dictionaryIds

// Calls run synchronously on the GUI thread without pumping events. An async
// provider needs a separate contract; it must not nest an event loop here.
class DictionaryService
{
public:
    virtual ~DictionaryService() = default;
    virtual QVector<DictionaryChoice> choices() const = 0;

    virtual void setLanguage(const QString &) { }

    virtual QString preferredDictionary(const QString &) const { return {}; }

    virtual bool select(const QString &book, const QString &id, QString *error) = 0;
    virtual DictionaryResult lookup(const QString &book, const QString &word) = 0;
    // Looks up `words` in order and returns the first with a definition, or
    // the first word's result. `matchedIndex` receives the match or -1.
    virtual DictionaryResult lookupAny(const QString &book, const QStringList &words,
                                       int *matchedIndex = nullptr);
};

inline DictionaryResult DictionaryService::lookupAny(const QString &book, const QStringList &words,
                                                     int *matchedIndex)
{
    return firstDefinition(words, matchedIndex,
                           [&](const QString &word) { return lookup(book, word); });
}
} // namespace kobalt
