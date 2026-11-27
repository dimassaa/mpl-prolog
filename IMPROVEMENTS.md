# IMPROVEMENTS

Prioritised backlog of non-critical findings. Nothing here blocks the current
state: `make test` passes and the documented examples run correctly.

## High value

1. **Term memory reclamation.** The arena never reuses memory. A correct
   improvement is to record an arena mark in every choice point and reset it on
   backtracking. This is only safe if no surviving choice point can reference a
   term allocated after its mark; proving that requires care around the goal
   stack (which is already immutable) and the trail. Until then memory grows
   linearly with search effort.
2. **Predicate indexing.** `find_clause` scans the clause array linearly.
   Indexing on functor/arity, then on the first argument, would matter for
   programs with hundreds of facts.
3. **ISO error terms.** Arithmetic on unbound variables and calls to undefined
   predicates currently print to stderr and fail. Proper behaviour is
   `instantiation_error` / `existence_error` terms with `catch/throw`.
4. **`assertz/1`, `retract/1`, `abolish/1`.** Would make the interpreter usable
   for dynamic knowledge bases and let tests count solutions without `findall`.
5. **Optional occurs check.** It is always on for safety. A flag to disable it
   would allow rational trees and speed up heavy unification, at the cost of
   cyclic-term hazards that the printer/copy code currently avoids.

## Medium value

6. **Floats and strings.** Integer-only arithmetic is a documented limit.
   Adding doubles (with `is` coercion rules) and double-quoted strings (code
   lists or a string type) would widen the usable subset.
7. **`sort/2`, `msort/2`, `compare/3`.** Requires a total order over terms
   (standard order of terms); useful for many Prolog idioms.
8. **`read/1` and `consult/1`.** The parser is already term-oriented; exposing
   it to programs would allow meta-interpreters and runtime loading.
9. **Minimal-parenthesis operator printing.** Output is correct and
   re-parseable, but fully parenthesised. A precedence-aware printer would be
   more readable, especially for the differentiation example.
10. **Multi-line REPL input.** Currently one goal per line; a continuation
    prompt until the terminating `.` would be friendlier.
11. **REPL history/completion.** Needs a terminal library; out of scope for a
    libc-only build.
12. **Better undefined-predicate diagnostics.** Deduplicate the warning and
    suggest near-miss predicate names.

## Low value / polish

13. **Safety caps are silent.** `=../2` accepts at most 1000 list elements and
    `functor/3` at most 100000 arguments. They fail instead of reporting why.
14. **Arithmetic overflow.** `long` arithmetic wraps silently; checked
    arithmetic or a bignum layer would be needed for correctness on large
    values.
15. **`nth0/3` with unbound index.** The prelude version requires the index to
    be bound because comparisons on unbound variables error. A nondeterministic
    definition using `between/3` and recursion would fix it.
16. **Arena alignment.** Payload is 8-byte aligned, which suffices for all
    current term fields. A future field needing 16-byte alignment (e.g. long
    double) would require fixing the chunk header alignment.
17. **Tests for parser errors.** The suite tests successful programs; negative
    parser tests (unterminated quote, missing dot, bad token) are not covered.
18. **Benchmarks.** A small `make bench` target for queens 8/9 and deep
    recursion would make performance regressions visible.
