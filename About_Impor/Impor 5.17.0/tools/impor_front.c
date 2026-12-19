#include "front_core.h"

/* ---------------- 输出 ---------------- */

static void emit_tokens(Buf *b, const char *file)
{
    int i;
    buf_puts(b, "{\"file\":");
    buf_json(b, file, (int)strlen(file));
    buf_puts(b, ",\"tokens\":[");
    for (i = 0; i < g_toks.n; i++) {
        Tok *t = &g_toks.a[i];
        if (i) buf_putc(b, ',');
        buf_puts(b, "{\"t\":\"");
        buf_puts(b, tok_type_name(t->type));
        buf_puts(b, "\",\"v\":");
        buf_json(b, t->val, t->vlen);
        buf_puts(b, ",\"line\":");
        buf_puti(b, t->line);
        buf_puts(b, ",\"col\":");
        buf_puti(b, t->col);
        buf_puts(b, ",\"s\":");
        buf_puti(b, t->start);
        buf_puts(b, ",\"e\":");
        buf_puti(b, t->end);
        buf_putc(b, '}');
    }
    buf_puts(b, "]}");
}

static void emit_node(Buf *b, Node *n)
{
    int i;
    buf_puts(b, "{\"kind\":");
    buf_json(b, n->kind, (int)strlen(n->kind));
    buf_puts(b, ",\"line\":");
    buf_puti(b, n->line);
    buf_puts(b, ",\"col\":");
    buf_puti(b, n->col);
    if (n->name) {
        buf_puts(b, ",\"name\":");
        buf_json(b, n->name, (int)strlen(n->name));
    }
    if (n->op) {
        buf_puts(b, ",\"op\":");
        buf_json(b, n->op, (int)strlen(n->op));
    }
    if (n->value) {
        buf_puts(b, ",\"value\":");
        buf_json(b, n->value, (int)strlen(n->value));
    }
    if (n->nk > 0) {
        buf_puts(b, ",\"kids\":[");
        for (i = 0; i < n->nk; i++) {
            if (i) buf_putc(b, ',');
            emit_node(b, n->kid[i]);
        }
        buf_putc(b, ']');
    }
    buf_putc(b, '}');
}

static void emit_ast(Buf *b, const char *file, Node *root)
{
    int i;
    buf_puts(b, "{\"file\":");
    buf_json(b, file, (int)strlen(file));
    buf_puts(b, ",\"ast\":");
    emit_node(b, root);
    buf_puts(b, ",\"diagnostics\":[");
    for (i = 0; i < g_ndiag; i++) {
        if (i) buf_putc(b, ',');
        buf_puts(b, "{\"message\":");
        buf_json(b, g_diags[i].msg, (int)strlen(g_diags[i].msg));
        buf_puts(b, ",\"line\":");
        buf_puti(b, g_diags[i].line);
        buf_puts(b, ",\"col\":");
        buf_puti(b, g_diags[i].col);
        buf_putc(b, '}');
    }
    buf_puts(b, "]}");
}

/* ---------------- 主程序 ---------------- */

static char *read_file(const char *path, int *out_len)
{
    FILE *f = fopen(path, "rb");
    long n;
    char *p;

    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); return 0; }
    p = (char *)malloc(n + 1);
    n = (long)fread(p, 1, n, f);
    p[n] = 0;
    fclose(f);
    *out_len = (int)n;
    return p;
}

int main(int argc, char **argv)
{
    const char *mode;
    const char *file;
    char *src;
    int slen = 0;
    Buf out;

    _setmode(_fileno(stdout), _O_BINARY);

    if (argc < 3) {
        fprintf(stderr,
                "Impor 前端 v1\n"
                "  impor_front --tokens <file.impor>   输出 token 流(JSON)\n"
                "  impor_front --ast    <file.impor>   输出语法树(JSON)\n");
        return 2;
    }

    mode = argv[1];
    file = argv[2];

    src = read_file(file, &slen);
    if (!src) {
        fprintf(stderr, "无法打开 %s\n", file);
        return 5;
    }

    g_src = src;
    g_len = slen;
    g_pos = 0;

    buf_init(&out);

    if (strcmp(mode, "--tokens") == 0) {
        lex_all();
        emit_tokens(&out, file);
    } else if (strcmp(mode, "--ast") == 0) {
        Node *root;
        lex_all();
        g_tp = 0;
        root = parse_program();
        emit_ast(&out, file, root);
    } else {
        fprintf(stderr, "未知模式 %s\n", mode);
        return 2;
    }

    fwrite(out.p, 1, out.len, stdout);
    fputc('\n', stdout);
    return g_ndiag > 0 ? 1 : 0;
}