#ifndef Q_MOC_RUN
#  include "window_presentation.h"
#  include "native_dialog_overlay.h"
#  include "native_font_scale.h"
#  include "../display/book_handoff.h"
#  include "native_ui.h"
#  include "../display/sleep_refresh.h"
#  include "platform/api/display_refresh.h"
#  include "platform/api/reader_refresh.h"
#  include "render/image_damage.h"
#  include "support/qt_compat.h"
#endif
#include <QApplication>
#include <QDialog>
#include <QEvent>
#include <QKeyEvent>
#include <QGraphicsProxyWidget>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QPixmap>
#include <QPaintEvent>
#include <QPointer>
#include <QVector>
#include <QPainter>
#include <QScreen>
#include <QTimer>
#include <utility>
#include <algorithm>
#include <vector>

namespace kobalt {
namespace nickel {
namespace {
// A widget shown through a graphics scene, as the Library's book list is,
// is a top-level widget of its own. It belongs to the reader when a view of
// its scene does.
bool partOf(const QWidget *reader, const QWidget *widget)
{
    if (widget == reader || reader->isAncestorOf(widget))
        return true;
    const auto *proxy = widget->graphicsProxyWidget();
    if (!proxy || !proxy->scene())
        return false;
    for (const auto *view : proxy->scene()->views())
        if (partOf(reader, view->window()))
            return true;
    return false;
}

bool nativeDialog(const QWidget *widget)
{
    return qobject_cast<const QDialog *>(widget) || widget->inherits("ConfirmationDialog")
            || widget->inherits("ProgressDialog")
            || widget->objectName() == QStringLiteral("N3Dialog");
}

// Nickel can return from its opener with an empty ReadingView. Listen before
// calling the opener so a synchronous completion cannot be missed.
class HandoffCover final : public QWidget
{
    Q_OBJECT
public:
    HandoffCover(QWidget *parent, QPixmap image, HandoffEnd end)
        : QWidget(parent), ready(end == HandoffEnd::NativeLoader), frame(std::move(image))
    {
        setObjectName("handoffCover");
        // Do not turn a page under the message if the reader loads quickly.
        minimum.setSingleShot(true);
        minimum.setTimerType(Qt::PreciseTimer);
        connect(&minimum, &QTimer::timeout, this, [this] {
            if (ready)
                deleteLater();
        });
        qApp->installEventFilter(this);
        if (!ready) {
            // A firmware that signals before Show, or never signals, must
            // not strand the reader behind a permanent input barrier.
            auto *watchdog = new QTimer(this);
            watchdog->setSingleShot(true);
            connect(watchdog, &QTimer::timeout, this, &QObject::deleteLater);
            watchdog->start(30000);
        }
    }

    QPointer<QWidget> reader;
    std::shared_ptr<platform::BookHandoff> refresh;
    QTimer minimum;

    bool finished() const { return ready && !minimum.isActive(); }

private slots:

    void loaded()
    {
        // A KEPUB can report completion while its web view is still white.
        // Leave the content paintable behind this non-opaque widget.
        if (reader) {
            for (auto *child : reader->findChildren<QWidget *>()) {
                if (child->inherits("CustomWebView") && child->isVisible()) {
                    page = child;
                    connect(child, &QObject::destroyed, this, &QObject::deleteLater);
                    child->update();
                    return;
                }
            }
        }
        pageReady();
    }

private:
    void pageReady()
    {
        ready = true;
        if (!minimum.isActive())
            deleteLater();
    }

    bool ready;
    QPixmap frame;
    QPointer<QWidget> page;

    void paintEvent(QPaintEvent *) override { QPainter(this).drawPixmap(0, 0, frame); }

    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (isVisible()
            && (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease)) {
            const int key = static_cast<QKeyEvent *>(event)->key();
            if (key == Qt::Key_F23 || key == Qt::Key_F24 || key == Qt::Key_Left
                || key == Qt::Key_Right || key == Qt::Key_Up || key == Qt::Key_Down
                || key == Qt::Key_PageUp || key == Qt::Key_PageDown)
                return true;
        }
        if (!ready && event->type() == QEvent::Paint && object == page)
            pageReady();
        if (event->type() == QEvent::Hide && (object == reader || object == page)) {
            hide();
            deleteLater();
        }
        if (event->type() != QEvent::Show || !isVisible())
            return false;
        auto *widget = qobject_cast<QWidget *>(object);
        if (!widget || !parentWidget()->isAncestorOf(widget))
            return false;
        if (!reader && widget->inherits("ReadingView")
            && (ready
                || (widget->metaObject()->indexOfSignal("readerDoneLoading()") >= 0
                    && connect(widget, SIGNAL(readerDoneLoading()), this, SLOT(loaded()))))) {
            reader = widget;
            if (widget->metaObject()->indexOfSignal("readerLoadFailed()") >= 0)
                connect(widget, SIGNAL(readerLoadFailed()), this, SLOT(deleteLater()));
            connect(widget, &QObject::destroyed, this, &QObject::deleteLater);
            raise();
        } else if (nativeDialog(widget) || widget->inherits("AbstractPowerView")) {
            hide();
            deleteLater();
        }
        return false;
    }
};

class SleepFrame final : public QWidget
{
public:
    SleepFrame(QWidget *parent, QImage image, Qt::ScreenOrientation orientation,
               platform::SleepRefresh &refresh)
        : QWidget(parent), image(std::move(image)), orientation(orientation), refresh(refresh)
    {
        setObjectName("sleepFrame");
        setAttribute(Qt::WA_OpaquePaintEvent);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFocusPolicy(Qt::NoFocus);
        setGeometry(parent->rect());
        parent->installEventFilter(this);
    }

