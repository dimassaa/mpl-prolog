% Integer arithmetic and comparisons.
:- ( X is 2 + 3 * 4, write(X), nl ).
:- ( X is (2 + 3) * 4, write(X), nl ).
:- ( X is 7 // 2, write(X), nl ).
:- ( X is 7 mod 2, write(X), nl ).
:- ( 3 < 5 -> write(lt) ; write(ge) ), nl.
:- ( findall(X, between(1, 5, X), L), write(L), nl ).
:- ( findall(X, between(1, 100, X), L), length(L, N), write(N), nl ).
:- ( X is 2 ^ 10, write(X), nl ).
:- ( X is abs(0 - 9), write(X), nl ).
