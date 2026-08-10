CXX      := g++
CXXFLAGS := -std=c++20 -O3 -march=native -Wall -Wextra -Iinclude
LDFLAGS  := -pthread

SRC := src/order_book.cpp src/matching_engine.cpp src/main.cpp
OBJ := $(SRC:.cpp=.o)
BIN := matching_engine

TEST_BIN := test_order_book

.PHONY: all clean run test

all: $(BIN)

$(BIN): $(OBJ)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

%.o: %.cpp
	$(CXX) $(CXXFLAGS) -c -o $@ $<

run: $(BIN)
	./$(BIN)

# Correctness tests: no threading involved, so -O2 (not -O3/-march=native)
# and no -pthread needed; sanitizers left off here for speed, use
# `make test-asan` for the instrumented version.
test: src/order_book.cpp src/test_order_book.cpp
	$(CXX) -std=c++20 -O2 -Wall -Wextra -Iinclude -o $(TEST_BIN) $^
	./$(TEST_BIN)

test-asan: src/order_book.cpp src/test_order_book.cpp
	$(CXX) -std=c++20 -O0 -g -fsanitize=address,undefined -Wall -Wextra -Iinclude -o $(TEST_BIN)_asan $^
	./$(TEST_BIN)_asan

clean:
	rm -f $(OBJ) $(BIN) $(TEST_BIN) $(TEST_BIN)_asan
