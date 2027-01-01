# window-buttons.so for the Hyprland installed on this machine. After an update of Hyprland: `make clean test install`,
# then set BUILT_FOR in windowbuttons.lua.
B      := build
PREFIX ?= $(HOME)/.local/lib
CXX    ?= g++
WARN   := -Wall -Wextra
FLAGS  := -O2 -g1 -fPIC $(WARN)
CAIRO   = $(shell pkg-config --cflags pangocairo | sed 's/-I/-isystem /g')
HOST    = $(shell pkg-config --cflags hyprland lua pangocairo | sed 's/-I/-isystem /g')

all: $(B)/window-buttons.so

$(B):
	mkdir -p $@
$(B)/titlebar.o: titlebar.cpp titlebar.hpp | $(B)
	$(CXX) -std=c++23 $(FLAGS) $(CAIRO) -c $< -o $@
# -fno-gnu-unique: without it the library could never be unloaded
$(B)/plugin.o: plugin.cpp titlebar.hpp | $(B)
	$(CXX) -std=c++26 $(FLAGS) -fno-gnu-unique $(HOST) -c $< -o $@
# Hyprland itself provides its own symbols, GLES, Lua, cairo and pango
$(B)/window-buttons.so: $(B)/titlebar.o $(B)/plugin.o
	$(CXX) -shared -Wl,-z,relro,-z,now $^ -o $@

$(B)/test: tests/titlebar_test.cpp $(B)/titlebar.o
	$(CXX) -std=c++23 $(FLAGS) $(CAIRO) $^ -o $@ $(shell pkg-config --libs pangocairo)
test: $(B)/test
	$(B)/test

# The same with the address and undefined behavior sanitizers. fontconfig and pango keep their caches: no leak check there
test-asan: | $(B)
	$(CXX) -std=c++23 -O1 -g $(WARN) -fsanitize=address,undefined -fno-sanitize-recover=all $(CAIRO) tests/titlebar_test.cpp titlebar.cpp \
		-o $(B)/test-asan $(shell pkg-config --libs pangocairo)
	ASAN_OPTIONS=detect_leaks=0 $(B)/test-asan

# Moved into place, never written over: the running Hyprland has the old file mapped
install: $(B)/window-buttons.so
	mkdir -p $(PREFIX)
	cp $< $(PREFIX)/window-buttons.so.tmp && mv $(PREFIX)/window-buttons.so.tmp $(PREFIX)/window-buttons.so

clean:
	rm -rf $(B)

.PHONY: all test test-asan install clean
