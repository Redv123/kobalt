#pragma once
#include <QtGlobal>

namespace kobalt {
// FAT stores modification times as local time without a zone. On a Kobo every
// file on user storage moved by whole hours after waking or a USB session
// although none changed, so checks of files there accept such a move.
constexpr qint64 fileTimeHour = 3600 * 1000;

// Compares the kept and current modification times, in milliseconds since
// the epoch, of one or more files. A time matches when it is equal, or when
// it moved by a whole number of hours, at most 26, the largest difference
// between two zones. Every file a check compares must move by the same hours.
class FileTimeMatch
{
public:
    bool same(qint64 kept, qint64 current)
    {
        const qint64 delta = current - kept;
        if (delta % fileTimeHour != 0 || delta > 26 * fileTimeHour || delta < -26 * fileTimeHour
            || (delta && shift_ && delta != shift_))
            return false;
        if (delta)
            shift_ = delta;
        return true;
    }

    // The hours by which the matched times moved, 0 when none moved.
    int shiftHours() const { return int(shift_ / fileTimeHour); }

private:
    qint64 shift_ = 0;
};

inline bool sameFileTime(qint64 kept, qint64 current)
{
    return FileTimeMatch().same(kept, current);
}

// The part of a modification time that such a move keeps, for a key that is
// stored as a digest and cannot compare times. FAT keeps times to 2 seconds,
// so a replaced file of the same size goes unnoticed 1 time in 1,800.
inline qint64 fileTimeWithinHour(qint64 time)
{
    const qint64 rest = time % fileTimeHour;
    return rest < 0 ? rest + fileTimeHour : rest;
}
} // namespace kobalt
