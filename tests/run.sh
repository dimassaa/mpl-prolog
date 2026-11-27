#!/bin/sh
# Regression tests: each tests/tNN_*.pl is run and its stdout compared with the
# matching .out file.  Stderr is kept aside and shown only on failure.
set -u
cd "$(dirname "$0")/.." || exit 1
MPL=./mpl
fail=0

for t in tests/t*.pl; do
    base=${t%.pl}
    exp=$base.out
    act=$base.actual
    err=$base.stderr

    if ! "$MPL" -q "$t" </dev/null >"$act" 2>"$err"; then
        echo "FAIL $t (interpreter exit status)"
        sed 's/^/  stderr: /' "$err"
        fail=1
        rm -f "$act"
        continue
    fi

    if diff -u "$exp" "$act" >"$act.diff"; then
        echo "ok   $t"
        rm -f "$act" "$act.diff" "$err"
    else
        echo "FAIL $t"
        cat "$act.diff"
        fail=1
        rm -f "$act.diff"
    fi
done

if [ "$fail" -eq 0 ]; then
    echo "all tests passed"
else
    echo "some tests FAILED"
fi
exit "$fail"
