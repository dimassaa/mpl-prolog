/*
 * mpl - a small Prolog interpreter in C11.
 *
 * Design notes:
 *  - Terms are allocated from a bump arena and never freed during a run.
 *    This keeps the implementation small and makes it impossible for a
 *    backtracked term to be reused by mistake.  The price is unbounded
 *    memory growth for long searches; documented as a limitation.
 *  - Variables are cells with an optional reference; the trail records every
 *    binding so backtracking can undo bindings in O(bindings).
 *  - The solver is an explicit goal stack + choice point stack machine.
 *    Each choice point records the goal stack height, frame height and trail
 *    height it must restore, which makes backtracking cheap and iterative.
 *  - Cut is implemented with a frame stack: entering a clause pushes the
 *    choice point height before that clause's own alternatives; cut truncates
 *    the choice point stack to that height.
 *  - Arithmetic is integer-only.  Division by zero and non-evaluable terms
 *    print a diagnostic and fail (no exceptions in this subset).
 */

#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <errno.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* Arena                                                              */
/* ------------------------------------------------------------------ */

typedef struct Chunk {
    struct Chunk *next;
    size_t used;
    size_t cap;
    char data[];
} Chunk;

#define CHUNK_SIZE 65536

static Chunk *g_chunks;

/* Align to 8 bytes; malloc gives 16-byte alignment, and the header keeps the
 * payload 8-byte aligned, which is enough for pointers and longs. */
static void *xalloc(size_t n)
{
    n = (n + 7) & ~(size_t)7;
    Chunk *c = g_chunks;
    if (!c || c->used + n > c->cap) {
        size_t cap = n > CHUNK_SIZE ? n : CHUNK_SIZE;
        c = malloc(sizeof(Chunk) + cap);
        if (!c) {
            fprintf(stderr, "mpl: out of memory\n");
            exit(1);
        }
        c->next = g_chunks;
        c->used = 0;
        c->cap = cap;
        g_chunks = c;
    }
    void *p = c->data + c->used;
    c->used += n;
    return p;
}

static char *xstrndup(const char *s, size_t n)
{
    char *p = xalloc(n + 1);
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

static char *xstrdup(const char *s)
{
    return xstrndup(s, strlen(s));
}

static void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n);
    if (!q) {
        fprintf(stderr, "mpl: out of memory\n");
        exit(1);
    }
    return q;
}

/* ------------------------------------------------------------------ */
/* Atoms (interned strings; pointer equality is name equality)        */
/* ------------------------------------------------------------------ */

typedef struct Atom {
    char *name;
    struct Atom *next;
} Atom;

#define ATOM_BUCKETS 1024
static Atom *g_atoms[ATOM_BUCKETS];

static unsigned atom_hash(const char *s)
{
    unsigned h = 5381;
    while (*s)
        h = h * 33 + (unsigned char)*s++;
    return h;
}

static Atom *intern(const char *s)
{
    unsigned h = atom_hash(s) % ATOM_BUCKETS;
    for (Atom *a = g_atoms[h]; a; a = a->next)
        if (!strcmp(a->name, s))
            return a;
    Atom *a = xalloc(sizeof *a);
    a->name = xstrdup(s);
    a->next = g_atoms[h];
    g_atoms[h] = a;
    return a;
}

/* ------------------------------------------------------------------ */
/* Terms                                                              */
/* ------------------------------------------------------------------ */

typedef enum { T_VAR, T_ATOM, T_INT, T_STRUCT, T_MARKER } Tag;

typedef struct Term Term;
struct Term {
    Tag tag;
    union {
        struct {
            Term *ref; /* NULL when unbound */
            int id;
        } var;
        Atom *atom;
        long ival;
        struct {
            Atom *functor;
            int arity;
            Term **args;
        } s;
    } u;
};

static int g_var_counter;

static Term *mk_term(Tag t)
{
    Term *x = xalloc(sizeof *x);
    memset(x, 0, sizeof *x);
    x->tag = t;
    return x;
}

static Term *mk_var(void)
{
    Term *t = mk_term(T_VAR);
    t->u.var.id = ++g_var_counter;
    return t;
}

static Term *mk_int(long v)
{
    Term *t = mk_term(T_INT);
    t->u.ival = v;
    return t;
}

static Term *mk_structv(Atom *f, Term **args, int arity)
{
    if (arity == 0) {
        Term *t = mk_term(T_ATOM);
        t->u.atom = f;
        return t;
    }
    Term *t = mk_term(T_STRUCT);
    t->u.s.functor = f;
    t->u.s.arity = arity;
    t->u.s.args = xalloc(sizeof(Term *) * (size_t)arity);
    memcpy(t->u.s.args, args, sizeof(Term *) * (size_t)arity);
    return t;
}

static Term *mk_atom(const char *name)
{
    Term *t = mk_term(T_ATOM);
    t->u.atom = intern(name);
    return t;
}

static Term *mk_struct1(const char *f, Term *a)
{
    Term *args[1] = { a };
    return mk_structv(intern(f), args, 1);
}

static Term *mk_struct2(const char *f, Term *a, Term *b)
{
    Term *args[2] = { a, b };
    return mk_structv(intern(f), args, 2);
}

static Term g_marker = { .tag = T_MARKER };

/* ------------------------------------------------------------------ */
/* Trail and unification                                              */
/* ------------------------------------------------------------------ */

static Term **g_trail;
static int g_trail_n, g_trail_cap;

static void trail_push(Term *v)
{
    if (g_trail_n == g_trail_cap) {
        g_trail_cap = g_trail_cap ? g_trail_cap * 2 : 256;
        g_trail = xrealloc(g_trail, sizeof(Term *) * (size_t)g_trail_cap);
    }
    g_trail[g_trail_n++] = v;
}

/* Undo every binding recorded after `mark`. */
static void undo_to(int mark)
{
    while (g_trail_n > mark) {
        Term *v = g_trail[--g_trail_n];
        v->u.var.ref = NULL;
    }
}

static Term *deref(Term *t)
{
    while (t->tag == T_VAR && t->u.var.ref)
        t = t->u.var.ref;
    return t;
}

/* Occurs check is always on: it costs a traversal per binding but keeps
 * cyclic terms out, which would otherwise hang the printer and term copying.
 * This is a deliberate deviation from ISO Prolog's default. */
static int occurs(Term *v, Term *t)
{
    t = deref(t);
    if (t == v)
        return 1;
    if (t->tag == T_STRUCT) {
        for (int i = 0; i < t->u.s.arity; i++)
            if (occurs(v, t->u.s.args[i]))
                return 1;
    }
    return 0;
}

