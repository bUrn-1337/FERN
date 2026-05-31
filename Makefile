CXX      := g++
CXXFLAGS := -std=c++17 -Wall -Wextra -Wpedantic -pthread -O2

SRC := src

# ─── Server ──────────────────────────────────────────────────────────────────
SERVER_SRCS := \
    $(SRC)/main_server.cpp        \
    $(SRC)/server/server.cpp      \
    $(SRC)/server/session.cpp     \
    $(SRC)/server/filestore.cpp   \
    $(SRC)/server/lru_cache.cpp

SERVER_BIN := fern_server

# ─── Client ──────────────────────────────────────────────────────────────────
CLIENT_SRCS := \
    $(SRC)/main_client.cpp        \
    $(SRC)/client/client.cpp

CLIENT_BIN := fern_client

# ─── Stress test ─────────────────────────────────────────────────────────────
# Links server + client code together under a single test main().
STRESS_SRCS := \
    tests/concurrent_test.cpp     \
    $(SRC)/server/server.cpp      \
    $(SRC)/server/session.cpp     \
    $(SRC)/server/filestore.cpp   \
    $(SRC)/server/lru_cache.cpp   \
    $(SRC)/client/client.cpp

STRESS_BIN := fern_stress_test

# ─── Targets ─────────────────────────────────────────────────────────────────

.PHONY: all server client stress clean

all: server client

server: $(SERVER_SRCS)
	$(CXX) $(CXXFLAGS) -I$(SRC) $(SERVER_SRCS) -o $(SERVER_BIN)
	@echo "Built: $(SERVER_BIN)"

client: $(CLIENT_SRCS)
	$(CXX) $(CXXFLAGS) -I$(SRC) $(CLIENT_SRCS) -o $(CLIENT_BIN)
	@echo "Built: $(CLIENT_BIN)"

stress: $(STRESS_SRCS)
	$(CXX) $(CXXFLAGS) -I$(SRC) $(STRESS_SRCS) -o $(STRESS_BIN)
	@echo "Built: $(STRESS_BIN)"

clean:
	rm -f $(SERVER_BIN) $(CLIENT_BIN) $(STRESS_BIN)
	@echo "Cleaned."
