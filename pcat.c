/*
 * pcat - a `cat` clone that colorizes Pascal and Markdown on stdout.
 *
 * Build:   cc -O2 -Wall -Wextra -o pcat pcat.c
 * Usage:   pcat [OPTIONS] [FILE...]
 *
 * Language is auto-detected from the file extension:
 *   Pascal   : .pas .pp .inc .lpr .dpr .p
 *   Markdown : .md .markdown .mdown .mkd
 * Everything else (and stdin) is copied verbatim unless -l/-p/-m is given.
 * Pascal code inside ```pascal fences in Markdown is highlighted too.
 */
#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>
#include <unistd.h>

#define VERSION "1.0"

/* ---------- colors (plain 16-color ANSI, works everywhere) ---------- */
#define C_KEYWORD   "\033[1;34m"
#define C_TYPE      "\033[36m"
#define C_STRING    "\033[32m"
#define C_NUMBER    "\033[33m"
#define C_COMMENT   "\033[3;90m"
#define C_DIRECTIVE "\033[35m"
#define C_OPERATOR  "\033[31m"
#define C_BUILTIN   "\033[94m"
#define C_CONST     "\033[95m"
#define C_LINENO    "\033[90m"

#define C_CODE      "\033[33m"
#define C_FENCE     "\033[90m"
#define C_QUOTE     "\033[3;37m"
#define C_HR        "\033[90m"
#define C_LISTMARK  "\033[1;31m"
#define C_LINK      "\033[4;34m"
#define C_URL       "\033[90m"

static const char *const HEADER_COLORS[6] = {
    "\033[1;31m", "\033[1;33m", "\033[1;32m",
    "\033[1;36m", "\033[1;34m", "\033[1;35m"
};

static int use_color;

static void sgr(const char *code) { if (use_color && code && *code) fputs(code, stdout); }
static void rst(void)             { if (use_color) fputs("\033[0m", stdout); }
static void out(const char *s, size_t n) { if (n) fwrite(s, 1, n, stdout); }
static void span(const char *color, const char *s, size_t n)
{
    if (!n) return;
    sgr(color); out(s, n); rst();
}
/* end a styled span and go back to the surrounding base style */
static void reapply(const char *base) { rst(); sgr(base); }

/* ---------- Pascal word lists (matched case-insensitively) ---------- */
static const char *const PAS_KEYWORDS[] = {
    "absolute","abstract","and","array","as","asm","begin","case","class",
    "const","constructor","default","destructor","div","do","downto","else",
    "end","except","exports","external","file","finalization","finally","for",
    "forward","function","goto","if","implementation","in","inherited",
    "initialization","inline","interface","is","label","library","mod",
    "not","object","of","on","operator","or","out","overload","override",
    "packed","private","procedure","program","property","protected","public",
    "published","raise","record","repeat","resourcestring","set","shl","shr",
    "then","threadvar","to","try","type","unit","until","uses","var",
    "virtual","while","with","xor", NULL
};
static const char *const PAS_TYPES[] = {
    "ansichar","ansistring","boolean","byte","bytebool","cardinal","char",
    "comp","currency","double","extended","int64","integer","longbool",
    "longint","longword","pchar","pointer","qword","real","shortint",
    "shortstring","single","smallint","string","text","unicodestring",
    "variant","widechar","widestring","word","tobject", NULL
};
static const char *const PAS_CONSTS[] = { "true","false","nil","maxint", NULL };
static const char *const PAS_BUILTINS[] = {
    "abs","append","assign","chr","close","concat","copy","dec","delete",
    "dispose","eof","eoln","exit","freemem","getmem","halt","high","inc",
    "insert","length","low","new","odd","ord","pos","pred","random",
    "randomize","read","readln","reset","rewrite","round","setlength","sizeof",
    "sqr","sqrt","str","succ","trunc","upcase","val","write","writeln", NULL
};

static int in_list(const char *const *list, const char *w)
{
    for (; *list; list++)
        if (strcmp(*list, w) == 0) return 1;
    return 0;
}

/* ---------- Pascal highlighter (line based, comment state carried) ---------- */
enum { PM_NONE, PM_BRACE, PM_PAREN };

typedef struct {
    int mode;       /* inside { } or (* *) comment across lines */
    int directive;  /* that comment is a compiler directive {$...} */
} PasState;

static int is_op(char c) { return c && strchr(":=+-*/<>@^", c) != NULL; }

