# SPDX-License-Identifier: GPL-2.0-only
# See DESIGN.md, section 17.

MODE := debug
SAN  := address,undefined
CC   := clang
# One vendored copy of the libraries per mode; test and fuzz builds share it.
V    := build/vendor-$(MODE)
ifeq ($(MODE)-$(SAN),debug-address,undefined)
  B  := build/debug
else ifeq ($(MODE),debug)
  comma := ,
  B  := build/debug-$(subst $(comma),-,$(SAN))
else
  B  := build/$(MODE)
endif

SRC   := $(wildcard src/*.c)
TSRC  := $(wildcard tests/unit/*.c)
VSRC  := $(wildcard third_party/lua/*.c) \
         third_party/sqlite/sqlite3.c \
         $(addprefix third_party/argon2/src/,argon2.c core.c encoding.c ref.c thread.c blake2/blake2b.c)
OBJ   := $(SRC:%.c=$(B)/%.o)
TOBJ  := $(TSRC:%.c=$(B)/%.o)
VOBJ  := $(VSRC:third_party/%.c=$(V)/%.o)
CORE  := $(filter-out $(B)/src/main.o,$(OBJ)) $(VOBJ)
# A whole server, for the fuzz targets that need one.
FUZZOBJ := $(addprefix $(B)/tests/,fuzz/whole.o fuzz/standin.o unit/game.o unit/client.o unit/stage.o unit/program.o unit/dump.o)
# The tests replay what the fuzzer found.
REPLAY := $(patsubst %.c,$(B)/%.o,$(wildcard tests/fuzz/fuzz_*.c)) $(B)/tests/fuzz/whole.o

INC    := -Isrc -isystem third_party/lua -isystem third_party/sqlite \
          -isystem third_party/argon2/include -isystem third_party/argon2/src
CFLAGS := -std=c90 -pedantic-errors -Wall -Wextra -Wconversion -Werror \
          -Wstrict-prototypes -Wmissing-prototypes \
          -D_POSIX_C_SOURCE=200809L -MD -MP $(INC)
VFLAGS := -O2 -g -w -DSQLITE_THREADSAFE=2 -DSQLITE_OMIT_LOAD_EXTENSION \
          -DSQLITE_DQS=0 -DSQLITE_DEFAULT_MEMSTATUS=0 -DLUA_USE_POSIX -MD -MP $(INC)
LDLIBS := -lm -lpthread

ifeq ($(MODE),debug)
  CFLAGS  += -DBUILD_DEBUG -O1 -g3 -fno-omit-frame-pointer -fsanitize=$(SAN)
  LDFLAGS += -fsanitize=$(SAN)
  VFLAGS  += -DLUA_USE_APICHECK
  # ThreadSanitizer does not follow _longjmp, which Lua would choose.
  VFLAGS  += -D'LUAI_THROW(L,c)=longjmp((c)->b,1)' -D'luai_jmpbuf=jmp_buf' \
             -D'LUAI_TRY(L,c,a)=if (setjmp((c)->b) == 0) { a }'
  ifneq ($(findstring undefined,$(SAN)),)
    CFLAGS += -fno-sanitize-recover=undefined
  endif
else ifeq ($(MODE),release)
  CFLAGS  += -DBUILD_RELEASE -O2 -g -fstack-protector-strong
else
  $(error MODE must be debug or release)
endif

$(B)/mud: $(OBJ) $(VOBJ)
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@

# Some tests run the program itself.
$(B)/mudtest: $(CORE) $(TOBJ) $(REPLAY) | $(B)/mud
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(B)/fuzz_%: tests/fuzz/fuzz_%.c $(CORE) $(FUZZOBJ)
	$(CC) $(CFLAGS) -fsanitize=fuzzer $(filter %.c %.o,$^) $(LDLIBS) -o $@

$(B)/soak $(B)/siege: $(B)/%: $(B)/tests/soak/%.o $(CORE)
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@

# Not C90 and only for Linux: it takes the place of functions of the C library.
$(B)/liar.so: tests/soak/liar.c Makefile
	@mkdir -p $(@D)
	$(CC) -std=gnu99 -O2 -g -Wall -Wextra -Werror -fPIC -shared $< -ldl -o $@

$(V)/%.o: third_party/%.c Makefile
	@mkdir -p $(@D)
	$(CC) $(VFLAGS) -c $< -o $@

$(B)/tests/fuzz/fuzz_%.o: tests/fuzz/fuzz_%.c Makefile
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -DLLVMFuzzerTestOneInput=fuzz_$* -c $< -o $@

$(B)/%.o: %.c Makefile
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

# The fuzzer needs coverage from the core too, so it gets its own build of it.
FUZZSAN := address,undefined,fuzzer-no-link

.PHONY: test fuzz soak siege clean
.PRECIOUS: $(V)/%.o $(B)/%.o
test: $(B)/mudtest
	$< $(ARGS)
fuzz:
	@mkdir -p tests/corpus/$(T) build/corpus/$(T)
	$(MAKE) MODE=debug SAN=$(FUZZSAN) build/debug-address-undefined-fuzzer-no-link/fuzz_$(T)
	build/debug-address-undefined-fuzzer-no-link/fuzz_$(T) -artifact_prefix=build/corpus/$(T)- $(if $(filter play admin map signin,$(T)),-detect_leaks=0) $(FUZZARGS) build/corpus/$(T) tests/corpus/$(T)
soak:
	$(MAKE) MODE=release build/release/mud build/release/soak
	build/release/soak $(SOAKARGS)
siege: $(B)/mud $(B)/siege
	$(B)/siege --server $(B)/mud $(SIEGEARGS)
clean:
	rm -rf build

-include $(OBJ:.o=.d) $(TOBJ:.o=.d) $(VOBJ:.o=.d) $(FUZZOBJ:.o=.d) $(REPLAY:.o=.d) $(wildcard $(B)/fuzz_*.d $(B)/tests/soak/*.d)
