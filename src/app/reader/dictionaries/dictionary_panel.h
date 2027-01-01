#pragma once
#include "app/reader/panels/reading_card.h"
#include "ui/controls/buttons/cell_button.h"
#include "ui/controls/paging.h"
#include "ui/controls/panel.h"
#include "ui/controls/paged_text.h"
#include "ui/style/metrics.h"
#include "platform/api/dictionary_service.h"
#include "platform/api/keyboard_controller.h"
#include <QFont>
#include <QLabel>
#include "ui/dialogs/modal_overlay.h"
#include <QPointer>
class QUrl;

namespace kobalt::ui {
class TextField;
}

namespace kobalt {
class DictionaryPanel : public ReadingCard
{
public:
    struct FormChoice
    {
        QString word, surface, reason;
    };

    explicit DictionaryPanel(QWidget *parent, KeyboardFactory makeKeyboard = {});
    std::function<void()> dismissed;
    std::function<void()> backRequested;
    std::function<void(QString)> chosen;
    std::function<void(int)> formChosen;
    std::function<void(QString)> requested, searchRequested, nestedRequested;
    std::function<bool()> webSearchAvailable;
    std::function<void(const QUrl &)> webSearchRequested;
    // The My Words button shows a plus or a checkmark.
    // Hidden when My Words is disabled.
    void setSaved(bool saved, bool available = true);
    QWidget *saveActionButton() const;
    std::function<void(bool)> saveToggled;
    void setChoices(QVector<DictionaryChoice> values);
    void setFormInfo(const QString &inflectionNote, QVector<FormChoice> forms = {},
                     int activeForm = 0);

    const QString &shownDictionary() const { return currentId; }

    void setSafeTop(int top) { safeTop = top; }

    void setLanguage(const QString &language);
    // The resolved book face supplies the header and default definition text.
    void setBookFont(const QString &family, int weight = 0);
    void setDefinitionFont(const QString &family, int percent);
    void setDefinitionAlignment(Qt::Alignment alignment);

    void setWebSearchProvider(const QString &id) { webSearchProvider = id; }

    void open(const QString &word, const DictionaryResult &result, const QRect &selection,
              bool canGoBack = false, int definitionPage = 0, QPair<int, int> definitionWord = {},
              const QRect &readingArea = {}, bool vertical = false);
    void reposition(const QRect &selection, const QRect &readingArea, bool vertical);

    int definitionPage() const { return text->page(); }

    QPair<int, int> definitionWord() const { return text->wordSelection(); }

    void dismiss();
    // Kobo entries become separate paragraphs. With `emPixels`, images sized
    // in em get pixel sizes for that font size.
    static QString formatDefinition(const QString &html, int emPixels = 0);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *) override;
    void hideEvent(QHideEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    int safeTop = 0;
    ui::PagerBar *pages, *choicesPaging;
    KeyboardFactory keyboardFactory;
    std::unique_ptr<KeyboardController> keyboard;
    // On a narrow sheet, `actions` opens a menu with edit and search.
    ui::CellButton *dictionary, *back, *close, *edit, *submit, *search, *actions;
    ui::CellButton *save, *formsButton;
    QAbstractButton *editWord;
    QPointer<ui::ModalOverlay> actionMenu;
    void openActions();
    bool saved = false, saveAvailable = false;
    ui::TextField *query;
    QRect selection, readingArea;
    bool vertical = false;
    bool editing = false;
    bool canGoBack = false, hasDefinition = false;
    QLabel *headword, *editHint, *inflectionLabel;
    QString word, bookFamily, language, definitionFamily;
    QString inflectionNote;
    QVector<FormChoice> formChoices;
    int activeFormIndex = 0;
    QString definitionHtml, sourceText, renderedHtml;
    QString webSearchProvider;
    int definitionPercent = 100;
    int definitionWeight = 0;
    QFont headwordFont, inflectionFont;
    QFont bookFont(int pixels) const;
    enum class DropdownMode { None, Dictionaries, Forms };
    DropdownMode dropdownMode = DropdownMode::None;
    ui::Panel *dropdown;
    QVector<DictionaryChoice> options;
    QVector<QPushButton *> optionButtons;
    QString currentId;
    int optionsPage = 0; // -1 opens the page with the selected dictionary.
    bool lower = true;
    bool hasFormStrip() const;
    int formStripHeight() const;
    void redrawChoices();
    void redrawFormChoices();
    int rowTop() const;
    int contentBottom() const;
    void relayoutCard() override;
    void arrange();
    int fittedCardHeight(QSize limit) override;
    void updateDefinition(int panelWidth);
    void closeChoices();
    void refresh();
    void editQuery();
    void finishEditing(bool restore = true);
    void submitQuery();
};
} // namespace kobalt