/* find end of a block comment starting the scan at `from`; closes state if found */
static size_t comment_end(PasState *st, const char *s, size_t n, size_t from)
{
    size_t j = from;
    if (st->mode == PM_BRACE) {
        while (j < n && s[j] != '}') j++;
        if (j < n) { j++; st->mode = PM_NONE; }
    } else {
        while (j < n) {
            if (s[j] == '*' && j + 1 < n && s[j + 1] == ')') {
                j += 2; st->mode = PM_NONE; break;
            }
            j++;
        }
    }
    return j;
}

static void pascal_line(PasState *st, const char *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        size_t end;
        unsigned char c = (unsigned char)s[i];

        /* continuation of a multi-line comment */
        if (st->mode != PM_NONE) {
            end = comment_end(st, s, n, i);
            span(st->directive ? C_DIRECTIVE : C_COMMENT, s + i, end - i);
            i = end;
            continue;
        }
        /* { comment } or {$directive} */
        if (c == '{') {
            st->mode = PM_BRACE;
            st->directive = (i + 1 < n && s[i + 1] == '$');
            end = comment_end(st, s, n, i + 1);
            span(st->directive ? C_DIRECTIVE : C_COMMENT, s + i, end - i);
            i = end;
            continue;
        }
        /* (* comment *) or (*$directive*) */
        if (c == '(' && i + 1 < n && s[i + 1] == '*') {
            st->mode = PM_PAREN;
            st->directive = (i + 2 < n && s[i + 2] == '$');
            end = comment_end(st, s, n, i + 2);
            span(st->directive ? C_DIRECTIVE : C_COMMENT, s + i, end - i);
            i = end;
            continue;
        }
        /* // comment */
        if (c == '/' && i + 1 < n && s[i + 1] == '/') {
            span(C_COMMENT, s + i, n - i);
            return;
        }
        /* 'string' with '' as escaped quote */
        if (c == '\'') {
            size_t j = i + 1;
            while (j < n) {
                if (s[j] == '\'') {
                    if (j + 1 < n && s[j + 1] == '\'') { j += 2; continue; }
                    j++;
                    break;
                }
                j++;
            }
            span(C_STRING, s + i, j - i);
            i = j;
            continue;
        }
        /* #13 / #$0D character codes */
        if (c == '#' && i + 1 < n && (isdigit((unsigned char)s[i + 1]) || s[i + 1] == '$')) {
            size_t j = i + 1;
            if (s[j] == '$') { j++; while (j < n && isxdigit((unsigned char)s[j])) j++; }
            else             { while (j < n && isdigit((unsigned char)s[j])) j++; }
            span(C_STRING, s + i, j - i);
            i = j;
            continue;
        }
        /* numbers: 123  1.5e-3  $FF  %1010  &17 */
        if (isdigit(c)
            || (c == '$' && i + 1 < n && isxdigit((unsigned char)s[i + 1]))
            || (c == '%' && i + 1 < n && (s[i + 1] == '0' || s[i + 1] == '1'))
            || (c == '&' && i + 1 < n && s[i + 1] >= '0' && s[i + 1] <= '7')) {
            size_t j = i;
            if (c == '$') {
                j++; while (j < n && isxdigit((unsigned char)s[j])) j++;
            } else if (c == '%') {
                j++; while (j < n && (s[j] == '0' || s[j] == '1')) j++;
            } else if (c == '&') {
                j++; while (j < n && s[j] >= '0' && s[j] <= '7') j++;
            } else {
                while (j < n && isdigit((unsigned char)s[j])) j++;
                if (j + 1 < n && s[j] == '.' && isdigit((unsigned char)s[j + 1])) {
                    j++;
                    while (j < n && isdigit((unsigned char)s[j])) j++;
                }
                if (j < n && (s[j] == 'e' || s[j] == 'E')) {
                    size_t k = j + 1;
                    if (k < n && (s[k] == '+' || s[k] == '-')) k++;
                    if (k < n && isdigit((unsigned char)s[k])) {
                        while (k < n && isdigit((unsigned char)s[k])) k++;
                        j = k;
                    }
                }
            }
            span(C_NUMBER, s + i, j - i);
            i = j;
            continue;
        }
        /* identifiers / keywords */
        if (isalpha(c) || c == '_' || (c == '&' && i + 1 < n && isalpha((unsigned char)s[i + 1]))) {
            size_t st0 = i + (c == '&');
            size_t j = st0;
            while (j < n && (isalnum((unsigned char)s[j]) || s[j] == '_')) j++;
            size_t len = j - st0;
            const char *color = NULL;
            if (c != '&' && len < 32) {
                char lw[32];
                for (size_t k = 0; k < len; k++)
                    lw[k] = (char)tolower((unsigned char)s[st0 + k]);
                lw[len] = '\0';
                if      (in_list(PAS_KEYWORDS, lw)) color = C_KEYWORD;
                else if (in_list(PAS_TYPES, lw))    color = C_TYPE;
                else if (in_list(PAS_CONSTS, lw))   color = C_CONST;
                else if (in_list(PAS_BUILTINS, lw)) color = C_BUILTIN;
            }
            if (color) span(color, s + i, j - i);
            else       out(s + i, j - i);
            i = j;
            continue;
        }
        /* operators (run of operator characters, e.g. := <> >=) */
        if (is_op((char)c)) {
            size_t j = i;
            while (j < n && is_op(s[j])) {
                if (s[j] == '/' && j + 1 < n && s[j + 1] == '/') break;
                j++;
            }
            if (j == i) j = i + 1;
            span(C_OPERATOR, s + i, j - i);
            i = j;
            continue;
        }
        out(s + i, 1);
        i++;
    }
}

