# mpl — a small Prolog interpreter in pure C

`mpl` is a self-contained Prolog interpreter written in one C11 file
(`src/mpl.c`), with no dependencies beyond the C standard library and POSIX
`getline`/`isatty`.

It is not a toy parser demo: it implements a real resolution engine with
unification, backtracking, cut, arithmetic, lists, `findall/3`, if-then-else
and a small prelude. The 8-queens benchmark finds all **92** solutions in about
0.15 s on a laptop, which is used as a regression test.

No 3D graphics, no external runtime, no build system beyond `make`.

## Build and run

Requires a C11 compiler and POSIX `getline`/`isatty` (any Linux, macOS or BSD
system). No configure step, no dependencies to install.

```sh
make            # builds ./mpl
make test       # runs the regression suite (11 programs, expected stdout)
make clean      # removes the binary
```

Interactive session after loading a program:

```sh
./mpl examples/family.pl
?- ancestor(tom, X).
X = bob ;
X = ann ;
X = pat ;
```

At the `;` prompt press `;` + Enter for the next solution, or Enter to stop.

Run a single goal from the shell:

```sh
./mpl -g "append([1,2], [3], L)"
L = [1, 2, 3]

./mpl -a -g "member(X, [a,b,c])"      # enumerate all solutions
X = a
X = b
X = c

./mpl -h                              # options: -g GOAL, -a, -q, -h
```

`-q` suppresses the REPL prompt (useful when stdin is redirected).

Load one or more files (`mpl file1.pl file2.pl`); all clauses share one
database. A loaded file may also contain `:- Goal.` directives, which are
executed immediately (used by the test suite to render deterministic output).

Exit status is 0 for normal runs; parse/IO errors exit nonzero.

## Examples

| File | Shows |
| --- | --- |
| `examples/queens.pl` | backtracking search, arithmetic, `\+`, `findall`, 92 8-queens solutions |
| `examples/family.pl` | recursive rules, list building with `findall` |
| `examples/diff.pl` | symbolic differentiation (unsimplified expressions) |

```sh
./mpl -q examples/queens.pl     # [5, 3, 1, 6, 4, 2] and 92
./mpl -q examples/family.pl     # [ann, pat] etc.
./mpl -q examples/diff.pl       # (((1 * x) + (x * 1)) + 0) ...
```

## Language subset

### Terms

* Atoms: `foo`, `'hello world'`, `[]`, `'+'` (quoted atoms use `''` to escape a
  quote).
* Variables: `X`, `_Foo`, `_` (each `_` is fresh).
* Integers: decimal, including negative literals such as `-3`.
* Compound terms: `f(a, 1, [x|T])`.
* Lists: `[]`, `[a,b]`, `[H|T]`.

### Programs

```prolog
fact(a).
rule(X) :- goal1(X), goal2(X).
rule(X) :- ( X > 0 -> positive(X) ; nonpositive(X) ).
```

Clauses end with `.`. `%` starts a line comment, `/* ... */` a block comment.
`:- Goal.` at load time runs a directive.

### Operators

Precedence follows the usual Prolog table for the supported subset:

| Precedence | Operators |
| --- | --- |
| 1200 | `:-` (xfx), `:-` (prefix, directives) |
| 1100 | `;` (xfy) |
| 1050 | `->` (xfy) |
| 1000 | `,` (xfy) |
| 700 | `=`, `\=`, `==`, `\==`, `=:=`, `=\=`, `<`, `>`, `=<`, `>=`, `is`, `=..` (xfx) |
| 500 | `+`, `-`, `/\`, `\/` (yfx) |
| 400 | `*`, `/`, `//`, `mod`, `rem`, `<<`, `>>` (yfx) |
| 200 | `^` (xfy), unary `-`, unary `+` |
| 900 | `\+` (prefix) |

Operator atoms are also legal functors when written in quoted form:
`'+'(1,2)`.

### Built-in predicates

* Control: `true/0`, `fail/0`, `false/0`, `!/0`, `,`/2, `;`/2, `->`/2,
  `call/1`, `once/1`, `\+`/1.
* Unification: `=/2`, `\=/2`, `==/2`, `\==/2`.
* Types: `var/1`, `nonvar/1`, `atom/1`, `integer/1`, `number/1`, `atomic/1`,
  `compound/1`, `callable/1`.
* Arithmetic: `is/2`, `=:=/2`, `=\=/2`, `</2`, `>/2`, `=</2`, `>=/2`;
  expression functors `+ - * / // mod rem ^ min max abs` (integers only).
* Lists/meta: `length/2`, `findall/3`, `copy_term/2`, `functor/3`, `arg/3`,
  `=../2`.
