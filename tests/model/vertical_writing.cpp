#include "reader_inputs.h"
#include "check.h"
#include "epub_fixture.h"
#include "engine/blaze/adapter/engine_document.h"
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
            return QByteArray("<html xmlns='http://www.w3.org/1999/xhtml' class='vrtl'><head><style>")
                    + selector
                    + "{margin:0;writing-mode:vertical-rl;font-family:Noto Serif CJK JP}"
                      "p{margin:0;text-indent:0}</style></head><body>"
                    + longParagraph + "</body></html>";
        };
        QByteArray frontmatter =
                "<html xmlns='http://www.w3.org/1999/xhtml'><head><style>"
                "body{margin:0;font-family:Noto Serif CJK JP}p{margin:0}</style></head><body>";
        for (int i = 0; i < 70; ++i)
            frontmatter += "<p>目次 " + QByteArray::number(i) + "</p>";
        frontmatter += "</body></html>";

        const auto checkMargins = [&](const kobalt::test::BookFiles &bookData,
                                      int firstVerticalPage, const char *label) {
            EngineDocument doc(test::readerFonts());
            QJsonObject saved{ { "margin_pixels", 24 },
                               { "top_margin_pixels", 36 },
                               { "bottom_margin_pixels", 36 } };
            require(doc.openResources(kobalt::test::memoryResources(bookData),
                                      kobalt::test::resourceSizes(bookData), QSize(600, 800), saved,
                                      &error),
                    qPrintable(error));
            const int narrowMarginPages = doc.pages();
            require(narrowMarginPages > firstVerticalPage + 1, label);
            const auto narrowInk = ink(doc.image(firstVerticalPage));
            std::printf("%s margin=24 pages=%d ink=%d..%d (width=%d)\n", label, narrowMarginPages,
                        narrowInk.left(), narrowInk.right(), narrowInk.width());
            require(narrowInk.left() >= 20 && narrowInk.right() <= 600 - 20, label);

            require(doc.style(doc.fontSize(), doc.spacing(), doc.fontFace(), 120), label);
            const int wideMarginPages = doc.pages();
            const auto wideInk = ink(doc.image(firstVerticalPage));
            std::printf("%s margin=120 pages=%d ink=%d..%d (width=%d)\n", label, wideMarginPages,
                        wideInk.left(), wideInk.right(), wideInk.width());
            require(wideMarginPages > narrowMarginPages, label);
            require(wideInk.left() >= 116 && wideInk.right() <= 600 - 116, label);
        };

        // Pure vertical-rl book
        {
            kobalt::test::EpubPackage pkg("Pure vertical margins", "ja");
            pkg.version = "3.0";
            pkg.spine = { "v.xhtml" };
            pkg.spineAttributes = "page-progression-direction='rtl'";
            auto pureBook = kobalt::test::epub({ { "v.xhtml", verticalChapter("body") } }, pkg);
            checkMargins(pureBook, 0, "pure-vertical-body");
        }
        // Horizontal frontmatter (>64 nodes) followed by vertical-rl chapter on body
        {
            kobalt::test::EpubPackage pkg("Frontmatter vertical body", "ja");
            pkg.version = "3.0";
            pkg.spine = { "toc.xhtml", "v.xhtml" };
            pkg.spineAttributes = "page-progression-direction='rtl'";
            auto mixedBook = kobalt::test::epub(
                    { { "toc.xhtml", frontmatter }, { "v.xhtml", verticalChapter("body") } }, pkg);
            EngineDocument probe(test::readerFonts());
            require(probe.openResources(kobalt::test::memoryResources(mixedBook),
                                        kobalt::test::resourceSizes(mixedBook), QSize(600, 800),
                                        { { "margin_pixels", 24 },
                                          { "top_margin_pixels", 36 },
                                          { "bottom_margin_pixels", 36 } },
                                        &error),
                    qPrintable(error));
            int firstVert = -1;
            for (int p = 0; p < probe.pages(); ++p) {
                const auto b = ink(probe.image(p));
                if (b.height() > b.width() && b.right() > 400 && p > 0) {
                    firstVert = p;
                    break;
                }
            }
            require(firstVert > 0, "Could not locate vertical chapter after frontmatter");
            checkMargins(mixedBook, firstVert, "frontmatter-vertical-body");
        }
        // Horizontal frontmatter (>64 nodes) followed by vertical-rl chapter on html.vrtl
        {
            kobalt::test::EpubPackage pkg("Frontmatter vertical html", "ja");
            pkg.version = "3.0";
            pkg.spine = { "toc.xhtml", "v.xhtml" };
            pkg.spineAttributes = "page-progression-direction='rtl'";
            auto mixedBook = kobalt::test::epub(
                    { { "toc.xhtml", frontmatter }, { "v.xhtml", verticalChapter("html.vrtl") } },
                    pkg);
            EngineDocument probe(test::readerFonts());
            require(probe.openResources(kobalt::test::memoryResources(mixedBook),
                                        kobalt::test::resourceSizes(mixedBook), QSize(600, 800),
                                        { { "margin_pixels", 24 },
                                          { "top_margin_pixels", 36 },
                                          { "bottom_margin_pixels", 36 } },
                                        &error),
                    qPrintable(error));
            int firstVert = -1;
            for (int p = 0; p < probe.pages(); ++p) {
                const auto b = ink(probe.image(p));
                if (b.height() > b.width() && b.right() > 400 && p > 0) {
                    firstVert = p;
                    break;
                }
            }
            require(firstVert > 0, "Could not locate html.vrtl chapter after frontmatter");
            require(kobalt::pageVertical(probe.image(firstVert)),
                    "Vertical chapter page was not marked vertical");
            checkMargins(mixedBook, firstVert, "frontmatter-vertical-html");
        }
        // Vertical chapter followed by a horizontal backmatter (>64 nodes) —
        // the LIFO root DFS visits the last fragment first and exhausts its budget
        // before reaching the vertical chapter.
        {
            kobalt::test::EpubPackage pkg("Vertical then horizontal backmatter", "ja");
            pkg.version = "3.0";
            pkg.spine = { "v.xhtml", "back.xhtml" };
            pkg.spineAttributes = "page-progression-direction='rtl'";
            auto mixedBook = kobalt::test::epub(
                    { { "v.xhtml", verticalChapter("body") }, { "back.xhtml", frontmatter } }, pkg);
            checkMargins(mixedBook, 0, "vertical-then-backmatter");
        }
        // Vertical chapter at spine index 15 (past stack[16] cap in root DFS):
        // root DFS misses vertical-rl, leaving page_width=0 unless passed unconditionally.
        {
            kobalt::test::EpubPackage pkg("Late vertical chapter", "ja");
            pkg.version = "3.0";
            kobalt::test::BookFiles files;
            for (int i = 0; i < 16; ++i) {
                const QString name = QStringLiteral("h%1.xhtml").arg(i);
                pkg.spine.append(name);
                files.insert(name,
                             "<html xmlns='http://www.w3.org/1999/xhtml'><body><p>Horizontal</p></body></html>");
            }
            pkg.spine.append("v.xhtml");
            pkg.spineAttributes = "page-progression-direction='rtl'";
            files.insert("v.xhtml", verticalChapter("body"));
            auto lateBook = kobalt::test::epub(files, pkg);
            checkMargins(lateBook, 16, "late-vertical-chapter");
        }
    }
    std::puts(
            "PASS: mixed chapters and blocks, inline acceptance, page progression, selection and reflow");
}