static int unify(Term *a, Term *b)
{
    a = deref(a);
    b = deref(b);
    if (a == b)
        return 1;
    if (a->tag == T_VAR) {
        if (occurs(a, b))
            return 0;
        a->u.var.ref = b;
        trail_push(a);
        return 1;
    }
    if (b->tag == T_VAR) {
        if (occurs(b, a))
            return 0;
        b->u.var.ref = a;
        trail_push(b);
        return 1;
    }
    if (a->tag != b->tag)
        return 0;
    switch (a->tag) {
    case T_ATOM:
        return a->u.atom == b->u.atom;
    case T_INT:
        return a->u.ival == b->u.ival;
    case T_STRUCT:
        if (a->u.s.functor != b->u.s.functor || a->u.s.arity != b->u.s.arity)
            return 0;
        for (int i = 0; i < a->u.s.arity; i++)
            if (!unify(a->u.s.args[i], b->u.s.args[i]))
                return 0;
        return 1;
    default:
        return 0;
    }
}

/* ------------------------------------------------------------------ */
/* Term copying (clause instantiation, findall, copy_term)            */
/* ------------------------------------------------------------------ */

typedef struct {
    Term **from;
    Term **to;
    int n, cap;
} CopyMap;

static Term *copy_term(Term *t, CopyMap *m)
{
    t = deref(t);
    if (t->tag == T_VAR) {
        for (int i = 0; i < m->n; i++)
            if (m->from[i] == t)
                return m->to[i];
        if (m->n == m->cap) {
            m->cap = m->cap ? m->cap * 2 : 16;
            m->from = xrealloc(m->from, sizeof(Term *) * (size_t)m->cap);
            m->to = xrealloc(m->to, sizeof(Term *) * (size_t)m->cap);
        }
        Term *v = mk_var();
        m->from[m->n] = t;
        m->to[m->n] = v;
        m->n++;
        return v;
    }
    if (t->tag == T_STRUCT) {
        Term **args = xalloc(sizeof(Term *) * (size_t)t->u.s.arity);
        for (int i = 0; i < t->u.s.arity; i++)
            args[i] = copy_term(t->u.s.args[i], m);
        return mk_structv(t->u.s.functor, args, t->u.s.arity);
    }
    return t; /* atoms and integers are immutable, share them */
}

static void copymap_free(CopyMap *m)
{
    free(m->from);
    free(m->to);
}

/* ------------------------------------------------------------------ */
/* Printing                                                           */
/* ------------------------------------------------------------------ */

static int atom_is_plain(const char *s)
{
    if (!islower((unsigned char)s[0]))
        return 0;
    for (const char *p = s + 1; *p; p++)
        if (!isalnum((unsigned char)*p) && *p != '_')
            return 0;
    return 1;
}

/* write/1 prints atoms unquoted (standard), writeq/1 and diagnostics use
 * quoted form so the output can be read back. */
static int g_print_quoted = 1;

static void print_atom(FILE *out, const char *s)
{
    if (!g_print_quoted) {
        fputs(s, out);
        return;
    }
    if (!strcmp(s, "[]") || !strcmp(s, "{}") || atom_is_plain(s)) {
        fputs(s, out);
        return;
    }
    fputc('\'', out);
    for (const char *p = s; *p; p++) {
        if (*p == '\'')
            fputs("''", out);
        else
            fputc(*p, out);
    }
    fputc('\'', out);
}

static int is_infix_functor(const char *s)
{
    static const char *ops[] = {
        "+", "-", "*", "/", "//", "mod", "rem", "^",
        "=", "\\=", "==", "\\==", "=:=", "=\\=",
        "<", ">", "=<", ">=", "@<", "@>", "@=<", "@>=", "is", "=..",
        ",", ";", "->", ":-", NULL
    };
    for (int i = 0; ops[i]; i++)
        if (!strcmp(ops[i], s))
            return 1;
    return 0;
}

static void print_term(FILE *out, Term *t, int depth);

static void print_list(FILE *out, Term *t, int depth)
{
    fputc('[', out);
    int first = 1;
    int guard = 0;
    for (;;) {
        t = deref(t);
        if (t->tag == T_ATOM && !strcmp(t->u.atom->name, "[]"))
            break;
        if (!(t->tag == T_STRUCT && t->u.s.arity == 2 &&
              !strcmp(t->u.s.functor->name, "."))) {
            fputc('|', out);
            print_term(out, t, depth + 1);
            break;
        }
        if (!first)
            fputs(", ", out);
        print_term(out, t->u.s.args[0], depth + 1);
        first = 0;
        t = t->u.s.args[1];
        if (++guard > 100000) {
            fputs("|...", out);
            break;
        }
    }
    fputc(']', out);
}