* IO: `write/1`, `writeq/1`, `print/1`, `writeln/1`, `nl/0`, `tab/1`.
* Process: `halt/0`, `halt/1`.

### Prelude

Written in Prolog itself (`PRELUDE` in `src/mpl.c`), available in every
session: `member/2`, `append/3`, `select/3`, `reverse/2`, `between/3`,
`numlist/3`, `last/2`, `nth0/3`, `forall/2`. User clauses are added after the prelude; a user definition of
the same name/arity is shadowed by the prelude (there is no `abolish`).

### Verification

`make test` runs:

```
t01_unify   unification, occurs check, type tests
t02_lists   append/reverse/member/select/length/findall
t03_arith   integer arithmetic, comparisons, between, power
t04_cut     cut inside predicates and at query level
t05_ite     if-then-else, once, negation
t06_queens  counts 4 solutions for 6-queens and 92 for 8-queens
t07_family  recursive ancestry and answer ordering
t08_diff    symbolic differentiation
t09_recursion 50,000-deep recursive countdown (explicit goal stack)
t10_meta    functor/3, arg/3, =../2, last, nth0, forall
t11_syntax  quoted atoms, unary minus, precedence, writeq
```

Each test is a `.pl` file with directives that print results; `tests/run.sh`
diffs stdout against the checked-in `.out` file. The suite also passes under
AddressSanitizer/UBSan.

## How it works (short tour)

1. **Arena**: all terms live in bump-allocated chunks and are never freed
   during a run. This removes lifetime bugs at the cost of memory growth.
2. **Unification**: variables are mutable cells with an optional reference;
   the trail records each binding so backtracking can undo it. The occurs
   check is always enabled to keep cyclic terms out.
3. **Solver**: an explicit machine with two stacks.
   * The goal stack is an immutable linked list of `GNode`s. Choice points
     store the continuation pointer, so executing a goal can never overwrite
     a continuation that a choice point still needs.
   * Choice points store the next clause to try, the trail height, the frame
     height and the continuation.
4. **Cut**: entering a clause pushes the choice-point height before its own
   alternatives onto a frame stack. `!` truncates the choice-point stack to
   that height. At query top level the barrier is zero.
5. **Disjunction and if-then-else**: `;` pushes a choice point holding the
   right branch. `(C -> T ; E)` runs `C` in an isolated sub-solver, commits to
   its first solution while keeping bindings, then runs `T`; if `C` fails all
   of its bindings are undone and `E` runs. `\+`, `once/1` and `findall/3`
   use the same sub-solver isolation, which also makes cut inside them local.

Because the goal stack is explicit, deep Prolog recursion does not consume C
stack: the suite runs a 50,000-step countdown, and a 200,000-step one was
verified manually.

## Known limitations

* **Integers only**; no floats, rationals, strings, chars or code lists.
* **Occurs check always on** (`X = f(X)` fails). Safer and simpler than ISO
  Prolog's default, but a deviation.
* **`/` and `//` truncate toward zero; `mod` follows the C `%` sign rule**,
  which differs from ISO `mod` for negative operands.
* **Term memory is never reclaimed** (no GC, no arena reset). Fine for
  example-sized programs; a long-running server would grow unboundedly.
* **No `assert`/`retract`**, no modules, no DCG, no tabling, no exceptions
  (`catch`/`throw`), no attributed variables.
* **No indexing**: clause selection scans all clauses of a predicate.
* **Undefined predicates** print a warning to stderr and fail instead of
  raising an existence error.
* Arithmetic overflow is not checked; integer parsing uses `long`.
* Safety caps: `=../2` accepts at most 1000 list elements, `functor/3` at most
  100000 arguments; exceeding them just fails.
* `nth0/3` needs a bound index because comparisons on unbound variables print
  an error and fail rather than raising an instantiation error.
* The REPL reads **single-line goals**; files are loaded from seekable streams.
* Operator output is fully parenthesised rather than minimal.

See `IMPROVEMENTS.md` for the prioritised backlog.

## Repository layout

```
src/mpl.c        the whole interpreter: lexer, parser, solver, builtins
Makefile         build, test and clean targets
examples/        small Prolog programs used in the README
tests/           .pl programs plus checked-in expected output and run.sh
IMPROVEMENTS.md  prioritised backlog of known gaps
LICENSE          MIT
```

## Sources and licensing

Everything here is original code written for this exercise; no third-party
source, data or libraries were copied or downloaded. The language follows the
publicly documented Prolog/ISO conventions and the classic WAM design ideas
(heap/trail/choice points), which are concepts, not copied code. No external
data sets are used. `mpl` is provided under the MIT license (see `LICENSE`).
