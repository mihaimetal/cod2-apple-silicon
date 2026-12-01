CAP = $(shell brew --prefix capstone)
GEN = gen
lift: lift.c
	clang -O2 -g -Wall -Wno-unused-function -I$(CAP)/include -o $@ $< -L$(CAP)/lib -lcapstone

# regenerate lifted C for the MP client
# functions replaced by host code (GHOOK) must stay guest calls so the hook runs
exclude.txt: $(wildcard ../src/*.c ../src/*.m)
	grep -h '^[[:space:]]*GHOOK(' $^ | grep -o 'GHOOK([^,]*, *"[^"]*"' | sed 's/.*"\(.*\)"/\1/' | sort -u > $@
gen: lift ../tools/cod2mp_i386 exclude.txt
	rm -rf $(GEN).new && mkdir -p $(GEN).new $(GEN) && ./lift ../tools/cod2mp_i386 -o $(GEN).new -x exclude.txt -stats 12
	rsync -rc --delete $(GEN).new/ $(GEN)/ && rm -rf $(GEN).new   # only touch changed files (avoids full rebuilds)

GEN_C = $(wildcard $(GEN)/*.c)
GEN_O = $(GEN_C:$(GEN)/%.c=build/%.o)
liblifted.a: $(GEN_O)
	rm -f $@ && ar rcs $@ $^
build/%.o: $(GEN)/%.c $(GEN)/lifted.h rt.h | build
	clang -O2 -w -c $< -o $@
build:
	mkdir -p build
.PHONY: gen
