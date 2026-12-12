CXX ?= g++
BUILD ?= build
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -I native/include
CAIRO := $(shell pkg-config --cflags --libs cairo x11)
CORE := native/src/core.cpp native/src/fixtures.cpp
JSON := native/src/json.cpp
VIEW := native/src/viewer.cpp

.PHONY: all tests view replay tools data verify clean

all: $(BUILD)/tiltpick-view $(BUILD)/tiltpick-replay $(BUILD)/core_tests \
     $(BUILD)/gen_assets $(BUILD)/gen_heatmap

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/core_tests: tests/core_tests.cpp $(CORE) native/include/tiltpick/core.h \
                     native/include/tiltpick/fixtures.h | $(BUILD)
	$(CXX) $(CXXFLAGS) $(CORE) tests/core_tests.cpp -o $@

$(BUILD)/tiltpick-replay: native/src/replay_main.cpp $(CORE) $(JSON) $(VIEW) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(CORE) $(JSON) $(VIEW) native/src/replay_main.cpp -o $@

$(BUILD)/tiltpick-view: native/src/viewer_app.cpp $(CORE) $(JSON) $(VIEW) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(CORE) $(JSON) $(VIEW) native/src/viewer_app.cpp \
	    $(CAIRO) -lpng -o $@

$(BUILD)/gen_assets: tools/gen_sample_assets.cpp $(CORE) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(CORE) tools/gen_sample_assets.cpp $(CAIRO) -lpng -o $@

$(BUILD)/gen_heatmap: tools/gen_heatmap.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) tools/gen_heatmap.cpp -lpng -o $@

# Regenerate the bundled sample sheet and heat raster from the generators.
data: $(BUILD)/gen_assets $(BUILD)/gen_heatmap
	$(BUILD)/gen_assets data
	$(BUILD)/gen_heatmap 600 500 data/sample_heat.pgm 2

tests: $(BUILD)/core_tests
	taskset -c 0 $(BUILD)/core_tests --bench

view: $(BUILD)/tiltpick-view
	$(BUILD)/tiltpick-view --data data --record $(BUILD)/session.json

replay: $(BUILD)/tiltpick-replay
	$(BUILD)/tiltpick-replay --grid data/sample_sheet.json $(BUILD)/session.json

verify: all
	tests/verify.sh

clean:
	rm -rf $(BUILD)
