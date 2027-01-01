# Host tests of the xlat-itlubs-auto core (ASan + UBSan). Run: make -C firmware/xlat-auto/test
# The per-edge/summary lines the test prints are compared with golden-lines.txt, which the
# web/benchmark-legacy parser test reads as well (one file, both sides).
CC ?= cc
CFLAGS = -std=gnu99 -O1 -g -Wall -Wextra -Wshadow -Werror -I../src \
         -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
BUILD = build

all: run

$(BUILD)/test_xa_core: test_xa_core.c ../src/xa_core.c ../src/xa_core.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ test_xa_core.c ../src/xa_core.c -lm

run: $(BUILD)/test_xa_core
	./$(BUILD)/test_xa_core $(BUILD)/lines.txt
	cmp $(BUILD)/lines.txt golden-lines.txt

# regenerate the golden file after an intended format change (then review the diff)
golden: $(BUILD)/test_xa_core
	./$(BUILD)/test_xa_core golden-lines.txt

clean:
	rm -rf $(BUILD)

.PHONY: all run golden clean
