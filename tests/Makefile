SRC := $(wildcard ../source/core/*.cpp ../source/mtp/*.cpp ../source/install/*.cpp ../source/saves/*.cpp ../source/web/*.cpp ../source/platform/host/*.cpp)
QR := build/qr.o
build/qr.o: ../source/qr/qrcodegen.c
	@mkdir -p build
	gcc -std=c11 -O2 -c $< -o $@
FLAGS := -std=c++20 -O1 -g -Wall -Wextra -I../source -I. -Ifake_libnx
NX := fake_nx.cpp ../source/platform/switch/usb.cpp
HDR := $(wildcard ../source/*/*.hpp ../source/*/*/*.hpp *.hpp)
CORE := ../source/app/core.cpp ../source/app/update.cpp
build/tests: tests.cpp $(NX) $(SRC) $(CORE) $(HDR) $(QR)
	@mkdir -p build
	g++ $(FLAGS) $(SAN) -o $@ tests.cpp $(NX) $(SRC) $(CORE) $(QR) -lz -lzstd -lpthread
build/saves: saves_test.cpp $(SRC) $(HDR) $(QR)
	@mkdir -p build
	g++ $(FLAGS) $(SAN) -o $@ saves_test.cpp $(SRC) $(QR) -lz -lzstd -lpthread
build/pack: pack_test.cpp $(SRC) $(HDR) $(QR)
	@mkdir -p build
	g++ $(FLAGS) $(SAN) -o $@ pack_test.cpp $(SRC) $(QR) -lz -lzstd -lpthread
build/drives: drives_test.cpp $(SRC) $(CORE) $(HDR) $(QR)
	@mkdir -p build
	g++ $(FLAGS) $(SAN) -o $@ drives_test.cpp $(SRC) $(CORE) $(QR) -lz -lzstd -lpthread
check: build/tests build/saves build/pack build/drives
	./build/tests
	./build/saves
	./build/pack
	./build/drives
sanitize:
	@mkdir -p build
	g++ $(FLAGS) -fsanitize=address,undefined -o build/tests-asan tests.cpp $(NX) $(SRC) $(CORE) $(QR) -lz -lzstd -lpthread && ./build/tests-asan
	g++ $(FLAGS) -fsanitize=address,undefined -o build/drives-asan drives_test.cpp $(SRC) $(CORE) $(QR) -lz -lzstd -lpthread && ./build/drives-asan
	g++ $(FLAGS) -fsanitize=thread -o build/drives-tsan drives_test.cpp $(SRC) $(CORE) $(QR) -lz -lzstd -lpthread && ./build/drives-tsan
	g++ $(FLAGS) -fsanitize=thread -o build/tests-tsan tests.cpp $(NX) $(SRC) $(CORE) $(QR) -lz -lzstd -lpthread && ./build/tests-tsan
.PHONY: check sanitize
APP := $(wildcard ../source/app/*.cpp ../source/ui/*.cpp)
build/shots-bin: shots.cpp $(SRC) $(APP) $(HDR) $(QR)
	@mkdir -p build
	g++ $(FLAGS) -DNXDROP_VERSION='"$(shell cat ../VERSION)"' $(shell sdl2-config --cflags) -o $@ shots.cpp $(SRC) $(APP) -lSDL2 -lSDL2_ttf -lSDL2_image $(QR) -lz -lzstd -lpthread
monkey: build/shots-bin
	SDL_VIDEODRIVER=dummy ./build/shots-bin monkey 40
.PHONY: monkey
shots: build/shots-bin
	SDL_VIDEODRIVER=dummy ./build/shots-bin build/shots 720
.PHONY: shots
# every screen in every language: nothing cut, nothing on top of something else
LANGS := en de es fr it nl pt pt-BR ru ja ko zh-Hans zh-Hant
# Three at a time only if each gets a network of its own, otherwise the consoles of two languages find each other.
ALONE := $(shell unshare -rn true 2>/dev/null && command -v ip >/dev/null && echo unshare -rn)
UP := $(if $(ALONE),ip link set lo up;)
SIDE := $(if $(ALONE),3,1)
langs: build/shots-bin
	@bash fonts.sh
	@rm -f build/lang-*.log; printf '%s\n' $(LANGS) | SDL_VIDEODRIVER=dummy xargs -P $(SIDE) -I{} $(ALONE) sh -c '$(UP) ./build/shots-bin build/lang/{} 720 light {} > build/lang-{}.log 2>&1 || echo {} >> build/lang-bad.log'
	@grep -h '^  \|faults' build/lang-*.log | cut -c1-240; [ ! -f build/lang-bad.log ] && echo "languages on the screen: every picture in $(words $(LANGS)) languages, 0 wrong"
.PHONY: langs
foreign: libmtp_test.sh mtp_server.cpp libusb_shim.c $(SRC) $(HDR) $(QR)
	@mkdir -p build/shim
	gcc -shared -fPIC -o build/shim/libusb-1.0.so.0 libusb_shim.c
	g++ -std=c++20 -O1 -I../source -I. -o build/mtp_server mtp_server.cpp $(SRC) $(QR) -lz -lzstd -lpthread
	./libmtp_test.sh
.PHONY: foreign
# Against nsz itself (pip install nsz).
nsz: unpack.cpp nsz_test.py $(SRC) $(HDR) $(QR)
	@mkdir -p build
	g++ $(FLAGS) -O2 -o build/unpack unpack.cpp $(SRC) $(QR) -lz -lzstd -lpthread
	python3 nsz_test.py build/unpack
.PHONY: nsz
build/web_server: web_server.cpp $(SRC) $(CORE) $(HDR) $(QR)
	@mkdir -p build
	g++ $(FLAGS) $(SAN) -DNXDROP_VERSION='"test"' -o $@ web_server.cpp $(SRC) $(CORE) $(QR) -lz -lzstd -lpthread
web: build/web_server
	python3 web_test.py build/web_server
.PHONY: web