/* ---------- Markdown highlighter ---------- */
typedef struct {
    char     fence_ch;      /* '`' or '~' while inside a fenced block, else 0 */
    size_t   fence_len;
    int      lang_pascal;   /* fenced block holds Pascal code */
    PasState pas;
} MdState;

static ssize_t find_close(const char *s, size_t n, size_t from, char ch, size_t r)
{
    for (size_t j = from; j < n; j++) {
        if (s[j] == '\\') { j++; continue; }
        if (s[j] == ch) {
            size_t k = j;
            while (k < n && s[k] == ch) k++;
            if (k - j >= r && j > from && !isspace((unsigned char)s[j - 1])) {
                if (ch == '_' && j + r < n && isalnum((unsigned char)s[j + r])) {
                    j = k - 1;
                    continue;
                }
                return (ssize_t)j;
            }
            j = k - 1;
        }
    }
    return -1;
}

/* inline spans: `code`, **bold**, *italic*, [text](url), ![alt](url) */
static void md_inline(const char *s, size_t n, const char *base)
{
    size_t i = 0, start = 0;
    while (i < n) {
        char c = s[i];

        if (c == '\\' && i + 1 < n && ispunct((unsigned char)s[i + 1])) {
            i += 2;
            continue;
        }
        if (c == '`') {
            size_t k = 0;
            while (i + k < n && s[i + k] == '`') k++;
            size_t j = i + k;
            ssize_t end = -1;
            while (j < n) {
                if (s[j] == '`') {
                    size_t m = 0;
                    while (j + m < n && s[j + m] == '`') m++;
                    if (m == k) { end = (ssize_t)(j + m); break; }
                    j += m;
                } else j++;
            }
            if (end >= 0) {
                out(s + start, i - start);
                sgr(C_CODE); out(s + i, (size_t)end - i); reapply(base);
                i = (size_t)end; start = i;
            } else i += k;
            continue;
        }
        if (c == '*' || c == '_') {
            size_t r = 0;
            while (i + r < n && s[i + r] == c) r++;
            if (r > 3) { i += r; continue; }
            int ok = (i + r < n) && !isspace((unsigned char)s[i + r]);
            if (ok && c == '_' && i > 0 && isalnum((unsigned char)s[i - 1])) ok = 0;
            if (ok) {
                ssize_t j = find_close(s, n, i + r, c, r);
                if (j >= 0) {
                    size_t end = (size_t)j + r;
                    out(s + start, i - start);
                    sgr(r == 1 ? "\033[3m" : r == 2 ? "\033[1m" : "\033[1;3m");
                    out(s + i, end - i);
                    reapply(base);
                    i = end; start = i;
                    continue;
                }
            }
            i += r;
            continue;
        }
        if (c == '[' || (c == '!' && i + 1 < n && s[i + 1] == '[')) {
            size_t b = i + (c == '!');
            size_t j = b + 1;
            int depth = 1;
            while (j < n && depth) {
                if (s[j] == '\\') { j += 2; continue; }
                if (s[j] == '[') depth++;
                else if (s[j] == ']') depth--;
                j++;
            }
            if (depth == 0 && j < n && s[j] == '(') {
                size_t k = j + 1;
                int pd = 1;
                while (k < n && pd) {
                    if (s[k] == '(') pd++;
                    else if (s[k] == ')') pd--;
                    k++;
                }
                if (pd == 0) {
                    out(s + start, i - start);
                    sgr(C_LINK); out(s + i, j - i);
                    sgr(C_URL);  out(s + j, k - j);
                    reapply(base);
                    i = k; start = i;
                    continue;
                }
            }
        }
        i++;
    }
    out(s + start, n - start);
}