static void print_term(FILE *out, Term *t, int depth)
{
    if (depth > 100) {
        fputs("...", out);
        return;
    }
    t = deref(t);
    switch (t->tag) {
    case T_VAR:
        fprintf(out, "_G%d", t->u.var.id);
        break;
    case T_INT:
        fprintf(out, "%ld", t->u.ival);
        break;
    case T_ATOM:
        print_atom(out, t->u.atom->name);
        break;
    case T_STRUCT: {
        const char *f = t->u.s.functor->name;
        if (t->u.s.arity == 2 && !strcmp(f, ".")) {
            print_list(out, t, depth);
            break;
        }
        if (t->u.s.arity == 2 && is_infix_functor(f)) {
            fputc('(', out);
            print_term(out, t->u.s.args[0], depth + 1);
            fprintf(out, " %s ", f);
            print_term(out, t->u.s.args[1], depth + 1);
            fputc(')', out);
            break;
        }
        print_atom(out, f);
        fputc('(', out);
        for (int i = 0; i < t->u.s.arity; i++) {
            if (i)
                fputs(", ", out);
            print_term(out, t->u.s.args[i], depth + 1);
        }
        fputc(')', out);
        break;
    }
    case T_MARKER:
        fputs("<marker>", out);
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Arithmetic                                                         */
/* ------------------------------------------------------------------ */

static int eval_arith(Term *t, long *out)
{
    t = deref(t);
    if (t->tag == T_INT) {
        *out = t->u.ival;
        return 1;
    }
    if (t->tag != T_STRUCT) {
        fprintf(stderr, "mpl: error: cannot evaluate term: ");
        print_term(stderr, t, 0);
        fputc('\n', stderr);
        return 0;
    }
    const char *f = t->u.s.functor->name;
    int ar = t->u.s.arity;
    if (ar == 1) {
        long a;
        if (!eval_arith(t->u.s.args[0], &a))
            return 0;
        if (!strcmp(f, "-")) {
            *out = -a;
            return 1;
        }
        if (!strcmp(f, "+")) {
            *out = a;
            return 1;
        }
        if (!strcmp(f, "abs")) {
            *out = a < 0 ? -a : a;
            return 1;
        }
    } else if (ar == 2) {
        long a, b;
        if (!eval_arith(t->u.s.args[0], &a) ||
            !eval_arith(t->u.s.args[1], &b))
            return 0;
        if (!strcmp(f, "+")) { *out = a + b; return 1; }
        if (!strcmp(f, "-")) { *out = a - b; return 1; }
        if (!strcmp(f, "*")) { *out = a * b; return 1; }
        if (!strcmp(f, "/") || !strcmp(f, "//")) {
            if (b == 0) {
                fprintf(stderr, "mpl: error: division by zero\n");
                return 0;
            }
            *out = a / b;
            return 1;
        }
        if (!strcmp(f, "mod") || !strcmp(f, "rem")) {
            if (b == 0) {
                fprintf(stderr, "mpl: error: division by zero\n");
                return 0;
            }
            *out = a % b;
            return 1;
        }
        if (!strcmp(f, "^")) {
            if (b < 0) {
                fprintf(stderr, "mpl: error: negative exponent\n");
                return 0;
            }
            long r = 1;
            for (long i = 0; i < b; i++)
                r *= a;
            *out = r;
            return 1;
        }
        if (!strcmp(f, "min")) { *out = a < b ? a : b; return 1; }
        if (!strcmp(f, "max")) { *out = a > b ? a : b; return 1; }
        if (!strcmp(f, "<<")) { *out = a << b; return 1; }
        if (!strcmp(f, ">>")) { *out = a >> b; return 1; }
    }
    fprintf(stderr, "mpl: error: cannot evaluate term: ");
    print_term(stderr, t, 0);
    fputc('\n', stderr);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Lexer                                                              */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *src;
    size_t pos;
    int line;
    const char *file;
} Lexer;

enum {
    TK_EOF, TK_ATOM, TK_VAR, TK_INT, TK_DOT,
    TK_LP, TK_RP, TK_LB, TK_RB, TK_COMMA, TK_BAR
};

typedef struct {
    int kind;
    char *text;
    long ival;
    int quoted;
    int line;
} Token;

/* Shared by the lexer and parser: in REPL mode a malformed line must not kill
 * the session, so both report through a longjmp-able path. */
static jmp_buf g_parse_jmp;
static int g_parse_recover;

static _Noreturn void lex_error(Lexer *lx, const char *msg)
{
    fprintf(stderr, "%s:%d: %s\n", lx->file, lx->line, msg);
    if (g_parse_recover)
        longjmp(g_parse_jmp, 1);
    exit(1);
}

static int lx_peek(Lexer *lx)
{
    return (unsigned char)lx->src[lx->pos];
}

static void lx_adv(Lexer *lx)
{
    int c = lx_peek(lx);
    if (c) {
        lx->pos++;
        if (c == '\n')
            lx->line++;
    }
}

static void lx_skip(Lexer *lx)
{
    for (;;) {
        int c = lx_peek(lx);
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            lx_adv(lx);
            continue;
        }
        if (c == '%') {
            while (lx_peek(lx) && lx_peek(lx) != '\n')
                lx_adv(lx);
            continue;
        }
        if (c == '/' && lx->src[lx->pos + 1] == '*') {
            lx_adv(lx);
            lx_adv(lx);
            while (lx_peek(lx) &&
                   !(lx_peek(lx) == '*' && lx->src[lx->pos + 1] == '/'))
                lx_adv(lx);
            if (lx_peek(lx)) {
                lx_adv(lx);
                lx_adv(lx);
            }
            continue;
        }
        break;
    }
}

static Token lx_next(Lexer *lx)
{
    lx_skip(lx);
    Token t = { TK_EOF, NULL, 0, 0, lx->line };
    int c = lx_peek(lx);
    if (!c)
        return t;

    if (c == '=' && lx->src[lx->pos + 1] == '.' &&
        lx->src[lx->pos + 2] == '.') {
        lx->pos += 3;
        t.kind = TK_ATOM;
        t.text = xstrdup("=..");
        return t;
    }
    if (c == '.') { lx_adv(lx); t.kind = TK_DOT; return t; }
    if (c == '(') { lx_adv(lx); t.kind = TK_LP; return t; }
    if (c == ')') { lx_adv(lx); t.kind = TK_RP; return t; }
    if (c == '[') { lx_adv(lx); t.kind = TK_LB; return t; }
    if (c == ']') { lx_adv(lx); t.kind = TK_RB; return t; }
    if (c == ',') { lx_adv(lx); t.kind = TK_COMMA; return t; }
    if (c == '|') { lx_adv(lx); t.kind = TK_BAR; return t; }

    if (c == '\'') {
        lx_adv(lx);
        size_t cap = 32, n = 0;
        char *buf = malloc(cap);
        if (!buf) { fprintf(stderr, "mpl: out of memory\n"); exit(1); }
        for (;;) {
            int d = lx_peek(lx);
            if (!d) {
                free(buf);
                lex_error(lx, "unterminated quoted atom");
            }
            if (d == '\'') {
                lx_adv(lx);
                if (lx_peek(lx) == '\'') { /* '' escapes a quote */
                    lx_adv(lx);
                    if (n + 1 >= cap) { cap *= 2; buf = xrealloc(buf, cap); }
                    buf[n++] = '\'';
                    continue;
                }
                break;
            }
            lx_adv(lx);
            if (n + 1 >= cap) { cap *= 2; buf = xrealloc(buf, cap); }
            buf[n++] = (char)d;
        }
        buf[n] = '\0';
        t.kind = TK_ATOM;
        t.text = xstrndup(buf, n);
        t.quoted = 1;
        free(buf);
        return t;
    }

    if (isdigit(c)) {
        long v = 0;
        while (isdigit(lx_peek(lx))) {
            v = v * 10 + (lx_peek(lx) - '0');
            lx_adv(lx);
        }
        t.kind = TK_INT;
        t.ival = v;
        return t;
    }

    if (isalpha(c) || c == '_') {
        size_t start = lx->pos;
        int first = c;
        while (isalnum(lx_peek(lx)) || lx_peek(lx) == '_')
            lx_adv(lx);
        t.text = xstrndup(lx->src + start, lx->pos - start);
        t.kind = (isupper(first) || first == '_') ? TK_VAR : TK_ATOM;
        return t;
    }

    if (strchr("+-*/\\^<>=~:?@#&$;!", c)) {
        size_t start = lx->pos;
        while (strchr("+-*/\\^<>=~:?@#&$;!", lx_peek(lx)))
            lx_adv(lx);
        t.kind = TK_ATOM;
        t.text = xstrndup(lx->src + start, lx->pos - start);
        return t;
    }

    {
        char msg[64];
        snprintf(msg, sizeof msg, "unexpected character '%c'", c);
        lex_error(lx, msg);
    }
}

/* ------------------------------------------------------------------ */
/* Parser                                                             */
/* ------------------------------------------------------------------ */

static Lexer *g_lx;
static Token g_tok;

static void adv(void)
{
    g_tok = lx_next(g_lx);
}

static _Noreturn void parse_error(const char *msg)
{
    fprintf(stderr, "%s:%d: parse error: %s\n", g_lx->file, g_lx->line, msg);
    if (g_parse_recover)
        longjmp(g_parse_jmp, 1);
    exit(1);
}

/* Variable scope of the term currently being read.  Each clause (and each
 * REPL query) resets this; repeated names must share one variable cell. */
#define MAX_NAMED 512
typedef struct {
    char *name;
    Term *var;
} NamedVar;

static NamedVar g_named[MAX_NAMED];
static int g_named_n;

static Term *var_lookup(const char *name)
{
    if (!strcmp(name, "_"))
        return mk_var(); /* each `_` is a fresh anonymous variable */
    for (int i = 0; i < g_named_n; i++)
        if (!strcmp(g_named[i].name, name))
            return g_named[i].var;
    if (g_named_n >= MAX_NAMED)
        parse_error("too many distinct variables in one clause");
    Term *v = mk_var();
    g_named[g_named_n].name = xstrdup(name);
    g_named[g_named_n].var = v;
    g_named_n++;
    return v;
}

typedef enum { OP_XFX, OP_XFY, OP_YFX, OP_FX, OP_FY } OpType;

typedef struct {
    const char *name;
    int prec;
    OpType type;
} OpDef;

static const OpDef OP_TABLE[] = {
    { ":-",  1200, OP_XFX },
    { ";",   1100, OP_XFY },
    { "->",  1050, OP_XFY },
    { ",",   1000, OP_XFY },
    { "=",    700, OP_XFX },
    { "\\=",  700, OP_XFX },
    { "==",   700, OP_XFX },
    { "\\==", 700, OP_XFX },
    { "=:=",  700, OP_XFX },
    { "=\\=", 700, OP_XFX },
    { "<",    700, OP_XFX },
    { ">",    700, OP_XFX },
    { "=<",   700, OP_XFX },
    { ">=",   700, OP_XFX },
    { "@<",   700, OP_XFX },
    { "@>",   700, OP_XFX },
    { "@=<",  700, OP_XFX },
    { "@>=",  700, OP_XFX },
    { "is",   700, OP_XFX },
    { "=..",  700, OP_XFX },
    { "+",    500, OP_YFX },
    { "-",    500, OP_YFX },
    { "/\\",  500, OP_YFX },
    { "\\/",  500, OP_YFX },
    { "*",    400, OP_YFX },
    { "/",    400, OP_YFX },
    { "//",   400, OP_YFX },
    { "mod",  400, OP_YFX },
    { "rem",  400, OP_YFX },
    { "<<",   400, OP_YFX },
    { ">>",   400, OP_YFX },
    { "^",    200, OP_XFY },
    { "+",    200, OP_FX },
    { "-",    200, OP_FY },
    { "\\+",  900, OP_FY },
    { ":-",  1200, OP_FX },
    { NULL,     0, OP_XFX }
};

static const OpDef *lookup_infix(const char *name)
{
    for (int i = 0; OP_TABLE[i].name; i++)
        if ((OP_TABLE[i].type == OP_XFX || OP_TABLE[i].type == OP_XFY ||
             OP_TABLE[i].type == OP_YFX) &&
            !strcmp(OP_TABLE[i].name, name))
            return &OP_TABLE[i];
    return NULL;
}

static const OpDef *lookup_prefix(const char *name)
{
    for (int i = 0; OP_TABLE[i].name; i++)
        if ((OP_TABLE[i].type == OP_FX || OP_TABLE[i].type == OP_FY) &&
            !strcmp(OP_TABLE[i].name, name))
            return &OP_TABLE[i];
    return NULL;
}

static Term *parse_term(int maxprec);

static Term *parse_list(void)
{
    adv(); /* '[' */
    if (g_tok.kind == TK_RB) {
        adv();
        return mk_atom("[]");
    }
    Term **items = NULL;
    int n = 0, cap = 0;
    for (;;) {
        if (n == cap) {
            cap = cap ? cap * 2 : 8;
            items = xrealloc(items, sizeof(Term *) * (size_t)cap);
        }
        items[n++] = parse_term(999);
        if (g_tok.kind == TK_COMMA) {
            adv();
            continue;
        }
        break;
    }
    Term *tail = mk_atom("[]");
    if (g_tok.kind == TK_BAR) {
        adv();
        tail = parse_term(999);
    }
    if (g_tok.kind != TK_RB)
        parse_error("expected ']'");
    adv();
    for (int i = n - 1; i >= 0; i--)
        tail = mk_struct2(".", items[i], tail);
    free(items);
    return tail;
}

static Term *parse_primary(void)
{
    Token t = g_tok;
    switch (t.kind) {
    case TK_INT:
        adv();
        return mk_int(t.ival);
    case TK_VAR:
        adv();
        return var_lookup(t.text);
    case TK_LP: {
        adv();
        Term *x = parse_term(1200);
        if (g_tok.kind != TK_RP)
            parse_error("expected ')'");
        adv();
        return x;
    }
    case TK_LB:
        return parse_list();
    case TK_ATOM: {
        if (!t.quoted) {
            /* `-` is special: -3 is a negative literal, -X is unary minus. */
            if (!strcmp(t.text, "-")) {
                adv();
                if (g_tok.kind == TK_INT) {
                    long v = g_tok.ival;
                    adv();
                    return mk_int(-v);
                }
                return mk_struct1("-", parse_term(200));
            }
            const OpDef *pfx = lookup_prefix(t.text);
            if (pfx) {
                adv();
                /* Both fx and fy take an operand of strictly lower
                 * precedence, so the same bound works for either. */
                return mk_struct1(pfx->name, parse_term(pfx->prec - 1));
            }
        }
        adv();
        if (g_tok.kind == TK_LP) {
            adv();
            Term **args = NULL;
            int n = 0, cap = 0;
            if (g_tok.kind != TK_RP) {
                for (;;) {
                    if (n == cap) {
                        cap = cap ? cap * 2 : 8;
                        args = xrealloc(args, sizeof(Term *) * (size_t)cap);
                    }
                    args[n++] = parse_term(999);
                    if (g_tok.kind == TK_COMMA) {
                        adv();
                        continue;
                    }
                    break;
                }
            }
            if (g_tok.kind != TK_RP)
                parse_error("expected ')'");
            adv();
            Term *r = mk_structv(intern(t.text), args, n);
            free(args);
            return r;
        }
        return mk_atom(t.text);
    }
    default:
        parse_error("expected a term");
    }
    return NULL;
}

static Term *parse_term(int maxprec)
{
    Term *left = parse_primary();
    for (;;) {
        const OpDef *op = NULL;
        const char *name = NULL;
        if (g_tok.kind == TK_ATOM) {
            name = g_tok.text;
            op = lookup_infix(name);
        } else if (g_tok.kind == TK_COMMA) {
            name = ",";
            op = lookup_infix(",");
        }
        if (!op || op->prec > maxprec)
            break;
        adv();
        int rmax = (op->type == OP_XFY) ? op->prec : op->prec - 1;
        Term *right = parse_term(rmax);
        left = mk_struct2(name, left, right);
    }
    return left;
}

/* ------------------------------------------------------------------ */
/* Clause database                                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    Term *head;
    Term *body; /* NULL for facts */
} Clause;

