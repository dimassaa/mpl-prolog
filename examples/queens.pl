% N-queens: place one queen per row without shared columns or diagonals.
% Demonstrates backtracking search, arithmetic, negation as failure, findall.

queens(N, Qs) :-
    numlist(1, N, Ns),
    queens(Ns, [], Qs).

queens([], Acc, Acc).
queens(Unplaced, Acc, Qs) :-
    select(Q, Unplaced, Rest),
    \+ attacks(Q, Acc),
    queens(Rest, [Q|Acc], Qs).

% Acc holds already placed queens, nearest row first.  A queen at column Q is
% attacked if any placed queen P sits at distance D = row difference.
attacks(Q, Ps) :- attacks(Q, Ps, 1).
attacks(Q, [P|_], D) :- Q =:= P + D.
attacks(Q, [P|_], D) :- Q =:= P - D.
attacks(Q, [P|Ps], D) :- D1 is D + 1, attacks(Q, Ps, D1).

:- ( queens(6, Qs), write(Qs), nl ).
:- ( findall(Qs, queens(8, Qs), L), length(L, N), write(N), nl ).
