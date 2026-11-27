% Unification, occurs check, type tests.
:- ( X = 42, write(X), nl ).
:- ( f(A, b) = f(7, B), write(A), write(' '), write(B), nl ).
:- ( ( a = b -> write(bad) ; write(no_unify) ), nl ).
% mpl always uses the occurs check, so X = f(X) must fail.
:- ( \+ (Y = f(Y)) -> write(no_cycle) ; write(cycle) ), nl.
:- ( Z = 3, Z = 3, write(ok), nl ).
:- ( X = a, X \= b -> write(differs) ; write(same) ), nl.
:- ( atom(foo), integer(7), compound(f(a)) -> write(types_ok) ; write(types_bad) ), nl.
:- ( var(V) -> write(unbound) ; write(bound) ), nl.