static Clause *g_clauses;
static int g_clause_n, g_clause_cap;

static void add_clause(Term *head, Term *body)
{
    if (g_clause_n == g_clause_cap) {
        g_clause_cap = g_clause_cap ? g_clause_cap * 2 : 64;
        g_clauses = xrealloc(g_clauses,
                             sizeof(Clause) * (size_t)g_clause_cap);
    }
    g_clauses[g_clause_n].head = head;
    g_clauses[g_clause_n].body = body;
    g_clause_n++;
}

/* ------------------------------------------------------------------ */
/* Solver                                                             */
/* ------------------------------------------------------------------ */

enum { CP_CLAUSES, CP_DISJ };

/* The goal stack is an immutable linked list.  A choice point stores the list
 * as it was when its goal was selected; executing a goal never mutates nodes
 * below the current point, so a continuation cannot be overwritten by later
 * pushes (an array stack cannot guarantee that). */
typedef struct GNode {
    Term *goal;
    struct GNode *next;
} GNode;

typedef struct {
    Term *goal;
    int next_clause;
    GNode *cont; /* continuation goals, in execution order */
    int frame_h;
    int trail_mark;
    int kind;
    Term *alt; /* second branch for CP_DISJ */
} CP;

typedef struct Solver {
    GNode *goals;
    CP *cp;
    int cn, cc;
    int *fr;
    int fn, fc;
} Solver;

