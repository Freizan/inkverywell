/* lookup.h: the dictionary card in Books. It lies over the top or the
 * bottom of the page and shows the word, the dictionary and the entry.
 * More shows the rest of a long entry and then the next dictionary's,
 * Look up asks for a word to type, and a tap beside the card closes it.
 * With no dictionary yet, Download fetches WordNet over Wi-Fi.
 * Needs ui.h and stardict.h. */
#ifndef LOOKUP_H
#define LOOKUP_H

#define CARD_PX 30
#define CARD_LINE_H 42
#define CARD_LINES_MAX 800
enum { CARD_CLOSED, CARD_TYPE };

/* WordNet 1.7 as StarDict (10 MB, from KOReader's list of dictionaries),
 * checked against its SHA-256 before it is unpacked. */
#define WORDNET_URL "https://gitlab.com/avsej/dicts-stardict-form-xdxf/raw/d636cc5e8d4a47e22ac7466f4af6d435a8a3f650/001/stardict-comn_dictd03_wn-2.4.2.tar.gz"
#define WORDNET_SHA256 "f7570f98c18214d73210f67aba9b3daa1555ef74a10c02b42c2286a24292140c"
#define DOWNLOAD_DIR "/mnt/us/documents/dictionaries"

/* Downloads WordNet into DOWNLOAD_DIR and unpacks it. 0 when it worked. */
static int dict_download(void) {
    static const char script[] =
        "mkdir -p " DOWNLOAD_DIR " && cd " DOWNLOAD_DIR " && "
        "curl -sfL --max-time 600 -o wordnet.tar.gz.part '" WORDNET_URL "' && "
        "echo '" WORDNET_SHA256 "  wordnet.tar.gz.part' | sha256sum -c - && "
        "tar -xzf wordnet.tar.gz.part; s=$?; rm -f wordnet.tar.gz.part; exit $s";
    pid_t pid = fork();
    if (pid == 0) {
        int null = open("/dev/null", O_WRONLY);
        dup2(null, 1);
        dup2(null, 2);
        execl("/bin/sh", "sh", "-c", script, (char *)0);
        _exit(127);
    }
    int st = 0;
    if (pid < 0 || waitpid(pid, &st, 0) != pid) return -1;
    return WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 0 : -1;
}

typedef struct { const char *start; int len; } card_line;
static card_line card_lines[CARD_LINES_MAX];
static int card_nlines;

static void card_add_line(const char *line, int n, void *ctx) {
    (void)ctx;
    if (card_nlines < CARD_LINES_MAX) card_lines[card_nlines++] = (card_line){line, n};
}

/* Shows the entries for word in a card at the top or bottom of the page,
 * which is view_h high, and waits. whole refreshes the whole screen with
 * the card, for when the page under it is not on the screen yet. Returns
 * CARD_TYPE when Look up is tapped, CARD_CLOSED when the card is closed;
 * the caller draws the page again. */
