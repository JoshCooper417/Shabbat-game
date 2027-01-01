CXX := g++
CXXFLAGS := -std=c++20 -O3 -march=native -fno-math-errno -Wall -Wextra -Wpedantic -pthread
NN_CXXFLAGS := -std=c++20 -O3 -march=native -fno-math-errno -fno-trapping-math -fassociative-math -freciprocal-math -fno-signed-zeros -funroll-loops -Wall -Wextra -pthread

BUILD_DIR := build
SPARE_DIR := $(BUILD_DIR)/spare
ENGINE_OBJS := $(BUILD_DIR)/engine.o $(BUILD_DIR)/determinizer.o $(BUILD_DIR)/baseline_policies.o
SEARCH_OBJS := $(BUILD_DIR)/canonical_actions.o $(BUILD_DIR)/features.o $(BUILD_DIR)/nn.o $(BUILD_DIR)/expectimax.o $(BUILD_DIR)/ismcts.o
LAB_OBJS := $(BUILD_DIR)/trainer.o $(BUILD_DIR)/oracle.o

COOP_SPARE_FLAGS := -DMAZ2_SPARE_SLOT=4 -DMAZ2_SPARE_GLOB=16 -DMAZ2_SPARE_ACTS=8
GREM_SPARE_FLAGS := -DGAZ2_SPARE_SLOT=4 -DGAZ2_SPARE_GLOB=16 -DGAZ2_SPARE_T_ACTS=8
GREM4_FLAGS := -DGAZ2_ALL4_MODE -DGAZ2_SPARE_SLOT=4 -DGAZ2_SPARE_GLOB=16 -DGAZ2_SPARE_T_ACTS=8
SPARE_SEARCH_OBJS := $(SPARE_DIR)/canonical_actions.o $(SPARE_DIR)/features.o $(SPARE_DIR)/nn.o $(SPARE_DIR)/expectimax.o $(SPARE_DIR)/ismcts.o
SPARE_LAB_OBJS := $(SPARE_DIR)/trainer.o $(SPARE_DIR)/oracle.o

.PHONY: all test clean

all: $(BUILD_DIR)/shabbat_test $(BUILD_DIR)/shabbat_lab $(BUILD_DIR)/shabbat_lockdown_lab $(BUILD_DIR)/shabbat_gremlin_lab $(BUILD_DIR)/shabbat_gremlin_az $(BUILD_DIR)/shabbat_lab_spare $(BUILD_DIR)/shabbat_gremlin_az_spare $(BUILD_DIR)/shabbat_gremlin4_az

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(SPARE_DIR):
	mkdir -p $(SPARE_DIR)

$(BUILD_DIR)/nn.o: src/nn.cpp | $(BUILD_DIR)
	$(CXX) $(NN_CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/%.o: src/%.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(SPARE_DIR)/nn.o: src/nn.cpp | $(SPARE_DIR)
	$(CXX) $(NN_CXXFLAGS) $(COOP_SPARE_FLAGS) -MMD -MP -c $< -o $@

$(SPARE_DIR)/%.o: src/%.cpp | $(SPARE_DIR)
	$(CXX) $(CXXFLAGS) $(COOP_SPARE_FLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/shabbat_test: $(ENGINE_OBJS) $(SEARCH_OBJS) $(BUILD_DIR)/trainer.o $(BUILD_DIR)/oracle.o $(BUILD_DIR)/test_main.o
	$(CXX) $(CXXFLAGS) $^ -o $@

$(BUILD_DIR)/shabbat_lab: $(ENGINE_OBJS) $(SEARCH_OBJS) $(LAB_OBJS) $(BUILD_DIR)/lab_main.o
	$(CXX) $(CXXFLAGS) $^ -o $@

$(BUILD_DIR)/shabbat_lab_spare: $(ENGINE_OBJS) $(SPARE_SEARCH_OBJS) $(SPARE_LAB_OBJS) $(SPARE_DIR)/lab_main.o
	$(CXX) $(CXXFLAGS) $^ -o $@

$(BUILD_DIR)/shabbat_lockdown_lab: src/lockdown_lab.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -MMD -MP -MF $@.d $< -o $@

$(BUILD_DIR)/shabbat_gremlin_lab: src/gremlin_lab.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -MMD -MP -MF $@.d $< -o $@

$(BUILD_DIR)/shabbat_gremlin_az: src/gremlin_az.cpp | $(BUILD_DIR)
	$(CXX) $(NN_CXXFLAGS) -MMD -MP -MF $@.d $< -o $@

$(BUILD_DIR)/shabbat_gremlin_az_spare: src/gremlin_az.cpp | $(BUILD_DIR)
	$(CXX) $(NN_CXXFLAGS) $(GREM_SPARE_FLAGS) -MMD -MP -MF $@.d $< -o $@

$(BUILD_DIR)/shabbat_gremlin4_az: src/gremlin_az.cpp | $(BUILD_DIR)
	$(CXX) $(NN_CXXFLAGS) $(GREM4_FLAGS) -MMD -MP -MF $@.d $< -o $@

test: $(BUILD_DIR)/shabbat_test
	./$(BUILD_DIR)/shabbat_test ../sim/tests/ts_parity_golden.json

clean:
	rm -rf $(BUILD_DIR)

-include $(wildcard $(BUILD_DIR)/*.d $(SPARE_DIR)/*.d)