static Solver *solver_new(void)
{
    Solver *s = malloc(sizeof *s);
    if (!s) {
        fprintf(stderr, "mpl: out of memory\n");
        exit(1);
    }
    memset(s, 0, sizeof *s);
    return s;
}

static void solver_free(Solver *s)
{
    free(s->cp);
    free(s->fr);
    free(s);
}

static void push_goal(Solver *s, Term *t)
{
    GNode *n = xalloc(sizeof *n);
    n->goal = t;
    n->next = s->goals;
    s->goals = n;
}

static void push_cp(Solver *s, CP cp)
{
    if (s->cn == s->cc) {
        s->cc = s->cc ? s->cc * 2 : 32;
        s->cp = xrealloc(s->cp, sizeof(CP) * (size_t)s->cc);
    }
    s->cp[s->cn++] = cp;
}

static void push_frame(Solver *s, int barrier)
{
    if (s->fn == s->fc) {
        s->fc = s->fc ? s->fc * 2 : 16;
        s->fr = xrealloc(s->fr, sizeof(int) * (size_t)s->fc);
    }
    s->fr[s->fn++] = barrier;
}

static int find_clause(Term *goal, int start)
{
    Atom *f;
    int ar;
    if (goal->tag == T_ATOM) {
        f = goal->u.atom;
        ar = 0;
    } else if (goal->tag == T_STRUCT) {
        f = goal->u.s.functor;
        ar = goal->u.s.arity;
    } else {
        return -1;
    }
    for (int i = start; i < g_clause_n; i++) {
        Term *h = g_clauses[i].head;
        if (ar == 0) {
            if (h->tag == T_ATOM && h->u.atom == f)
                return i;
        } else if (h->tag == T_STRUCT && h->u.s.functor == f &&
                   h->u.s.arity == ar) {
            return i;
        }
    }
    return -1;
}

static int run_solver(Solver *s, int (*cb)(void *), void *ctx);

static int exec_goal(Solver *s, Term *g);
static int exec_builtin(Solver *s, Term *g, int *handled);

static int activate(Solver *s, Clause *c, Term *goal)
{
    /* Cut barrier: height of the choice point stack before this clause's own
     * alternative-clause choice point was pushed.  A cut in the body drops
     * that choice point (committing to this clause) and everything newer. */
    int barrier = s->cn - 1;
    CopyMap m = { 0 };
    Term *head = copy_term(c->head, &m);
    Term *body = c->body ? copy_term(c->body, &m) : NULL;
    copymap_free(&m);

    if (!unify(head, goal))
        return 0;
    if (!body)
        return 1; /* fact: nothing to execute, no frame needed */

    push_frame(s, barrier);
    push_goal(s, &g_marker); /* runs after the body, pops the frame */
    push_goal(s, body);
    return 1;
}

static int backtrack(Solver *s)
{
    while (s->cn > 0) {
        CP cp = s->cp[--s->cn];
        undo_to(cp.trail_mark);
        s->goals = cp.cont;
        s->fn = cp.frame_h;

        if (cp.kind == CP_DISJ) {
            push_goal(s, cp.alt);
            return 1;
        }

        int idx = find_clause(cp.goal, cp.next_clause);
        if (idx < 0)
            continue;
        CP nc = cp;
        nc.next_clause = idx + 1;
        push_cp(s, nc);
        if (activate(s, &g_clauses[idx], cp.goal))
            return 1;
        /* Head unification failed; the choice point just pushed is popped by
         * the next loop iteration, which tries the following clause. */
    }
    return 0;
}

/* Enumerate solutions.  cb is called with every solution while bindings are
 * still in place; a nonzero return stops the search.  Returns solution count. */
