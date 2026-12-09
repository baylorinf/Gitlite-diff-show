PYTHON ?= python3
TESTER_FLAGS ?=
TESTS := $(wildcard samples/[1-5]-*.in samples/Comp-*.in samples/Bonus-diff-*.in samples/Bonus-show-*.in)

.PHONY: default check clean

default: check

check:
	$(PYTHON) tester.py $(TESTER_FLAGS) $(TESTS)

clean:
	$(RM) out.txt
