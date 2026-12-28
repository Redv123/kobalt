#pragma once
#include <QBackingStore>
#include <QElapsedTimer>
#include <QImage>
#include <QPointer>
#include <QWidget>
#include <QWindow>
#include <memory>

namespace kobalt::platform {
// The held reader page and Nickel's loading cover show the same message.
// Share its last submission across that change of widget, on the GUI thread.
class BookHandoff
{
public:
    QElapsedTimer shown;

    void watch(QWidget *widget)
    {
        cover = widget;
        active() = this;
    }

    ~BookHandoff()
    {
        if (active() == this)
            active() = nullptr;
    }

    static bool redundant(QBackingStore *store, const QRegion &damage, QWindow *target,
                          const QPoint &offset)
    {
        auto *current = active();
        if (!current)
            return false;
        auto *window = store->window();
        auto *widget = current->cover.data();
        if (!widget || !widget->isVisible() || !window || (target && target != window)
            || widget->window()->windowHandle() != window || !offset.isNull()
            || widget->size() != window->size()) {
            current->pixels = {};
            return false;
        }
        // Nickel can submit a partial paint as a full panel refresh. Compare
        // the whole image, but only a full paint can establish the baseline.
        return current->unchanged(dynamic_cast<QImage *>(store->paintDevice()),
                                  damage == QRegion(widget->rect()));
    }

    bool unchanged(const QImage *image, bool complete = true)
    {
        if (!image || image->isNull()) {
            pixels = {};
            return false;
        }
        if (pixels == *image)
            return true;
        // The backing store can reuse its memory on the next paint.
        pixels = complete ? image->copy() : QImage{};
        return false;
    }

private:
    static BookHandoff *&active()
    {
        static BookHandoff *current = nullptr;
        return current;
    }

    QPointer<QWidget> cover;
    QImage pixels;
};
} // namespace kobalt::platform
