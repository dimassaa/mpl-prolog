% Term inspection and construction: functor/3, arg/3, =../2, prelude helpers.
:- ( foo(a,b) =.. L, write(L), nl ).
:- ( T =.. [bar, 1, 2], write(T), nl ).
:- ( functor(foo(a,b), F, N), write(F), write('/'), write(N), nl ).
:- ( arg(2, foo(a,b), A), write(A), nl ).
:- ( last([1,2,3], X), write(X), nl ).
:- ( nth0(1, [a,b,c], X), write(X), nl ).
:- ( forall(member(X,[1,2,3]), X > 0) -> write(all_pos) ; write(not_all) ), nl.
:- ( findall(X-Y, (member(X,[1,2,3]), Y is X*X), L), write(L), nl ).