    void replaceImage(QImage next, const QRect &damage)
    {
        const auto previous = std::exchange(image, std::move(next));
        const auto transform = imageTransform();
        if (transform != paintedTransform || image.size() != previous.size()) {
            update();
            return;
        }
        // Framed's status spans two full-width rows even when only a digit changed.
        const auto changed = render::imageDamage(previous, image).intersected(damage);
        if (!changed.isEmpty())
            update(transform.mapRect(QRectF(changed)).toAlignedRect().intersected(rect()));
    }

    void present(QImage next, Qt::ScreenOrientation nextOrientation)
    {
        if (next.cacheKey() == image.cacheKey() && orientation == nextOrientation)
            return;
        orientation = nextOrientation;
        image = std::move(next);
        update();
    }

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (object == parentWidget() && event->type() == QEvent::Resize) {
            setGeometry(parentWidget()->rect());
        }
        return false;
    }

    void paintEvent(QPaintEvent *event) override
    {
        QPainter painter(this);
        if (event->rect() == rect())
            platform::prepareImagePaint(this, painter, platform::ImageSurface::SleepFrame);
        paintedTransform = imageTransform();
        painter.setWorldTransform(paintedTransform);
        painter.drawImage(QRectF(image.rect()), image);
        refresh.painted(this);
    }

private:
    QTransform imageTransform() const
    {
        const auto *screen = QGuiApplication::primaryScreen();
        const int angle = screen ? screen->angleBetween(orientation, screen->orientation()) : 0;
        // Nickel's power view can return to portrait after the capture. On
        // Clara Colour and BW the panel turns the opposite way for landscape.
        return platform::sleepFrameTransform(image.size(), size(), bezelOnLeft ? -angle : angle);
    }

    // One opaque screen-sized image, released with the native view or on wake,
    // USB, reader closure or destruction. No file reads or timers during sleep.
    QImage image;
    QTransform paintedTransform;
    Qt::ScreenOrientation orientation;
    platform::SleepRefresh &refresh;
    const bool bezelOnLeft = nativeLandscapeBezelOnLeft();
};

class Presentation final : public QObject, public WindowPresentation
{
public:
    Presentation(QWidget *reader, bool sleepScreenSupported,
                 std::function<void(const sleep::Snapshot &)> save, HandoffEnd end)
        : save(std::move(save)),
          reader(reader),
          sleepSupported(sleepScreenSupported),
          handoffEnd(end)
    {
        qApp->installEventFilter(this);
    }

    void saveSleepScreen(const sleep::Snapshot &snapshot) override
    {
        if (save)
            save(snapshot);
    }

    ~Presentation() override
    {
        dialogs.clear();
        clearSleepScreen();
        resumeBackground();
    }

    bool supportsSleepScreen() const override { return sleepSupported; }

    bool presentSleepScreen(QImage image, Qt::ScreenOrientation orientation, bool clean) override
    {
        if (!sleepSupported || image.isNull()) {
            clearSleepScreen();
            return false;
        }
        QWidget *powerView = nullptr;
        for (auto *widget : QApplication::allWidgets()) {
            // Cover the native power view only. PIN and USB dialogs retain
            // their own windows and input, regardless of the sleep layout.
            if (widget->inherits("AbstractPowerView") && widget->isVisible()
                && widget->window()->inherits("MainWindowView")) {
                if (powerView) {
                    delete sleepFrame.data();
                    return false;
                }
                powerView = widget;
            }
        }
        if (!powerView) {
            delete sleepFrame.data();
            return false;
        }
        if (sleepFrame && sleepFrame->parentWidget() == powerView) {
            sleepFrame->present(std::move(image), orientation);
            return true;
        }
        delete sleepFrame.data();
        if (!presented) {
            sleepRefresh.begin(clean);
            presented = true;
        }
        sleepFrame = new SleepFrame(powerView, std::move(image), orientation, sleepRefresh);
        sleepFrame->show();
        sleepFrame->raise();
        return true;
    }