static int is_hr(const char *s, size_t n, size_t ws)
{
    if (ws > 3 || ws >= n) return 0;
    char ch = s[ws];
    if (ch != '-' && ch != '*' && ch != '_') return 0;
    int cnt = 0;
    for (size_t i = ws; i < n; i++) {
        if (s[i] == ch) cnt++;
        else if (s[i] != ' ' && s[i] != '\t') return 0;
    }
    return cnt >= 3;
}

/* length of "  - " / "  1. " marker (without trailing space), 0 if none */
static size_t list_marker_len(const char *s, size_t n, size_t ws)
{
    size_t i = ws;
    if (i < n && (s[i] == '-' || s[i] == '*' || s[i] == '+')) {
        if (i + 1 == n || s[i + 1] == ' ' || s[i + 1] == '\t') return i + 1;
        return 0;
    }
    size_t d = i;
    while (d < n && isdigit((unsigned char)s[d]) && d - i < 9) d++;
    if (d > i && d < n && (s[d] == '.' || s[d] == ')')
        && (d + 1 == n || s[d + 1] == ' ' || s[d + 1] == '\t'))
        return d + 1;
    return 0;
}

static int lang_is_pascal(const char *l, size_t n)
{
    static const char *const names[] = {
        "pascal","pas","delphi","fpc","objectpascal","freepascal","lazarus", NULL
    };
    for (int k = 0; names[k]; k++)
        if (strlen(names[k]) == n && strncasecmp(names[k], l, n) == 0) return 1;
    return 0;
}

static void md_line(MdState *st, const char *s, size_t n)
{
    size_t ws = 0;
    while (ws < n && s[ws] == ' ') ws++;

    /* inside a fenced code block */
    if (st->fence_ch) {
        size_t k = ws;
        while (k < n && s[k] == st->fence_ch) k++;
        if (k - ws >= st->fence_len) {
            size_t m = k;
            while (m < n && (s[m] == ' ' || s[m] == '\t')) m++;
            if (m == n) {                       /* closing fence */
                span(C_FENCE, s, n);
                st->fence_ch = 0;
                return;
            }
        }
        if (st->lang_pascal) pascal_line(&st->pas, s, n);
        else                 span(C_CODE, s, n);
        return;
    }

    /* opening fence */
    if (ws < n && (s[ws] == '`' || s[ws] == '~')) {
        char ch = s[ws];
        size_t k = ws;
        while (k < n && s[k] == ch) k++;
        if (k - ws >= 3) {
            int bad = 0;
            if (ch == '`')
                for (size_t q = k; q < n; q++) if (s[q] == '`') bad = 1;
            if (!bad) {
                size_t l0 = k;
                while (l0 < n && (s[l0] == ' ' || s[l0] == '\t')) l0++;
                size_t l1 = l0;
                while (l1 < n && s[l1] != ' ' && s[l1] != '\t' && s[l1] != '{') l1++;
                st->fence_ch = ch;
                st->fence_len = k - ws;
                st->lang_pascal = lang_is_pascal(s + l0, l1 - l0);
                memset(&st->pas, 0, sizeof st->pas);
                span(C_FENCE, s, n);
                return;
            }
        }
    }

    /* ATX heading */
    if (ws <= 3 && ws < n && s[ws] == '#') {
        size_t k = ws;
        while (k < n && s[k] == '#') k++;
        size_t level = k - ws;
        if (level <= 6 && (k == n || s[k] == ' ' || s[k] == '\t')) {
            const char *col = HEADER_COLORS[level - 1];
            sgr(col);
            md_inline(s, n, col);
            rst();
            return;
        }
    }

    if (is_hr(s, n, ws)) { span(C_HR, s, n); return; }

    /* blockquote */
    if (ws <= 3 && ws < n && s[ws] == '>') {
        span(C_LISTMARK, s, ws + 1);
        sgr(C_QUOTE);
        md_inline(s + ws + 1, n - ws - 1, C_QUOTE);
        rst();
        return;
    }

    /* list item */
    size_t ml = list_marker_len(s, n, ws);
    if (ml) {
        out(s, ws);
        span(C_LISTMARK, s + ws, ml - ws);
        md_inline(s + ml, n - ml, NULL);
        return;
    }

    md_inline(s, n, NULL);
}

