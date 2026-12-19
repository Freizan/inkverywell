/* llm_proto.h: the line protocol between Quill and inkllm, shared by the
 * GUI, quill-code and the host tests. Messages escape newlines and
 * backslashes as \n and \\; replies are READY, T <piece>, ERR <message>
 * and END. */
#ifndef LLM_PROTO_H
#define LLM_PROTO_H
#include <ctype.h>
#include <stddef.h>
#include <string.h>

enum llm_line_kind {
    LLM_LINE_OTHER = 0,
    LLM_LINE_READY,
    LLM_LINE_TOKEN,
    LLM_LINE_ERROR,
    LLM_LINE_END,
};

static int llm_reply_kind(const char *line, const char **payload) {
    if (payload) *payload = "";
    if (!line) return LLM_LINE_OTHER;
    if (!strncmp(line, "READY", 5) && (line[5] == 0 || line[5] == ' ')) return LLM_LINE_READY;
    if (!strncmp(line, "T ", 2)) {
        if (payload) *payload = line + 2;
        return LLM_LINE_TOKEN;
    }
    if (!strncmp(line, "ERR", 3) && (line[3] == 0 || line[3] == ' ')) {
        if (payload) *payload = line[3] == ' ' ? line + 4 : line + 3;
        return LLM_LINE_ERROR;
    }
    if (!strncmp(line, "END", 3) && (line[3] == 0 || line[3] == ' ')) return LLM_LINE_END;
    return LLM_LINE_OTHER;
}

/* Escapes len bytes of in into out. Returns bytes written (excluding NUL). */
static size_t llm_escape(const char *in, size_t len, char *out, size_t outn) {
    size_t o = 0;
    if (!outn) return 0;
    for (size_t i = 0; i < len; i++) {
        if (in[i] == '\n' || in[i] == '\\') {
            if (o + 2 >= outn) break;
            out[o++] = '\\';
            out[o++] = in[i] == '\n' ? 'n' : '\\';
        } else {
            if (o + 1 >= outn) break;
            out[o++] = in[i];
        }
    }
    out[o] = 0;
    return o;
}

/* Unescapes len bytes into out. Returns 0, or -1 if out is too small. */
static int llm_unescape(const char *in, size_t len, char *out, size_t outn) {
    size_t o = 0;
    if (!out || !outn) return -1;
    for (size_t i = 0; i < len; i++) {
        char c = in[i];
        if (c == '\\' && i + 1 < len) {
            i++;
            c = in[i] == 'n' ? '\n' : in[i];
        }
        if (o + 1 >= outn) {
            out[o] = 0;
            return -1;
        }
        out[o++] = c;
    }
    out[o] = 0;
    return 0;
}

/* The last fenced code block in answer, even when the closing fence is
 * missing. Returns 1 when one was found, filling code and language. */
static int llm_last_code(const char *answer, char *code, size_t coden, char *lang, size_t langn) {
    const char *p = answer ? answer : "", *best = 0;
    if (code && coden) code[0] = 0;
    if (lang && langn) lang[0] = 0;
    while ((p = strstr(p, "```"))) {
        const char *body = strchr(p, '\n');
        if (!body) break;
        const char *end = strstr(body + 1, "```");
        best = p;
        p = end ? end + 3 : body + strlen(body);
    }
    if (!best) return 0;
    size_t k = 0;
    for (const char *q = best + 3; *q && *q != '\n' && k + 1 < langn; q++)
        lang[k++] = (char)tolower((unsigned char)*q);
    if (lang && langn) lang[k] = 0;
    const char *body = strchr(best, '\n') + 1;
    const char *end = strstr(body, "```");
    size_t len = end ? (size_t)(end - body) : strlen(body);
    if (code && coden) {
        if (len >= coden) len = coden - 1;
        memcpy(code, body, len);
        code[len] = 0;
    }
    return 1;
}

static int llm_is_python(const char *lang, const char *code) {
    lang = lang ? lang : "";
    code = code ? code : "";
    if (strstr(lang, "py")) return 1;
    if (strstr(lang, "sh") || strstr(lang, "bash")) return 0;
    return strstr(code, "print(") || strstr(code, "def ") || strstr(code, "import ") ? 1 : 0;
}

#endif
