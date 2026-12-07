#pragma once

#include "dictionaries/kobo_dicthtml.h"
#include "platform/api/dictionary_service.h"
#include "support/cjk_text.h"
#include "support/diagnostics.h"
#include "support/qt_compat.h"
#include "support/strings.h"
#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QStringList>
#include <atomic>
#include <memory>

namespace kobalt::nickel {
// Caches one book's resolved unencrypted Kobo dictionary archive so repeated
// direct lookups skip Nickel's database and settings calls. A new dictionary
// installed in Nickel while the reader stays open takes effect on reopen.
struct DirectDictionaryCache
{
    struct Entry
    {
        QString book, selected, language, dictionary, dictionaryId, archive, source;
    };

    KoboDictHtml direct;
    QString attempt;
    Entry cached;
    std::shared_ptr<std::atomic_bool> aliasLoad;

    ~DirectDictionaryCache() { stopAliases(); }

    void stopAliases()
    {
        if (aliasLoad) {
            aliasLoad->store(true);
            aliasLoad.reset();
        }
    }

    void clearCached() { cached = {}; }

    bool open(const QString &archive)
    {
        if (archive != attempt) {
            attempt = archive;
            stopAliases();
            direct.open(archive);
        }
        return direct.readable();
    }

    bool matches(const QString &book, const QString &selected) const
    {
        return !cached.archive.isEmpty() && cached.book == book && cached.selected == selected
                && cached.archive == attempt && direct.readable();
    }

    bool lookup(QObject *owner, const QString &aliasCacheDir, const Entry &entry,
                const QStringList &words, const QElapsedTimer &timer, qint64 resolved,
                DictionaryResult &result, int *matchedIndex, bool &directMiss)
    {
        int found = -1;
        const auto hit = direct.lookupAny(words, &found);
        // Alternative spellings in another group are found once the aliases load.
        // Only Japanese dictionaries are known to file spellings that way, so the
        // first CJK lookup in an archive starts the load, which may scan it.
        // An encrypted archive is usually unreadable by now; otherwise its scan
        // stops at the first group.
        if (!aliasLoad && direct.readable() && containsCjkWordText(words.first())) {
            const QString archive = entry.archive;
            aliasLoad = loadDictHtmlAliases(archive, aliasCacheDir, owner,
                                            [this, archive](DictHtmlAliases aliases) {
                                                if (attempt == archive)
                                                    direct.setAliases(std::move(aliases));
                                            });
        }
        if (hit.received && (found >= 0 || containsCjkWordText(words.first()))) {
            result.language = entry.language;
            result.dictionary = entry.dictionary;
            result.dictionaryId = entry.dictionaryId;
            result.word = hit.word;
            result.html = hit.html;
            if (found < 0)
                result.error = strings::get("error.no_definition_found");
            result.received = result.restored = true;
            result.source = entry.source;
            if (matchedIndex)
                *matchedIndex = found;
            result.elapsedMs = timer.elapsed();
            diagnostic("dictionary-lookup",
                       kobalt::qt::object({ { "elapsed_ms", double(result.elapsedMs) },
                                            { "direct", true },
                                            { "failed", found < 0 },
                                            { "candidates", int(words.size()) },
                                            { "matched", found },
                                            { "setup_ms", double(resolved) },
                                            { "probe_ms", double(result.elapsedMs - resolved) } }));
            return true;
        }
        directMiss = hit.received;
        return false;
    }
};
} // namespace kobalt::nickel
