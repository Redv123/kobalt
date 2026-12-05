#include "reader_inputs.h"
#include "check.h"
#include "epub_fixture.h"
#include "engine/blaze/adapter/engine_document.h"
#include "dictionaries/cjk_lookup.h"
#include "platform/api/dictionary_service.h"
#include "render/page_content.h"
#include <lvfntman.h>
#include <QGuiApplication>
#include <QBuffer>
#include <QColor>
#include <cstdio>
#include "engine/blaze/extensions/vertical/lvfntman_vert_buffer.h"
#include "engine/blaze/extensions/vertical/lvtextfm_vert_diag.h"

using namespace kobalt;

static QRect ink(const QImage &image)
{
    QRect box;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x) {
            const auto c = image.pixel(x, y);
            if (qRed(c) < 100 && qGreen(c) < 100 && qBlue(c) < 100)
                box = box.united(QRect(x, y, 1, 1));
        }
    return box;
}

static void checkNominalFallback()
{
    const auto original = fontMan->GetFallbackFontFaces();
    const lString8 serif("Noto Serif"), japanese("Noto Serif CJK JP");
    require(fontMan->SetFallbackFontFaces(serif + "|" + japanese),
            "Cannot select the vertical fallback fixture");
    auto check = [&](int px, int weight, bool italic, const lString8 &after,
                     const lString8 &family) {
        auto expected = fontMan->GetFallbackFont(px, weight, italic, after);
        require(!expected.isNull() && expected->getTypeFace() == family
                        && expected->getSize() == px,
                "Vertical fallback fixture selected the wrong face");
        for (int i = 0; i < 2; ++i)
            require(fontMan->GetNominalFallbackFont(px, weight, italic, after).get()
                            == expected.get(),
                    "Vertical fallback changed the selected font instance");
    };
    for (int px : { 31, 32 }) {
        for (bool italic : { false, true }) {
            for (int weight : { 400, 700 }) {
                check(px, weight, italic, lString8(), serif);
                check(px, weight, italic, serif, japanese);
                require(fontMan->GetNominalFallbackFont(px, weight, italic, japanese).isNull(),
                        "Vertical fallback continued beyond the final face");
            }
        }
    }
    require(fontMan->SetFallbackFontFaces(japanese + "|" + serif), "Cannot reorder fallback fonts");
    check(32, 700, true, lString8(), japanese);
    check(32, 700, true, japanese, serif);
    require(fontMan->GetNominalFallbackFont(32, 700, true, serif).isNull(),
            "Vertical fallback retained a previous next face");
    fontMan->gc();
    check(32, 700, true, japanese, serif);
    require(fontMan->SetFallbackFontFaces(original), "Cannot restore the fallback chain");
}