    void clearSleepScreen() override
    {
        delete sleepFrame.data();
        sleepRefresh.reset();
        presented = false;
    }

    bool updateSleepScreen(QImage image, const QRect &damage) override
    {
        if (!sleepFrame || !sleepFrame->isVisible() || image.isNull()) {
            return false;
        }
        sleepFrame->replaceImage(std::move(image), damage);
        return true;
    }

    void pauseBackground(bool waking) override
    {
        // A reader in a page of Nickel's view stack draws in Nickel's window,
        // and Nickel's own views and dialogs lie over it as over Nickel's
        // reader. There is no background to pause.
        if (!reader || reader->window()->inherits("MainWindowView"))
            return;
        for (auto *window : QApplication::topLevelWidgets()) {
            // During wake only pause the library/sleep backing store. Native
            // PIN and USB windows must remain able to draw and respond.
            if (waking && !window->inherits("MainWindowView"))
                continue;
            // The reader's window: the reader itself, or the Library's window
            // that holds the reader.
            if (!partOf(reader->window(), window) && window->isVisible()
                && window->updatesEnabled()) {
                paused.append(window);
                window->setUpdatesEnabled(false);
            }
        }
    }

    void resumeBackground() override
    {
        for (const auto &window : paused)
            if (window)
                window->setUpdatesEnabled(true);
        paused.clear();
    }

    void resumeAndRepaintBackground() override
    {
        const auto windows = paused;
        resumeBackground();
        for (const auto &window : windows)
            if (window && window->isVisible()) {
                // Complete deferred child paints before exposing Nickel's
                // backing store. After a PIN unlock it can still hold the PIN
                // frame. Do not process unrelated events during the handoff.
                for (auto *child : window->findChildren<QWidget *>())
                    QCoreApplication::sendPostedEvents(child, QEvent::UpdateLater);
                QCoreApplication::sendPostedEvents(window, QEvent::UpdateLater);
                window->repaint();
            }
    }

    // As a page of Nickel's view stack, the reader shows and hides with its
    // page: Nickel's power view covers the page at sleep, and Nickel shows the
    // page again at wake. Hiding the reader itself would leave an empty page
    // on screen at wake.
    void showReader(QWidget *reader, bool fullScreen) override
    {
        if (reader->isWindow())
            WindowPresentation::showReader(reader, fullScreen);
        else
            reader->show();
    }

    void hideReader(QWidget *reader) override
    {
        if (reader->isWindow())
            WindowPresentation::hideReader(reader);
    }

    void acceptHandoff(QDialog &dialog, const std::function<void()> &accept) override
    {
        withHandoffCover(dialog, accept, nullptr, handoffEnd);
    }

private:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        // A Nickel dialog over the reader's page closed.
        if ((event->type() == QEvent::Hide || event->type() == QEvent::Destroy)
            && object->property("kobalt_native_dialog_followed").toBool()) {
            object->setProperty("kobalt_native_dialog_followed", false);
            object->removeEventFilter(this);
            // Nickel cleans the screen once when a dialog over its library
            // closes. Do the same for the reader's page.
            if (reader && reader->isVisible()) {
                platform::requestScreenCleanup(reader);
                reader->update();
            }
            resumeAfterDialog();
            return false;
        }
        // An application-wide filter: check the event type first.
        if (event->type() != QEvent::Polish && event->type() != QEvent::Show)
            return false;
        if (reader && reader->isVisible()) {
            // Nickel's dialogs keep Nickel's Large Print scale over the reader.
            // Over a reader that is a page of Nickel's window, they are child
            // widgets of that window, not windows.
            auto *widget = qobject_cast<QWidget *>(object);
            if (widget && (widget->isWindow() || !reader->isWindow()) && nativeDialog(widget)
                && !ownedByReader(widget))
                allowNativeFontScale(widget, event->type() == QEvent::Polish);
        }
        if (reader && reader->isVisible() && event->type() == QEvent::Show) {
            auto *widget = qobject_cast<QWidget *>(object);
            if (widget && nativeDialog(widget)) {
                QPointer<QWidget> candidate(widget);
                qt::later(0, this, [this, candidate] {
                    if (candidate)
                        presentDialog(candidate);
                });
            }
        }
        return false;
    }

