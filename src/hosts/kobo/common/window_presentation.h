#pragma once
#include "platform/api/window_presentation.h"
#include <memory>
class QWidget;

namespace kobalt {
namespace platform {
class BookHandoff;
}
} // namespace kobalt

namespace kobalt::nickel {
// Some readers supply a loading screen of their own after the handoff.
enum class HandoffEnd { FirstPage, NativeLoader };
HandoffEnd nativeHandoffEnd();
void cancelHandoff(QWidget *parent);

void withHandoffCover(QDialog &dialog, const std::function<void()> &open,
                      std::shared_ptr<platform::BookHandoff> handoff = {},
                      HandoffEnd end = HandoffEnd::FirstPage);
std::unique_ptr<WindowPresentation>
makeWindowPresentation(QWidget *reader, bool sleepScreenSupported,
                       std::function<void(const sleep::Snapshot &)> save = {},
                       HandoffEnd end = HandoffEnd::FirstPage);
} // namespace kobalt::nickel
