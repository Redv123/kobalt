// =============================================================================
// Fork-only LVDocView vertical-rl helpers.
//
// This is a separate translation unit. Member definitions retain access to
// LVDocView's private state while keeping the fork-only implementation out of
// the upstream-owned lvdocview.cpp translation unit.
//
// Created during the upstream-merge-friendliness pass to keep lvdocview.cpp
// closer to upstream.  Future upstream changes to LVDocView won't conflict
// with these methods since they live in a separate fork-only file.
// =============================================================================

#include "lvdocview.h"
#include "fb2def.h"

/// Returns the screen-X anchor for the right edge of a vertical-rl page.
/// The first column sits at this anchor and later columns progress leftward.
///
/// The page width is rarely a whole number of columns, so a full page leaves
/// up to one column of unused width. Anchoring every page at the right margin
/// put all of it on the left, which made the left margin visibly wider than
/// the right one. A full page (one that ended because its next column did not
/// fit) is therefore centred: half of its unused width goes to each side.
///
/// A short page, such as a chapter's last page, must not be centred on its
/// own content: its few columns would float in the middle of the page instead
/// of starting at the right. It uses the offset of the nearest full vertical
/// page in the same flow instead, so its first column lines up with the pages
/// around it, and keeps its unused space on the left.
///
/// drawPageTo, docToWindowPoint and windowToDocPoint all call this function,
/// so the anchor stays consistent between rendering and coordinate conversion.
int LVDocView::vertPageRight( const lvRect & pageRect, const LVRendPageInfo & page ) const {
    const int right = pageRect.right - m_pageMargins.right;
    const int available = pageRect.width() - m_pageMargins.left - m_pageMargins.right;
    const int unused = available - page.height;
    if ( available <= 0 || unused <= 0 )
        return right;
    // A page with more unused width than this is not treated as full, so that
    // a page shortened by widow and orphan protection does not float either.
    const int limit = available / 4;
    const int count = m_pages.length();
    const int index = page.index >= 0 && page.index < count && m_pages[page.index] == &page
            ? page.index : -1;
    // A page is full when the text continues on the next page of its flow:
    // not at a forced break (a chapter end) and not at the end of the flow.
    auto fullPageGap = [&]( const LVRendPageInfo & candidate, int position ) {
        if ( candidate.flags & (RN_PAGE_ENDS_AT_FORCED_BREAK | RN_PAGE_TYPE_COVER) )
            return -1;
        if ( m_pages.hasMixedWritingModes() && !css_wm_is_vertical(candidate.writing_mode) )
            return -1;
        if ( position >= 0 && (position + 1 >= count || m_pages[position + 1]->flow != candidate.flow) )
            return -1;
        const int gap = available - candidate.height;
        return gap >= 0 && gap <= limit ? gap : -1;
    };
    int gap = fullPageGap( page, index );
    if ( gap < 0 && index >= 0 ) {
        // Look a few pages back first: a short page usually ends a chapter.
        constexpr int search = 8;
        for ( int distance = 1; gap < 0 && distance <= search; ++distance ) {
            for ( int other : { index - distance, index + distance } ) {
                if ( other < 0 || other >= count || m_pages[other]->flow != page.flow )
                    continue;
                gap = fullPageGap( *m_pages[other], other );
                if ( gap >= 0 )
                    break;
            }
        }
    }
    if ( gap < 0 )
        return right;
    // Never move a page's own content past the left margin.
    return right - ( gap < unused ? gap : unused ) / 2;
}

/// Returns true if the document is laid out vertically (vertical-rl/-lr).
///
/// Primary signal: the per-page writing mode recorded during rendering.  Each
/// page carries the css writing-mode of its content (stamped from its first
/// line in the page splitter), so a document with a horizontal cover followed
/// by vertical body text is correctly detected, while a purely horizontal
/// document is not — even if it contains a few short pages (title page, part
/// divider, cover).
///
/// The previous implementation only inspected the FIRST <body> (usually the
/// horizontal cover, whose writing-mode is unset) and then fell back to a
/// page-HEIGHT heuristic that returned true if ANY page was short.  That
/// false-positived on horizontal rtl-spine EPUBs with no writing-mode CSS
/// (e.g. calibre conversions): a short title page made isVerticalText() true,
/// and ReaderRolling forced RTL page-turn on horizontal text (horizontal-RTL).
bool LVDocView::isVerticalText() const {
    if (m_pages.length() > 0) {
        for (int i = 0; i < m_pages.length(); i++) {
            if (css_wm_is_vertical(m_pages[i]->writing_mode))
                return true;
        }
        return false; // pages rendered, none vertical → horizontal document
    }
    // Pre-render fallback (no pages yet): inspect the body element's style.
    if (m_doc) {
        ldomNode * root = m_doc->getRootNode();
        if (root) {
            // Walk shallowly to find <body> (typically root → DocFragment → body).
            for (int depth = 0; depth < 4; depth++) {
                if (!root) break;
                if (root->isElement() && root->getNodeId() == el_body) {
                    css_style_ref_t style = root->getStyle();
                    if (!style.isNull() && css_wm_is_vertical(style->writing_mode))
                        return true;
                    break;
                }
                // Descend to first element child.
                ldomNode * next = NULL;
                int cnt = root->getChildCount();
                for (int i = 0; i < cnt; i++) {
                    ldomNode * c = root->getChildNode(i);
                    if (c && c->isElement()) { next = c; break; }
                }
                root = next;
            }
        }
    }
    return false;
}

/// Vertical-rl doc → window for SCROLL view mode.
///   doc.y (column position) → screen.x = page_right − (doc.y − _pos)
///   doc.x (in-column pos)   → screen.y = doc.x
/// _pos is the doc-y at the viewport's right edge (entry point for forward
/// reading), kept in lockstep with corner-scroll's `_gotoPos(currentPos +
/// screen_w/3)` advances.  Mirrors PAGE-mode docToWindowPoint's vertical-rl
/// branch but with _pos in place of m_pages[page]->start and a single global
/// page_right anchor instead of per-page m_pageRects.
bool LVDocView::docToWindowPointScrollVert( lvPoint & pt ) const {
    int page_right = m_dx - m_pageMargins.right;
    int screen_x = page_right - (pt.y - _pos);
    int screen_y = pt.x;
    pt.x = screen_x;
    pt.y = screen_y;
    return true;
}

/// Reverse of docToWindowPointScrollVert.  pullInPageArea clamps screen.x to
/// the visible horizontal band (margin.left … page_right − 1) so taps in the
/// outer margins still resolve to the nearest in-page column, matching the
/// upstream SCROLL-mode pullInPageArea behaviour for horizontal text.
bool LVDocView::windowToDocPointScrollVert( lvPoint & pt, bool pullInPageArea ) const {
    int page_right = m_dx - m_pageMargins.right;
    if ( pullInPageArea ) {
        if ( pt.x < m_pageMargins.left )
            pt.x = m_pageMargins.left;
        if ( pt.x >= page_right )
            pt.x = page_right - 1;
    }
    int doc_y = page_right - pt.x + _pos;
    int doc_x = pt.y;
    pt.x = doc_x;
    pt.y = doc_y;
    return true;
}
