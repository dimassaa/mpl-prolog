% Symbolic differentiation of integer expressions.
% d(X, Expr, Derivative).  Output is deliberately unsimplified.

d(X, X, 1) :- !.
d(_, C, 0) :- number(C), !.
d(X, A + B, DA + DB) :- d(X, A, DA), d(X, B, DB).
d(X, A - B, DA - DB) :- d(X, A, DA), d(X, B, DB).
d(X, A * B, DA * B + A * DB) :- d(X, A, DA), d(X, B, DB).
d(X, A ^ N, N * A ^ N1 * DA) :-
    number(N),
    N1 is N - 1,
    d(X, A, DA).

:- ( d(x, x * x + 3, D), write(D), nl ).
:- ( d(x, 2 * x ^ 3, D), write(D), nl ).
