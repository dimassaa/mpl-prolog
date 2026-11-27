% If-then-else, once/1, negation.
classify(N, small) :- N < 10, !.
classify(N, medium) :- N < 100, !.
classify(_, large).

:- ( classify(5, C), write(C), nl ).
:- ( classify(50, C), write(C), nl ).
:- ( classify(500, C), write(C), nl ).
:- ( ( member(X,[1,2,3]), X > 2 -> write(found) ; write(none) ), nl ).
:- ( ( member(X,[1,2,3]), X > 9 -> write(found) ; write(none) ), nl ).
:- ( once(member(X,[a,b])), write(X), nl ).
:- ( \+ member(z, [a,b]) -> write(absent) ; write(present) ), nl.
