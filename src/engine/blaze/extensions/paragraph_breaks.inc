// Included from lvtextfm.cpp after LVFormatter is defined.
// Plan only constant-width justified prose. No formatter state changes until
// the whole plan succeeds, so an emergency wrap can use the normal path.
namespace {
struct ParagraphPlan {
    static constexpr int maxLines = 64;
    static constexpr int maxWords = 256;
    int ends[maxLines];
    short tightenFrom[maxLines] = {};
};

// The word index counts consumed spaces. A dictionary break ends partway
// through the next word. Its mark occupies space on the preceding line only.
struct LineEnd {
    int word;
    int offset; // Exclusive source end, or -1 for a missing choice.
    int mark;   // Width of the hyphen, or -1 for a whole word.
    bool split() const { return mark >= 0; }
};

struct Spread {
    double sum = 0, squares = 0, peak = 0;
    int count = 0, widest = 0;
    int loose = 0, veryLoose = 0, hyphens = 0, adjacent = 0, singles = 0;
    void add(int extra, int gaps, int natural) {
        // A lone word leaves a ragged edge, with no adjustable gap.
        if (natural <= 0 || !gaps) {
            ++singles;
            return;
        }
        const double ratio = double(extra) / natural;
        loose += extra > natural;
        veryLoose += extra > 2 * natural;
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

// Try a small amount of compression only when the ordinary plan left a
// loose line. Merge the dictionary points with the measured word ends once.
// A candidate can use at most one pixel from each space at least 4 px wide.
template<typename Boundary>
static bool tightenParagraph(LVFormatter *fmt, ParagraphPlan &plan, int lines, int first, int rest,
                             const int *ends, const int *spaces, int words, Boundary boundary,
                             int choices, bool changed)
{
    // Scale the per-line allowance with the opening font. The one-pixel
    // limit on any individual space stays the same at every size.
    const int font = static_cast<LVFont *>(fmt->m_srcs[0]->t.font)->getSize();
    const int budget = std::max(3, std::min(6, (3 * font + 16) / 32));
    const int *advance = fmt->m_advance;
    LineEnd points[ParagraphPlan::maxWords + ParagraphPlan::maxLines + 1];
    points[0] = {0, 0, -1};
    int last = 0, word = 0;
    int capacity[ParagraphPlan::maxWords + 1];
    capacity[0] = 0;
    auto appendWords = [&](int through) {
        while (word < through) {
            ++word;
            points[++last] = {word, ends[word], -1};
            if (word < words)
                capacity[word] = capacity[word - 1] + (spaces[word] - spaces[word - 1] >= 4);
        }
    };
    for (int line = 1; line < lines; ++line) {
        for (int k = 0; k < choices; ++k) {
            const auto stop = boundary(line, k);
            if (stop.offset < 0)
                break;
            if (stop.split()) {
                appendWords(stop.word);
                points[++last] = stop;
                break;
            }
        }
    }
    appendWords(words);
    using Route = int[ParagraphPlan::maxLines + 1];
    Route current;
    current[0] = 0;
    int pos = 0;
    for (int line = 1; line < lines; ++line) {
        const int offset = boundary(line, changed ? plan.ends[line - 1] : 0).offset;
        while (pos < last && points[pos].offset < offset)
            ++pos;
        if (pos == last || points[pos].offset != offset)
            return false;
        current[line] = pos;
    }
    current[lines] = last;

    auto unused = [&](int a, int b) {
        const auto start = points[a], stop = points[b];
        const int right = a ? advance[start.offset - 1] + rest : first;
        const int occupied = b == last ? advance[fmt->m_length - 1]
                : stop.split() ? advance[stop.offset - 1] + stop.mark : advance[stop.offset - 2];
        return right - occupied;
    };
    auto gapsBefore = [&](int b) { return points[b].word - !points[b].split(); };
    auto cost = [&](int extra, int gaps, bool final) {
        if (final && extra >= 0)
            return 0.;
        const double stretch = gaps ? double(extra < 0 ? -2 * extra : extra) / gaps : 2000.;
        return stretch * stretch * stretch;
    };
    struct Score : Spread {
        double cost = 0, adjustment = 0;
        int jumps = 0;
        bool penultimate = false;
        bool shortTail = false, tinyTail = false;
    };
    auto measure = [&](const Route &route, int count) {
        Score score;
        int previous = -1;
        for (int line = 1; line <= count; ++line) {
            const int a = route[line - 1], b = route[line];
            const int start = points[a].word, end = gapsBefore(b);
            const int extra = unused(a, b);
            score.cost += cost(extra, end - start, b == last);
            const int natural = spaces[end] - spaces[start];
            const double ratio = natural > 0 ? double(extra) / natural : 0.;
            // Only unused space on a ragged final line is free.
            if (b != last || extra < 0)
                score.adjustment += std::abs(ratio);
            if (b == last) {
                score.penultimate = points[a].split();
                score.shortTail = start == end;
                score.tinyTail = extra > rest * 0.88;
            } else {
                score.add(extra, end - start, natural);
                score.hyphens += points[b].split();
                score.adjacent += points[a].split() && points[b].split();
                if (natural <= 0) {
                    previous = -1;
                    continue;
                }
                // With a quarter-space shrink limit, the tightest spacing
                // class cannot occur. Only a jump from normal to very loose
                // (or back) skips a class.
                const int fit = ratio <= 0.5 ? 0 : ratio <= 1 ? 1 : 2;
                score.jumps += previous >= 0 && std::abs(fit - previous) > 1;
                previous = fit;
            }
        }
        return score;
    };
    const Score original = measure(current, lines);
    Score best = original;
    if (!best.loose)
        return false;

    // Each prefix group is sorted. Once a cost cannot enter the best four,
    // the rest of that group cannot either. All four share one width check.
    constexpr int ranks = 4;
    constexpr int slots = 7; // Six nearby breaks and the paragraph end.
    struct Prefix {
        int end;
        int size;
        double cost[ranks];
    };
    Prefix rows[2][slots];
    rows[0][0] = {0, 1, {0}};
    struct Step {
        short end;
        unsigned char parent[ranks]; // Encodes the previous slot and rank.
    };
    Step path[ParagraphPlan::maxLines + 1][slots];
    int finalSlot[2] = {-1, -1};
    Route winner;
    int winningLines = 0, reachable = 1;
    for (int line = 1; line <= lines; ++line) {
        const auto *prev = rows[(line - 1) & 1];
        auto *next = rows[line & 1];
        int count = 0;
        auto visit = [&](int b) {
            const int end = gapsBefore(b);
            auto &group = next[count];
            auto &step = path[line][count];
            group.size = 0;
            for (int i = 0; i < reachable; ++i) {
                const int a = prev[i].end, start = points[a].word;
                if (a >= b || (points[b].split() && start == end))
                    continue;
                const int extra = unused(a, b);
                if (extra < -budget || extra < capacity[start] - capacity[end])
                    continue;
                const double edge = cost(extra, end - start, b == last);
                for (int rank = 0; rank < prev[i].size; ++rank) {
                    const double total = prev[i].cost[rank] + edge;
                    if (group.size == ranks && total >= group.cost[ranks - 1])
                        break;
                    int at = group.size;
                    while (at && total < group.cost[at - 1]) {
                        if (at < ranks) {
                            group.cost[at] = group.cost[at - 1];
                            step.parent[at] = step.parent[at - 1];
                        }
                        --at;
                    }
                    group.cost[at] = total;
                    step.parent[at] = i * ranks + rank;
                    if (group.size < ranks)
                        ++group.size;
                }
            }
            if (group.size) {
                group.end = step.end = b;
                ++count;
            }
        };
        if (line < lines) {
            for (int b = std::max(1, current[line] - 2);
                 b <= std::min(last - 1, current[line] + 3); ++b)
                visit(b);
        }
        if (line >= lines - 1) {
            visit(last);
            if (count && next[count - 1].end == last)
                finalSlot[lines - line] = count - 1;
        }
        reachable = count;
    }
    // Prefer a plan that improves spacing without adding abrupt transitions.
    // Keep a penalized alternative only if neither length yields such a plan.
    // Charge each extra jump like stretching a line by one natural space per gap.
    const double meanGap = double(spaces[words - 1]) / (words - 1);
    const double jumpCost = meanGap * meanGap * meanGap;
    double fallbackCost = original.cost;
    bool guarded = false;
    for (int n = lines; n >= lines - 1; --n) {
        const int slot = finalSlot[lines - n];
        if (slot < 0)
            continue;
        const auto &lastGroup = rows[n & 1][slot];
        for (int rank = 0; rank < lastGroup.size; ++rank) {
            if (lastGroup.cost[rank] >= best.cost - 1e-8)
                break;
            Route candidate;
            int parent = slot * ranks + rank;
            for (int i = n; i > 0; --i) {
                const auto &step = path[i][parent / ranks];
                candidate[i] = step.end;
                parent = step.parent[parent % ranks];
            }
            candidate[0] = 0;
            const auto score = measure(candidate, n);
            // The score chooses which paths to inspect. These checks compare
            // each complete paragraph to the original, including the tail.
            if (score.adjustment > original.adjustment + 1e-8
                || score.penultimate > original.penultimate || score.hyphens > original.hyphens)
                continue;
            if (score.loose > best.loose || score.veryLoose > best.veryLoose
                || (score.loose == best.loose && score.veryLoose == best.veryLoose)
                || score.peak > best.peak || score.widest > best.widest
                || score.variance() >= best.variance() - 1e-10 || score.singles > best.singles
                || score.adjacent > best.adjacent || score.hyphens > best.hyphens
                        + std::max(best.loose - score.loose, best.veryLoose - score.veryLoose)
                || score.shortTail > best.shortTail || score.tinyTail > best.tinyTail)
                continue;
            if (score.jumps > original.jumps) {
                const double total = score.cost + jumpCost * (score.jumps - original.jumps);
                if (guarded || total >= fallbackCost - 1e-8)
                    continue;
                // Keep the original bounds while looking for a guarded
                // winner. A later rank can beat this path after penalties.
                fallbackCost = total;
            } else {
                best = score;
                guarded = true;
            }
            winningLines = n;
            std::copy_n(candidate, n + 1, winner);
            if (guarded)
                break;
        }
    }
    if (!winningLines)
        return false;
    for (int i = 0; i < winningLines; ++i) {
        const int a = winner[i], b = winner[i + 1];
        const auto stop = points[b];
        plan.ends[i] = stop.offset;
        if (stop.split())
            fmt->m_flags[stop.offset - 1] |= LCHAR_ALLOW_HYPH_WRAP_AFTER;
        // Match the formatter's distribution of a small deficit across
        // equal capacities. Only the last eligible gaps lose a pixel.
        int need = -unused(a, b);
        for (int j = gapsBefore(b); need > 0 && j > points[a].word; --j) {
            if (capacity[j] != capacity[j - 1]) {
                plan.tightenFrom[i] = ends[j];
                --need;
            }
        }
    }
    return true;
}

template<bool hyphenate, typename Boundary>
static bool chooseParagraph(LVFormatter *fmt, ParagraphPlan &plan, int lines, int first, int rest,
                            const int *ends, const int *spaces, int words, Boundary boundary)
{
    const int *advance = fmt->m_advance;
    auto limit = [&](LineEnd a) { return a.offset ? advance[a.offset - 1] + rest : first; };
    auto visible = [&](LineEnd b) {
        return b.split() ? advance[b.offset - 1] + b.mark : advance[b.offset - 2];
    };
    auto gapsBefore = [](LineEnd b) { return b.word - !b.split(); };
    // Work back from the ragged last line. Keep one continuation for each
    // possible start, rejecting increases in either count of loose lines.
    struct Suffix {
        long long cost;
        int loose;
        int veryLoose;
    };
    constexpr long long impossible = 1LL << 60;
    constexpr int choices = hyphenate ? 4 : 3;
    Suffix rows[2][choices];
    unsigned char path[ParagraphPlan::maxLines][choices];
    int reachable = 1;
    for (int line = lines - 1; line >= 0; --line) {
        auto *current = rows[line & 1];
        const auto *next = rows[(line + 1) & 1];
        int count = 0;
        for (int a = 0; a < choices; ++a) {
            const auto start = boundary(line, a);
            if (start.offset < 0)
                break;
            const int right = limit(start);
            if (line == lines - 1) {
                if (advance[fmt->m_length - 1] > right)
                    break;
                current[a] = {0, 0, 0};
                path[line][a] = 0;
                ++count;
                continue;
            }
            Suffix best = {impossible, 0, 0};
            for (int b = 0; b < reachable; ++b) {
                const auto stop = boundary(line + 1, b);
                if (stop.offset <= start.offset)
                    break;
                const int extra = right - visible(stop);
                if (extra < 0)
                    continue;
                const int gaps = gapsBefore(stop) - start.word;
                const int natural = spaces[gapsBefore(stop)] - spaces[start.word];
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
            // Earlier starts have even less room for the remaining text.
            if (best.cost == impossible)
                break;
            current[a] = best;
            ++count;
        }
        if (!count)
            return false;
        reachable = count;
    }
    // A lower cubic cost can still make an individual gap much worse,
    // especially when the greedy layout left a word on a line by itself.
    // Check only changed paragraphs. Use the measured width of spaces so
    // mixed fonts are compared relative to their own natural spacing.
    int choice = 0;
    bool changed = false;
    for (int line = 0; line + 1 < lines; ++line) {
        choice = path[line][choice];
        changed |= choice != 0;
        plan.ends[line] = choice;
    }
    bool loose = rows[0][0].loose != 0;
    if (changed) {
        auto measure = [&](bool proposed) {
            Spread spread;
            auto start = boundary(0, 0);
            for (int line = 0; line + 1 < lines; ++line) {
                const auto stop = boundary(line + 1, proposed ? plan.ends[line] : 0);
                const int n = gapsBefore(stop);
                spread.add(limit(start) - visible(stop), n - start.word,
                           spaces[n] - spaces[start.word]);
                spread.hyphens += stop.split();
                spread.adjacent += start.split() && stop.split();
                start = stop;
            }
            return spread;
        };
        const auto before = measure(false);
        const auto after = measure(true);
        // Each extra hyphen must eliminate a loose or very loose line.
        // Use the larger reduction so a line cannot earn two hyphens.
        const int saved = std::max(before.loose - after.loose, before.veryLoose - after.veryLoose);
        if (after.widest > before.widest || after.peak > before.peak
            || after.variance() >= before.variance())
            changed = false;
        if (hyphenate && (after.singles > before.singles || after.adjacent > before.adjacent
                             || after.loose > before.loose || after.veryLoose > before.veryLoose
                             || after.hyphens > before.hyphens + saved))
            changed = false;
        loose = (changed ? after : before).loose != 0;
    }
    if (loose
        && tightenParagraph(fmt, plan, lines, first, rest, ends, spaces, words, boundary,
                            choices, changed))
        return true;
    for (int line = 0; line + 1 < lines; ++line) {
        const auto stop = boundary(line + 1, changed ? plan.ends[line] : 0);
        plan.ends[line] = stop.offset;
        if (stop.split())
            fmt->m_flags[stop.offset - 1] |= LCHAR_ALLOW_HYPH_WRAP_AFTER;
    }
    plan.ends[lines - 1] = fmt->m_length;
    return true;
}

// Ask the ordinary formatter about the word straddling a boundary. Reuse
// its language, dictionary exceptions, minimum fragments and spacing threshold.
// It leaves exactly one flag on success. Defer that flag until the plan wins.
static bool splitWord(LVFormatter *fmt, int start, int left, int right, int limit, int width,
                      LineEnd &point)
{
    if (right - left < MIN_WORD_LEN_TO_HYPHENATE || fmt->m_advance[left] > limit)
        return true;
    // A word crossing a style boundary may change language, permission or
    // hyphen width within the word. Leave it to the ordinary formatter.
    auto *source = fmt->m_srcs[left];
    if (source != fmt->m_srcs[right - 1])
        return false;
    if (!(source->flags & LTEXT_HYPHENATE))
        return true;
    const int unused = limit - fmt->m_advance[left - 1];
    const int percent = unused * 100 / width;
    if (percent <= fmt->m_pbuffer->unused_space_threshold_percent)
        return true;
    int pos = left;
    while (pos + 1 < right && fmt->m_advance[pos + 1] <= limit)
        ++pos;
    int split = -1;
    tryHyphenBreak(fmt, start, pos, left - 1, -1, 0, 0, limit, 0, percent, split);
    if (split < 0)
        return true;
    fmt->m_flags[split] &= ~LCHAR_ALLOW_HYPH_WRAP_AFTER;
    // Splitting a ligature would require remeasuring both fragments.
    if (split < left || split + 1 >= right || (fmt->m_flags[split + 1] & LCHAR_IS_CLUSTER_TAIL))
        return false;
    point.offset = split + 1;
    point.mark = source->lang_cfg->hideHyphenationMark() ? 0
            : static_cast<LVFont *>(source->t.font)->getHyphenWidth();
    return true;
}

static bool planHyphenated(LVFormatter *fmt, ParagraphPlan &plan, int first, int rest,
                           const int *ends, const int *spaces, int words, int end)
{
    const int *advance = fmt->m_advance;
    const int width = fmt->getCurrentLineWidth();
    // At most one dictionary alternative among three whole-word ends.
    // The first choice always reproduces normal hyphenating line breaking.
    struct Row {
        int whole;
        LineEnd point;
    };
    Row rows[ParagraphPlan::maxLines + 1];
    rows[0] = {0, {0, 0, -1}};
    int lines = 0;
    auto wordEnd = [&](int j) { return j == words ? end : ends[j] - 1; };
    int word = 0, start = 0;
    for (;;) {
        if (lines == ParagraphPlan::maxLines)
            return false;
        const int right = start ? advance[start - 1] + rest : first;
        const int previous = word;
        while (word < words && advance[wordEnd(word + 1) - 1] <= right)
            ++word;
        if (word == previous)
            return false;
        ++lines;
        if (word == words)
            break;
        Row &row = rows[lines];
        row.whole = word;
        row.point = {word, 0, -1};
        if (!splitWord(fmt, start, ends[word], wordEnd(word + 1), right, width, row.point))
            return false;
        if (row.point.split()) {
            start = row.point.offset;
            continue;
        }
        // If the previous line gives back a word, this line may need to
        // split its last complete word. Keep the whole word as choice zero.
        if (word > previous + 1) {
            row.point.word = word - 1;
            if (!splitWord(fmt, start, ends[word - 1], wordEnd(word), right, width, row.point))
                return false;
        }
        start = ends[word];
    }
    auto boundary = [&](int line, int index) -> LineEnd {
        const auto &row = rows[line];
        if (row.point.split()) {
            const int at = row.whole - row.point.word;
            if (index == at)
                return row.point;
            index -= index > at;
        }
        const int j = row.whole - index;
        return {j, index < 3 && (j > 0 || (!line && !index)) ? ends[j] : -1, -1};
    };
    return chooseParagraph<true>(fmt, plan, lines, first, rest, ends, spaces, words, boundary);
}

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
    bool hyphenate = false;
    for (int i = 0; i < fragments; ++i) {
        hyphenate |= (para[i].flags & LTEXT_HYPHENATE) != 0;
        if (para[i].letter_spacing < 0
            || (para[i].flags & (LTEXT_FLAG_NOWRAP | LTEXT_FLAG_PREFORMATTED
                                 | LTEXT_LOCKED_SPACING | LTEXT_SRC_IS_OBJECT | LTEXT_IS_FIRST_LINE_CLONE)))
            return false;
    }

    // Only isolated, breakable spaces. An end includes its space for source
    // positions, but the space never contributes to the visible line width.
    constexpr int maxWords = ParagraphPlan::maxWords;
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
    if (hyphenate)
        return planHyphenated(fmt, plan, first, rest, ends, spaces, words, end);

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

    auto boundary = [&](int line, int index) -> LineEnd {
        const int j = greedy[line] - index;
        return {j, j > 0 || (!line && !index) ? ends[j] : -1, -1};
    };
    return chooseParagraph<false>(fmt, plan, lines, first, rest, ends, spaces, words, boundary);
}
} // namespace