static int run_solver(Solver *s, int (*cb)(void *), void *ctx)
{
    int nsol = 0;
    for (;;) {
        if (!s->goals) {
            nsol++;
            if (cb && cb(ctx))
                return nsol;
            if (!backtrack(s))
                return nsol;
            continue;
        }
        GNode *node = s->goals;
        s->goals = node->next;
        Term *g = node->goal;
        if (g->tag == T_MARKER) {
            s->fn--;
            continue;
        }
        g = deref(g);
        if (!exec_goal(s, g)) {
            if (!backtrack(s))
                return nsol;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Built-in predicates                                                */
/* ------------------------------------------------------------------ */

#define B(v) do { *handled = 1; return (v); } while (0)

static int cb_stop(void *ctx)
{
    (void)ctx;
    return 1;
}

typedef struct {
    Term **items;
    int n, cap;
    Term *tmpl;
} FindCtx;

static int findall_cb(void *p)
{
    FindCtx *c = p;
    CopyMap m = { 0 };
    Term *copy = copy_term(c->tmpl, &m);
    copymap_free(&m);
    if (c->n == c->cap) {
        c->cap = c->cap ? c->cap * 2 : 8;
        c->items = xrealloc(c->items, sizeof(Term *) * (size_t)c->cap);
    }
    c->items[c->n++] = copy;
    return 0;
}

static int exec_builtin(Solver *s, Term *g, int *handled)
{
    if (g->tag == T_ATOM) {
        const char *n = g->u.atom->name;
        if (!strcmp(n, "true"))
            B(1);
        if (!strcmp(n, "fail") || !strcmp(n, "false"))
            B(0);
        if (!strcmp(n, "!")) {
            /* Inside a clause, cut drops the choice points created since that
             * clause was entered.  At the top level of a query or directive
             * there is no frame, and a cut commits the whole query, so the
             * barrier is zero. */
            s->cn = s->fn > 0 ? s->fr[s->fn - 1] : 0;
            B(1);
        }
        if (!strcmp(n, "nl")) {
            putchar('\n');
            B(1);
        }
        if (!strcmp(n, "halt")) {
            fflush(stdout);
            exit(0);
        }
        return 0;
    }
    if (g->tag != T_STRUCT)
        return 0;

    const char *n = g->u.s.functor->name;
    int ar = g->u.s.arity;
    Term **a = g->u.s.args;

    /* Conjunction: execute left then right.  Goals are a LIFO stack, so the
     * right operand is pushed first. */
    if (ar == 2 && !strcmp(n, ",")) {
        push_goal(s, a[1]);
        push_goal(s, a[0]);
        B(1);
    }

    /* Disjunction and if-then-else. */
    if (ar == 2 && !strcmp(n, ";")) {
        Term *left = deref(a[0]);
        if (left->tag == T_STRUCT && left->u.s.arity == 2 &&
            !strcmp(left->u.s.functor->name, "->")) {
            /* (C -> T ; E): run C in an isolated solver, commit to its first
             * solution (keeping its bindings), then run T.  On failure of C
             * all of C's bindings are undone and E is executed. */
            int mark = g_trail_n;
            Solver *sub = solver_new();
            push_goal(sub, left->u.s.args[0]);
            int ns = run_solver(sub, cb_stop, NULL);
            solver_free(sub);
            if (ns > 0) {
                push_goal(s, left->u.s.args[1]);
            } else {
                undo_to(mark);
                push_goal(s, a[1]);
            }
            B(1);
        }
        CP cp = { NULL, 0, s->goals, s->fn, g_trail_n, CP_DISJ, a[1] };
        push_cp(s, cp);
        push_goal(s, a[0]);
        B(1);
    }
    if (ar == 2 && !strcmp(n, "->")) {
        int mark = g_trail_n;
        Solver *sub = solver_new();
        push_goal(sub, a[0]);
        int ns = run_solver(sub, cb_stop, NULL);
        solver_free(sub);
        if (ns == 0) {
            undo_to(mark);
            B(0);
        }
        push_goal(s, a[1]);
        B(1);
    }

    if (ar == 1) {
        if (!strcmp(n, "write") || !strcmp(n, "print")) {
            int saved = g_print_quoted;
            g_print_quoted = 0;
            print_term(stdout, a[0], 0);
            g_print_quoted = saved;
            B(1);
        }
        if (!strcmp(n, "writeln")) {
            int saved = g_print_quoted;
            g_print_quoted = 0;
            print_term(stdout, a[0], 0);
            g_print_quoted = saved;
            putchar('\n');
            B(1);
        }
        if (!strcmp(n, "writeq")) {
            int saved = g_print_quoted;
            g_print_quoted = 1;
            print_term(stdout, a[0], 0);
            g_print_quoted = saved;
            B(1);
        }
        if (!strcmp(n, "tab")) {
            long v;
            if (!eval_arith(a[0], &v))
                B(0);
            for (long i = 0; i < v; i++)
                putchar(' ');
            B(1);
        }
        if (!strcmp(n, "var")) {
            Term *x = deref(a[0]);
            B(x->tag == T_VAR);
        }
        if (!strcmp(n, "nonvar")) {
            Term *x = deref(a[0]);
            B(x->tag != T_VAR);
        }
        if (!strcmp(n, "atom")) {
            Term *x = deref(a[0]);
            B(x->tag == T_ATOM);
        }
        if (!strcmp(n, "integer") || !strcmp(n, "number")) {
            Term *x = deref(a[0]);
            B(x->tag == T_INT);
        }
        if (!strcmp(n, "compound")) {
            Term *x = deref(a[0]);
            B(x->tag == T_STRUCT);
        }
        if (!strcmp(n, "atomic")) {
            Term *x = deref(a[0]);
            B(x->tag == T_ATOM || x->tag == T_INT);
        }
        if (!strcmp(n, "callable")) {
            Term *x = deref(a[0]);
            B(x->tag == T_ATOM || x->tag == T_STRUCT);
        }
        if (!strcmp(n, "call")) {
            Term *x = deref(a[0]);
            if (x->tag == T_VAR || x->tag == T_INT) {
                fprintf(stderr, "mpl: error: call/1 of non-callable term\n");
                B(0);
            }
            push_goal(s, x);
            B(1);
        }
        if (!strcmp(n, "once")) {
            int mark = g_trail_n;
            Solver *sub = solver_new();
            push_goal(sub, a[0]);
            int ns = run_solver(sub, cb_stop, NULL);
            solver_free(sub);
            if (ns == 0) {
                undo_to(mark);
                B(0);
            }
            B(1);
        }
        if (!strcmp(n, "\\+")) {
            int mark = g_trail_n;
            Solver *sub = solver_new();
            push_goal(sub, a[0]);
            int ns = run_solver(sub, cb_stop, NULL);
            solver_free(sub);
            undo_to(mark);
            B(ns == 0);
        }
        if (!strcmp(n, "halt")) {
            Term *x = g->u.s.args[0];
            long v;
            if (!eval_arith(x, &v))
                B(0);
            fflush(stdout);
            exit((int)v);
        }
    }

    if (ar == 2) {
        if (!strcmp(n, "="))
            B(unify(a[0], a[1]));
        if (!strcmp(n, "\\=")) {
            int mark = g_trail_n;
            int ok = unify(a[0], a[1]);
            undo_to(mark);
            B(!ok);
        }
        if (!strcmp(n, "==")) {
            Term *x = deref(a[0]), *y = deref(a[1]);
            B(x == y);
        }
        if (!strcmp(n, "\\==")) {
            Term *x = deref(a[0]), *y = deref(a[1]);
            B(x != y);
        }
        if (!strcmp(n, "is")) {
            long v;
            if (!eval_arith(a[1], &v))
                B(0);
            B(unify(a[0], mk_int(v)));
        }
        if (!strcmp(n, "=:=") || !strcmp(n, "=\\=") ||
            !strcmp(n, "<") || !strcmp(n, ">") ||
            !strcmp(n, "=<") || !strcmp(n, ">=")) {
            long x, y;
            if (!eval_arith(a[0], &x) || !eval_arith(a[1], &y))
                B(0);
            if (!strcmp(n, "=:=")) B(x == y);
            if (!strcmp(n, "=\\=")) B(x != y);
            if (!strcmp(n, "<")) B(x < y);
            if (!strcmp(n, ">")) B(x > y);
            if (!strcmp(n, "=<")) B(x <= y);
            B(x >= y);
        }
        if (!strcmp(n, "length")) {
            Term *l = deref(a[0]);
            long cnt = 0;
            for (;;) {
                l = deref(l);
                if (l->tag == T_STRUCT && l->u.s.arity == 2 &&
                    !strcmp(l->u.s.functor->name, ".")) {
                    cnt++;
                    l = l->u.s.args[1];
                    if (cnt > 1000000)
                        B(0);
                    continue;
                }
                break;
            }
            if (!(l->tag == T_ATOM && !strcmp(l->u.atom->name, "[]")))
                B(0);
            Term *len = deref(a[1]);
            if (len->tag == T_INT)
                B(len->u.ival == cnt);
            B(unify(a[1], mk_int(cnt)));
        }
        if (!strcmp(n, "copy_term")) {
            CopyMap m = { 0 };
            Term *c = copy_term(a[0], &m);
            copymap_free(&m);
            B(unify(a[1], c));
        }
    }

    if (ar == 3 && !strcmp(n, "functor")) {
        Term *t = deref(a[0]);
        if (t->tag == T_VAR) {
            Term *f = deref(a[1]);
            Term *cnt = deref(a[2]);
            if (f->tag != T_ATOM || cnt->tag != T_INT)
                B(0);
            long k = cnt->u.ival;
            if (k < 0 || k > 100000)
                B(0);
            if (k == 0)
                B(unify(a[0], mk_atom(f->u.atom->name)));
            Term **args = xalloc(sizeof(Term *) * (size_t)k);
            for (long i = 0; i < k; i++)
                args[i] = mk_var();
            B(unify(a[0], mk_structv(f->u.atom, args, (int)k)));
        }
        if (t->tag == T_ATOM)
            B(unify(a[1], mk_atom(t->u.atom->name)) &&
              unify(a[2], mk_int(0)));
        if (t->tag == T_INT)
            B(unify(a[1], mk_int(t->u.ival)) && unify(a[2], mk_int(0)));
        if (t->tag == T_STRUCT)
            B(unify(a[1], mk_atom(t->u.s.functor->name)) &&
              unify(a[2], mk_int(t->u.s.arity)));
        B(0);
    }
    if (ar == 3 && !strcmp(n, "arg")) {
        Term *idx = deref(a[0]);
        Term *t = deref(a[1]);
        if (idx->tag != T_INT || t->tag != T_STRUCT)
            B(0);
        long i = idx->u.ival;
        if (i < 1 || i > t->u.s.arity)
            B(0);
        B(unify(a[2], t->u.s.args[i - 1]));
    }
    if (ar == 2 && !strcmp(n, "=..")) {
        Term *t = deref(a[0]);
        if (t->tag != T_VAR) {
            Term *args[2];
            (void)args;
            Term *list;
            if (t->tag == T_STRUCT) {
                int k = t->u.s.arity;
                Term **elems = xalloc(sizeof(Term *) * (size_t)(k + 1));
                elems[0] = mk_atom(t->u.s.functor->name);
                for (int i = 0; i < k; i++)
                    elems[i + 1] = t->u.s.args[i];
                list = mk_atom("[]");
                for (int i = k; i >= 0; i--)
                    list = mk_struct2(".", elems[i], list);
            } else {
                list = mk_struct2(".", t, mk_atom("[]"));
            }
            B(unify(a[1], list));
        }
        Term *l = deref(a[1]);
        Term *elems[1000];
        int n = 0;
        for (;;) {
            l = deref(l);
            if (l->tag == T_ATOM && !strcmp(l->u.atom->name, "[]"))
                break;
            if (!(l->tag == T_STRUCT && l->u.s.arity == 2 &&
                  !strcmp(l->u.s.functor->name, ".")) || n >= 1000)
                B(0);
            elems[n++] = l->u.s.args[0];
            l = l->u.s.args[1];
        }
        if (n == 0)
            B(0);
        Term *f = deref(elems[0]);
        if (f->tag != T_ATOM)
            B(0);
        if (n == 1)
            B(unify(a[0], mk_atom(f->u.atom->name)));
        B(unify(a[0], mk_structv(f->u.atom, elems + 1, n - 1)));
    }

    if (ar == 3 && !strcmp(n, "findall")) {
        int mark = g_trail_n;
        FindCtx fc = { NULL, 0, 0, a[0] };
        Solver *sub = solver_new();
        push_goal(sub, a[1]);
        run_solver(sub, findall_cb, &fc);
        solver_free(sub);
        undo_to(mark);
        Term *list = mk_atom("[]");
        for (int i = fc.n - 1; i >= 0; i--)
            list = mk_struct2(".", fc.items[i], list);
        free(fc.items);
        B(unify(a[2], list));
    }

    return 0;
}

static int exec_goal(Solver *s, Term *g)
{
    if (g->tag == T_VAR || g->tag == T_INT) {
        fprintf(stderr, "mpl: error: call of non-callable term: ");
        print_term(stderr, g, 0);
        fputc('\n', stderr);
        return 0;
    }
    int handled = 0;
    int r = exec_builtin(s, g, &handled);
    if (handled)
        return r;

    int idx = find_clause(g, 0);
    if (idx < 0) {
        fprintf(stderr, "mpl: warning: undefined predicate ");
        if (g->tag == T_ATOM)
            fprintf(stderr, "%s/0\n", g->u.atom->name);
        else
            fprintf(stderr, "%s/%d\n", g->u.s.functor->name, g->u.s.arity);
        return 0;
    }
    CP cp = { g, idx + 1, s->goals, s->fn, g_trail_n, CP_CLAUSES, NULL };
    push_cp(s, cp);
    return activate(s, &g_clauses[idx], g);
}

/* ------------------------------------------------------------------ */
/* Source loading, queries, REPL                                      */
/* ------------------------------------------------------------------ */

static void run_directive(Term *goal, const char *file, int line)
{
    Solver *s = solver_new();
    push_goal(s, goal);
    int n = run_solver(s, cb_stop, NULL);
    solver_free(s);
    if (n == 0)
        fprintf(stderr, "%s:%d: warning: directive failed\n", file, line);
}

static void load_source(const char *src, const char *name)
{
    Lexer lx = { src, 0, 1, name };
    g_lx = &lx;
    adv();
    while (g_tok.kind != TK_EOF) {
        int start_line = g_tok.line;
        g_named_n = 0;
        Term *t = parse_term(1200);
        if (g_tok.kind != TK_DOT)
            parse_error("expected '.' at end of clause");
        adv();
        if (t->tag == T_STRUCT && t->u.s.arity == 2 &&
            !strcmp(t->u.s.functor->name, ":-")) {
            add_clause(t->u.s.args[0], t->u.s.args[1]);
        } else if (t->tag == T_STRUCT && t->u.s.arity == 1 &&
                   !strcmp(t->u.s.functor->name, ":-")) {
            run_directive(t->u.s.args[0], name, start_line);
        } else {
            Term *h = t;
            if (!(h->tag == T_ATOM || h->tag == T_STRUCT))
                parse_error("clause head must be an atom or compound term");
            add_clause(h, NULL);
        }
    }
}

static char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "mpl: cannot open %s: %s\n", path, strerror(errno));
        exit(1);
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fprintf(stderr, "mpl: cannot seek %s\n", path);
        exit(1);
    }
    long sz = ftell(f);
    if (sz < 0) {
        fprintf(stderr, "mpl: cannot size %s\n", path);
        exit(1);
    }
    rewind(f);
    char *buf = malloc((size_t)sz + 1);
    if (!buf) {
        fprintf(stderr, "mpl: out of memory\n");
        exit(1);
    }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[got] = '\0';
    return buf;
}

