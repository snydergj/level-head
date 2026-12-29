# PC-side checks. ARDUINOJSON points at ArduinoJson's src folder.
ARDUINOJSON ?= .pio/libdeps/level-head/ArduinoJson/src
CXXFLAGS = -std=c++17 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ilib/core -I$(ARDUINOJSON)
CORE = lib/core/lh_app.cpp lib/core/lh_canvas.cpp lib/core/lh_ui.cpp lib/core/qrcodegen.cpp
all: build/tests build/sim
build/%.o: lib/core/%.cpp $(wildcard lib/core/*.h)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -c $< -o $@
build/tests: test/tests.cpp $(CORE:lib/core/%.cpp=build/%.o)
	$(CXX) $(CXXFLAGS) $^ -o $@
build/sim: tools/sim.cpp $(CORE:lib/core/%.cpp=build/%.o)
	$(CXX) $(CXXFLAGS) $^ -o $@
test: build/tests
	./build/tests
.PHONY: all test
