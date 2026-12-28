#pragma once

#include <QImage>
#include <QRegion>

namespace kobalt {

inline bool hasVisibleColor(QRgb pixel)
{
    const int red = qRed(pixel), green = qGreen(pixel), blue = qBlue(pixel);
    return qMax(red, qMax(green, blue)) - qMin(red, qMin(green, blue)) > 10;
}

// Keep inline image processing and the display's illustration policy disjoint.
inline bool coversHalfPage(QSize image, QSize page)
{
    return !image.isEmpty() && !page.isEmpty()
            && quint64(image.width()) * image.height() * 2 >= quint64(page.width()) * page.height();
}

// Return the page areas that need a full refresh after a page turn.
QRegion pageRefreshRegions(const QImage &image, bool colorDevice);

// Both answers of pageRefreshRegions from one read of the page's regions.
struct PageRefreshRegions
{
    QRegion mono, colour;
    // A single loaded illustration covering at least half the body, without text.
    QRect illustration;
};

PageRefreshRegions pageRefreshRegions(const QImage &image);
// Image-viewer targets use displayed size, independently of source resolution.
bool pageImageAtPoint(const QImage &image, QPoint point);
// Empty unless the page has exactly one eligible image and no body text.
QRect pageSingleImage(const QImage &image);

} // namespace kobalt
