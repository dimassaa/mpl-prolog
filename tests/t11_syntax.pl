% Syntax: quoted atoms, unary minus, precedence, writeq round-trip.
:- ( X = 'hello world', write(X), nl ).
:- ( writeq('hello world'), nl ).
:- ( X is -3 + 5, write(X), nl ).
:- ( X = (1 + 2) * 3, write(X), nl ).
:- ( X = 'don''t', write(X), nl ).
:- ( f(X) = f(1), write(X), nl ).
