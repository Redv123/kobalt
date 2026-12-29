// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

namespace blaze {
// Follow each edge once per use. A cycle or missing target leaves the original
// chapter readable. Image resolution only looks at archive metadata.
inline EpubItem *manifestFallback(EpubItem *item, EpubItems &manifest, LVContainerRef archive,
                                  const lString32 &base, bool image)
{
    LVArray<EpubItem *> path;
    EpubItem *result = nullptr;
    while (item) {
        auto &resolution = image ? item->image : item->chapter;
        if (resolution.visited) {
            result = resolution.selected;
            break;
        }
        resolution.visited = true;
        path.add(item);
        const auto &type = item->mediaType;
        const bool supported = image
                ? type == "image/jpeg" || type == "image/png" || type == "image/webp"
                        || type == "image/avif" || type == "image/jxl"
                        || type == "image/gif" || type == "image/svg+xml"
                : !item->scripted && (item->is_xhtml || type == "application/x-dtbook+xml"
                                      || type == "image/svg+xml" || type == "text/html");
        if (supported && archive->GetObjectInfo(LVCombineEpubPaths(base, item->href))) {
            result = item;
            break;
        }
        item = manifest.findById(item->fallback);
    }
    for (int i = 0; i < path.length(); ++i)
        (image ? path[i]->image : path[i]->chapter).selected = result;
    return result;
}
}
