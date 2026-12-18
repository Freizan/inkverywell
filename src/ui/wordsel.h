/* wordsel.h: the words on a page and a selection of them. Books fills
 * page_words from MuPDF with each word's box on the screen, and a finger
 * held on the page picks the word under it. A selection is a run of
 * words, first to last, so a drag can stretch it over a passage, while a
 * dictionary lookup takes one word. Needs ui.h for rect. */
#ifndef WORDSEL_H
#define WORDSEL_H

#define WORDS_MAX 1500
#define WORD_REACH 40 /* how far from a word, in pixels, a finger still picks it */

typedef struct { char text[48]; int line; rect r; } page_word; /* line: the line's number on the page */
typedef struct { page_word w[WORDS_MAX]; int n; } page_words;
typedef struct { int first, last; } selection;

static void words_add(page_words *pw, const char *text, int line, rect r) {
    if (pw->n >= WORDS_MAX) return;
    page_word *w = &pw->w[pw->n++];
    snprintf(w->text, sizeof w->text, "%s", text);
    w->line = line;
    w->r = r;
}

/* The word nearest to (x, y), or -1 when none is within reach. */
static int word_at(const page_words *pw, int x, int y) {
    int best = -1;
    long best_d = (long)WORD_REACH * WORD_REACH;
    for (int i = 0; i < pw->n; i++) {
        rect r = pw->w[i].r;
        long dx = x < r.x ? r.x - x : x >= r.x + r.w ? x - (r.x + r.w - 1) : 0;
        long dy = y < r.y ? r.y - y : y >= r.y + r.h ? y - (r.y + r.h - 1) : 0;
        if (dx * dx + dy * dy <= best_d) { best_d = dx * dx + dy * dy; best = i; }
        if (!best_d) break;
    }
    return best;
}

/* The length of the hyphen at the end of text, or 0: a hyphen-minus, a
 * hyphen (U+2010) or a soft hyphen (U+00AD). */
static int trailing_hyphen(const char *text) {
    size_t n = strlen(text);
    if (n >= 1 && text[n - 1] == '-') return 1;
    if (n >= 3 && !strcmp(text + n - 3, "\xE2\x80\x90")) return 3;
    if (n >= 2 && !strcmp(text + n - 2, "\xC2\xAD")) return 2;
    return 0;
}

/* 1 when word i is the first half of a word hyphenated across lines. */
static int hyphen_break(const page_words *pw, int i) {
    return i + 1 < pw->n && pw->w[i + 1].line != pw->w[i].line && trailing_hyphen(pw->w[i].text);
}

/* Word i alone, or with its other half when it is hyphenated across lines. */
static selection word_selection(const page_words *pw, int i) {
    selection s = {i, i};
    if (hyphen_break(pw, i)) s.last = i + 1;
    else if (i > 0 && hyphen_break(pw, i - 1)) s.first = i - 1;
    return s;
}

/* The text of a selection: its words with a space between them, and a
 * word hyphenated across lines joined up again. */
static void selection_text(const page_words *pw, selection s, char *out, int n) {
    int k = 0;
    out[0] = 0;
    for (int i = s.first; i <= s.last && i < pw->n && k < n - 1; i++) {
        const char *t = pw->w[i].text;
        int len = (int)strlen(t), joined = i < s.last && hyphen_break(pw, i);
        if (joined) len -= trailing_hyphen(t);
        k += snprintf(out + k, n - k, "%.*s%s", len, t, i < s.last && !joined ? " " : "");
    }
}

#endif
