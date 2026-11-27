% Family relations: recursion, findall, list building.

parent(tom, bob).
parent(bob, ann).
parent(bob, pat).
parent(pat, jim).

grandparent(X, Z) :- parent(X, Y), parent(Y, Z).

ancestor(X, Y) :- parent(X, Y).
ancestor(X, Y) :- parent(X, Z), ancestor(Z, Y).

:- ( findall(X, grandparent(tom, X), L), write(L), nl ).
:- ( findall(X, ancestor(tom, X), L), write(L), nl ).
:- ( findall(X, ancestor(X, jim), L), write(L), nl ).