/* ---------- cat core ---------- */
typedef enum { LANG_AUTO, LANG_NONE, LANG_PASCAL, LANG_MD } Lang;

static int  opt_number;          /* 0 none, 1 all lines (-n), 2 non-blank (-b) */
static unsigned long lineno;
static const char *prog = "pcat";

static Lang detect_lang(const char *name)
{
    const char *dot = strrchr(name, '.');
    const char *slash = strrchr(name, '/');
    if (!dot || (slash && dot < slash)) return LANG_NONE;
    dot++;
    static const char *const pas[] = { "pas","pp","inc","lpr","dpr","p", NULL };
    static const char *const md[]  = { "md","markdown","mdown","mkd", NULL };
    for (int i = 0; pas[i]; i++) if (strcasecmp(dot, pas[i]) == 0) return LANG_PASCAL;
    for (int i = 0; md[i];  i++) if (strcasecmp(dot, md[i])  == 0) return LANG_MD;
    return LANG_NONE;
}

static int cat_stream(FILE *fp, const char *name, Lang lang)
{
    char *line = NULL;
    size_t cap = 0;
    ssize_t got;
    PasState ps;
    MdState  ms;
    memset(&ps, 0, sizeof ps);
    memset(&ms, 0, sizeof ms);

    while ((got = getline(&line, &cap, fp)) != -1) {
        size_t len = (size_t)got;
        int nl = 0, cr = 0;
        if (len && line[len - 1] == '\n') { len--; nl = 1; }
        if (len && line[len - 1] == '\r') { len--; cr = 1; }

        if (opt_number == 1 || (opt_number == 2 && len > 0)) {
            char num[32];
            snprintf(num, sizeof num, "%6lu\t", ++lineno);
            if (use_color) { sgr(C_LINENO); fputs(num, stdout); rst(); }
            else fputs(num, stdout);
        }

        switch (lang) {
        case LANG_PASCAL: pascal_line(&ps, line, len); break;
        case LANG_MD:     md_line(&ms, line, len);      break;
        default:          out(line, len);               break;
        }
        if (cr) fputc('\r', stdout);
        if (nl) fputc('\n', stdout);
    }
    free(line);

    if (ferror(fp)) {
        fprintf(stderr, "%s: %s: %s\n", prog, name, strerror(errno));
        return 1;
    }
    return 0;
}

static void usage(FILE *f)
{
    fprintf(f,
"Usage: %s [OPTION]... [FILE]...\n"
"Concatenate FILE(s) to standard output, with syntax colors for Pascal and\n"
"Markdown. With no FILE, or when FILE is -, read standard input.\n"
"\n"
"  -n, --number            number all output lines\n"
"  -b, --number-nonblank   number non-empty output lines\n"
"  -l, --lang=LANG         force language: pascal, markdown, none, auto\n"
"  -p                      same as --lang=pascal\n"
"  -m                      same as --lang=markdown\n"
"  -r                      same as --lang=none (raw, no highlighting)\n"
"  -c, --color[=WHEN]      WHEN is always, never or auto (default: auto)\n"
"  -h, --help              display this help and exit\n"
"      --version           output version information and exit\n"
"\n"
"Auto-detection by extension:\n"
"  Pascal:   .pas .pp .inc .lpr .dpr .p\n"
"  Markdown: .md .markdown .mdown .mkd\n"
"Colors are disabled automatically when stdout is not a terminal or when\n"
"the NO_COLOR environment variable is set.\n", prog);
}

static int parse_lang(const char *v, Lang *out_lang)
{
    if (!strcasecmp(v, "pascal") || !strcasecmp(v, "pas")) *out_lang = LANG_PASCAL;
    else if (!strcasecmp(v, "markdown") || !strcasecmp(v, "md")) *out_lang = LANG_MD;
    else if (!strcasecmp(v, "none") || !strcasecmp(v, "raw") || !strcasecmp(v, "text")) *out_lang = LANG_NONE;
    else if (!strcasecmp(v, "auto")) *out_lang = LANG_AUTO;
    else return -1;
    return 0;
}