static Term *parse_query(const char *src)
{
    Lexer lx = { src, 0, 1, "<query>" };
    g_lx = &lx;
    g_named_n = 0;
    adv();
    Term *t = parse_term(1200);
    if (g_tok.kind != TK_EOF && g_tok.kind != TK_DOT)
        parse_error("trailing input after goal");
    return t;
}

static void print_bindings(void)
{
    int any = 0;
    for (int i = 0; i < g_named_n; i++) {
        const char *name = g_named[i].name;
        if (name[0] == '_')
            continue; /* named-with-underscore and anonymous are hidden */
        Term *v = g_named[i].var;
        Term *d = deref(v);
        if (d == v)
            continue; /* unbound */
        if (any)
            fputs(", ", stdout);
        printf("%s = ", name);
        print_term(stdout, d, 0);
        any = 1;
    }
    if (!any)
        fputs("true", stdout);
    fputc('\n', stdout);
}

static int cb_first(void *ctx)
{
    (void)ctx;
    print_bindings();
    return 1;
}

static int cb_all(void *ctx)
{
    (void)ctx;
    print_bindings();
    return 0;
}

static int g_quiet;

static int cb_interactive(void *ctx)
{
    (void)ctx;
    print_bindings();
    if (!g_quiet) {
        fputs(" ; ", stdout);
        fflush(stdout);
    }
    int c;
    int more = 0;
    while ((c = getchar()) != EOF && c != '\n') {
        if (c == ';')
            more = 1;
    }
    return !more;
}

