% Cut: commit to a clause and prune alternatives.
max(X, Y, X) :- X >= Y, !.
max(X, Y, Y).

first_even(L, X) :- member(X, L), 0 =:= X mod 2, !.

:- ( max(3, 5, M), write(M), nl ).
:- ( max(7, 5, M), write(M), nl ).
% The cut inside first_even must be local to the findall sub-search.
:- ( findall(X, first_even([1,2,3,4], X), L), write(L), nl ).
% A cut at the top level of a query commits the whole query.
:- ( findall(X, ( member(X,[1,2,3]), X >= 2, ! ), L), write(L), nl ).
