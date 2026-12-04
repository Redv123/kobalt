#include "check.h"
#include "epub_fixture.h"
#include "engine_fixtures.h"
#include "engine/blaze/extensions/word_cache.h"
#include "reader_inputs.h"
#include "engine/blaze/adapter/engine_document.h"
#include "engine/font_defaults.h"
#include <QGuiApplication>
#include <QTemporaryDir>
#include <cstdio>
#include <koblaze.h>
#include <lvfntman.h>
#include <lvdrawbuf.h>
#include <lvrend.h>
#include <lvtextfm.h>

using kobalt::EngineDocument;

namespace {
const QSize viewport(800, 1136);

// A hit on the oldest glyph must protect it from the next eviction.
void checkGlyphEviction()
{
    const int bytes = offsetof(LVFontGlyphCacheItem, bmp) + 1;
    LVFontGlobalGlyphCache global(2 * bytes);
    LVFontLocalGlyphCache local(&global);
    auto add = [&](lChar32 value) {
        local.put(LVFontGlyphCacheItem::newItem(&local, value, 1, 1));
    };
    add(U'A');
    add(U'a');
    require(local.getByChar(U'A'), "Cannot find the oldest glyph");
    add(U'!');
    require(local.getByChar(U'A') && !local.getByChar(U'a') && local.getByChar(U'!'),
            "A recently used glyph was evicted");
    global.clear();
    require(!local.getByChar(U'!'), "Global eviction left a local glyph");
}

void checkShortRtlRuns()
{
    require(InitFontManager(lString8()), "Cannot initialize shaping fonts");
    require(fontMan->RegisterFont(lString8(KOBALT_FONT_DIRECTORY "/NotoSerifHebrew-Regular.ttf"))
                    && fontMan->RegisterFont(
                            lString8(KOBALT_FONT_DIRECTORY "/NotoNaskhArabic-Regular.ttf")),
            "Cannot register shaping fonts");
    fontMan->SetKerningMode(KERNING_MODE_HARFBUZZ);
    for (const auto &family : { "Noto Serif Hebrew", "Noto Naskh Arabic" }) {
        auto font = fontMan->GetFont(48, 400, false, css_ff_serif, lString8(family));
        require(!font.isNull() && font->getTypeFace() == lString8(family), "Wrong shaping font");
        const auto render = [&](const lString32 &text, bool measureFirst) {
            const unsigned hints = LFNT_HINT_DIRECTION_KNOWN | LFNT_HINT_DIRECTION_IS_RTL;
            lUInt16 widths[8]{};
            lUInt8 flags[8]{};
            const auto measure = [&] {
                require(font->measureText(text.c_str(), text.length(), widths, flags, 512, U'?',
                                          nullptr, 0, false, hints)
                                == text.length(),
                        "Incomplete short run");
            };
            LVColorDrawBuf buf(256, 96, 32);
            buf.Clear(0xffffff);
            buf.SetTextColor(0);
            if (measureFirst)
                measure();
            const int advance = font->DrawTextString(&buf, 0, 0, text.c_str(), text.length(), U'?',
                                                     nullptr, false, nullptr, hints);
            if (!measureFirst)
                measure();
            QByteArray result(reinterpret_cast<const char *>(widths), sizeof(widths));
            result.append(reinterpret_cast<const char *>(flags), sizeof(flags));
            result.append(QByteArray::number(advance));
            for (int y = 0; y < buf.GetHeight(); ++y)
                result.append(reinterpret_cast<const char *>(buf.GetScanLine(y)), buf.GetRowSize());
            return result;
        };
        // The first two words collide in a 64-slot cache. The marked words can
        // produce a different number of glyphs than input codepoints.
        const lString32 runs[] = { U"אר", U"בכ", U"שָׁלוֹם", U"لَا" };
        QVector<QByteArray> expected;
        for (const auto &run : runs) {
            font->clearCache();
            expected.append(render(run, false));
        }
        require(expected[0] != expected[1] || font->getTypeFace() != lString8("Noto Serif Hebrew"),
                "Colliding Hebrew words must have different glyphs");
        for (int i = 0; i < expected.size(); ++i) {
            require(render(runs[i], true) == expected[i] && render(runs[i], false) == expected[i],
                    "Reused RTL shaping changed the glyphs or their widths");
        }
    }
    ShutdownFontManager();
}

void checkFallbackChainChange()
{
    require(InitFontManager(lString8()), "Cannot initialize fallback chain fixture fonts");
    for (const char *file : { KOBALT_FONT_DIRECTORY "/InstrumentSerif-Regular.ttf",
                              KOBALT_FONT_DIRECTORY "/IBMPlexMono-Regular.ttf",
                              KOBALT_FONT_DIRECTORY "/NotoSerif-Regular.ttf" })
        require(fontMan->RegisterFont(lString8(file)),
                "Cannot register fallback chain fixture font");
    {
        fontMan->SetFallbackFontSizesAdjusted(false);
        LVFontStyleContext context{ nullptr, 0, false };
        const auto font = [&](const char *family, int features = 0) {
            auto result = fontMan->GetFont(25, 400, false, css_ff_serif, lString8(family), features,
                                           -1, false, nullptr, -1, &context);
            require(!result.isNull(), "Cannot load fallback chain fixture font");
            return result;
        };
        const auto width = [&](const LVFontRef &face, bool asFallback) {
            LVFont::glyph_info_t glyph{};
            require(face->getGlyphInfo(U'Ж', &glyph, U'?', false, asFallback),
                    "Cannot measure Ж in the fallback chain");
            return glyph.width;
        };
        const auto first = font("Instrument Serif");
        const auto mono = font("IBM Plex Mono");
        const auto serif = font("Noto Serif");
        require(!first->hasOwnGlyph(U'Ж') && mono->hasOwnGlyph(U'Ж') && serif->hasOwnGlyph(U'Ж'),
                "Ж must come from the second font in the fallback chain");
        const auto monoWidth = width(mono, false);
        const auto serifWidth = width(serif, false);
        require(monoWidth != serifWidth, "The fallback fonts must give Ж different widths");
        require(fontMan->SetFallbackFontFaces(lString8("Instrument Serif"))
                        && width(first, true) != monoWidth,
                "The fallback chain without a successor must substitute a glyph for Ж");
        require(fontMan->SetFallbackFontFaces(lString8("Instrument Serif|IBM Plex Mono"))
                        && width(first, true) == monoWidth,
                "Appending IBM Plex Mono must clear the cached miss for Ж");
        require(fontMan->SetFallbackFontFaces(lString8("Instrument Serif|Noto Serif"))
                        && width(first, true) == serifWidth,
                "A live fallback face must use the new second font after a list change");
        fontMan->SetFallbackFontSizesAdjusted(true);
        const auto warmWidth = width(first, true);
        first->setNextFallbackFont(LVFontRef());
        const auto coldWidth = width(first, true);
        require(coldWidth != serifWidth && warmWidth == coldWidth,
                "Changing fallback sizing must update the size of an already resolved successor");

        fontMan->SetFallbackFontSizesAdjusted(false);
        const auto smallCaps = font("Instrument Serif", LFNT_OT_FEATURES_P_SMCP);
        require(fontMan->SetFallbackFontFaces(lString8("IBM Plex Mono"))
                        && width(smallCaps, false) == monoWidth,
                "Small caps must use the configured fallback for Ж");
        require(fontMan->SetFallbackFontFaces(lString8("Noto Serif"))
                        && width(smallCaps, false) == serifWidth,
                "A live small-caps face must use the new fallback after a list change");
    }
    ShutdownFontManager();
}

void checkReentrantFallback()
{
    require(InitFontManager(lString8()), "Cannot initialize fallback fonts");
    for (auto path : { KOBALT_FONT_DIRECTORY "/IBMPlexSans-Regular.ttf",
                       KOBALT_FONT_DIRECTORY "/NotoSerifGeorgian-Regular.ttf",
                       KOBALT_FONT_DIRECTORY "/NotoNaskhArabic-Regular.ttf" })
        require(fontMan->RegisterFont(lString8(path)), "Cannot register a fallback fixture face");
    fontMan->SetKerningMode(KERNING_MODE_HARFBUZZ);
    fontMan->SetFallbackFontSizesAdjusted(false);
    auto font = fontMan->GetFont(48, 400, false, css_ff_sans_serif, lString8("IBM Plex Sans"));
    const lChar32 text[] = U"AشB";
    require(!font.isNull() && font->hasOwnGlyph(text[0]) && !font->hasOwnGlyph(text[1])
                    && font->hasOwnGlyph(text[2]),
            "The fallback fixture must surround one missing glyph with known glyphs");

    struct Collector : public SVGGlyphsCollector
    {
        QVector<QPair<lUInt32, bool>> adjustments;

        void addGlyph() override { adjustments.append({ _base_char, _can_adjust_from_previous }); }
    };

    const auto probe = [&](lUInt32 hints) {
        lUInt16 widths[3]{};
        lUInt8 flags[3]{};
        require(font->measureText(text, 3, widths, flags, 512, U'?', nullptr, 0, false, hints) == 3,
                "The fallback run did not measure all three characters");
        LVColorDrawBuf buffer(256, 96, 32);
        buffer.Clear(0xffffff);
        buffer.SetTextColor(0);
        const int advance =
                font->DrawTextString(&buffer, 2, 2, text, 3, U'?', nullptr, false, nullptr, hints);
        QByteArray raster(reinterpret_cast<const char *>(widths), sizeof(widths));
        raster.append(reinterpret_cast<const char *>(flags), sizeof(flags));
        raster.append(QByteArray::number(advance));
        for (int y = 0; y < buffer.GetHeight(); ++y)
            raster.append(reinterpret_cast<const char *>(buffer.GetScanLine(y)),
                          buffer.GetRowSize());

        Collector collector;
        font->DrawTextString(&buffer, 0, 0, text, 3, U'?', nullptr, false, nullptr, hints, 0, -1, 0,
                             -1, -1, &collector);
        return qMakePair(raster, collector.adjustments);
    };

    for (const bool rtl : { false, true }) {
        const lUInt32 hints = LFNT_HINT_DIRECTION_KNOWN | (rtl ? LFNT_HINT_DIRECTION_IS_RTL : 0);
        require(fontMan->SetFallbackFontFaces(lString8("Noto Naskh Arabic")),
                "Cannot set the non-reentrant fallback baseline");
        const auto expected = probe(hints);
        require(!expected.second.isEmpty() && expected.second.last().first == text[rtl ? 0 : 2]
                        && expected.second.last().second,
                "The non-reentrant run must allow adjustment after the fallback");

        for (const auto *beforePrimary : { "", "Noto Serif Georgian" }) {
            lString8 chain(beforePrimary);
            if (!chain.empty())
                chain << "|";
            chain << "IBM Plex Sans|Noto Naskh Arabic";
            require(fontMan->SetFallbackFontFaces(chain)
                            && fontMan->GetFallbackFont(48, 400, false, lString8(beforePrimary))
                                            .get()
                                    == font.get(),
                    "The fallback chain must reuse the active face");
            require(probe(hints) == expected,
                    "Reentrant fallback changed widths, pixels, or the surrounding SVG glyphs");
        }

        struct CollectorError
        {
        };

        struct ThrowingCollector : public SVGGlyphsCollector
        {
            int calls = 0;

            void addGlyph() override
            {
                ++calls;
                throw CollectorError();
            }
        } collector;

        LVColorDrawBuf buffer(256, 96, 32);
        const lUInt32 shapingHints = hints;
        bool exceptionPropagated = false;
        try {
            font->DrawTextString(&buffer, 0, 0, text, 3, U'?', nullptr, false, nullptr,
                                 shapingHints, 0, -1, 0, -1, -1, &collector);
        } catch (const CollectorError &) {
            exceptionPropagated = true;
        }
        require(exceptionPropagated && collector.calls == 1 && probe(shapingHints) == expected,
                "A throwing SVG collector must stop drawing and allow the face to shape again");
    }
    font.Clear();
    ShutdownFontManager();
}

// A run with no glyph in the reading face goes to the fallback font unshaped. Widths, flags,
// advance and pixels must be those of full shaping, including the cases where HarfBuzz could
// still reach a glyph of the face: decomposition, space fallback, vertical and mirrored forms.
void checkMissingRuns()
{
    require(InitFontManager(lString8()), "Cannot initialize missing run fonts");
    for (const char *file :
         { "InstrumentSerif-Regular.ttf", "NotoSerif-Regular.ttf", "NotoNaskhArabic-Regular.ttf",
           "NotoSerifHebrew-Regular.ttf", "NotoSerifArmenian-Regular.ttf",
           "NotoSerifGeorgian-Regular.ttf", "NotoSerifDevanagari-Regular.ttf",
           "NotoSerifBengali-Regular.ttf", "NotoSerifTamil-Regular.ttf",
           "NotoSerifThai-Regular.ttf", "NotoSansMath-Regular.ttf", "NotoSerifCJK-Regular.ttc" })
        require(fontMan->RegisterFont(lString8(KOBALT_FONT_DIRECTORY "/") << file),
                "Cannot register a missing run font");
    fontMan->SetKerningMode(KERNING_MODE_HARFBUZZ);
    require(fontMan->SetFallbackFontFaces(lString8(kobalt::fallbackFontFaces)),
            "Cannot set the fallback chain");
    const lString32 runs[] = {
        U"吾輩は猫である。名前はまだ無い。",
        U"豈更車", // compatibility ideographs decompose
        U"がか\u3099ガ", // precomposed and combining sound marks
        U"ｶﾞｷﾟ", // halfwidth sound marks extend the cluster
        U"한국\u1100\u1161", // syllables and conjoining jamo
        U"漢\u3000字\u00A0字", // spaces have a space fallback
        U"葛\U000E0100城\u200B字", // variation selector and zero width space
        U"\U0001F468\u200D\U0001F469\U0001F1EF\U0001F1F5\U0001F44D\U0001F3FD",
        U"——……「」（）、。！？", // vertical forms
        U"→∀∑≤½⁄⅓", // math fallback and fraction slash
        U"Ⅷ①㈱\uE000\u2011", // private use and no-break hyphen
        U"漢字Abc漢字", // mixed with glyphs of the face
    };

    struct Style
    {
        int weight;
        bool italic;
        int spacing;
        lUInt32 hints;
        const char *language;
    };

    const lUInt32 known = LFNT_HINT_DIRECTION_KNOWN;
    const lUInt32 vertical = LFNT_HINT_IS_VERTICAL | known | LFNT_HINT_DIRECTION_IS_TTB;
    const Style styles[] = {
        { 400, false, 0, 0, nullptr },
        { 400, false, 0, known | LFNT_HINT_BEGINS_PARAGRAPH | LFNT_HINT_ENDS_PARAGRAPH, "ja" },
        { 400, false, 0, known | LFNT_HINT_DIRECTION_IS_RTL, nullptr },
        { 400, false, 0, vertical, "ja" },
        { 700, false, 3, known | LFNT_DRAW_UNDERLINE, "zh-Hant" },
        { 400, true, 0, vertical | LFNT_DRAW_LINE_THROUGH, nullptr },
    };
    const auto render = [&](const LVFontRef &font, const lString32 &text, const Style &style,
                            int maxWidth) {
        TextLangCfg *language =
                style.language ? TextLangMan::getTextLangCfg(lString32(style.language)) : nullptr;
        const int length = text.length();
        QVector<lUInt16> widths(length + 1);
        QVector<lUInt8> flags(length + 1);
        const int measured = font->measureText(text.c_str(), length, widths.data(), flags.data(),
                                               maxWidth, U'?', language, style.spacing, false,
                                               style.hints & ~LFNT_DRAW_DECORATION_MASK);
        // Widths past the measured characters are not part of the result.
        QByteArray result = QByteArray::number(measured);
        result.append(reinterpret_cast<const char *>(widths.constData()),
                      measured * int(sizeof(lUInt16)));
        result.append(reinterpret_cast<const char *>(flags.constData()), length);
        LVColorDrawBuf buf(640, 640, 32);
        buf.Clear(0xffffff);
        buf.SetTextColor(0);
        const int advance = font->DrawTextString(&buf, 8, 8, text.c_str(), length, U'?', nullptr,
                                                 true, language, style.hints, style.spacing,
                                                 measured ? widths[measured - 1] : 0, 0);
        result.append(QByteArray::number(advance));
        for (int y = 0; y < buf.GetHeight(); ++y)
            result.append(reinterpret_cast<const char *>(buf.GetScanLine(y)), buf.GetRowSize());
        return result;
    };
    const auto before = koblazeMissingRunCount();
    for (const auto &style : styles) {
        LVFontStyleContext context{ nullptr, 0, false };
        auto font =
                fontMan->GetFont(30, style.weight, style.italic, css_ff_serif,
                                 lString8("Instrument Serif"), 0, -1, false, nullptr, -1, &context);
        require(!font.isNull() && font->getTypeFace() == lString8("Instrument Serif"),
                "Cannot load the missing run reading face");
        for (const auto &text : runs) {
            for (int maxWidth : { 0x7FFF, 100 }) {
                koblazeSetMissingRuns(false);
                const auto expected = render(font, text, style, maxWidth);
                koblazeSetMissingRuns(true);
                const auto actual = render(font, text, style, maxWidth);
                if (actual != expected) {
                    std::fprintf(stderr, "Missing run differs: %s, hints %x, weight %d\n",
                                 UnicodeToUtf8(text).c_str(), style.hints, style.weight);
                    require(false, "A run passed to the fallback font changed the result");
                }
            }
        }
    }
    require(koblazeMissingRunCount() > before, "No run went to the fallback font unshaped");
    ShutdownFontManager();
}

// Whole documents in Japanese, horizontal and vertical, with a reading face that has no
// Japanese: pages and pixels must be the same with and without the shortcut.
void checkMissingRunDocuments()
{
    QByteArray text;
    for (int i = 0; i < 40; ++i)
        text += u8"<p>吾輩は猫である。名前はまだ無い。「どこで生れたかとんと見当がつかぬ」"
                u8"<ruby>何<rt>なに</rt></ruby>でも薄暗いじめじめした所で、ニャーニャー泣いて"
                u8"いた事だけは記憶している。Version 2.0 — ½ — 🇯🇵 — 葛\U000E0100城。</p>";
    for (const auto *mode : { "horizontal-tb", "vertical-rl" }) {
        const auto chapter = "<html xmlns='http://www.w3.org/1999/xhtml'><head><style>body{"
                             "writing-mode:"
                + QByteArray(mode) + "}</style></head><body>" + text + "</body></html>";
        kobalt::test::EpubPackage package("Missing runs", "ja");
        package.version = "3.0";
        package.spine = { "c.xhtml" };
        package.spineAttributes = "page-progression-direction='rtl'";
        const auto data = kobalt::test::epub({ { "c.xhtml", chapter } }, package);
        const auto open = [&](EngineDocument &model) {
            QString error;
            require(model.openResources(kobalt::test::memoryResources(data),
                                        kobalt::test::resourceSizes(data), viewport,
                                        { { "font_face", "Instrument Serif" } }, &error),
                    qPrintable(error));
        };
        koblazeSetMissingRuns(false);
        EngineDocument reference(kobalt::test::readerFonts());
        open(reference);
        QVector<QImage> expected;
        for (int page = 0; page < reference.pages(); ++page)
            expected.append(reference.image(page));
        koblazeSetMissingRuns(true);
        const auto before = koblazeMissingRunCount();
        EngineDocument model(kobalt::test::readerFonts());
        open(model);
        require(model.pages() == reference.pages() && model.pages() > 1,
                "Missing runs changed the page count");
        for (int page = 0; page < model.pages(); ++page) {
            require(model.pageStart(page) == reference.pageStart(page),
                    "Missing runs changed page boundaries");
            require(model.image(page) == expected[page], "Missing runs changed page pixels");
        }
        require(koblazeMissingRunCount() > before, "The document shaped every missing run");
    }
}

void checkWordCache()
{
    blaze::WordCache cache;
    const auto english = hb_language_from_string("en", -1);
    const auto turkish = hb_language_from_string("tr", -1);
    cache.selectLanguage(english);
    const auto first = cache.findOrAdd(U"ink", 3, 42);
    const auto collision = cache.findOrAdd(U"pen", 3, 42);
    require(first.inserted && collision.inserted && first.offset != collision.offset,
            "Different words with the same hash must have separate records");
    cache.record(first.offset)[blaze::word::KW_LAST_ADVANCE] = 17;

    // Grow past the initial table's load limit, then revisit both collided words.
    for (unsigned int i = 0; i < 2100; ++i) {
        const lChar32 letter = 0x3000 + i;
        cache.findOrAdd(&letter, 1, i);
    }
    for (unsigned int i = 0; i < 2100; ++i) {
        const lChar32 letter = 0x3000 + i;
        require(!cache.findOrAdd(&letter, 1, i).inserted,
                "Growing the table lost the word that triggered the rehash");
    }
    cache.selectLanguage(turkish);
    const auto other = cache.findOrAdd(U"ink", 3, 42);
    require(other.inserted, "A new language must shape the word for itself");
    cache.record(other.offset)[blaze::word::KW_LAST_ADVANCE] = 23;
    cache.selectLanguage(english);
    const auto ink = cache.findOrAdd(U"ink", 3, 42);
    const auto pen = cache.findOrAdd(U"pen", 3, 42);
    require(!ink.inserted && !pen.inserted && ink.offset == first.offset
                    && pen.offset == collision.offset
                    && cache.record(ink.offset)[blaze::word::KW_LAST_ADVANCE] == 17,
            "Changing language and growing the table must preserve earlier word metrics");

    cache.glyphs().char_glyph.resize(4096);
    cache.glyphs().pair_kern.reserve(4096);
    cache.clear();
    require(cache.glyphs().char_glyph.capacity() == 0
                    && cache.glyphs().pair_kern.bucket_count()
                            == blaze::WordCache::Glyphs{}.pair_kern.bucket_count(),
            "Clearing a face retained its glyph storage");

    for (const auto language : { english, turkish }) {
        cache.selectLanguage(language);
        require(cache.findOrAdd(U"ink", 3, 42).inserted,
                "Clearing the face must discard records in every language");
    }
    // A language that reaches the word limit starts a fresh cache on the next run.
    for (unsigned i = 0; i <= 50000; ++i) {
        const lChar32 letter = 0x10000 + i;
        cache.findOrAdd(&letter, 1, i);
    }
    cache.glyphs().char_advance.resize(4096);
    cache.selectLanguage(turkish);
    require(cache.language() == turkish && cache.glyphs().char_advance.capacity() == 0
                    && cache.findOrAdd(U"ink", 3, 42).inserted,
            "The word limit did not release storage and restart the selected language");
}

void open(EngineDocument &model, const QByteArray &body, const QString &face)
{
    auto files = kobalt::test::engineBook(false, 1, 1);
    files["OEBPS/c1.xhtml"] = kobalt::test::publisherHtml(body);
    const auto sizes = kobalt::test::resourceSizes(files);
    auto resources = kobalt::test::memoryResources(files);
    QString error;
    require(model.openResources(resources, sizes, viewport, { { "font_face", face } }, &error),
            qPrintable(error));
}

void open(EngineDocument &model, int characters, const QString &face)
{
    const QByteArray prose("The reader crossed the quiet room and opened the book. ");
    QByteArray body;
    int remaining = characters;
    while (remaining > 0) {
        const auto text = prose.left(qMin(remaining, prose.size()));
        body += "<p>" + text + "</p>";
        remaining -= text.size();
    }
    open(model, body, face);
}

void checkChoice(EngineDocument &model, bool expected)
{
    require(model.resourceStats().value("fast_shaping").toBool() == expected,
            "Document selected the wrong shaping path");
    model.releaseImages();
    require(!model.image(0).isNull(), "Cannot draw the shaping fixture");
    require(koblazeWordWidths() == expected && koblazePairKerning() == expected
                    && koblazeWordPairs() == expected && koblazePlainJoiner() == expected,
            "Another document changed the active shaping path");
}

void compare(EngineDocument &automatic, EngineDocument &reference)
{
    require(automatic.pages() == reference.pages(), "Conditional shaping changed page count");
    for (int page : { 0, automatic.pages() / 2, automatic.pages() - 1 }) {
        require(automatic.pageStart(page) == reference.pageStart(page),
                "Conditional shaping changed page boundaries");
        require(automatic.image(page) == reference.image(page),
                "Conditional shaping changed page pixels");
    }
}

// Long runs outside the word cache nearly always hold a pair that the
// kerning memory cannot use, such as a line break in preformatted text.
// The face then shapes them once, as a whole. The pages stay the same.
void checkLongRuns()
{
    const QByteArray line("The reader crossed the quiet room and opened the book.\n");
    const QByteArray cyrillic(u8"Съешь же ещё этих мягких французских булок, да выпей чаю. ");
    for (const auto &body : { "<pre>" + line.repeated(1200) + "</pre>",
                              ("<p>" + cyrillic.repeated(5) + "</p>").repeated(240) }) {
        EngineDocument fast(kobalt::test::readerFonts()), normal(kobalt::test::readerFonts());
        qputenv("KOBALT_FAST_SHAPING", "1");
        open(fast, body, "Libron");
        qputenv("KOBALT_FAST_SHAPING", "0");
        open(normal, body, "Libron");
        qunsetenv("KOBALT_FAST_SHAPING");
        compare(fast, normal);
    }
}

void checkExtendedLatin()
{
    // Warm the word cache past its initial shaping checks before introducing ḷ.
    // The old glyph index for ḷ was also the index for w.
    QByteArray body("<p>w a ");
    for (int word = 0; word < 853; ++word) {
        int digits = word;
        for (int i = 0; i < 5; ++i) {
            body += "abcd"[digits % 4];
            digits /= 4;
        }
        body += ' ';
    }
    body += "</p>";
    body += ("<p>" + QByteArray(u8"ḷ ").repeated(71) + "</p>").repeated(95);
    EngineDocument fast(kobalt::test::readerFonts()), normal(kobalt::test::readerFonts());
    qputenv("KOBALT_FAST_SHAPING", "1");
    open(fast, body, "Libron");
    qputenv("KOBALT_FAST_SHAPING", "0");
    open(normal, body, "Libron");
    qunsetenv("KOBALT_FAST_SHAPING");
    compare(fast, normal);
}
} // namespace

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    checkGlyphEviction();
    checkShortRtlRuns();
    checkFallbackChainChange();
    checkReentrantFallback();
    checkMissingRuns();
    checkMissingRunDocuments();
    checkWordCache();
    checkExtendedLatin();
    checkLongRuns();
    for (const auto &face : { QStringLiteral("Libron"), kobalt::test::alternateReadingFace(),
                              kobalt::test::headingReadingFace() }) {
        for (int characters : { 8000, 249999, 250000 }) {
            const bool fast = characters >= 250000;
            qunsetenv("KOBALT_FAST_SHAPING");
            EngineDocument automatic(kobalt::test::readerFonts());
            open(automatic, characters, face);
            checkChoice(automatic, fast);
            qputenv("KOBALT_FAST_SHAPING", fast ? "1" : "0");
            EngineDocument reference(kobalt::test::readerFonts());
            open(reference, characters, face);
            qunsetenv("KOBALT_FAST_SHAPING");
            compare(automatic, reference);
            if (fast) {
                qputenv("KOBALT_FAST_SHAPING", "0");
                EngineDocument normal(kobalt::test::readerFonts());
                open(normal, characters, face);
                qunsetenv("KOBALT_FAST_SHAPING");
                compare(automatic, normal);
            }
            for (auto *model : { &automatic, &reference })
                require(model->applyAppearance(
                                kobalt::appearance::Patch(QJsonObject{ { "font_pixels", 52 } }),
                                viewport),
                        "Cannot reflow shaping fixture");
            checkChoice(automatic, fast);
            compare(automatic, reference);
        }
    }
    qunsetenv("KOBALT_FAST_SHAPING");
    EngineDocument large(kobalt::test::readerFonts()), small(kobalt::test::readerFonts());
    open(large, 300000, "Libron");
    open(small, 8000, "Libron");
    checkChoice(large, true);
    checkChoice(small, false);
    checkChoice(large, true);
    large.setChapterSlices(2);
    QString error;
    require(large.showSpineItems(0, 0, &error), qPrintable(error));
    checkChoice(large, false);
    QTemporaryDir cache;
    require(cache.isValid(), "Cannot prepare shaping cache");
    const auto prepare = [&](EngineDocument &model) {
        model.setDocumentCache(cache.path(), QByteArray(64, 'a'), "fast-shaping", 1024 * 1024);
        open(model, 300000, "Libron");
    };
    {
        EngineDocument cached(kobalt::test::readerFonts());
        prepare(cached);
        require(cached.saveDocumentCache(), "Cannot save shaping cache");
    }
    {
        EngineDocument restored(kobalt::test::readerFonts());
        prepare(restored);
        require(restored.openedFromCache(), "Shaping count discarded the parsed cache");
        require(restored.resourceStats().value("shaping_text_characters").toInt() == 250000,
                "Cached shaping count was lost");
        checkChoice(restored, true);
    }
    return 0;
}
