% List predicates from the prelude plus findall.
:- ( append([1,2], [3,4], L), write(L), nl ).
:- ( reverse([1,2,3], R), write(R), nl ).
% fail forces backtracking, so the directive itself succeeds at `true`.
:- ( member(X, [a,b,c]), write(X), nl, fail ; true ).
:- ( findall(X, member(X, [a,b,c]), L), write(L), nl ).
:- ( length([a,b,c], N), write(N), nl ).
:- ( select(2, [1,2,3], R), write(R), nl ).
:- ( numlist(1, 5, L), write(L), nl ).
:- ( append(X, [3], [1,2,3]), write(X), nl ).
