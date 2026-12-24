CXX := g++
CXXFLAGS := -std=c++20 -O3 -march=native -fno-math-errno -Wall -Wextra -Wpedantic -pthread
NN_CXXFLAGS := -std=c++20 -O3 -march=native -fno-math-errno -fno-trapping-math -fassociative-math -freciprocal-math -fno-signed-zeros -funroll-loops -Wall -Wextra -pthread

BUILD_DIR := build
ENGINE_OBJS := $(BUILD_DIR)/engine.o $(BUILD_DIR)/determinizer.o $(BUILD_DIR)/baseline_policies.o
SEARCH_OBJS := $(BUILD_DIR)/canonical_actions.o $(BUILD_DIR)/features.o $(BUILD_DIR)/nn.o $(BUILD_DIR)/expectimax.o $(BUILD_DIR)/ismcts.o
LAB_OBJS := $(BUILD_DIR)/trainer.o $(BUILD_DIR)/oracle.o

.PHONY: all test clean

all: $(BUILD_DIR)/shabbat_test $(BUILD_DIR)/shabbat_lab $(BUILD_DIR)/shabbat_lockdown_lab $(BUILD_DIR)/shabbat_gremlin_lab $(BUILD_DIR)/shabbat_gremlin_az

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/nn.o: src/nn.cpp | $(BUILD_DIR)
	$(CXX) $(NN_CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: src/%.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/shabbat_test: $(ENGINE_OBJS) $(SEARCH_OBJS) $(BUILD_DIR)/trainer.o $(BUILD_DIR)/oracle.o $(BUILD_DIR)/test_main.o
	$(CXX) $(CXXFLAGS) $^ -o $@

$(BUILD_DIR)/shabbat_lab: $(ENGINE_OBJS) $(SEARCH_OBJS) $(LAB_OBJS) $(BUILD_DIR)/lab_main.o
	$(CXX) $(CXXFLAGS) $^ -o $@

$(BUILD_DIR)/shabbat_lockdown_lab: src/lockdown_lab.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $< -o $@

$(BUILD_DIR)/shabbat_gremlin_lab: src/gremlin_lab.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $< -o $@

$(BUILD_DIR)/shabbat_gremlin_az: src/gremlin_az.cpp | $(BUILD_DIR)
	$(CXX) $(NN_CXXFLAGS) $< -o $@

test: $(BUILD_DIR)/shabbat_test
	./$(BUILD_DIR)/shabbat_test ../sim/tests/ts_parity_golden.json

clean:
	rm -rf $(BUILD_DIR)