// Checks vertical Japanese text: column layout, page progression, selection, reflow, mixed writing modes and combined underline and overline.
int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    // A rotated run may draw wider than it measured. Growth must preserve
    // every row and leave overflow spacing empty, including repeated growth.
    int width = 57;
    constexpr int height = 46;
    auto *buffer = new unsigned char[width * height]();
    buffer[(height - 1) * width + width - 1] = 127;
    ensureVerticalRotationBufferWidth(buffer, width, height, 58);
    require(width >= 58 && buffer[(height - 1) * width + 56] == 127
                    && buffer[(height - 1) * width + 57] == 0,
            "Rotated text growth lost a row or retained unrelated glyph pixels");
    const int previousWidth = width;
    buffer[width - 1] = 91;
    ensureVerticalRotationBufferWidth(buffer, width, height, previousWidth + 1);
    require(width > previousWidth && buffer[previousWidth - 1] == 91 && buffer[previousWidth] == 0,
            "Repeated rotated text growth lost pixels or left spacing uninitialized");
    delete[] buffer;

    const auto chapter = [](const QByteArray &mode) {
        return QByteArray(
                       "<html xmlns='http://www.w3.org/1999/xhtml'><head><style>body{margin:0;writing-mode:")
                + mode
                + ";font-family: Noto Serif CJK JP}p{margin:0;text-indent:0}</style></head><body><p>日本語縦書文章</p></body></html>";
    };
    kobalt::test::EpubPackage dataPackage("Writing modes", "ja");
    dataPackage.version = "3.0";
    dataPackage.spine = { "v.xhtml", "h.xhtml" };
    dataPackage.spineAttributes = "page-progression-direction='rtl'";
    auto data = kobalt::test::epub(
            { { "v.xhtml", chapter("vertical-rl") }, { "h.xhtml", chapter("horizontal-tb") } },
            dataPackage);
    data["v.xhtml"].replace("日本語縦書文章", "日本語縦書文章春夏秋冬花鳥風");
    data["v.xhtml"].replace("p{margin:0;text-indent:0}",
                            "p{margin:0;margin-inline-end:2em;text-indent:0}");
    const auto open = [&](EngineDocument &reader, QString *error) {
        return reader.openResources(kobalt::test::memoryResources(data),
                                    kobalt::test::resourceSizes(data), QSize(600, 800), {}, error);
    };
    const auto checkLookup = [](EngineDocument &reader, const char *glyph) {
        const auto text = QString::fromUtf8(glyph);
        const auto hits = reader.searchPage(text, 0).hits;
        require(hits.size() == 1, qPrintable("Cannot locate vertical fixture glyph " + text));
        const auto rects = reader.rangeRects(hits.first().start, hits.first().end);
        require(rects.size() == 1, qPrintable("Missing vertical glyph geometry for " + text));
        const auto token = reader.annotationTokenAt(rects.first().center());
        require(token.text == text,
                qPrintable("Selecting vertical " + text + " returned '" + token.text + "'"));
        const auto range =
                reader.annotationRange(token.start, token.end, token.start, token.end, true, true);
        require(reader.textRange(range.start, range.end, true).text == text,
                qPrintable("Cannot extract lookup query for vertical " + text));
    };
    QString error;
    {
        const auto originalChapter = data["v.xhtml"];
        data["v.xhtml"].replace("Noto Serif CJK JP", "Instrument Serif");
        data["v.xhtml"].replace(
                "日本語縦書文章春夏秋冬花鳥風",
                "これは縦書きの日本語です。<ruby>漢字<rt>かんじ</rt></ruby>を読みます。");
        EngineDocument reader(test::readerFonts());
        require(open(reader, &error), qPrintable(error));
        ltext_reset_vert_fallback_size();
        for (int page = 0; page < reader.pages(); ++page)
            require(!reader.image(page).isNull(), "Cannot draw the vertical fallback fixture");
        int samples, mismatches, difference;
        ltext_get_vert_fallback_size(&samples, &mismatches, &difference);
        require(samples > 0 && mismatches == 0, "Japanese fallback used the wrong nominal size");
        checkNominalFallback();
        require(reader.go(0), "Cannot return to the vertical fallback chapter");
        checkLookup(reader, "漢");
        {
            // Multi-character vertical selection, handle dragging and ruby-free lookup context.
            const auto firstHits = reader.searchPage(QString::fromUtf8("漢"), 0).hits;
            const auto secondHits = reader.searchPage(QString::fromUtf8("字"), 0).hits;
            const auto thirdHits = reader.searchPage(QString::fromUtf8("読"), 0).hits;
            require(firstHits.size() == 1 && secondHits.size() == 1 && thirdHits.size() == 1,
                    "Cannot locate multi-character vertical lookup glyphs");
            const auto firstRect =
                    reader.rangeRects(firstHits.first().start, firstHits.first().end);
            const auto thirdRect =
                    reader.rangeRects(thirdHits.first().start, thirdHits.first().end);
            require(firstRect.size() == 1 && thirdRect.size() == 1,
                    "Missing vertical glyph rects for multi-character selection");
            const auto firstToken = reader.annotationTokenAt(firstRect.first().center());
            const auto dragged = reader.annotationDragTokenAt(
                    QPoint(thirdRect.first().center().x(), thirdRect.first().bottom() + 4),
                    firstToken.end, false);
            require(dragged.text == QString::fromUtf8("読"),
                    qPrintable("Vertical handle drag returned '" + dragged.text + "'"));
            const auto multiRange = reader.annotationRange(
                    firstToken.start, firstToken.end, dragged.start, dragged.end, false, false);
            require(!multiRange.start.isEmpty() && !multiRange.end.isEmpty(),
                    "Vertical multi-character annotationRange failed");
            const auto multiGeometry = reader.annotationGeometry(multiRange.start, multiRange.end);
            require(multiGeometry.vertical && !multiGeometry.rectangles.isEmpty()
                            && multiGeometry.start.visible && multiGeometry.end.visible
                            && multiGeometry.start.outward == QPoint(0, -1)
                            && multiGeometry.end.outward == QPoint(0, 1),
                    "Vertical multi-character selection geometry lost its vertical handles");

            // Lookup context skips <rt> furigana and lists base characters for longest match.
            const auto ctx = reader.textRange(firstToken.start, firstToken.end, true);
            QString forward;
            for (const auto &ch : ctx.lookupForward)
                forward += ch.text;
            require(forward == QString::fromUtf8("漢字を読みます"),
                    qPrintable("Expected ruby-free forward lookup context, got '" + forward + "'"));

            const auto secondRect =
                    reader.rangeRects(secondHits.first().start, secondHits.first().end);
            const auto secondToken = reader.annotationTokenAt(secondRect.first().center());
            const auto secondCtx = reader.textRange(secondToken.start, secondToken.end, true);
            require(secondCtx.lookupPrefix.text == QString::fromUtf8("漢"),
                    qPrintable("Expected preceding base kanji '漢', got '"
                               + secondCtx.lookupPrefix.text + "'"));

            const auto candidates = buildCjkLookupCandidates(ctx, QStringLiteral("ja"), true);
            QStringList queries;
            for (const auto &c : candidates)
                queries.append(c.query);
            require(queries.contains(QString::fromUtf8("漢字")),
                    "Longest-match candidates missed compound word '漢字'");
            require(queries.indexOf(QString::fromUtf8("漢字"))
                            < queries.indexOf(QString::fromUtf8("漢")),
                    "Compound word '漢字' must be tried before single character '漢'");

            const auto prefixCandidates =
                    buildCjkLookupCandidates(secondCtx, QStringLiteral("ja"), true);
            QStringList prefixQueries;
            for (const auto &c : prefixCandidates)
                prefixQueries.append(c.query);
            require(prefixQueries.contains(QString::fromUtf8("漢字"))
                            && prefixQueries.indexOf(QString::fromUtf8("漢字"))
                                    < prefixQueries.indexOf(QString::fromUtf8("字")),
                    "Tapping the second character must try prefix compound '漢字' before '字'");
        }
        data["v.xhtml"] = originalChapter;
    }
    EngineDocument model(test::readerFonts());
    require(open(model, &error), qPrintable(error));
    require(model.pages() == 2, "Separate writing modes must occupy separate pages");
    const auto v = model.image(0), h = model.image(1);
    require(kobalt::pageVertical(v), "Vertical chapter page was not marked vertical");
    require(!kobalt::pageVertical(h), "Horizontal chapter page was marked vertical");
    const auto vb = ink(v), hb = ink(h);
    std::printf("vertical %d,%d %dx%d; horizontal %d,%d %dx%d\n", vb.x(), vb.y(), vb.width(),
                vb.height(), hb.x(), hb.y(), hb.width(), hb.height());
    if (argc > 1) {
        v.save(QString::fromLocal8Bit(argv[1]) + "/vertical.png");
        h.save(QString::fromLocal8Bit(argv[1]) + "/horizontal.png");
    }
    require(vb.height() > vb.width() * 3, "Japanese text did not form a vertical column");
    require(hb.width() > hb.height() * 3, "Horizontal chapter inherited vertical layout");
    require(vb.center().x() > 300, "Vertical column must start on the right");
    require(model.state().value("page_progression_rtl").toBool(), "EPUB page progression was lost");
    require(model.go(0), "Cannot return to the vertical chapter");
    bool selected = false;
    for (int y = vb.top(); y <= vb.bottom() && !selected; y += 4)
        for (int x = vb.left(); x <= vb.right() && !selected; x += 4) {
            const auto word = model.wordAt({ x, y });
            if (word.text.isEmpty())
                continue;
            require(!model.rangeRects(word.start, word.end).isEmpty(),
                    "Vertical selection lost its highlight");
            const auto geometry = model.annotationGeometry(word.start, word.end);
            require(geometry.vertical && geometry.start.visible && geometry.end.visible,
                    "Vertical source endpoints or explicit writing axis are missing");
            require(geometry.start.outward == QPoint(0, -1) && geometry.end.outward == QPoint(0, 1),
                    "Vertical endpoint normals did not rotate with the source glyph");
            require(geometry.start.first.y() == geometry.start.last.y()
                            && geometry.end.first.y() == geometry.end.last.y()
                            && geometry.start.first.y() < geometry.end.first.y(),
                    "Vertical endpoint spans did not rotate across the column");
            require(model.goTo(word.start), "Vertical selection position cannot be restored");
            selected = true;
        }
    require(selected, "Vertical glyphs cannot be selected");
    for (const auto *glyph :
         { "日", "本", "語", "縦", "書", "文", "章", "春", "夏", "秋", "冬", "花", "鳥", "風" })
        checkLookup(model, glyph);
    require(model.annotationTokenAt({ vb.center().x(), vb.bottom() + 48 }).text.isEmpty(),
            "Blank space below the vertical text selected a glyph");
    const auto anchor = model.position();
    require(model.style(56, model.spacing()), "Cannot reflow vertical text");
    require(model.goTo(anchor), "Vertical bookmark did not survive reflow");
    require(model.pagesOf({ anchor }).first() == model.page(),
            "Vertical bookmark resolved to the wrong page");
    // A single spine item must restore the parent direction after a mixed block.
    data["book.opf"].replace("<itemref idref='" + kobalt::test::epubItemId("h.xhtml") + "'/>", "");
    for (const bool vertical : { true, false }) {
        const QByteArray outer = vertical ? "vertical-rl" : "horizontal-tb";
        const QByteArray inner = vertical ? "horizontal-tb" : "vertical-rl";
        auto content = chapter(outer);
        content.replace("</body>",
                        "<div style='writing-mode:" + inner
                                + "'><p>日本語横書文章</p></div><p>日本語続文章</p></body>");
        data["v.xhtml"] = content;
        EngineDocument mixed(test::readerFonts());
        require(open(mixed, &error), qPrintable(error));
        require(mixed.pages() == 3, "Mixed blocks must occupy three separate pages");
        for (int page = 0; page < 3; ++page) {
            const auto bounds = ink(mixed.image(page));
            const bool expectedVertical = page == 1 ? !vertical : vertical;
            require(expectedVertical ? bounds.height() > bounds.width() * 3
                                     : bounds.width() > bounds.height() * 3,
                    "A mixed block or following paragraph used the wrong writing direction");
        }
    }
    // Inline mixtures open without a book-wide rejection; their layout can still be incorrect.
    for (const auto *display : { "inline", "inline-block" }) {
        auto content = chapter("vertical-rl");
        content.replace("日本語縦書文章",
                        QByteArray("日本語<span style='writing-mode:horizontal-tb;display:")
                                + display + "'>Horizontal</span>続文章");
        data["v.xhtml"] = content;
        EngineDocument mixed(test::readerFonts());
        require(open(mixed, &error), qPrintable(error));
        require(!ink(mixed.image(0)).isEmpty(), "Inline mixed content rendered an empty page");
    }
    // Use an inherited writing mode on the decorated paragraph. Its background
    // image belongs inside its painted column, including when the column is on the right.
    QImage tile(8, 8, QImage::Format_RGB32);
    tile.fill(Qt::black);
    for (int y = 0; y < tile.height(); ++y)
        tile.setPixelColor(0, y, Qt::white);
    QBuffer png;
    require(png.open(QIODevice::WriteOnly) && tile.save(&png, "PNG"), "Encode background tile");
    data["tile.png"] = png.data();
    data["book.opf"].replace("</manifest>",
                             "<item id='tile' href='tile.png' media-type='image/png'/></manifest>");
    for (const auto *mode : { "vertical-rl", "vertical-lr" }) {
        QImage pages[4];
        for (int variant = 0; variant < 4; ++variant) {
            auto content = chapter(mode);
            QByteArray rule = "p{border:3px solid black;background-color:";
            rule += variant ? "#bbb;" : "white;";
            if (variant == 2)
                rule += "background-image:url(tile.png);background-repeat:no-repeat;"
                        "background-position:50% 50%;";
            if (variant == 3)
                rule += "background-image:url(tile.png);background-repeat:repeat-y;"
                        "background-size:8px 5%;background-position:50% 25%;";
            content.replace("</style>", rule + "}</style>");
            data["v.xhtml"] = content;
            EngineDocument decorated(test::readerFonts());
            require(open(decorated, &error), qPrintable(error));
            pages[variant] = decorated.image(0);
            require(!pages[variant].isNull(), "Cannot draw a decorated vertical box");
            if (argc > 1)
                require(pages[variant].save(QStringLiteral("%1/%2-box-%3.png")
                                                    .arg(QString::fromLocal8Bit(argv[1]),
                                                         QString::fromLatin1(mode))
                                                    .arg(variant)),
                        "Save vertical box capture");
        }
        const auto border = ink(pages[0]);
        QRect fill, image, repeated;
        for (int y = 0; y < pages[0].height(); ++y) {
            for (int x = 0; x < pages[0].width(); ++x) {
                if (pages[0].pixel(x, y) != pages[1].pixel(x, y))
                    fill = fill.united(QRect(x, y, 1, 1));
                if (pages[1].pixel(x, y) != pages[2].pixel(x, y))
                    image = image.united(QRect(x, y, 1, 1));
                if (pages[1].pixel(x, y) != pages[3].pixel(x, y))
                    repeated = repeated.united(QRect(x, y, 1, 1));
            }
        }
        require(fill.height() > 3 * fill.width() && border.contains(fill) && border != fill,
                "The vertical background fill left its border");
        require(image.width() > 1 && image.height() > 1 && fill.contains(image),
                "The vertical background image left its filled column");
        require(repeated.height() > 2 * image.height() && repeated.width() <= fill.width(),
                "The vertical background tile did not repeat down the column");
    }
    // Combined decorations must equal the union of each separate stroke,
    // including an overline that continues through a nested underline span.
    for (const auto *mode : { "vertical-rl", "vertical-lr" }) {
        for (const bool nested : { false, true }) {
            QImage pages[3];
            for (int variant = 0; variant < 3; ++variant) {
                const bool underline = variant != 0, overline = variant != 1;
                const QByteArray rules = underline && overline ? "underline overline"
                        : underline                            ? "underline"
                                                               : "overline";
                const QByteArray text = nested
                        ? "<span style='text-decoration:"
                                + QByteArray(overline ? "overline" : "none")
                                + "'>日本<span style='font-size:150%;text-decoration:"
                                + QByteArray(underline ? "underline" : "none")
                                + "'>語縦</span>書文章</span>"
                        : "<span style='text-decoration:" + rules + "'>日本語縦書文章</span>";
                auto content = chapter(mode);
                content.replace("日本語縦書文章", text);
                data["v.xhtml"] = content;
                EngineDocument decorated(test::readerFonts());
                require(open(decorated, &error), qPrintable(error));
                pages[variant] = decorated.image(0);
            }
            for (int y = 0; y < pages[2].height(); ++y)
                for (int x = 0; x < pages[2].width(); ++x)
                    require(qGray(pages[2].pixel(x, y))
                                    == qMin(qGray(pages[0].pixel(x, y)),
                                            qGray(pages[1].pixel(x, y))),
                            "Combined vertical decorations lost a stroke or changed its edge");
        }
    }
    // Horizontal margins must bound every vertical page on both sides, both in
    // pure vertical books and when horizontal frontmatter precedes vertical chapters.
    {
        QByteArray longParagraph = "<p>";
        for (int i = 0; i < 40; ++i)
            longParagraph += "日本語縦書文章は右から左へ行が進みます。余白の内側に収まるはずです。";
        longParagraph += "</p>";
        const auto verticalChapter = [&](const QByteArray &selector) {
            return QByteArray("<html xmlns='http://www.w3.org/1999/xhtml' class='vrtl'>"
                              "<head><style>")
                    + selector
                    + "{margin:0;writing-mode:vertical-rl;font-family:Noto Serif CJK JP}"
                      "p{margin:0;text-indent:0}</style></head><body>"
                    + longParagraph
                    // A short final page, which must keep the full pages' right edge.
                    + "<p style='page-break-before:always'>短い終わり。</p></body></html>";
        };
        QByteArray frontmatter =
                "<html xmlns='http://www.w3.org/1999/xhtml'><head><style>"
                "body{margin:0;font-family:Noto Serif CJK JP}p{margin:0}</style></head><body>";
        for (int i = 0; i < 70; ++i)
            frontmatter += "<p>目次 " + QByteArray::number(i) + "</p>";
        frontmatter += "</body></html>";

        const auto firstVerticalPage = [](EngineDocument &doc) {
            for (int page = 0; page < doc.pages(); ++page)
                if (pageVertical(doc.image(page)))
                    return page;
            return -1;
        };
        const auto checkMargins = [&](const kobalt::test::BookFiles &bookData, const char *label,
                                      int expectedFirst = -1) {
            EngineDocument doc(test::readerFonts());
            QJsonObject saved{ { "margin_pixels", 24 },
                               { "top_margin_pixels", 36 },
                               { "bottom_margin_pixels", 36 } };
            require(doc.openResources(kobalt::test::memoryResources(bookData),
                                      kobalt::test::resourceSizes(bookData), QSize(600, 800), saved,
                                      &error),
                    qPrintable(error));
            const int narrowMarginPages = doc.pages();
            const int narrowFirst = firstVerticalPage(doc);
            require(narrowFirst >= 0 && (expectedFirst < 0 || narrowFirst == expectedFirst)
                            && narrowMarginPages > narrowFirst + 1,
                    label);
            const auto narrowInk = ink(doc.image(narrowFirst));
            std::printf("%s margin=24 pages=%d ink=%d..%d (width=%d)\n", label, narrowMarginPages,
                        narrowInk.left(), narrowInk.right(), narrowInk.width());
            require(narrowInk.left() >= 20 && narrowInk.right() <= 600 - 20, label);

            require(doc.style(doc.fontSize(), doc.spacing(), doc.fontFace(), 120), label);
            const int wideMarginPages = doc.pages();
            const int wideFirst = firstVerticalPage(doc);
            require(wideFirst >= 0, label);
            const auto wideInk = ink(doc.image(wideFirst));
            std::printf("%s margin=120 pages=%d ink=%d..%d (width=%d)\n", label, wideMarginPages,
                        wideInk.left(), wideInk.right(), wideInk.width());
            require(wideMarginPages > narrowMarginPages, label);
            require(wideInk.left() >= 116 && wideInk.right() <= 600 - 116, label);
            // A full page splits its unused width between both sides, and the short
            // last page starts at the same right edge instead of floating inward.
            const auto sidesEqual = [](const QRect &ink) {
                return qAbs(ink.left() - (600 - 1 - ink.right())) <= 4;
            };
            require(sidesEqual(narrowInk) && sidesEqual(wideInk),
                    "Vertical page margins differ between the left and right sides");
            // The chapter's last page holds one short paragraph.
            int shortPage = -1;
            QRect shortInk;
            for (int page = wideFirst + 1; page < wideMarginPages; ++page) {
                const auto image = doc.image(page);
                const auto bounds = ink(image);
                if (pageVertical(image) && !bounds.isEmpty()
                    && (shortPage < 0 || bounds.width() < shortInk.width())) {
                    shortPage = page;
                    shortInk = bounds;
                }
            }
            std::printf("%s short vertical page %d ink=%d..%d\n", label, shortPage, shortInk.left(),
                        shortInk.right());
            require(shortPage > wideFirst && shortInk.width() < wideInk.width() / 2
                            && qAbs(shortInk.right() - wideInk.right()) <= 2,
                    "A short vertical page did not start at the full page's right edge");
        };
        const auto book = [](const char *title, const kobalt::test::BookFiles &files,
                             const QStringList &spine) {
            kobalt::test::EpubPackage pkg(title, "ja");
            pkg.version = "3.0";
            pkg.spine = spine;
            pkg.spineAttributes = "page-progression-direction='rtl'";
            return kobalt::test::epub(files, pkg);
        };

        checkMargins(book("Pure vertical margins", { { "v.xhtml", verticalChapter("body") } },
                          { "v.xhtml" }),
                     "pure-vertical-body", 0);
        // The shallow root scan for a vertical mode stops after 64 elements, so these
        // vertical chapters need the page width passed regardless of the root's mode.
        checkMargins(book("Frontmatter vertical body",
                          { { "toc.xhtml", frontmatter }, { "v.xhtml", verticalChapter("body") } },
                          { "toc.xhtml", "v.xhtml" }),
                     "frontmatter-vertical-body");
        checkMargins(
                book("Frontmatter vertical html",
                     { { "toc.xhtml", frontmatter }, { "v.xhtml", verticalChapter("html.vrtl") } },
                     { "toc.xhtml", "v.xhtml" }),
                "frontmatter-vertical-html");
        // The scan visits the last fragment first and spends its budget on the backmatter.
        checkMargins(book("Vertical then horizontal backmatter",
                          { { "v.xhtml", verticalChapter("body") }, { "back.xhtml", frontmatter } },
                          { "v.xhtml", "back.xhtml" }),
                     "vertical-then-backmatter", 0);
        // The scan's stack holds 16 entries, so a seventeenth fragment is never reached.
        {
            kobalt::test::BookFiles files;
            QStringList spine;
            for (int i = 0; i < 16; ++i) {
                const QString name = QStringLiteral("h%1.xhtml").arg(i);
                spine.append(name);
                files.insert(name,
                             "<html xmlns='http://www.w3.org/1999/xhtml'><body>"
                             "<p>Horizontal</p></body></html>");
            }
            spine.append("v.xhtml");
            files.insert("v.xhtml", verticalChapter("body"));
            checkMargins(book("Late vertical chapter", files, spine), "late-vertical-chapter", 16);
        }
    }
    // Verify Japanese deinflection and batch candidate lookup.
    {
        auto hasBase = [](const char *surface, const char *expected) {
            return deinflectJapanese(QString::fromUtf8(surface))
                    .contains(QString::fromUtf8(expected));
        };
        require(hasBase("食べていました", "食べる"), "Failed to deinflect 食べていました -> 食べる");
        require(hasBase("食べなかった", "食べる"), "Failed to deinflect 食べなかった -> 食べる");
        require(hasBase("食べませんでした", "食べる"),
                "Failed to deinflect 食べませんでした -> 食べる");
        require(hasBase("美しかった", "美しい"), "Failed to deinflect 美しかった -> 美しい");
        require(hasBase("美しくなかった", "美しい"), "Failed to deinflect 美しくなかった -> 美しい");
        require(hasBase("読みました", "読む"), "Failed to deinflect 読みました -> 読む");
        require(hasBase("読ませられた", "読む"), "Failed to deinflect 読ませられた -> 読む");
        require(hasBase("行った", "行く"), "Failed to deinflect 行った -> 行く");
        require(!hasBase("図書館", "図書館る"), "Plain noun 図書館 must not append る");

        struct StubDictionary final : DictionaryService
        {
            QVector<DictionaryChoice> choices() const override { return {}; }
            bool select(const QString &, const QString &, QString *) override { return true; }
            DictionaryResult lookup(const QString &, const QString &word) override
            {
                DictionaryResult r;
                r.word = word;
                r.received = true;
                if (word == QString::fromUtf8("食べる") || word == QString::fromUtf8("图书馆"))
                    r.html = QStringLiteral("<p>found</p>");
                return r;
            }
        } dict;
        int matched = -1;
        const auto jaResult = dict.lookupAny(
                QStringLiteral("book"),
                QStringList{ QString::fromUtf8("食べていた"), QString::fromUtf8("食べる"),
                             QString::fromUtf8("食") },
                &matched);
        require(matched == 1 && !jaResult.html.isEmpty()
                        && jaResult.word == QString::fromUtf8("食べる"),
                "lookupAny did not return the matched deinflected dictionary entry");

        TextRange zhRange;
        zhRange.start = QStringLiteral("s0");
        zhRange.end = QStringLiteral("e0");
        zhRange.text = QString::fromUtf8("图");
        zhRange.lookupForward = {
            { QString::fromUtf8("图"), QStringLiteral("s0"), QStringLiteral("e0") },
            { QString::fromUtf8("书"), QStringLiteral("s1"), QStringLiteral("e1") },
            { QString::fromUtf8("馆"), QStringLiteral("s2"), QStringLiteral("e2") },
        };
        const auto zhCandidates = buildCjkLookupCandidates(zhRange, QStringLiteral("zh"), true);
        require(zhCandidates.size() == 3 && zhCandidates.first().query == QString::fromUtf8("图书馆")
                        && zhCandidates.first().end == QStringLiteral("e2"),
                "Chinese longest-match candidates should try 图书馆 first without Japanese rules");

        // A long inflected run must not crowd out short words or the pressed character.
        TextRange longRange;
        longRange.start = QStringLiteral("s0");
        longRange.end = QStringLiteral("e0");
        longRange.text = QString::fromUtf8("食");
        const auto run = QString::fromUtf8("食べさせられなかった");
        for (int i = 0; i < 8; ++i)
            longRange.lookupForward.append({ run.mid(i, 1),
                                             QStringLiteral("s%1").arg(i),
                                             QStringLiteral("e%1").arg(i) });
        longRange.lookupPrefix = { QString::fromUtf8("を"), QStringLiteral("p"),
                                   QStringLiteral("pe") };
        const auto longCandidates =
                buildCjkLookupCandidates(longRange, QStringLiteral("ja"), true);
        QStringList longQueries;
        for (const auto &c : longCandidates)
            longQueries.append(c.query);
        require(longCandidates.size() <= 25,
                qPrintable(QStringLiteral("Too many lookup candidates: %1")
                                   .arg(longCandidates.size())));
        require(longQueries.contains(QString::fromUtf8("食べ"))
                        && longQueries.contains(QString::fromUtf8("を食"))
                        && longQueries.last() == QString::fromUtf8("食")
                        && longQueries.indexOf(QString::fromUtf8("食べ"))
                                < longQueries.indexOf(QString::fromUtf8("を食")),
                qPrintable("Long run dropped short candidates: " + longQueries.join(',')));

        // Nickel answers 部屋の外 with its nearest entry, 部屋: the entry, not
        // the echoed query, decides the match.
        const QStringList room{ QString::fromUtf8("部屋の外"), QString::fromUtf8("部屋の"),
                                QString::fromUtf8("部屋"), QString::fromUtf8("部") };
        const auto anchored = QString::fromUtf8(
                "<w><a name=\"部屋\" /><b>部屋</b>部屋の外へ出る。</w>");
        require(definedCandidate(room.first(), anchored, room, 0) == 2,
                "An anchored entry did not decide the matched candidate");
        require(definedCandidate(room.first(), QString::fromUtf8("<p>部屋</p>"), room, 0) == 2,
                "Entry text did not decide the matched candidate");
        require(definedCandidate(QString::fromUtf8("部屋"), QString::fromUtf8("<p>…</p>"),
                                 room, 0)
                        == 2,
                "A reported headword did not decide the matched candidate");
        require(definedCandidate(room.first(), QString::fromUtf8("<w><a name=\"外\" /></w>"),
                                 room, 0)
                        == -1,
                "An unrelated entry matched a candidate");
    }
    std::puts(
            "PASS: mixed chapters and blocks, inline acceptance, page progression, selection and reflow");
}