static void solve_and_report(Term *goal, int all, int interactive)
{
    Solver *s = solver_new();
    push_goal(s, goal);
    int (*cb)(void *) = all ? cb_all : (interactive ? cb_interactive : cb_first);
    int n = run_solver(s, cb, NULL);
    solver_free(s);
    if (n == 0)
        fputs("false.\n", stdout);
    else if (interactive && all)
        fputc('\n', stdout);
}

static void repl(void)
{
    char *line = NULL;
    size_t cap = 0;
    for (;;) {
        if (!g_quiet) {
            fputs("?- ", stdout);
            fflush(stdout);
        }
        ssize_t n = getline(&line, &cap, stdin);
        if (n < 0)
            break;
        while (n > 0 && isspace((unsigned char)line[n - 1]))
            line[--n] = '\0';
        if (n == 0)
            continue;
        if (!strcmp(line, "halt.") || !strcmp(line, "halt"))
            break;
        if (!strcmp(line, "help")) {
            fputs("Enter a Prolog goal ending with '.'; 'halt.' exits.\n"
                  "Supported: facts, rules, lists, integer arithmetic, cut (!),\n"
                  "if-then-else, findall/3, between/3, member/2, append/3, etc.\n",
                  stdout);
            continue;
        }
        if (setjmp(g_parse_jmp)) {
            g_parse_recover = 0;
            continue;
        }
        g_parse_recover = 1;
        Term *q = parse_query(line);
        g_parse_recover = 0;
        solve_and_report(q, 0, 1);
    }
    free(line);
}

/* A tiny prelude keeps the C core free of list utility boilerplate and shows
 * that the language is expressive enough to define its own tools. */
static const char *PRELUDE =
    "member(X, [X|_]).\n"
    "member(X, [_|T]) :- member(X, T).\n"
    "append([], L, L).\n"
    "append([H|T], L, [H|R]) :- append(T, L, R).\n"
    "select(X, [X|T], T).\n"
    "select(X, [H|T], [H|R]) :- select(X, T, R).\n"
    "reverse(L, R) :- rev_(L, [], R).\n"
    "rev_([], A, A).\n"
    "rev_([H|T], A, R) :- rev_(T, [H|A], R).\n"
    "between(L, H, X) :- L =< H, ( X = L ; L1 is L + 1, between(L1, H, X) ).\n"
    "numlist(L, H, []) :- L > H.\n"
    "numlist(L, H, [L|T]) :- L =< H, L1 is L + 1, numlist(L1, H, T).\n"
    "last([X], X).\n"
    "last([_|T], X) :- last(T, X).\n"
    "nth0(0, [X|_], X).\n"
    "nth0(I, [_|T], X) :- I > 0, I1 is I - 1, nth0(I1, T, X).\n"
    "forall(C, A) :- \\+ (C, \\+ A).\n";

static void usage(FILE *out, const char *prog)
{
    fprintf(out,
            "usage: %s [options] [file.pl ...]\n"
            "  -g GOAL   run GOAL after loading files, print bindings\n"
            "  -a        with -g, enumerate all solutions\n"
            "  -q        do not print the REPL prompt\n"
            "  -h        show this help\n"
            "Without -g, files are loaded and an interactive session starts\n"
            "when stdin is a terminal.\n",
            prog);
}

int main(int argc, char **argv)
{
    load_source(PRELUDE, "<prelude>");

    const char *goal_src = NULL;
    int all = 0;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-q")) {
            g_quiet = 1;
        } else if (!strcmp(argv[i], "-a")) {
            all = 1;
        } else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            usage(stdout, argv[0]);
            return 0;
        } else if (!strcmp(argv[i], "-g")) {
            if (++i >= argc) {
                fprintf(stderr, "mpl: -g needs a goal argument\n");
                return 1;
            }
            goal_src = argv[i];
        } else if (argv[i][0] == '-' && argv[i][1]) {
            fprintf(stderr, "mpl: unknown option %s\n", argv[i]);
            usage(stderr, argv[0]);
            return 1;
        } else {
            char *src = read_file(argv[i]);
            load_source(src, argv[i]);
            free(src); /* the lexer copies every token into the arena */
        }
    }

    if (goal_src) {
        Term *q = parse_query(goal_src);
        solve_and_report(q, all, 0);
        return 0;
    }
    if (!isatty(0))
        return 0;
    repl();
    return 0;
}
