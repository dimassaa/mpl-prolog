CC      ?= cc
CFLAGS  ?= -O2 -std=c11 -Wall -Wextra -pedantic
TARGET   = mpl

all: $(TARGET)

$(TARGET): src/mpl.c
	$(CC) $(CFLAGS) -o $@ $<

test: $(TARGET)
	./tests/run.sh

clean:
	rm -f $(TARGET)

.PHONY: all test clean