static int lookup_card(const char *word, int at_top, int view_h, int whole) {
    definition defs[DICT_MAX];
    char title[WORD_MAX * 2], line[400];
    int ndefs = dict_lookup(word, defs, DICT_MAX), shown = 0, top = 0;
    int h = view_h * 45 / 100, x = 24, w = W - 48, y = at_top ? 24 : view_h - h - 24;
    const rect card = {x, y, w + 8, h + 10}; /* with its shadow */
    const rect type_b = {x + 30, y + h - 110, 240, 84}, more_b = {x + w - 270, y + h - 110, 240, 84};
    int body_y = y + 124, per = (type_b.y - 12 - body_y) / CARD_LINE_H, more = 0, downloading = 0;
    const char *none = dicts_load() ? tr("This word is not in your dictionaries.", "Ce mot n'est pas dans vos dictionnaires.")
                                    : tr("No dictionaries yet. Tap Download for WordNet, an English dictionary (10 MB, over "
                                      "Wi-Fi), or copy a StarDict dictionary (its .ifo, .idx and .dict or .dict.dz files) "
                                      "into a dictionaries folder in documents.",
                                      "Aucun dictionnaire. Touchez T\xC3\xA9l\xC3\xA9" "charger pour WordNet, un dictionnaire anglais (10 Mo, via "
                                      "Wi-Fi), ou copiez un dictionnaire StarDict (ses fichiers .ifo, .idx et .dict ou .dict.dz) "
                                      "dans un dossier dictionaries dans documents.");
    for (int layout = 1;; ) {
        if (layout) {
            card_nlines = 0;
            text_wrap(&f_ui, CARD_PX, ndefs ? defs[shown].text : none, w - 72, card_add_line, 0);
            layout = 0;
        }
        int can_download = !dicts_load() && !downloading;
        more = top + per < card_nlines || ndefs > 1 || can_download;
        rrect_fill(x + 8, y + 10, w, h, 28, 0x80);
        rrect_fill(x, y, w, h, 28, WHITE);
        rrect_line(x + 2, y + 2, w - 4, h - 4, 26, 4, BLACK);
        const char *dict = ndefs ? defs[shown].dict : "";
        int dict_w = dict[0] ? text_width(&f_ui, 26, dict) + 30 : 0;
        if (dict_w > w / 2) dict_w = w / 2;
        if (ndefs) snprintf(line, sizeof line, "%s", defs[shown].head);
        else dict_clean_word(word, line, sizeof line);
        text_fit(&f_ui_bold, 44, line, w - 72 - dict_w, title, sizeof title);
        text(&f_ui_bold, 44, x + 36, y + 34, title, BLACK);
        text_fit(&f_ui, 26, dict, dict_w - 30, line, sizeof line);
        text_right(&f_ui, 26, x + w - 36, y + 48, line, 0x50);
        fill(x + 36, y + 104, w - 72, 2, 0xB0);
        for (int i = 0; i < per && top + i < card_nlines; i++) {
            snprintf(line, sizeof line, "%.*s", card_lines[top + i].len, card_lines[top + i].start);
            text(&f_ui, CARD_PX, x + 36, body_y + i * CARD_LINE_H, line, BLACK);
        }
        pill(type_b, tr("Look up", "Rechercher"), 0);
        if (more) pill(more_b, can_download ? tr("Download", "T\xC3\xA9l\xC3\xA9" "charger") : tr("More", "Plus"), 0);
        if (whole) refresh(0, 0, W, H, WF_GC16, 0, 0);
        else refresh(card.x, card.y, card.w, card.h, WF_GC16, 0, 0);
        whole = 0;
        if (downloading) { /* the card says so while it runs */
            int failed = dict_download();
            dicts_forget();
            ndefs = dict_lookup(word, defs, DICT_MAX);
            none = failed ? tr("The download failed. Is Wi-Fi on?", "Le t\xC3\xA9l\xC3\xA9" "chargement a \xC3\xA9" "chou\xC3\xA9. Le Wi-Fi est-il activ\xC3\xA9 ?") : tr("This word is not in your dictionaries.", "Ce mot n'est pas dans vos dictionnaires.");
            downloading = 0;
            layout = 1;
            continue;
        }
        for (int redraw = 0; !redraw;) {
            event e = input_wait(-1);
            if (e.type == EV_POWER) { sleep_now(); continue; }
            if (e.type == EV_DOWN) {
                if (hit(type_b, e.x, e.y)) press_on(type_b);
                else if (more && hit(more_b, e.x, e.y)) press_on(more_b);
                continue;
            }
            if (e.type != EV_TAP) continue;
            if (hit(type_b, e.x, e.y) || !hit(card, e.x, e.y)) {
                press_forget();
                definitions_free(defs, ndefs);
                return hit(type_b, e.x, e.y) ? CARD_TYPE : CARD_CLOSED;
            }
            if (more && hit(more_b, e.x, e.y)) {
                press_forget();
                if (can_download) { none = tr("Downloading WordNet (10 MB)...", "T\xC3\xA9l\xC3\xA9" "chargement de WordNet (10 Mo)..."); downloading = 1; top = 0; layout = 1; }
                else if (top + per < card_nlines) top += per;
                else { shown = (shown + 1) % (ndefs ? ndefs : 1); top = 0; layout = 1; }
                redraw = 1;
            } else {
                press_off();
            }
        }
    }
}

#endif
