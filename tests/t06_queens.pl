% N-queens regression: known counts 4 for N=6 and 92 for N=8.
queens(N, Qs) :-
    numlist(1, N, Ns),
    queens(Ns, [], Qs).

queens([], Acc, Acc).
queens(Unplaced, Acc, Qs) :-
    select(Q, Unplaced, Rest),
    \+ attacks(Q, Acc),
    queens(Rest, [Q|Acc], Qs).

attacks(Q, Ps) :- attacks(Q, Ps, 1).
attacks(Q, [P|_], D) :- Q =:= P + D.
attacks(Q, [P|_], D) :- Q =:= P - D.
attacks(Q, [P|Ps], D) :- D1 is D + 1, attacks(Q, Ps, D1).

:- ( queens(6, Qs), write(Qs), nl ).
:- ( findall(Qs, queens(6, Qs), L), length(L, N), write(N), nl ).
:- ( findall(Qs, queens(8, Qs), L), length(L, N), write(N), nl ).
