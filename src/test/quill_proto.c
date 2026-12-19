/* Host tests for the inkllm protocol helpers and the sandboxed code runner. */
#include "llm_proto.h"
#include "run_cmd.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_reply_kind(void) {
    const char *payload = NULL;
    assert(llm_reply_kind("READY", &payload) == LLM_LINE_READY);
    assert(llm_reply_kind("READY extra", &payload) == LLM_LINE_READY);
    assert(llm_reply_kind("READYx", &payload) == LLM_LINE_OTHER);
    assert(llm_reply_kind("T hello\\nworld", &payload) == LLM_LINE_TOKEN);
    assert(!strcmp(payload, "hello\\nworld"));
    assert(llm_reply_kind("T ", &payload) == LLM_LINE_TOKEN);
    assert(!strcmp(payload, ""));
    assert(llm_reply_kind("ERR boom", &payload) == LLM_LINE_ERROR);
    assert(!strcmp(payload, "boom"));
    assert(llm_reply_kind("ERR", &payload) == LLM_LINE_ERROR);
    assert(!strcmp(payload, ""));
    assert(llm_reply_kind("END", &payload) == LLM_LINE_END);
    assert(llm_reply_kind("ENDx", &payload) == LLM_LINE_OTHER);
    assert(llm_reply_kind("", &payload) == LLM_LINE_OTHER);
    assert(llm_reply_kind(NULL, &payload) == LLM_LINE_OTHER);
}

static void test_escape(void) {
    const char *in = "a\nb\\c\r\t";
    char esc[64], out[64];
    size_t n = llm_escape(in, strlen(in), esc, sizeof esc);
    assert(!strcmp(esc, "a\\nb\\\\c\r\t"));
    assert(n == strlen(esc));
    assert(llm_unescape(esc, n, out, sizeof out) == 0);
    assert(!strcmp(out, in));
    /* trailing backslash and unknown escapes decode like the wire reader */
    assert(llm_unescape("x\\", 2, out, sizeof out) == 0);
    assert(!strcmp(out, "x\\"));
    assert(llm_unescape("\\q", 2, out, sizeof out) == 0);
    assert(!strcmp(out, "q"));
    /* too small buffer fails cleanly */
    assert(llm_unescape("hello", 5, out, 3) == -1);
    char tiny[4];
    assert(llm_escape("abcdef", 6, tiny, sizeof tiny) == 3);
    assert(!strcmp(tiny, "abc"));
}

static void test_code_extraction(void) {
    char code[256], lang[32];
    const char *multi = "first\n```sh\necho one\necho two\n```\n"
                        "middle\n```PYTHON\nprint(42)\n```\ndone";
    assert(llm_last_code(multi, code, sizeof code, lang, sizeof lang) == 1);
    assert(!strcmp(lang, "python"));
    assert(!strcmp(code, "print(42)\n"));
    assert(llm_is_python(lang, code) == 1);

    const char *truncated = "before\n```python\ndef f():\n    return 1";
    assert(llm_last_code(truncated, code, sizeof code, lang, sizeof lang) == 1);
    assert(!strcmp(lang, "python"));
    assert(!strcmp(code, "def f():\n    return 1"));
    assert(llm_is_python(lang, code) == 1);

    const char *plain = "just prose";
    strcpy(code, "stale");
    assert(llm_last_code(plain, code, sizeof code, lang, sizeof lang) == 0);
    assert(!code[0] && !lang[0]);

    assert(llm_last_code("```\necho hi\n```", code, sizeof code, lang, sizeof lang) == 1);
    assert(!lang[0]);
    assert(!strcmp(code, "echo hi\n"));
    assert(llm_is_python(lang, code) == 0);
    assert(llm_is_python("sh", "print(1)") == 0);
    assert(llm_is_python("bash", "print(1)") == 0);
    assert(llm_is_python("", "import os") == 1);
    assert(llm_is_python("", "echo hi") == 0);

    char small[8];
    assert(llm_last_code("```py\nprint(123456789)\n```", small, sizeof small, lang, sizeof lang) == 1);
    assert(!strcmp(small, "print(1"));
}

static void test_runner(void) {
    char tail[64];
    run_result rr;
    char *ok[] = {(char *)"sh", (char *)"-c", (char *)"printf 'hello'; printf 'err' >&2; exit 3", NULL};
    assert(run_program(ok, 2000, NULL, -1, tail, sizeof tail, &rr) == 0);
    assert(rr.started && !rr.timed_out && !rr.interrupted);
    assert(rr.exit_code == 3);
    assert(strstr(tail, "hello") && strstr(tail, "err"));

    char *sleeper[] = {(char *)"sh", (char *)"-c", (char *)"sleep 10", NULL};
    assert(run_program(sleeper, 200, NULL, -1, tail, sizeof tail, &rr) == 0);
    assert(rr.started && rr.timed_out);
    assert(rr.elapsed_ms < 3000);
    assert(rr.exit_code == 124);

    char *missing[] = {(char *)"definitely-not-a-command-inkwell", NULL};
    assert(run_program(missing, 2000, NULL, -1, tail, sizeof tail, &rr) == 0);
    assert(rr.exit_code == 127);

    char *tailer[] = {(char *)"sh", (char *)"-c", (char *)"printf '0123456789abcdefghijklmnopqrstuvwxyz'", NULL};
    char tiny[8];
    assert(run_program(tailer, 2000, NULL, -1, tiny, sizeof tiny, &rr) == 0);
    assert(!strcmp(tiny, "tuvwxyz"));
}

int main(void) {
    test_reply_kind();
    test_escape();
    test_code_extraction();
    test_runner();
    puts("PASS quill protocol and runner");
    return 0;
}
