% Deep recursion must not consume C stack: the solver goal stack is explicit.
count_down(0).
count_down(N) :- N > 0, N1 is N - 1, count_down(N1).

:- ( count_down(50000), write(done_50k), nl ).
:- ( findall(X, between(1, 2000, X), L), length(L, N), write(N), nl ).
