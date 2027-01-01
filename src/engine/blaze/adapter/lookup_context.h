#pragma once
#include "engine/types.h"

class ldomXPointerEx;

namespace kobalt {
// Fills `range.lookupForward`, `range.lookupBackward`, `range.lookupPrefix`,
// and `range.lookupAfter` for a short CJK selection starting at `start`. Other
// selections are left unchanged.
void addCjkLookupContext(const ldomXPointerEx &start, TextRange &range);
} // namespace kobalt