    void resumeAfterDialog()
    {
        // Leave the native dialog's hide or destruction stack before
        // continuing a sync. A new dialog or sleep can still block it.
        qt::later(0, this, [this] {
            if (reader && reader->isVisible() && !NativeDialogOverlay::activeFor(reader)
                && inputResumed) {
                const auto resumed = inputResumed;
                resumed();
            }
        });
    }

    bool ownedByReader(const QWidget *widget) const
    {
        for (auto *parent = widget; parent; parent = parent->parentWidget())
            if (parent == reader)
                return true;
        return false;
    }

    void presentDialog(QWidget *widget)
    {
        if (!reader || !reader->isVisible() || !widget->isVisible())
            return;
        auto *dialog = widget;
        for (auto *parent = widget->parentWidget(); parent; parent = parent->parentWidget())
            if (nativeDialog(parent))
                dialog = parent;
        // The reader can itself be a QDialog owned by Nickel's main window.
        // Never move it, or a dialog that contains it, into itself.
        if (dialog == reader->window() || dialog->isAncestorOf(reader))
            return;
        // The browser retains its existing full-screen handoff and wake guard.
        if (dialog->findChild<QWidget *>(QStringLiteral("N3BrowserView")))
            return;
        // As a page of Nickel's window, the reader lies under Nickel's
        // dialogs already. Follow the dialog only to continue when it closes.
        if (!reader->isWindow()) {
            if (!dialog->property("kobalt_native_dialog_followed").toBool()) {
                dialog->setProperty("kobalt_native_dialog_followed", true);
                dialog->installEventFilter(this);
            }
            return;
        }
        dialogs.erase(std::remove_if(dialogs.begin(), dialogs.end(),
                                     [](const auto &overlay) { return !overlay->active(); }),
                      dialogs.end());
        for (const auto &overlay : dialogs)
            if (overlay->contains(dialog))
                return;
        bool native = false;
        for (auto *parent = dialog->parentWidget(); parent; parent = parent->parentWidget())
            native = native || parent->inherits("MainWindowView");
        for (const auto &overlay : dialogs)
            native = native || overlay->contains(dialog->parentWidget());
        if (!native)
            return;
        auto overlay = std::make_unique<NativeDialogOverlay>([this] { resumeAfterDialog(); });
        overlay->present(dialog, reader->window());
        dialogs.push_back(std::move(overlay));
    }

    std::function<void(const sleep::Snapshot &)> save;
    std::vector<std::unique_ptr<NativeDialogOverlay>> dialogs;
    QPointer<QWidget> reader;
    bool sleepSupported;
    HandoffEnd handoffEnd;
    bool presented = false;
    platform::SleepRefresh sleepRefresh;
    QPointer<SleepFrame> sleepFrame;
    QVector<QPointer<QWidget>> paused;
};
} // namespace

void cancelHandoff(QWidget *parent)
{
    if (parent) {
        if (auto *cover = parent->findChild<HandoffCover *>(QStringLiteral("handoffCover"),
                                                            Qt::FindDirectChildrenOnly))
            cover->hide();
    }
}

void withHandoffCover(QDialog &dialog, const std::function<void()> &accept,
                      std::shared_ptr<platform::BookHandoff> handoff, HandoffEnd end)
{
    if (!dialog.parentWidget()) {
        accept();
        return;
    }
    QPointer<QWidget> background = dialog.parentWidget();
    QPointer<HandoffCover> cover = new HandoffCover(background, dialog.grab(), end);
    cover->setGeometry(background->rect());
    cover->refresh = handoff ? handoff : std::make_shared<platform::BookHandoff>();
    cover->refresh->watch(cover);
    cover->show();
    cover->raise();
    cover->repaint();
    // Count time already spent showing the same message while closing the
    // old book. Run the native opener immediately, even on a fast device.
    constexpr int minimumMs = 2000;
    const auto remaining = minimumMs - (handoff ? handoff->shown.elapsed() : 0);
    if (remaining > 0)
        cover->minimum.start(int(remaining));
    accept();
    if (cover && cover->isVisible() && !cover->finished()
        && (cover->reader || end == HandoffEnd::NativeLoader))
        return;
    delete cover.data();
    if (background && background->isVisible())
        background->repaint();
}

std::unique_ptr<WindowPresentation>
makeWindowPresentation(QWidget *reader, bool sleepScreenSupported,
                       std::function<void(const sleep::Snapshot &)> save, HandoffEnd end)
{
    return std::make_unique<Presentation>(reader, sleepScreenSupported, std::move(save), end);
}
} // namespace nickel
} // namespace kobalt

#include "window_presentation.moc"
