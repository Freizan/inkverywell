/* Host test for mupdf_client.h using a stub mutool: commands, error
 * answers, crash recovery with replay, and clean shutdown. */
#define _GNU_SOURCE
#include "../ui/mupdf_client.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    helper_start();
    assert(rin >= 0 && rout >= 0 && rpid > 0);
    char r[256];
    assert(ask(r, sizeof r, "open\t%s\t400\t600\t30", "book.epub") == 1);
    assert(!strncmp(r, "ok\t3\t1\tBook\tAuthor", 20));
    assert(ask(r, sizeof r, "layout\t400\t600\t32") == 1);
    assert(!strcmp(r, "ok\t4"));
    assert(ask(r, sizeof r, "bounds\t1") == 1);
    assert(!strcmp(r, "ok\t100\t200"));
    assert(ask(r, sizeof r, "text\t1") == 1);
    assert(!strcmp(r, "ok\tsome words"));
    assert(ask(r, sizeof r, "unknown\t") == 0);
    assert(!strncmp(r, "err", 3));
    /* The stub exits on this command: ask reports failure and restarts it;
     * the next command still works on the fresh helper. */
    assert(ask(r, sizeof r, "die\t") == 0);
    assert(ask(r, sizeof r, "text\t0") == 1);
    assert(!strcmp(r, "ok\tsome words"));
    helper_stop();
    assert(rin == -1 && rout == -1 && rpid == 0);
    puts("PASS mupdf client");
    return 0;
}
