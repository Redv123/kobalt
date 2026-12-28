// Included from lvtextfm.cpp after LVFormatter is defined.
// Plan only constant-width justified prose. No formatter state changes until
// the whole plan succeeds, so an emergency wrap can use the normal path.
namespace {
struct ParagraphPlan {
    static constexpr int maxLines = 64;
    int ends[maxLines];
};

static bool planParagraph(LVFormatter *fmt, src_text_fragment_t *para, int fragments,
                          ParagraphPlan &plan)
{
    const int length = fmt->m_length;
    if ((para->flags & LTEXT_FLAG_NEWLINE) != LTEXT_ALIGN_WIDTH
        || (para->flags & (LTEXT_LAST_LINE_ALIGN_WIDTH | LTEXT_LEGACY_RENDERING))
        || length < 16 || length > 2048 || fmt->m_pbuffer->floatcount
        || fmt->m_initial_letter_exclusion.active || fmt->m_para_dir_is_rtl)
        return false;
    const int width = fmt->getCurrentLineWidth();
    const int first = width - fmt->m_indent_current;
    const int rest = width - fmt->m_indent_after_first_line;
    const int *advance = fmt->m_advance;
    if (first <= 0 || rest <= 0 || width <= 3 * fmt->m_pbuffer->strut_height
        || advance[length - 1] <= first + rest)
        return false;
    for (int i = 0; i < fragments; ++i) {
        if (para[i].letter_spacing < 0
            || (para[i].flags & (LTEXT_HYPHENATE | LTEXT_FLAG_NOWRAP | LTEXT_FLAG_PREFORMATTED
                                 | LTEXT_LOCKED_SPACING | LTEXT_SRC_IS_OBJECT | LTEXT_IS_FIRST_LINE_CLONE)))
            return false;
    }

    // Only isolated, breakable spaces. An end includes its space for source
    // positions, but the space never contributes to the visible line width.
    constexpr int maxWords = 256;
    int ends[maxWords + 1];
    int spaces[maxWords + 1];
    ends[0] = 0;
    spaces[0] = 0;
    int words = 0;
    // EPUB indentation and newlines at the edges are collapsed by copyText.
    // Keep their source offsets on the first and last line.
    int begin = 0, end = length;
    while (begin < end && (fmt->m_flags[begin] & LCHAR_IS_COLLAPSED_SPACE))
        ++begin;
    while (end > begin && (fmt->m_flags[end - 1] & LCHAR_IS_COLLAPSED_SPACE))
        --end;
    if (begin == end || (fmt->m_flags[begin] & LCHAR_IS_CLUSTER_TAIL))
        return false;
    constexpr int allowed = LCHAR_ALLOW_WRAP_AFTER | LCHAR_IS_SPACE;
    constexpr int exceptional = LCHAR_DEPRECATED_WRAP_AFTER | LCHAR_ALLOW_HYPH_WRAP_AFTER
            | LCHAR_LOCKED_SPACING | LCHAR_IS_COLLAPSED_SPACE | LCHAR_IS_TO_IGNORE;
    unsigned invalid = 0;
    // Independent validation lets the compiler vectorize the text,
    // flags and advances before gathering the much sparser breaks.
    for (int i = begin; i < end; ++i) {
        const auto flags = fmt->m_flags[i];
        const bool space = fmt->m_text[i] == ' ';
        invalid |= (flags & (allowed | exceptional)) != (space ? allowed : 0);
        invalid |= fmt->m_text[i] == 0xad;
    }
    for (int i = begin + 1; i < end; ++i)
        invalid |= advance[i] < advance[i - 1];
    if (invalid)
        return false;
    // Keep overwriting the next slot until a space commits the break.
    for (int i = begin; i < end; ++i) {
        ends[words + 1] = i + 1;
        words += (fmt->m_flags[i] & LCHAR_IS_SPACE) != 0;
        if (words == maxWords)
            return false;
    }
    if (!words || ends[1] == begin + 1 || ends[words] == end)
        return false;
    for (int j = 1; j <= words; ++j) {
        const int pos = ends[j];
        if (pos == ends[j - 1] + 1 || (fmt->m_flags[pos] & LCHAR_IS_CLUSTER_TAIL))
            return false;
        spaces[j] = spaces[j - 1] + (advance[pos - 1] - advance[pos - 2]);
    }
    ends[++words] = length;

    // The greedy end of each line is the furthest reachable word. Keeping
    // this path in the search guarantees the same number of lines. Also
    // consider moving one or two words to the next line at each boundary.
    int greedy[ParagraphPlan::maxLines + 1];
    greedy[0] = 0;
    int lines = 0;
    auto limit = [&](int i) { return i ? advance[ends[i] - 1] + rest : first; };
    auto visible = [&](int j) { return advance[j == words ? end - 1 : ends[j] - 2]; };
    for (int i = 0; i < words;) {
        const int right = limit(i);
        int j = i;
        while (j < words && visible(j + 1) <= right)
            ++j;
        if (j == i || lines == ParagraphPlan::maxLines)
            return false;
        greedy[++lines] = j;
        i = j;
    }

    // Work back from the ragged last line. Only the next row of costs
    // and the selected transitions are needed to reconstruct the paragraph.
    constexpr int choices = 3;
    struct Suffix {
        long long cost;
        int loose;
        int veryLoose;
    };
    constexpr long long impossible = 1LL << 60;
    Suffix rows[2][choices];
    unsigned char path[ParagraphPlan::maxLines][choices];
    int reachable = 1;
    for (int line = lines - 1; line >= 0; --line) {
        auto *current = rows[line & 1];
        const auto *next = rows[(line + 1) & 1];
        // Once the earliest reachable end is too far, starting even
        // earlier cannot fit. Only pass feasible starts to the previous row.
        int count = 0;
        for (int a = 0; a < choices; ++a) {
            const int i = greedy[line] - a;
            if (i <= 0 && (line || a))
                break;
            const int right = limit(i);
            if (line == lines - 1) {
                if (visible(words) > right)
                    break;
                ++count;
                current[a] = {0, 0, 0};
                path[line][a] = 0;
                continue;
            }
            if (visible(greedy[line + 1] - reachable + 1) > right)
                break;
            ++count;
            Suffix best = {impossible, 0, 0};
            for (int b = 0; b < reachable; ++b) {
                const int j = greedy[line + 1] - b;
                if (j <= i)
                    break;
                const int extra = right - visible(j);
                if (extra < 0)
                    continue;
                const int gaps = j - i - 1;
                const int natural = spaces[j - 1] - spaces[i];
                // Avoid exchanging a very loose line for several loose ones.
                const int loose = next[b].loose + (extra > natural);
                const int veryLoose = next[b].veryLoose + (extra > 2 * natural);
                if (best.cost != impossible && (loose > best.loose || veryLoose > best.veryLoose))
                    continue;
                // Cubic badness in eighths of a pixel per gap. The cap keeps
                // even 64 single-word lines below the unreachable sentinel.
                const long long stretch = gaps ? std::min(65535, extra * 8 / gaps) : 65536;
                const auto cost = next[b].cost + stretch * stretch * stretch;
                if (cost < best.cost) {
                    best = {cost, loose, veryLoose};
                    path[line][a] = b;
                }
            }
            current[a] = best;
        }
        reachable = count;
    }
    // A lower cubic cost can still make an individual gap much worse,
    // especially when the greedy layout left a word on a line by itself.
    // Check only changed paragraphs. Use the measured width of spaces so
    // mixed fonts are compared relative to their own natural spacing.
    struct Spread {
        double sum = 0, squares = 0, peak = 0;
        int count = 0, widest = 0;
        void add(int extra, int gaps, int natural) {
            // A lone word leaves a ragged edge, with no adjustable gap.
            if (natural <= 0 || !gaps)
                return;
            const double ratio = double(extra) / natural;
            sum += ratio;
            squares += ratio * ratio;
            peak = std::max(peak, ratio);
            widest = std::max(widest, (extra + gaps - 1) / gaps);
            ++count;
        }
        double variance() const {
            return count ? (squares - sum * sum / count) / count : 0;
        }
    };
    // Keep word indices until we have chosen which layout to emit.
    int choice = 0;
    bool changed = false;
    for (int line = 0; line < lines; ++line) {
        choice = path[line][choice];
        changed |= choice != 0;
        plan.ends[line] = greedy[line + 1] - choice;
    }
    if (changed) {
        auto measure = [&](const int *breaks) {
            Spread spread;
            for (int line = 0, i = 0; line + 1 < lines; ++line) {
                const int j = breaks[line];
                spread.add(limit(i) - visible(j), j - i - 1, spaces[j - 1] - spaces[i]);
                i = j;
            }
            return spread;
        };
        const auto before = measure(greedy + 1);
        const auto after = measure(plan.ends);
        if (after.widest > before.widest || after.peak > before.peak
            || after.variance() >= before.variance())
            changed = false;
    }
    for (int line = 0; line < lines; ++line)
        plan.ends[line] = ends[changed ? plan.ends[line] : greedy[line + 1]];
    return true;
}
} // namespace