static int parse_color(const char *v, int *mode)
{
    if (!strcmp(v, "always") || !strcmp(v, "yes") || !strcmp(v, "force")) *mode = 1;
    else if (!strcmp(v, "never") || !strcmp(v, "no") || !strcmp(v, "none")) *mode = 0;
    else if (!strcmp(v, "auto") || !strcmp(v, "tty") || !strcmp(v, "if-tty")) *mode = -1;
    else return -1;
    return 0;
}

int main(int argc, char **argv)
{
    Lang forced = LANG_AUTO;
    int color_mode = -1;   /* -1 auto, 0 never, 1 always */
    int status = 0;
    int i;

    if (argc > 0 && argv[0] && *argv[0]) {
        const char *b = strrchr(argv[0], '/');
        prog = b ? b + 1 : argv[0];
    }

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--") == 0) { i++; break; }
        if (a[0] != '-' || a[1] == '\0') break;      /* "-" means stdin */

        if (a[1] == '-') {
            if      (!strcmp(a, "--help"))            { usage(stdout); return 0; }
            else if (!strcmp(a, "--version"))         { printf("pcat %s\n", VERSION); return 0; }
            else if (!strcmp(a, "--number"))          opt_number = 1;
            else if (!strcmp(a, "--number-nonblank")) opt_number = 2;
            else if (!strcmp(a, "--color"))           color_mode = 1;
            else if (!strncmp(a, "--color=", 8)) {
                if (parse_color(a + 8, &color_mode)) {
                    fprintf(stderr, "%s: invalid --color value '%s'\n", prog, a + 8);
                    return 2;
                }
            } else if (!strncmp(a, "--lang=", 7)) {
                if (parse_lang(a + 7, &forced)) {
                    fprintf(stderr, "%s: unknown language '%s'\n", prog, a + 7);
                    return 2;
                }
            } else {
                fprintf(stderr, "%s: unrecognized option '%s'\nTry '%s --help'.\n", prog, a, prog);
                return 2;
            }
            continue;
        }

        for (const char *p = a + 1; *p; p++) {
            switch (*p) {
            case 'n': if (opt_number != 2) opt_number = 1; break;
            case 'b': opt_number = 2; break;
            case 'p': forced = LANG_PASCAL; break;
            case 'm': forced = LANG_MD;     break;
            case 'r': forced = LANG_NONE;   break;
            case 'c': color_mode = 1;       break;
            case 'h': usage(stdout); return 0;
            case 'l': {
                const char *v = p[1] ? p + 1 : (i + 1 < argc ? argv[++i] : NULL);
                if (!v) {
                    fprintf(stderr, "%s: option requires an argument -- 'l'\n", prog);
                    return 2;
                }
                if (parse_lang(v, &forced)) {
                    fprintf(stderr, "%s: unknown language '%s'\n", prog, v);
                    return 2;
                }
                p += strlen(p) - 1;       /* argument consumed */
                break;
            }
            default:
                fprintf(stderr, "%s: invalid option -- '%c'\nTry '%s --help'.\n", prog, *p, prog);
                return 2;
            }
        }
    }

    if (color_mode == -1) {
        const char *term = getenv("TERM");
        use_color = isatty(STDOUT_FILENO)
                 && !getenv("NO_COLOR")
                 && !(term && strcmp(term, "dumb") == 0);
    } else {
        use_color = color_mode;
    }

    if (i >= argc) {
        Lang l = forced == LANG_AUTO ? LANG_NONE : forced;
        status |= cat_stream(stdin, "-", l);
    } else {
        for (; i < argc; i++) {
            const char *name = argv[i];
            FILE *fp;
            int is_stdin = (strcmp(name, "-") == 0);
            fp = is_stdin ? stdin : fopen(name, "r");
            if (!fp) {
                fprintf(stderr, "%s: %s: %s\n", prog, name, strerror(errno));
                status = 1;
                continue;
            }
            Lang l = forced != LANG_AUTO ? forced
                   : is_stdin            ? LANG_NONE
                   :                       detect_lang(name);
            status |= cat_stream(fp, name, l);
            if (!is_stdin) fclose(fp);
        }
    }

    if (fflush(stdout) != 0 || ferror(stdout)) {
        fprintf(stderr, "%s: write error: %s\n", prog, strerror(errno));
        status = 1;
    }
    return status;
}

